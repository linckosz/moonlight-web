/*
 * MoonlightWeb — native capture & encoding engine.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include "VaapiEncoder.h"

#include "../../core/Log.h"
#include "../../core/Selector.h"
#include "../Nv12Upload.h"
#include "../ParameterSets.h"
#include "../RateControl.h"

#include <fcntl.h>
#include <unistd.h>
#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>
#include <va/va_enc_av1.h>
#include <va/va_enc_h264.h>
#include <va/va_enc_hevc.h>

#include <algorithm>
#include <cstring>

namespace mw::native::encode {
namespace {

std::string vaText(VAStatus status)
{
    return vaErrorStr(status);
}

/// Five reconstructed pictures: the one being written and four that may still
/// be referenced. Two would be enough for a stream that always predicts from
/// the previous frame — but a receiver that names a frame it never got needs
/// the encoder to reach FURTHER BACK, to a picture it still has, and the depth
/// of that reach is the number of frames a loss report may lag behind. Four is
/// what the three Windows encoders were measured with (design §9.10), and the
/// cost there was nil: no B-frames and no lookahead means nothing waits.
constexpr int kReconSurfaces = 5;

/// How many of them a picture may choose between — the DPB the sequence
/// announces.
constexpr int kMaxReferences = kReconSurfaces - 1;

/// A coded buffer sized for the worst frame, not the average: an I-frame at a
/// high bitrate on a busy desktop. Undersizing this fails on exactly that frame.
size_t codedBufferSize(int width, int height)
{
    return static_cast<size_t>(width) * height * 3 / 2 + 65536;
}

/// A misc-parameter buffer: the VA header followed by the payload.
///
/// Built as bytes because VAEncMiscParameterBuffer ends in a flexible array
/// member, which C++ will not let sit at the head of a wrapper struct. Same
/// construction FFmpeg uses; the alternative, a struct with the header first,
/// does not compile.
template <typename T>
bool createMisc(VADisplay display, VAContextID context, VAEncMiscParameterType type,
                const T& payload, VABufferID& out)
{
    std::vector<uint8_t> bytes(sizeof(VAEncMiscParameterBuffer) + sizeof(T), 0);
    auto* header = reinterpret_cast<VAEncMiscParameterBuffer*>(bytes.data());
    header->type = type;
    std::memcpy(header->data, &payload, sizeof(T));
    return vaCreateBuffer(display, context, VAEncMiscParameterBufferType,
                          static_cast<unsigned>(bytes.size()), 1, bytes.data(),
                          &out) == VA_STATUS_SUCCESS;
}

/// One frame's band of the rolling intra-refresh wave. The unit is the codec's
/// own block — macroblocks for H.264, CTBs for HEVC — which is why the caller
/// passes the width already counted in them, and why this is shared: the wave
/// itself is the same idea on both, and one copy keeps it that way.
VABufferID refreshBand(VADisplay display, VAContextID context, int position, int bandWidth)
{
    VAEncMiscParameterRIR rir = {};
    rir.rir_flags.bits.enable_rir_column = 1;
    rir.intra_insertion_location = static_cast<uint32_t>(position);
    rir.intra_insert_size = static_cast<uint32_t>(bandWidth);
    rir.qp_delta_for_inserted_intra = 0;
    VABufferID id = VA_INVALID_ID;
    if (!createMisc(display, context, VAEncMiscParameterTypeRIR, rir, id)) return VA_INVALID_ID;
    return id;
}

/// What a driver that wants the headers from us must be able to take: the
/// sequence (VPS, SPS), the picture (PPS) and every slice header.
constexpr unsigned kPackedHeaders =
    VA_ENC_PACKED_HEADER_SEQUENCE | VA_ENC_PACKED_HEADER_PICTURE | VA_ENC_PACKED_HEADER_SLICE;

/// One NAL unit handed to the driver as a packed header: the parameter buffer
/// that says what it is, then its bytes. Annex-B with emulation prevention in
/// place, which is what `has_emulation_bytes` promises.
bool addPacked(VADisplay display, VAContextID context, VAEncPackedHeaderType type,
               const std::vector<uint8_t>& nal, std::vector<VABufferID>& buffers)
{
    VAEncPackedHeaderParameterBuffer param = {};
    param.type = type;
    param.bit_length = static_cast<uint32_t>(nal.size() * 8);
    param.has_emulation_bytes = 1;
    VABufferID paramId = VA_INVALID_ID;
    if (vaCreateBuffer(display, context, VAEncPackedHeaderParameterBufferType, sizeof(param), 1,
                       &param, &paramId) != VA_STATUS_SUCCESS)
        return false;
    buffers.push_back(paramId);
    VABufferID dataId = VA_INVALID_ID;
    if (vaCreateBuffer(display, context, VAEncPackedHeaderDataBufferType,
                       static_cast<unsigned>(nal.size()), 1, const_cast<uint8_t*>(nal.data()),
                       &dataId) != VA_STATUS_SUCCESS)
        return false;
    buffers.push_back(dataId);
    return true;
}

} // namespace

bool carriesParameterSets(const std::vector<uint8_t>& bitstream, Codec codec)
{
    bool sps = false;
    bool pps = false;
    for (size_t i = 0; i + 3 < bitstream.size(); ++i) {
        if (bitstream[i] != 0 || bitstream[i + 1] != 0 || bitstream[i + 2] != 1) continue;
        const uint8_t header = bitstream[i + 3];
        if (codec == Codec::Hevc) {
            const uint8_t type = static_cast<uint8_t>((header >> 1) & 0x3F);
            if (type == 33) sps = true; // SPS_NUT
            if (type == 34) pps = true; // PPS_NUT
        } else {
            const uint8_t type = static_cast<uint8_t>(header & 0x1F);
            if (type == 7) sps = true;
            if (type == 8) pps = true;
        }
        if (sps && pps) return true;
    }
    // AV1 has no NAL units and no separate parameter sets — its sequence header
    // is an OBU inside the frame, and renderAv1() is unreachable anyway.
    return codec == Codec::Av1;
}

bool doublesParameterSets(const std::vector<uint8_t>& bitstream, Codec codec)
{
    int sps = 0;
    for (size_t i = 0; i + 3 < bitstream.size(); ++i) {
        if (bitstream[i] != 0 || bitstream[i + 1] != 0 || bitstream[i + 2] != 1) continue;
        const uint8_t header = bitstream[i + 3];
        const bool isSps =
            codec == Codec::Hevc ? ((header >> 1) & 0x3F) == 33 : (header & 0x1F) == 7;
        if (isSps && ++sps > 1) return true;
    }
    return false;
}

struct VaapiEncoder::Impl
{
    int renderFd = -1;
    VADisplay display = nullptr;
    VAProfile profile = VAProfileNone;
    VAConfigID config = VA_INVALID_ID;
    VAContextID context = VA_INVALID_ID;

    VASurfaceID input = VA_INVALID_SURFACE;
    /// The image uploadI420() copies through where the driver will not map the
    /// input surface itself (vaDeriveImage refused once: not asked again).
    VAImage uploadImage = {};
    bool haveUploadImage = false;
    bool deriveRefused = false;
    VASurfaceID recon[kReconSurfaces] = {};
    int reconCurrent = 0;
    VABufferID coded = VA_INVALID_ID;

    /// What each reconstruction surface holds. `engineFrame` is the number the
    /// RECEIVER knows a picture by (EncodedFrame::frameNumber) — the only name
    /// it can use to say which one it never got; `picNum` is the number the
    /// BITSTREAM knows it by (frame_num for H.264, POC for HEVC), which counts
    /// from the last IDR. Keeping both is the whole trick: invalidation speaks
    /// the first language and the parameter buffers speak the second.
    struct ReconState
    {
        uint32_t engineFrame = 0;
        uint32_t picNum = 0;
        bool valid = false;
    };
    ReconState reconState[kReconSurfaces] = {};

    /// The slot the picture being encoded predicts from, chosen by encode()
    /// before the parameters are built. -1 for an IDR, which predicts from
    /// nothing.
    int referenceSlot = -1;

    /// The exported DMA-BUF descriptor of the input surface: the fds are ours
    /// to close at stop().
    VADRMPRIMESurfaceDescriptor exported = {};
    bool haveExport = false;

    /// The driver takes VPS/SPS/PPS and slice headers from us (kPackedHeaders)
    /// — asked of it at init, used only once it has shown it needs them.
    bool packedHeadersOffered = false;
    /// This encoder hands the driver every header (see ParameterSets.h).
    bool packedHeaders = false;
    bool rollingColumnRefresh = false;
};

VaapiEncoder::VaapiEncoder()
    : d(std::make_unique<Impl>())
{}

VaapiEncoder::~VaapiEncoder()
{
    stop();
}

bool VaapiEncoder::openDisplay(const std::string& renderNode, std::string& error)
{
    d->renderFd = ::open(renderNode.c_str(), O_RDWR | O_CLOEXEC);
    if (d->renderFd < 0) {
        error = "cannot open the render node " + renderNode;
        return false;
    }
    d->display = vaGetDisplayDRM(d->renderFd);
    if (!d->display) {
        error = "VA-API has no display for " + renderNode;
        return false;
    }
    int major = 0, minor = 0;
    const VAStatus status = vaInitialize(d->display, &major, &minor);
    if (status != VA_STATUS_SUCCESS) {
        error = "VA-API failed to initialize: " + vaText(status);
        d->display = nullptr;
        return false;
    }
    log::info(std::string("[native] VA-API ") + std::to_string(major) + "." +
              std::to_string(minor) + ": " + vaQueryVendorString(d->display));
    return true;
}

bool VaapiEncoder::chooseProfile(Codec codec, std::string& error)
{
    // Best profile the driver offers for the codec, with a real encode
    // entrypoint. Asked of the driver rather than assumed: the same libva sits
    // over silicon that spans a decade.
    const int count = vaMaxNumProfiles(d->display);
    std::vector<VAProfile> profiles(static_cast<size_t>(count));
    int have = 0;
    if (vaQueryConfigProfiles(d->display, profiles.data(), &have) != VA_STATUS_SUCCESS) {
        error = "VA-API cannot list its profiles";
        return false;
    }
    profiles.resize(static_cast<size_t>(have));

    const auto supportsEncode = [&](VAProfile p) {
        const int n = vaMaxNumEntrypoints(d->display);
        std::vector<VAEntrypoint> entrypoints(static_cast<size_t>(n));
        int got = 0;
        if (vaQueryConfigEntrypoints(d->display, p, entrypoints.data(), &got) != VA_STATUS_SUCCESS)
            return false;
        for (int i = 0; i < got; ++i)
            if (entrypoints[static_cast<size_t>(i)] == VAEntrypointEncSlice) return true;
        return false;
    };
    const auto pick = [&](std::initializer_list<VAProfile> wanted) {
        for (VAProfile w : wanted)
            for (VAProfile p : profiles)
                if (p == w && supportsEncode(p)) return w;
        return VAProfileNone;
    };

    switch (codec) {
    case Codec::H264:
        d->profile = pick({VAProfileH264High, VAProfileH264Main, VAProfileH264ConstrainedBaseline});
        break;
    case Codec::Hevc: d->profile = pick({VAProfileHEVCMain}); break;
    case Codec::Av1: d->profile = pick({VAProfileAV1Profile0}); break;
    }
    if (d->profile == VAProfileNone) {
        error = std::string("this GPU has no VA-API encoder for ") + toString(codec);
        return false;
    }
    return true;
}

bool VaapiEncoder::createSurfaces(std::string& error)
{
    VAStatus status =
        vaCreateSurfaces(d->display, VA_RT_FORMAT_YUV420, static_cast<unsigned>(m_Width),
                         static_cast<unsigned>(m_Height), &d->input, 1, nullptr, 0);
    if (status != VA_STATUS_SUCCESS) {
        error = "could not allocate the input surface: " + vaText(status);
        return false;
    }
    status =
        vaCreateSurfaces(d->display, VA_RT_FORMAT_YUV420, static_cast<unsigned>(m_Width),
                         static_cast<unsigned>(m_Height), d->recon, kReconSurfaces, nullptr, 0);
    if (status != VA_STATUS_SUCCESS) {
        error = "could not allocate the reconstruction surfaces: " + vaText(status);
        return false;
    }
    return true;
}

bool VaapiEncoder::exportInput(std::string& error)
{
    // Two layers, one per plane, so GlConvert can view each as its own image —
    // R8 for the luma, GR88 for the chroma — and render into them separately.
    const VAStatus status = vaExportSurfaceHandle(
        d->display, d->input, VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
        VA_EXPORT_SURFACE_WRITE_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS, &d->exported);
    if (status != VA_STATUS_SUCCESS) {
        error = "could not export the input surface: " + vaText(status);
        return false;
    }
    d->haveExport = true;
    if (d->exported.num_layers != 2) {
        error = "the input surface exported with " + std::to_string(d->exported.num_layers) +
                " layers, not the two NV12 planes";
        return false;
    }
    m_Input = convert::Nv12Target{};
    m_Input.width = m_Width;
    m_Input.height = m_Height;
    m_Input.modifier = d->exported.objects[0].drm_format_modifier;
    m_Input.fdY = d->exported.objects[d->exported.layers[0].object_index[0]].fd;
    m_Input.offsetY = d->exported.layers[0].offset[0];
    m_Input.pitchY = d->exported.layers[0].pitch[0];
    m_Input.fdUV = d->exported.objects[d->exported.layers[1].object_index[0]].fd;
    m_Input.offsetUV = d->exported.layers[1].offset[0];
    m_Input.pitchUV = d->exported.layers[1].pitch[0];
    return true;
}

bool VaapiEncoder::init(const std::string& renderNode, Codec codec, int width, int height, int fps,
                        int bitrateKbps, bool intraRefresh, const EncoderTuning& tuning,
                        std::string& error)
{
    stop();
    d = std::make_unique<Impl>();

    if (width <= 0 || height <= 0) {
        error = "invalid encoder parameters";
        return false;
    }
    m_Codec = codec;
    m_Width = width & ~1;
    m_Height = height & ~1;
    // H.264 carries a cropping window in its sequence parameters, so a picture
    // that is not a whole number of macroblocks is padded and cropped back.
    // HEVC's VA-API sequence buffer has no such field and the driver writes the
    // SPS, so the only honest coded size is a whole number of minimum coding
    // blocks. Rounding each side on its own would be enough to encode it — and
    // would stretch the picture, since 1366x768 becomes 1360x768, a desktop
    // 0.4% wider than it is. Both sides come down together instead
    // (alignedToBlocks), which costs a few more pixels and keeps the shape:
    // 1352x760. Every common resolution is already whole blocks — 1920x1080
    // included — so this costs nothing where it costs nothing.
    if (codec == Codec::Hevc) {
        const FrameSize aligned = alignedToBlocks(FrameSize{m_Width, m_Height}, 8);
        if (aligned.width != m_Width || aligned.height != m_Height)
            log::info("[native] VA-API HEVC: " + std::to_string(m_Width) + "x" +
                      std::to_string(m_Height) +
                      " is not a whole number of 8-pixel blocks — "
                      "encoding " +
                      std::to_string(aligned.width) + "x" + std::to_string(aligned.height) +
                      ", the same shape");
        m_Width = aligned.width;
        m_Height = aligned.height;
    }
    m_Fps = fps > 0 ? fps : 60;
    m_BitrateKbps = bitrateKbps > 0 ? bitrateKbps : 20000;
    m_Tuning = tuning;
    m_WantIntraRefresh = intraRefresh;
    m_PackedHeadersOffered = false;

    // HEVC: our headers wherever the driver takes them. Its own slice headers
    // (Mesa 23) keep a lost picture in the reference set, so a delta that
    // repairs a loss decodes against a picture the receiver never had. With
    // ours the repair is exact; where the driver refuses them, or writes its
    // own on top, it goes back to its own and repairs with a keyframe
    // (supportsReferenceInvalidation).
    if (codec == Codec::Hevc) {
        if (open(renderNode, /*packedHeaders=*/true, error)) return true;
        if (!m_PackedHeadersUsed) return false; // not offered: that was the driver's own
        log::info("[native] VA-API HEVC: " + error +
                  " — back to the driver's headers, keyframes after a loss");
        error.clear();
        return open(renderNode, /*packedHeaders=*/false, error);
    }

    // H.264, as every driver did until Mesa 25: the driver writes the headers.
    // Only when its first keyframe shows it wrote none — and it says it can
    // take them from us — is the encoder opened again with ours. A GPU that
    // works today never takes the second path.
    if (open(renderNode, /*packedHeaders=*/false, error)) return true;
    if (error.find(kNoParameterSets) == std::string::npos || !m_PackedHeadersOffered) return false;
    log::info("[native] VA-API: " + error + " — writing them here instead");
    error.clear();
    return open(renderNode, /*packedHeaders=*/true, error);
}

bool VaapiEncoder::open(const std::string& renderNode, bool packedHeaders, std::string& error)
{
    stop();
    d = std::make_unique<Impl>();
    const Codec codec = m_Codec;

    if (!openDisplay(renderNode, error)) return false;
    if (!chooseProfile(codec, error)) return false;

    // What this encoder can do, asked before it is configured: the rate
    // control mode, whether it writes its own headers, and whether it refreshes
    // by rolling columns. Each answer changes what is sent per frame.
    VAConfigAttrib attribs[4] = {};
    attribs[0].type = VAConfigAttribRTFormat;
    attribs[1].type = VAConfigAttribRateControl;
    attribs[2].type = VAConfigAttribEncPackedHeaders;
    attribs[3].type = VAConfigAttribEncIntraRefresh;
    if (vaGetConfigAttributes(d->display, d->profile, VAEntrypointEncSlice, attribs, 4) !=
        VA_STATUS_SUCCESS) {
        error = "VA-API cannot describe the encoder";
        return false;
    }
    if (!(attribs[0].value & VA_RT_FORMAT_YUV420)) {
        error = "the encoder does not take NV12";
        return false;
    }
    if (!(attribs[1].value & VA_RC_CBR)) {
        error = "the encoder has no constant-bitrate mode";
        return false;
    }
    d->packedHeadersOffered = attribs[2].value != VA_ATTRIB_NOT_SUPPORTED &&
                              (attribs[2].value & kPackedHeaders) == kPackedHeaders &&
                              codec != Codec::Av1;
    m_PackedHeadersOffered = d->packedHeadersOffered;
    d->packedHeaders = packedHeaders && d->packedHeadersOffered;
    m_PackedHeadersUsed = d->packedHeaders;
    d->rollingColumnRefresh = attribs[3].value != VA_ATTRIB_NOT_SUPPORTED &&
                              (attribs[3].value & VA_ENC_INTRA_REFRESH_ROLLING_COLUMN);

    VAConfigAttrib chosen[3] = {};
    chosen[0].type = VAConfigAttribRTFormat;
    chosen[0].value = VA_RT_FORMAT_YUV420;
    chosen[1].type = VAConfigAttribRateControl;
    chosen[1].value = VA_RC_CBR;
    chosen[2].type = VAConfigAttribEncPackedHeaders;
    chosen[2].value = kPackedHeaders;
    VAStatus status = vaCreateConfig(d->display, d->profile, VAEntrypointEncSlice, chosen,
                                     d->packedHeaders ? 3 : 2, &d->config);
    if (status != VA_STATUS_SUCCESS) {
        error = "could not create the encoder configuration: " + vaText(status);
        return false;
    }

    if (!createSurfaces(error)) return false;
    if (!exportInput(error)) return false;

    // The context is what binds the reconstruction surfaces to the encoder.
    status = vaCreateContext(d->display, d->config, m_Width, m_Height, VA_PROGRESSIVE, d->recon,
                             kReconSurfaces, &d->context);
    if (status != VA_STATUS_SUCCESS) {
        error = "could not create the encoder context: " + vaText(status);
        return false;
    }

    status = vaCreateBuffer(d->display, d->context, VAEncCodedBufferType,
                            static_cast<unsigned>(codedBufferSize(m_Width, m_Height)), 1, nullptr,
                            &d->coded);
    if (status != VA_STATUS_SUCCESS) {
        error = "could not create the coded buffer: " + vaText(status);
        return false;
    }

    // Intra-refresh only where the driver rolls columns; otherwise keyframes,
    // reported honestly so the receiver keeps its own recovery.
    m_IntraRefresh = m_WantIntraRefresh && d->rollingColumnRefresh;
    m_IntraRefreshPeriod = m_IntraRefresh ? intraRefreshPeriodFrames(m_Fps) : 0;
    // One sweep every four periods, as Vulkan Video and the Windows encoders
    // (Bruno, 05/10/2026, design §32.28): back to back, the wave took the
    // whole budget of a still screen. The bench's irdist= moves the gap, -1
    // puts the sweeps back to back.
    m_IntraRefreshDistance = !m_IntraRefresh                 ? 0
                             : m_Tuning.intraRefreshDist < 0 ? m_IntraRefreshPeriod
                             : m_Tuning.intraRefreshDist > 0
                                 ? std::max(m_Tuning.intraRefreshDist, m_IntraRefreshPeriod)
                                 : intraRefreshDistanceFrames(m_Fps);
    // Said on the first open only (packed for HEVC, not for H.264): a second
    // one would repeat it.
    if (m_WantIntraRefresh && !m_IntraRefresh && packedHeaders == (codec == Codec::Hevc))
        log::info(
            "[native] VA-API: this driver has no rolling intra-refresh — keyframes on demand");

    m_FrameNum = 0;
    m_IdrPicId = 0;
    m_HaveReference = false;
    m_RateDirty = true;
    m_RefreshPosition = 0;
    m_RefreshClock = 0;

    if (!parameterSetsAreWritten(error)) return false;

    log::info("[native] VA-API ready: " + std::to_string(m_Width) + "x" + std::to_string(m_Height) +
              "@" + std::to_string(m_Fps) + " " + toString(codec) + " CBR " +
              std::to_string(m_BitrateKbps) + " kbps, VBV " +
              std::to_string(
                  vbvBits(static_cast<uint32_t>(m_BitrateKbps) * 1000u, m_Fps, m_Tuning.vbvFrames) /
                  8 / 1024) +
              " KB, QP >= " + std::to_string(vaapiMinQp(m_Tuning.vaapiMinQp)) +
              (m_IntraRefresh
                   ? ", intra-refresh over " + std::to_string(m_IntraRefreshPeriod) + " frames" +
                         (m_IntraRefreshDistance > m_IntraRefreshPeriod
                              ? " every " + std::to_string(m_IntraRefreshDistance)
                              : std::string(", back to back"))
                   : ", keyframes on demand") +
              (d->packedHeaders ? ", headers written here" : ", headers by the driver") +
              (m_Tuning.isDefault() ? "" : " [bench: " + m_Tuning.describe() + "]"));
    return true;
}

/// Encode one IDR that nobody will ever see, and check it carries its parameter
/// sets. See the ⚠️ in the header for the machine that made this necessary.
///
/// The input surface holds whatever it was created with — undefined pixels, and
/// that is fine: what is read back is the SHAPE of the bitstream, not its
/// picture. Costs one frame's encode at start-up (about 4 ms at 1080p, less at
/// every rebuild the load cap triggers), and every trace of it is wiped
/// afterwards so the first real frame is still frame zero.
bool VaapiEncoder::parameterSetsAreWritten(std::string& error)
{
    EncoderOutput probe = {};
    if (!encode(true, 0, probe, error)) {
        error = "the encoder refused its first frame: " + error;
        return false;
    }
    const bool written = carriesParameterSets(m_Bitstream, m_Codec);
    const bool doubled = d->packedHeaders && doublesParameterSets(m_Bitstream, m_Codec);
    releaseOutput();

    // Back to a freshly initialized encoder: the probe never happened.
    m_FrameNum = 0;
    m_IdrPicId = 0;
    m_HaveReference = false;
    m_RateDirty = true;
    m_RefreshPosition = 0;
    m_RefreshClock = 0;
    for (auto& state : d->reconState)
        state = {};
    d->reconCurrent = 0;
    d->referenceSlot = -1;

    if (doubled) {
        error = "this driver writes its own parameter sets on top of ours";
        return false;
    }
    if (!written) {
        error = std::string("this driver ") + kNoParameterSets + " — its " + toString(m_Codec) +
                " keyframes carry the picture alone, and no client can configure a decoder from "
                "that";
        return false;
    }
    return true;
}

/// Whether this frame carries a band of the wave: one sweep, then nothing
/// until the next one is due (m_IntraRefreshDistance).
bool VaapiEncoder::refreshesThisFrame()
{
    const int distance = m_IntraRefreshDistance;
    if (distance <= m_IntraRefreshPeriod) return true;
    if (m_RefreshClock == 0) m_RefreshPosition = 0; // each sweep from the left edge
    const bool sweeping = m_RefreshClock < m_IntraRefreshPeriod;
    m_RefreshClock = (m_RefreshClock + 1) % distance;
    return sweeping;
}

bool VaapiEncoder::renderRateControl(std::string& error)
{
    // Sent with the first frame and whenever the bitrate moves — VA-API takes
    // rate-control changes as ordinary per-picture parameters, which is what
    // makes setBitrate() a no-restart operation here as everywhere else.
    const uint32_t bitsPerSecond = static_cast<uint32_t>(m_BitrateKbps) * 1000u;
    const uint32_t vbv = vbvBits(bitsPerSecond, m_Fps, m_Tuning.vbvFrames);

    VAEncMiscParameterRateControl rc = {};
    rc.bits_per_second = bitsPerSecond;
    rc.target_percentage = 100;
    rc.window_size = 1000;
    rc.initial_qp = 0;
    // A QP floor, as NVENC and AMF have (kVaapiMinQp, 18; vaminqp= for the
    // bench, -1 none). Measured 22/09/2026 on the 780M under Mesa 23.2, none
    // was needed: on a text page with a small spinner the rate control spent
    // ~3.5 s at the full budget, then under 1 KB a frame, and floors of 18 to
    // 26 left it byte for byte where it was. Under Mesa 26.2.3 the same page
    // never settles: the CBR refines below QP 18 until the budget is full
    // (17.3 Mbit/s of 20 in H.264), and 18 brings it to 0.25 (design §32.28,
    // bench §8o.19). The rolling intra-refresh Mesa 26 added is spaced like
    // Vulkan Video's (refreshesThisFrame).
    rc.min_qp = static_cast<uint32_t>(vaapiMinQp(m_Tuning.vaapiMinQp));
    rc.max_qp = 51;
    // No filler: on a still desktop CBR padding would be bytes on the wire that
    // carry nothing, and the still-screen floor already keeps the link alive.
    rc.rc_flags.bits.disable_bit_stuffing = 1;

    VAEncMiscParameterHRD hrd = {};
    hrd.buffer_size = vbv;
    hrd.initial_buffer_fullness = vbv;

    VAEncMiscParameterFrameRate frameRate = {};
    frameRate.framerate = static_cast<uint32_t>(m_Fps);

    VABufferID buffers[3] = {VA_INVALID_ID, VA_INVALID_ID, VA_INVALID_ID};
    if (!createMisc(d->display, d->context, VAEncMiscParameterTypeRateControl, rc, buffers[0]) ||
        !createMisc(d->display, d->context, VAEncMiscParameterTypeHRD, hrd, buffers[1]) ||
        !createMisc(d->display, d->context, VAEncMiscParameterTypeFrameRate, frameRate,
                    buffers[2])) {
        error = "could not create the rate-control buffers";
        for (VABufferID b : buffers)
            if (b != VA_INVALID_ID) vaDestroyBuffer(d->display, b);
        return false;
    }
    const VAStatus status = vaRenderPicture(d->display, d->context, buffers, 3);
    for (VABufferID b : buffers)
        if (b != VA_INVALID_ID) vaDestroyBuffer(d->display, b);
    if (status != VA_STATUS_SUCCESS) {
        error = "rate control refused: " + vaText(status);
        return false;
    }
    m_RateDirty = false;
    return true;
}

bool VaapiEncoder::renderH264(bool idr, std::string& error)
{
    const uint32_t widthMbs = static_cast<uint32_t>((m_Width + 15) / 16);
    const uint32_t heightMbs = static_cast<uint32_t>((m_Height + 15) / 16);
    const VASurfaceID current = d->recon[d->reconCurrent];
    const bool predicts = !idr && d->referenceSlot >= 0;
    const uint32_t referencePicNum = predicts ? d->reconState[d->referenceSlot].picNum : 0;

    std::vector<VABufferID> buffers;
    const auto add = [&](VABufferType type, const void* data, unsigned size) {
        VABufferID id = VA_INVALID_ID;
        if (vaCreateBuffer(d->display, d->context, type, size, 1, const_cast<void*>(data), &id) !=
            VA_STATUS_SUCCESS)
            return false;
        buffers.push_back(id);
        return true;
    };

    if (idr) {
        VAEncSequenceParameterBufferH264 seq = {};
        seq.seq_parameter_set_id = 0;
        seq.level_idc = 51;
        // No periodic keyframe: the largest period the field holds. The IDR the
        // client asks for is forced per picture, below.
        seq.intra_period = 0;
        seq.intra_idr_period = 0;
        seq.ip_period = 1;
        seq.bits_per_second = static_cast<uint32_t>(m_BitrateKbps) * 1000u;
        // The DPB the decoder must keep. One would do for a stream that always
        // predicts from the previous picture; four is what lets a picture reach
        // back past a frame the receiver lost and heal with a delta.
        seq.max_num_ref_frames = kMaxReferences;
        seq.picture_width_in_mbs = static_cast<uint16_t>(widthMbs);
        seq.picture_height_in_mbs = static_cast<uint16_t>(heightMbs);
        seq.seq_fields.bits.chroma_format_idc = 1;
        seq.seq_fields.bits.frame_mbs_only_flag = 1;
        seq.seq_fields.bits.direct_8x8_inference_flag = 1;
        seq.seq_fields.bits.log2_max_frame_num_minus4 = 12;
        // POC type 2: the order IS the decode order, which is the whole truth
        // of a stream with no B-frames, and the cheapest to signal.
        seq.seq_fields.bits.pic_order_cnt_type = 2;
        seq.seq_fields.bits.log2_max_pic_order_cnt_lsb_minus4 = 0;
        // The picture is padded to whole macroblocks; the crop says what is
        // real. 1080 is not a multiple of 16, so this is not theoretical.
        if (widthMbs * 16 != static_cast<uint32_t>(m_Width) ||
            heightMbs * 16 != static_cast<uint32_t>(m_Height)) {
            seq.frame_cropping_flag = 1;
            seq.frame_crop_right_offset = (widthMbs * 16 - static_cast<uint32_t>(m_Width)) / 2;
            seq.frame_crop_bottom_offset = (heightMbs * 16 - static_cast<uint32_t>(m_Height)) / 2;
        }
        // The VUI, and in it bitstream_restriction: without it a browser's
        // hardware decoder assumes a DPB's worth of reordering on a stream that
        // has none — 200 ms of decode latency, measured on NVENC (B8). The
        // timing info tells the same decoder the frame rate.
        seq.vui_parameters_present_flag = 1;
        seq.vui_fields.bits.timing_info_present_flag = 1;
        seq.vui_fields.bits.bitstream_restriction_flag = 1;
        seq.vui_fields.bits.log2_max_mv_length_horizontal = 15;
        seq.vui_fields.bits.log2_max_mv_length_vertical = 15;
        seq.num_units_in_tick = 1;
        seq.time_scale = static_cast<uint32_t>(m_Fps) * 2;
        // num_reorder_frames is not a field here: the driver derives it from
        // ip_period = 1 (no B-frames), and writes 0.
        if (!add(VAEncSequenceParameterBufferType, &seq, sizeof(seq))) {
            error = "could not create the sequence parameters";
            return false;
        }
    }

    VAEncPictureParameterBufferH264 pic = {};
    pic.CurrPic.picture_id = current;
    pic.CurrPic.frame_idx = m_FrameNum;
    pic.CurrPic.flags = 0;
    pic.CurrPic.TopFieldOrderCnt = static_cast<int32_t>(2 * m_FrameNum);
    pic.CurrPic.BottomFieldOrderCnt = pic.CurrPic.TopFieldOrderCnt;
    for (auto& ref : pic.ReferenceFrames) {
        ref.picture_id = VA_INVALID_SURFACE;
        ref.flags = VA_PICTURE_H264_INVALID;
    }
    int listed = 0;
    const auto listReference = [&](int slot) {
        auto& ref = pic.ReferenceFrames[listed++];
        ref.picture_id = d->recon[slot];
        ref.frame_idx = d->reconState[slot].picNum;
        ref.flags = VA_PICTURE_H264_SHORT_TERM_REFERENCE;
        ref.TopFieldOrderCnt = static_cast<int32_t>(2 * d->reconState[slot].picNum);
        ref.BottomFieldOrderCnt = ref.TopFieldOrderCnt;
    };
    if (predicts) listReference(d->referenceSlot);
    // With packed headers every picture still held is named too: Mesa drops a
    // surface from its DPB the second picture in a row that leaves it out, and
    // a repair that reaches back after a loss would then find it gone.
    if (predicts && d->packedHeaders)
        for (int i = 0; i < kReconSurfaces; ++i)
            if (i != d->reconCurrent && i != d->referenceSlot && d->reconState[i].valid)
                listReference(i);
    pic.coded_buf = d->coded;
    pic.pic_parameter_set_id = 0;
    pic.seq_parameter_set_id = 0;
    pic.frame_num = static_cast<uint16_t>(m_FrameNum);
    pic.pic_init_qp = 26;
    pic.num_ref_idx_l0_active_minus1 = 0;
    pic.pic_fields.bits.idr_pic_flag = idr ? 1 : 0;
    pic.pic_fields.bits.reference_pic_flag = 1;
    pic.pic_fields.bits.entropy_coding_mode_flag = 1; // CABAC
    pic.pic_fields.bits.deblocking_filter_control_present_flag = 1;
    pic.pic_fields.bits.transform_8x8_mode_flag = d->profile == VAProfileH264High ? 1 : 0;
    if (!add(VAEncPictureParameterBufferType, &pic, sizeof(pic))) {
        error = "could not create the picture parameters";
        return false;
    }

    if (d->packedHeaders) {
        // The same stream, described again as the headers themselves — after
        // the picture parameters, which say whether this one is an IDR.
        paramsets::H264Sequence seq;
        seq.profileIdc = d->profile == VAProfileH264High   ? 100
                         : d->profile == VAProfileH264Main ? 77
                                                           : 66;
        seq.levelIdc = 51;
        seq.widthMbs = widthMbs;
        seq.heightMbs = heightMbs;
        seq.cropRight = (widthMbs * 16 - static_cast<uint32_t>(m_Width)) / 2;
        seq.cropBottom = (heightMbs * 16 - static_cast<uint32_t>(m_Height)) / 2;
        seq.maxRefFrames = kMaxReferences;
        seq.log2MaxFrameNum = 16; // log2_max_frame_num_minus4 = 12, above
        seq.fps = m_Fps;
        paramsets::H264Slice header;
        header.idr = idr;
        header.frameNum = m_FrameNum;
        header.idrPicId = m_IdrPicId;
        header.referenceFrameNum = referencePicNum;
        if ((idr && (!addPacked(d->display, d->context, VAEncPackedHeaderSequence,
                                paramsets::h264Sps(seq), buffers) ||
                     !addPacked(d->display, d->context, VAEncPackedHeaderPicture,
                                paramsets::h264Pps(seq), buffers))) ||
            !addPacked(d->display, d->context, VAEncPackedHeaderSlice,
                       paramsets::h264SliceHeader(seq, header), buffers)) {
            error = "could not create the packed headers";
            return false;
        }
    }

    if (m_IntraRefresh && refreshesThisFrame()) {
        // The rolling column: which band of macroblocks is intra this frame.
        // After one period the whole picture has been refreshed — the wave that
        // replaces the periodic keyframe, as on the three Windows encoders.
        const int bandWidth = static_cast<int>((widthMbs + m_IntraRefreshPeriod - 1) /
                                               static_cast<uint32_t>(m_IntraRefreshPeriod));
        const VABufferID refresh =
            refreshBand(d->display, d->context, m_RefreshPosition, bandWidth);
        if (refresh == VA_INVALID_ID) {
            error = "could not create the intra-refresh parameters";
            return false;
        }
        buffers.push_back(refresh);
        m_RefreshPosition += bandWidth;
        if (m_RefreshPosition >= static_cast<int>(widthMbs)) m_RefreshPosition = 0;
    }

    VAEncSliceParameterBufferH264 slice = {};
    slice.macroblock_address = 0;
    slice.num_macroblocks = widthMbs * heightMbs;
    slice.slice_type = idr ? 2 : 0; // I : P
    slice.pic_parameter_set_id = 0;
    slice.idr_pic_id = static_cast<uint16_t>(m_IdrPicId);
    slice.pic_order_cnt_lsb = 0;
    slice.direct_spatial_mv_pred_flag = 1;
    slice.num_ref_idx_active_override_flag = 0;
    slice.cabac_init_idc = 0;
    slice.slice_qp_delta = 0;
    slice.disable_deblocking_filter_idc = 0;
    for (auto& ref : slice.RefPicList0) {
        ref.picture_id = VA_INVALID_SURFACE;
        ref.flags = VA_PICTURE_H264_INVALID;
    }
    for (auto& ref : slice.RefPicList1) {
        ref.picture_id = VA_INVALID_SURFACE;
        ref.flags = VA_PICTURE_H264_INVALID;
    }
    if (predicts) slice.RefPicList0[0] = pic.ReferenceFrames[0];
    if (!add(VAEncSliceParameterBufferType, &slice, sizeof(slice))) {
        error = "could not create the slice parameters";
        return false;
    }

    const VAStatus status =
        vaRenderPicture(d->display, d->context, buffers.data(), static_cast<int>(buffers.size()));
    for (VABufferID b : buffers)
        vaDestroyBuffer(d->display, b);
    if (status != VA_STATUS_SUCCESS) {
        error = "the H.264 picture was refused: " + vaText(status);
        return false;
    }
    return true;
}

bool VaapiEncoder::renderHevc(bool idr, std::string& error)
{
    // HEVC counts in coding tree blocks, not macroblocks. 64 is the CTB every
    // encoder in this class uses: log2 min CB 8 (minus3 = 0) plus a difference
    // of 3. The picture is a whole number of min-CBs by construction — init()
    // aligns it to 8 for this codec, because unlike H.264 the sequence
    // parameters carry no cropping window and the driver writes the SPS.
    const uint32_t ctbWidth = static_cast<uint32_t>((m_Width + 63) / 64);
    const uint32_t ctbHeight = static_cast<uint32_t>((m_Height + 63) / 64);
    const VASurfaceID current = d->recon[d->reconCurrent];
    const bool predicts = !idr && d->referenceSlot >= 0;
    const uint32_t referencePicNum = predicts ? d->reconState[d->referenceSlot].picNum : 0;

    std::vector<VABufferID> buffers;
    const auto add = [&](VABufferType type, const void* data, unsigned size) {
        VABufferID id = VA_INVALID_ID;
        if (vaCreateBuffer(d->display, d->context, type, size, 1, const_cast<void*>(data), &id) !=
            VA_STATUS_SUCCESS)
            return false;
        buffers.push_back(id);
        return true;
    };

    if (idr) {
        VAEncSequenceParameterBufferHEVC seq = {};
        seq.general_profile_idc = 1; // Main
        // Levels are 30× the number, so 5.1 — the same ceiling H.264 is given
        // here, and enough for 4K30 or 1440p60.
        seq.general_level_idc = 153;
        seq.general_tier_flag = 0;
        // No periodic keyframe, exactly as on H.264: the IDR the client asks
        // for is forced per picture, below.
        seq.intra_period = 0;
        seq.intra_idr_period = 0;
        seq.ip_period = 1;
        seq.bits_per_second = static_cast<uint32_t>(m_BitrateKbps) * 1000u;
        seq.pic_width_in_luma_samples = static_cast<uint16_t>(m_Width);
        seq.pic_height_in_luma_samples = static_cast<uint16_t>(m_Height);
        seq.seq_fields.bits.chroma_format_idc = 1; // 4:2:0
        seq.seq_fields.bits.bit_depth_luma_minus8 = 0;
        seq.seq_fields.bits.bit_depth_chroma_minus8 = 0;
        seq.seq_fields.bits.strong_intra_smoothing_enabled_flag = 1;
        seq.seq_fields.bits.amp_enabled_flag = 1;
        seq.seq_fields.bits.sample_adaptive_offset_enabled_flag = 1;
        // Temporal MV prediction off: it predicts motion from the collocated
        // picture, which is one more thing that breaks when a reference is lost
        // — and this stream heals by naming lost frames, not by keyframes.
        seq.seq_fields.bits.sps_temporal_mvp_enabled_flag = 0;
        // I and P only, no random-access B: says out loud what ip_period = 1
        // already means, and lets the rate control treat the GOP as flat.
        seq.seq_fields.bits.low_delay_seq = 1;
        seq.log2_min_luma_coding_block_size_minus3 = 0;
        seq.log2_diff_max_min_luma_coding_block_size = 3; // CTB 64
        seq.log2_min_transform_block_size_minus2 = 0;
        seq.log2_diff_max_min_transform_block_size = 3;
        seq.max_transform_hierarchy_depth_inter = 2;
        seq.max_transform_hierarchy_depth_intra = 2;
        // The VUI, and in it bitstream_restriction — the B8 lesson, which cost
        // 200 ms of decode latency on NVENC H.264 and applies to every codec a
        // browser hands to a hardware decoder: without it the decoder assumes a
        // DPB's worth of reordering on a stream that has none.
        seq.vui_parameters_present_flag = 1;
        seq.vui_fields.bits.vui_timing_info_present_flag = 1;
        seq.vui_fields.bits.bitstream_restriction_flag = 1;
        seq.vui_fields.bits.motion_vectors_over_pic_boundaries_flag = 1;
        seq.vui_fields.bits.restricted_ref_pic_lists_flag = 1;
        seq.vui_fields.bits.log2_max_mv_length_horizontal = 15;
        seq.vui_fields.bits.log2_max_mv_length_vertical = 15;
        // Unlike H.264, where the tick counts fields, an HEVC clock tick is a
        // frame: time_scale over num_units_in_tick IS the frame rate.
        seq.vui_num_units_in_tick = 1;
        seq.vui_time_scale = static_cast<uint32_t>(m_Fps);
        if (!add(VAEncSequenceParameterBufferType, &seq, sizeof(seq))) {
            error = "could not create the sequence parameters";
            return false;
        }
    }

    VAEncPictureParameterBufferHEVC pic = {};
    pic.decoded_curr_pic.picture_id = current;
    pic.decoded_curr_pic.pic_order_cnt = static_cast<int32_t>(m_FrameNum);
    pic.decoded_curr_pic.flags = 0;
    for (auto& ref : pic.reference_frames) {
        ref.picture_id = VA_INVALID_SURFACE;
        ref.flags = VA_PICTURE_HEVC_INVALID;
    }
    // Every picture still held, the one predicted from first — named for the
    // same reason as on H.264, and they are the reference picture set below.
    std::vector<uint32_t> kept;
    int listed = 0;
    const auto listReference = [&](int slot) {
        auto& ref = pic.reference_frames[listed++];
        ref.picture_id = d->recon[slot];
        ref.pic_order_cnt = static_cast<int32_t>(d->reconState[slot].picNum);
        ref.flags = 0;
        kept.push_back(d->reconState[slot].picNum);
    };
    if (predicts) listReference(d->referenceSlot);
    if (predicts && d->packedHeaders)
        for (int i = 0; i < kReconSurfaces; ++i)
            if (i != d->reconCurrent && i != d->referenceSlot && d->reconState[i].valid)
                listReference(i);
    pic.coded_buf = d->coded;
    // 0xFF is the "there is no collocated picture" value the header asks for
    // when slice_temporal_mvp_enabled_flag is 0.
    pic.collocated_ref_pic_index = 0xFF;
    pic.last_picture = 0;
    pic.pic_init_qp = 26;
    pic.diff_cu_qp_delta_depth = 0;
    pic.num_ref_idx_l0_default_active_minus1 = 0;
    pic.num_ref_idx_l1_default_active_minus1 = 0;
    pic.slice_pic_parameter_set_id = 0;
    // IDR_W_RADL for a keyframe, TRAIL_R for a referenced delta.
    pic.nal_unit_type = idr ? 19 : 1;
    pic.pic_fields.bits.idr_pic_flag = idr ? 1 : 0;
    pic.pic_fields.bits.coding_type = idr ? 1 : 2; // I : P
    pic.pic_fields.bits.reference_pic_flag = 1;
    // Per-CU QP deltas are what lets a bitrate-driven encoder spend unevenly
    // inside a picture; without them CBR can only move the whole frame.
    pic.pic_fields.bits.cu_qp_delta_enabled_flag = 1;
    pic.log2_parallel_merge_level_minus2 = 0;
    pic.ctu_max_bitsize_allowed = 0;
    if (!add(VAEncPictureParameterBufferType, &pic, sizeof(pic))) {
        error = "could not create the picture parameters";
        return false;
    }

    if (d->packedHeaders) {
        paramsets::HevcSequence seq;
        seq.width = static_cast<uint32_t>(m_Width);
        seq.height = static_cast<uint32_t>(m_Height);
        // The size Mesa's radeonsi codes — whole 64-wide CTB columns, rows of
        // 16 — whatever the SPS says: it re-writes the size itself and keeps
        // only the conformance window from ours, so the window must be measured
        // from THAT size or the client shows the padding.
        seq.codedWidth = (seq.width + 63) & ~63u;
        seq.codedHeight = (seq.height + 15) & ~15u;
        seq.levelIdc = 153;
        seq.maxReferences = kMaxReferences;
        seq.log2MaxPocLsb = 16;
        seq.fps = m_Fps;
        paramsets::HevcSlice header;
        header.idr = idr;
        header.poc = m_FrameNum;
        header.kept = kept;
        header.referencePoc = referencePicNum;
        if ((idr && (!addPacked(d->display, d->context, VAEncPackedHeaderSequence,
                                paramsets::hevcVps(seq), buffers) ||
                     !addPacked(d->display, d->context, VAEncPackedHeaderSequence,
                                paramsets::hevcSps(seq), buffers) ||
                     !addPacked(d->display, d->context, VAEncPackedHeaderPicture,
                                paramsets::hevcPps(seq), buffers))) ||
            !addPacked(d->display, d->context, VAEncPackedHeaderSlice,
                       paramsets::hevcSliceHeader(seq, header), buffers)) {
            error = "could not create the packed headers";
            return false;
        }
    }

    if (m_IntraRefresh && refreshesThisFrame()) {
        const int bandWidth = static_cast<int>((ctbWidth + m_IntraRefreshPeriod - 1) /
                                               static_cast<uint32_t>(m_IntraRefreshPeriod));
        const VABufferID refresh =
            refreshBand(d->display, d->context, m_RefreshPosition, bandWidth);
        if (refresh == VA_INVALID_ID) {
            error = "could not create the intra-refresh parameters";
            return false;
        }
        buffers.push_back(refresh);
        m_RefreshPosition += bandWidth;
        if (m_RefreshPosition >= static_cast<int>(ctbWidth)) m_RefreshPosition = 0;
    }

    VAEncSliceParameterBufferHEVC slice = {};
    slice.slice_segment_address = 0;
    slice.num_ctu_in_slice = ctbWidth * ctbHeight;
    // HEVC numbers its slice types the other way round from H.264: B 0, P 1, I 2.
    slice.slice_type = idr ? 2 : 1;
    slice.slice_pic_parameter_set_id = 0;
    slice.num_ref_idx_l0_active_minus1 = 0;
    slice.num_ref_idx_l1_active_minus1 = 0;
    for (auto& ref : slice.ref_pic_list0) {
        ref.picture_id = VA_INVALID_SURFACE;
        ref.flags = VA_PICTURE_HEVC_INVALID;
    }
    for (auto& ref : slice.ref_pic_list1) {
        ref.picture_id = VA_INVALID_SURFACE;
        ref.flags = VA_PICTURE_HEVC_INVALID;
    }
    if (predicts) slice.ref_pic_list0[0] = pic.reference_frames[0];
    slice.max_num_merge_cand = 5;
    slice.slice_qp_delta = 0;
    slice.slice_fields.bits.last_slice_of_pic_flag = 1;
    // SAO is on in the sequence, so it has to be allowed in the slice too, or
    // the filter the SPS promised never runs.
    slice.slice_fields.bits.slice_sao_luma_flag = 1;
    slice.slice_fields.bits.slice_sao_chroma_flag = 1;
    slice.slice_fields.bits.slice_temporal_mvp_enabled_flag = 0;
    slice.slice_fields.bits.num_ref_idx_active_override_flag = 0;
    slice.slice_fields.bits.collocated_from_l0_flag = 1;
    if (!add(VAEncSliceParameterBufferType, &slice, sizeof(slice))) {
        error = "could not create the slice parameters";
        return false;
    }

    const VAStatus status =
        vaRenderPicture(d->display, d->context, buffers.data(), static_cast<int>(buffers.size()));
    for (VABufferID b : buffers)
        vaDestroyBuffer(d->display, b);
    if (status != VA_STATUS_SUCCESS) {
        error = "the HEVC picture was refused: " + vaText(status);
        return false;
    }
    return true;
}

/// AV1, written but unreachable — and the reason is the driver's, not this
/// code's. `LinuxProbe` never claims AV1 (see the note there), so no session
/// selects it; what follows is the parameter set a working driver would need,
/// kept because it is most of the work and because the blockage is measurable
/// and may lift with a newer Mesa. Where it stops today: init() succeeds,
/// vaRenderPicture accepts these buffers, and vaEndPicture answers "invalid
/// VAContextID" — the same wall FFmpeg 7.1.1 hits from the other side with
/// "Attribute type:52 is not supported" (design §19.13).
///
/// What is still missing for a driver that DOES describe its AV1 encoder: the
/// sequence and frame header OBUs as packed headers, with the bit offsets
/// (`bit_offset_qindex` and its neighbours) pointing into them so rate control
/// can patch what it decides. That is a bitstream writer, not a parameter.
bool VaapiEncoder::renderAv1(bool key, std::string& error)
{
    // AV1 counts in superblocks. 64 rather than 128: the smaller block is what
    // the tile geometry below is written against, and nothing here needs the
    // compression 128 buys on very large pictures.
    const uint32_t sbCols = static_cast<uint32_t>((m_Width + 63) / 64);
    const uint32_t sbRows = static_cast<uint32_t>((m_Height + 63) / 64);
    const VASurfaceID current = d->recon[d->reconCurrent];
    const bool predicts = !key && d->referenceSlot >= 0;

    std::vector<VABufferID> buffers;
    const auto add = [&](VABufferType type, const void* data, unsigned size) {
        VABufferID id = VA_INVALID_ID;
        if (vaCreateBuffer(d->display, d->context, type, size, 1, const_cast<void*>(data), &id) !=
            VA_STATUS_SUCCESS)
            return false;
        buffers.push_back(id);
        return true;
    };

    if (key) {
        VAEncSequenceParameterBufferAV1 seq = {};
        seq.seq_profile = 0; // Main: 8-bit 4:2:0
        // Levels are indices here, not numbers: 13 is 5.1, the same ceiling the
        // other two codecs are given.
        seq.seq_level_idx = 13;
        seq.seq_tier = 0;
        seq.intra_period = 0; // no periodic keyframe; the client asks
        seq.ip_period = 1;    // no B-frames, as everywhere in this engine
        seq.bits_per_second = static_cast<uint32_t>(m_BitrateKbps) * 1000u;
        seq.seq_fields.bits.use_128x128_superblock = 0;
        seq.seq_fields.bits.enable_intra_edge_filter = 1;
        // Order hints are what let a picture name which reference it predicts
        // from — the mechanism reference invalidation rides on.
        seq.seq_fields.bits.enable_order_hint = 1;
        seq.order_hint_bits_minus_1 = 6; // 7 bits, 128 pictures of range
        // Deliberately off: every one of these is a tool that costs encode time
        // for compression this stream does not need, and two of them (warped
        // motion, ref-frame MVs) make a picture depend on more of the past than
        // the single reference this engine keeps.
        seq.seq_fields.bits.enable_filter_intra = 0;
        seq.seq_fields.bits.enable_interintra_compound = 0;
        seq.seq_fields.bits.enable_masked_compound = 0;
        seq.seq_fields.bits.enable_warped_motion = 0;
        seq.seq_fields.bits.enable_dual_filter = 0;
        seq.seq_fields.bits.enable_jnt_comp = 0;
        seq.seq_fields.bits.enable_ref_frame_mvs = 0;
        seq.seq_fields.bits.enable_superres = 0;
        seq.seq_fields.bits.enable_cdef = 0;
        seq.seq_fields.bits.enable_restoration = 0;
        if (!add(VAEncSequenceParameterBufferType, &seq, sizeof(seq))) {
            error = "could not create the sequence parameters";
            return false;
        }
    }

    VAEncPictureParameterBufferAV1 pic = {};
    pic.frame_width_minus_1 = static_cast<uint16_t>(m_Width - 1);
    pic.frame_height_minus_1 = static_cast<uint16_t>(m_Height - 1);
    pic.reconstructed_frame = current;
    pic.coded_buf = d->coded;
    // The whole ring is the decoded picture buffer; which slot this picture
    // refreshes is read from reconstructed_frame being one of them.
    for (int i = 0; i < 8; ++i)
        pic.reference_frames[i] =
            i < kReconSurfaces ? d->recon[i] : static_cast<VASurfaceID>(VA_INVALID_SURFACE);
    // AV1 has seven reference slots to point at; this engine keeps one picture
    // in flight, so they all point at the same chosen slot and the search is
    // told to look at LAST only.
    for (unsigned char& idx : pic.ref_frame_idx)
        idx = static_cast<uint8_t>(predicts ? d->referenceSlot : 0);
    pic.ref_frame_ctrl_l0.value = 0;
    if (predicts) pic.ref_frame_ctrl_l0.fields.search_idx0 = 1; // LAST_FRAME
    pic.ref_frame_ctrl_l1.value = 0;
    // Where the probability tables come from: the reference for an inter
    // picture, nowhere (PRIMARY_REF_NONE) for a key frame.
    pic.primary_ref_frame = predicts ? 0 : 7;
    pic.order_hint = static_cast<uint8_t>(m_FrameNum & 0x7F);
    pic.picture_flags.bits.frame_type = key ? 0 : 1; // KEY : INTER
    pic.picture_flags.bits.error_resilient_mode = 0;
    pic.picture_flags.bits.disable_cdf_update = 0;
    // The frame's own CDF update is dropped: it makes each picture's entropy
    // state depend only on its reference, which is what keeps a repair after a
    // named loss self-contained.
    pic.picture_flags.bits.disable_frame_end_update_cdf = 1;
    pic.picture_flags.bits.reduced_tx_set = 1;
    pic.picture_flags.bits.enable_frame_obu = 1;
    pic.num_tile_groups_minus1 = 0;
    pic.base_qindex = 128; // a starting point; CBR moves it from here
    pic.min_base_qindex = 1;
    pic.max_base_qindex = 255;
    pic.interpolation_filter = 0;                   // EIGHTTAP
    pic.mode_control_flags.bits.tx_mode = 2;        // TX_MODE_SELECT
    pic.mode_control_flags.bits.reference_mode = 0; // SINGLE_REFERENCE
    // One tile covering the picture: tiles buy parallelism this encoder does
    // not need and cost compression at the seams.
    pic.tile_cols = 1;
    pic.tile_rows = 1;
    pic.width_in_sbs_minus_1[0] = static_cast<uint16_t>(sbCols - 1);
    pic.height_in_sbs_minus_1[0] = static_cast<uint16_t>(sbRows - 1);
    pic.context_update_tile_id = 0;
    pic.tile_group_obu_hdr_info.bits.obu_has_size_field = 1;
    if (!add(VAEncPictureParameterBufferType, &pic, sizeof(pic))) {
        error = "could not create the picture parameters";
        return false;
    }

    VAEncTileGroupBufferAV1 tileGroup = {};
    tileGroup.tg_start = 0;
    tileGroup.tg_end = 0; // the single tile
    if (!add(VAEncSliceParameterBufferType, &tileGroup, sizeof(tileGroup))) {
        error = "could not create the tile group";
        return false;
    }

    const VAStatus status =
        vaRenderPicture(d->display, d->context, buffers.data(), static_cast<int>(buffers.size()));
    for (VABufferID b : buffers)
        vaDestroyBuffer(d->display, b);
    if (status != VA_STATUS_SUCCESS) {
        error = "the AV1 picture was refused: " + vaText(status);
        return false;
    }
    return true;
}

bool VaapiEncoder::encode(bool forceKeyframe, uint32_t frameNumber, EncoderOutput& out,
                          std::string& error)
{
    if (!d->display || d->context == VA_INVALID_ID) {
        error = "the encoder is not initialized";
        return false;
    }
    if (m_OutputHeld) {
        error = "the previous frame was not released";
        return false;
    }

    // The newest picture the receiver is still known to have. Normally that is
    // the one just encoded; after an invalidation it is older, and the delta
    // that reaches back over the hole is what saves a keyframe.
    d->referenceSlot = -1;
    uint32_t newest = 0;
    for (int i = 0; i < kReconSurfaces; ++i) {
        if (i == d->reconCurrent || !d->reconState[i].valid) continue;
        if (d->referenceSlot < 0 || d->reconState[i].picNum >= newest) {
            newest = d->reconState[i].picNum;
            d->referenceSlot = i;
        }
    }

    const bool idr = forceKeyframe || d->referenceSlot < 0;
    if (idr) {
        m_FrameNum = 0;
        ++m_IdrPicId;
        m_RateDirty = true; // the sequence goes out with the IDR, the rate with it
        d->referenceSlot = -1;
        // An IDR resets the decoder's whole picture buffer: nothing older
        // survives it, so nothing older may be referenced afterwards.
        for (int i = 0; i < kReconSurfaces; ++i)
            d->reconState[i].valid = false;
    }

    VAStatus status = vaBeginPicture(d->display, d->context, d->input);
    if (status != VA_STATUS_SUCCESS) {
        error = "vaBeginPicture: " + vaText(status);
        return false;
    }
    if (m_RateDirty && !renderRateControl(error)) return false;
    const bool rendered = m_Codec == Codec::H264   ? renderH264(idr, error)
                          : m_Codec == Codec::Hevc ? renderHevc(idr, error)
                                                   : renderAv1(idr, error);
    if (!rendered) return false;
    status = vaEndPicture(d->display, d->context);
    if (status != VA_STATUS_SUCCESS) {
        error = "vaEndPicture: " + vaText(status);
        return false;
    }
    // Synchronous, like the other three: one frame in flight by design.
    status = vaSyncSurface(d->display, d->input);
    if (status != VA_STATUS_SUCCESS) {
        error = "waiting for the encoded frame failed: " + vaText(status);
        return false;
    }

    // The coded data comes back as a chain of segments; they are gathered into
    // one Annex-B run the sender can fragment. One copy, GPU→CPU, as everywhere.
    VACodedBufferSegment* segment = nullptr;
    status = vaMapBuffer(d->display, d->coded, reinterpret_cast<void**>(&segment));
    if (status != VA_STATUS_SUCCESS) {
        error = "could not read the coded buffer: " + vaText(status);
        return false;
    }
    m_Bitstream.clear();
    for (VACodedBufferSegment* s = segment; s; s = static_cast<VACodedBufferSegment*>(s->next)) {
        const auto* bytes = static_cast<const uint8_t*>(s->buf);
        m_Bitstream.insert(m_Bitstream.end(), bytes, bytes + s->size);
    }
    vaUnmapBuffer(d->display, d->coded);

    m_OutputHeld = true;
    out.data = m_Bitstream.data();
    out.size = m_Bitstream.size();
    out.keyframe = idr;
    out.avgQp = -1;

    // This reconstruction is now a picture the receiver has — remembered under
    // BOTH names, the receiver's and the bitstream's.
    d->reconState[d->reconCurrent].engineFrame = frameNumber;
    d->reconState[d->reconCurrent].picNum = m_FrameNum;
    d->reconState[d->reconCurrent].valid = true;
    d->reconCurrent = (d->reconCurrent + 1) % kReconSurfaces;
    ++m_FrameNum;
    m_HaveReference = true;
    return true;
}

bool VaapiEncoder::invalidateReference(uint32_t frameNumber, std::string& error)
{
    if (!d->display) {
        error = "the encoder is not initialized";
        return false;
    }
    if (!supportsReferenceInvalidation()) {
        error = "the driver writes the HEVC slice headers — a keyframe is the only repair";
        return false;
    }
    // The named frame never arrived, and every picture encoded after it may
    // have predicted from it — so the whole tail goes, not just the one. What
    // is left is a picture the receiver demonstrably has, and the next delta
    // predicts from that.
    int survivors = 0;
    for (int i = 0; i < kReconSurfaces; ++i) {
        if (!d->reconState[i].valid) continue;
        if (d->reconState[i].engineFrame >= frameNumber)
            d->reconState[i].valid = false;
        else
            ++survivors;
    }
    if (survivors == 0) {
        error = "no reconstruction older than frame " + std::to_string(frameNumber) +
                " is still held — a keyframe is the only repair";
        return false;
    }
    return true;
}

void VaapiEncoder::releaseOutput()
{
    m_OutputHeld = false;
}

bool VaapiEncoder::setBitrate(int bitrateKbps, std::string& error)
{
    if (!d->display || bitrateKbps <= 0) {
        error = "the encoder is not initialized";
        return false;
    }
    // Taken by the next frame, with the VBV re-derived through the same floor
    // as init() — B4 on AMF and the oneVPL reset were both this step done wrong.
    m_BitrateKbps = bitrateKbps;
    m_RateDirty = true;
    return true;
}

bool VaapiEncoder::uploadI420(const I420Picture& picture, std::string& error)
{
    if (!d->display || d->input == VA_INVALID_SURFACE) {
        error = "the encoder is not open";
        return false;
    }
    // The surface itself where the driver maps it: one copy, no second pass.
    VAImage image = {};
    image.image_id = VA_INVALID_ID;
    bool derived = false;
    if (!d->deriveRefused) {
        const VAStatus status = vaDeriveImage(d->display, d->input, &image);
        if (status == VA_STATUS_SUCCESS && image.format.fourcc == VA_FOURCC_NV12) {
            derived = true;
        } else {
            if (status == VA_STATUS_SUCCESS) vaDestroyImage(d->display, image.image_id);
            d->deriveRefused = true;
            log::info("[native] VA-API: the input surface is not mapped by this driver — "
                      "the picture goes through an image, then into the surface");
        }
    }
    if (!derived) {
        if (!d->haveUploadImage) {
            VAImageFormat format = {};
            format.fourcc = VA_FOURCC_NV12;
            format.byte_order = VA_LSB_FIRST;
            format.bits_per_pixel = 12;
            const VAStatus status =
                vaCreateImage(d->display, &format, m_Width, m_Height, &d->uploadImage);
            if (status != VA_STATUS_SUCCESS) {
                error = "could not make an image to upload into: " + vaText(status);
                return false;
            }
            d->haveUploadImage = true;
        }
        image = d->uploadImage;
    }

    void* mapped = nullptr;
    VAStatus status = vaMapBuffer(d->display, image.buf, &mapped);
    if (status != VA_STATUS_SUCCESS) {
        if (derived) vaDestroyImage(d->display, image.image_id);
        error = "could not map the image to upload into: " + vaText(status);
        return false;
    }
    Nv12Destination dst;
    dst.y = static_cast<uint8_t*>(mapped) + image.offsets[0];
    dst.uv = static_cast<uint8_t*>(mapped) + image.offsets[1];
    dst.pitchY = static_cast<int>(image.pitches[0]);
    dst.pitchUV = static_cast<int>(image.pitches[1]);
    dst.width = m_Width;
    dst.height = m_Height;
    const bool written = uploadI420AsNv12(picture, dst);
    vaUnmapBuffer(d->display, image.buf);
    if (derived) vaDestroyImage(d->display, image.image_id);
    if (!written) {
        error = "the picture read back (" + std::to_string(picture.width) + "x" +
                std::to_string(picture.height) + ") is not the encoder's " +
                std::to_string(m_Width) + "x" + std::to_string(m_Height);
        return false;
    }
    if (!derived) {
        status = vaPutImage(d->display, d->input, image.image_id, 0, 0,
                            static_cast<unsigned>(m_Width), static_cast<unsigned>(m_Height), 0, 0,
                            static_cast<unsigned>(m_Width), static_cast<unsigned>(m_Height));
        if (status != VA_STATUS_SUCCESS) {
            error = "could not copy the picture into the input surface: " + vaText(status);
            return false;
        }
    }
    return true;
}

void VaapiEncoder::stop()
{
    if (!d) return;
    if (d->display) {
        if (d->coded != VA_INVALID_ID) vaDestroyBuffer(d->display, d->coded);
        if (d->context != VA_INVALID_ID) vaDestroyContext(d->display, d->context);
        if (d->config != VA_INVALID_ID) vaDestroyConfig(d->display, d->config);
        if (d->haveExport)
            for (unsigned i = 0; i < d->exported.num_objects; ++i)
                ::close(d->exported.objects[i].fd);
        if (d->haveUploadImage) vaDestroyImage(d->display, d->uploadImage.image_id);
        if (d->input != VA_INVALID_SURFACE) vaDestroySurfaces(d->display, &d->input, 1);
        if (d->recon[0] != VA_INVALID_SURFACE)
            vaDestroySurfaces(d->display, d->recon, kReconSurfaces);
        vaTerminate(d->display);
    }
    if (d->renderFd >= 0) ::close(d->renderFd);
    d = std::make_unique<Impl>();
    m_Input = convert::Nv12Target{};
    m_OutputHeld = false;
    m_HaveReference = false;
}

} // namespace mw::native::encode
