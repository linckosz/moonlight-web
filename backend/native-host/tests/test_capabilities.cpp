/*
 * MoonlightWeb — native capture & encoding engine, test suite.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>. GPLv3.
 */
#include "native_test_framework.h"

#include "mw/native/NativeHost.h"

#ifdef _WIN32
#include "encode/windows/MfCapabilities.h"
#include "platform/windows/IndirectDisplay.h"
#endif

#include <string>
#include <vector>

using namespace mw::native;

void run_capabilities_tests()
{
    SECTION("Capabilities — GPU lookup");

    {
        Capabilities caps;
        GpuInfo a;
        a.id = 0;
        a.name = "GPU A";
        GpuInfo b;
        b.id = 1;
        b.name = "GPU B";
        caps.gpus = {a, b};

        DisplayInfo onB;
        onB.id = 0;
        onB.gpuId = 1;
        CHECK(caps.gpuFor(onB) != nullptr);
        CHECK_EQ(caps.gpuFor(onB)->name, std::string("GPU B"));

        // A display whose GPU could not be identified must report "unknown"
        // rather than quietly resolving to the first adapter — the caller then
        // makes the cross-GPU decision deliberately.
        DisplayInfo orphan;
        orphan.id = 1;
        orphan.gpuId = -1;
        CHECK(caps.gpuFor(orphan) == nullptr);
    }

    SECTION("Capabilities — what kind of screen a display is");

    {
        // Windows: DISPLAYCONFIG_OUTPUT_TECHNOLOGY and the EDID name.
        const long long internal = 0x80000000LL, hdmi = 5, dpExternal = 10, dpEmbedded = 11,
                        lvds = 6, indirectWired = 16, indirectVirtual = 17, other = 0xFFFFFFFFLL;
        CHECK(classifyOutputTechnology(internal, "") == DisplayKind::BuiltIn);
        CHECK(classifyOutputTechnology(dpEmbedded, "LQ156M1") == DisplayKind::BuiltIn);
        CHECK(classifyOutputTechnology(lvds, "") == DisplayKind::BuiltIn);
        CHECK(classifyOutputTechnology(hdmi, "M27Q") == DisplayKind::External);
        CHECK(classifyOutputTechnology(dpExternal, "LINDY32115_V3") == DisplayKind::External);
        CHECK(classifyOutputTechnology(indirectVirtual, "") == DisplayKind::Virtual);
        // A DisplayLink dock is indirect too, and a real monitor: it has a name.
        CHECK(classifyOutputTechnology(indirectWired, "DELL P2419H") == DisplayKind::External);
        CHECK(classifyOutputTechnology(indirectWired, "") == DisplayKind::Virtual);
        CHECK(classifyOutputTechnology(other, "") == DisplayKind::Virtual);
        // The virtual display driver measured on bench-desk, whatever its path says.
        CHECK(classifyOutputTechnology(hdmi, "VDD by MTT") == DisplayKind::Virtual);
        CHECK(classifyOutputTechnology(hdmi, "HDMI Dummy") == DisplayKind::Virtual);

        // Linux: the kernel's connector names.
        CHECK(classifyConnectorName("eDP-1") == DisplayKind::BuiltIn);
        CHECK(classifyConnectorName("LVDS-1") == DisplayKind::BuiltIn);
        CHECK(classifyConnectorName("DSI-1") == DisplayKind::BuiltIn);
        CHECK(classifyConnectorName("HDMI-A-1") == DisplayKind::External);
        CHECK(classifyConnectorName("DP-2") == DisplayKind::External);
        CHECK(classifyConnectorName("Virtual-1") == DisplayKind::Virtual);
        CHECK(classifyConnectorName("Writeback-1") == DisplayKind::Virtual);
        CHECK(classifyConnectorName("") == DisplayKind::Unknown);

        // The strings travel to the browser and back through the service's
        // console probe.
        for (DisplayKind k : {DisplayKind::Unknown, DisplayKind::BuiltIn, DisplayKind::External,
                              DisplayKind::Virtual})
            CHECK(displayKindFromString(toString(k)) == k);
        CHECK(displayKindFromString("laptop") == DisplayKind::Unknown);

        CHECK(nameLooksVirtual("Virtual Display"));
        CHECK(!nameLooksVirtual("Studio Display"));
        CHECK(!nameLooksVirtual(""));
    }

    SECTION("Capabilities — probe never throws and never lies");

    {
        // On a build with no platform backend this reports unavailable; on a
        // real one it may report either. What is asserted here is the
        // invariant that holds in both cases: an unavailable probe always
        // carries a reason, and an available one never does.
        const Capabilities caps = NativeHost::probe();
        if (caps.available) {
            CHECK_EQ(caps.reason, Unavailability::None);
            CHECK(!caps.displays.empty());
        } else {
            CHECK(caps.reason != Unavailability::None);
        }
    }

    SECTION("Capabilities — a session is refused with a message, never a crash");

    {
        SessionConfig cfg;
        cfg.displayId = 0;
        cfg.clientCodecs = {Codec::H264};

        std::string error;
        auto session = NativeHost::createSession(
            cfg, [](const EncodedFrame&) {}, nullptr, nullptr, nullptr, nullptr, error);

        // Either it built (a machine with a real backend) or it refused with an
        // explanation. A null session with an empty error would leave the
        // caller nothing to log or show.
        if (!session) CHECK(!error.empty());
    }

    {
        // A session with no video callback would encode into nothing. Caught up
        // front rather than after a pipeline has been built.
        SessionConfig cfg;
        cfg.displayId = 0;
        cfg.clientCodecs = {Codec::H264};

        std::string error;
        auto session =
            NativeHost::createSession(cfg, nullptr, nullptr, nullptr, nullptr, nullptr, error);
        CHECK(session == nullptr);
        CHECK(!error.empty());
    }

    SECTION("Capabilities — a session of the guests' shared feed needs no video, only a display");
    {
        // VideoSource::External: the feed's process encodes, this session only
        // injects and captures audio — so no video callback is asked for.
        SessionConfig cfg;
        cfg.videoSource = VideoSource::External;
        cfg.displayId = 0;
        cfg.externalRight = 1920;
        cfg.externalBottom = 1080;
        std::string error;
        auto session =
            NativeHost::createSession(cfg, nullptr, nullptr, nullptr, nullptr, nullptr, error);
#ifdef _WIN32
        const Capabilities caps = NativeHost::probe();
        if (caps.available && !caps.displays.empty()) {
            CHECK(session != nullptr);
            if (session) {
                // Nothing is captured or encoded: the start is input (and
                // audio when asked) and nothing else.
                std::string startError;
                CHECK(session->start(startError));
                CHECK_EQ(session->info().displayId, 0);
                CHECK(session->info().capture == CaptureApi::None);
                CHECK(!session->info().audio); // no audio callback given
                session->setExternalDesktop(0, 0, 2560, 1440);
                session->stop();
            }
        } else {
            CHECK(session == nullptr && !error.empty());
        }
#else
        // Windows only, for now: said, never a crash.
        CHECK(session == nullptr);
        CHECK(!error.empty());
#endif
        // A display that is not there is refused with a reason, as always.
        SessionConfig gone = cfg;
        gone.displayId = 999;
        std::string why;
        CHECK(NativeHost::createSession(gone, nullptr, nullptr, nullptr, nullptr, nullptr, why) ==
              nullptr);
        CHECK(!why.empty());
    }

    SECTION("Capabilities — enum names are all populated");

    {
        // Every enumerator has a name: these strings reach the logs and the
        // stats overlay, where "unknown" would be a dead end for diagnosis.
        const std::vector<Codec> codecs = {Codec::Av1, Codec::Hevc, Codec::H264};
        for (Codec c : codecs)
            CHECK(std::string(toString(c)) != "unknown");

        const std::vector<EncoderApi> encoders = {EncoderApi::None,
                                                  EncoderApi::Nvenc,
                                                  EncoderApi::Amf,
                                                  EncoderApi::Vpl,
                                                  EncoderApi::VaApi,
                                                  EncoderApi::VideoToolbox,
                                                  EncoderApi::MediaFoundation,
                                                  EncoderApi::Software};
        for (EncoderApi e : encoders)
            CHECK(std::string(toString(e)) != "unknown");

        const std::vector<CaptureApi> captures = {
            CaptureApi::None, CaptureApi::DxgiDuplication, CaptureApi::WindowsGraphicsCapture,
            CaptureApi::PipeWire, CaptureApi::ScreenCaptureKit};
        for (CaptureApi c : captures)
            CHECK(std::string(toString(c)) != "unknown");

        const std::vector<Unavailability> reasons = {
            Unavailability::None,         Unavailability::NoDisplay,
            Unavailability::NoCaptureApi, Unavailability::CapturePermission,
            Unavailability::NoEncoder,    Unavailability::NoInteractiveSession,
            Unavailability::OsTooOld,     Unavailability::ArchNotSupported,
            Unavailability::ProbeFailed};
        for (Unavailability u : reasons)
            CHECK(std::string(toString(u)) != "unknown");
    }

    SECTION("Capabilities — what this machine actually reports");

    {
        // Not an assertion: an inventory. A suite that says "12 checks passed"
        // without saying what hardware it ran against is much harder to read
        // when a failure only happens on one bench, and this is the cheapest
        // possible way to have every run carry that context.
        const Capabilities caps = NativeHost::probe();
        std::fprintf(stderr, "  engine: %s (%s)\n", caps.available ? "available" : "unavailable",
                     caps.diagnostic.empty() ? toString(caps.reason) : caps.diagnostic.c_str());
        std::fprintf(stderr, "  capture: %s\n", toString(caps.capture));
        for (const GpuInfo& gpu : caps.gpus) {
            std::fprintf(
                stderr, "  gpu %d: %s [%04x:%04x] luid=%016llx driver=%s encoders=%zu codecs=%zu\n",
                gpu.id, gpu.name.c_str(), gpu.vendorId, gpu.deviceId,
                static_cast<unsigned long long>(gpu.nativeHandle),
                gpu.driverVersion ? driverVersionText(gpu.driverVersion).c_str() : "-",
                gpu.encoders.size(), gpu.codecs.size());
            for (EncoderApi e : gpu.encoders)
                std::fprintf(stderr, "        encoder: %s\n", toString(e));
        }
        for (const DisplayInfo& d : caps.displays) {
            std::fprintf(stderr, "  display %d: %s -> gpu %d%s%s\n", d.id, d.label.c_str(), d.gpuId,
                         d.hdrActive ? " [HDR]" : "", d.primary ? " [primary]" : "");
        }

        // Whatever the hardware, the association must hold: every display names
        // a GPU that exists. A display pointing at nothing would send the
        // Selector down the cross-GPU path on a machine that does not need it.
        // X11 capture reads the screen through the X server on no GPU: its
        // displays carry gpuId -1 and take the CPU route.
        for (const DisplayInfo& d : caps.displays) {
            if (caps.capture == CaptureApi::X11)
                CHECK(d.gpuId == -1);
            else
                CHECK(caps.gpuFor(d) != nullptr);
        }

#ifdef _WIN32
        // A virtual display driver's adapter goes by the name of the GPU that
        // renders for it; listed without a screen, it is that GPU twice (four
        // "UHD Graphics" on the N95, a second Arc A380 beside Parsec on
        // DualRTX), and each probe asked its encoders again.
        for (const GpuInfo& gpu : caps.gpus) {
            LUID luid = {};
            luid.LowPart = static_cast<DWORD>(gpu.nativeHandle & 0xFFFFFFFFu);
            luid.HighPart = static_cast<LONG>(gpu.nativeHandle >> 32);
            if (!platform::isIndirectDisplayOnly(luid)) continue;
            bool drivesOne = false;
            for (const DisplayInfo& d : caps.displays)
                drivesOne = drivesOne || d.gpuId == gpu.id;
            CHECK(drivesOne);
        }
        // Every GPU that encodes says its driver: the log line of a session and
        // the D3D12 route's list of excluded drivers both read it.
        for (const GpuInfo& gpu : caps.gpus)
            if (!gpu.encoders.empty()) CHECK(gpu.driverVersion != 0);
#endif
    }

#ifdef _WIN32
    SECTION("Capabilities — what Media Foundation offers this machine");

    {
        // The fallback tier is unreachable on a machine with a GPU encoder, so
        // on every bench here probe() never calls this. Asked directly, it stops
        // being code that ships untested until someone turns up with a
        // Snapdragon: if MFTEnumEx were being called wrongly, this is where it
        // shows, on hardware that exists today.
        //
        // Not an assertion about WHAT is found — that is a property of the
        // machine, not of the code. The assertion is that the answer is
        // coherent: usable implies a codec and a name, unusable implies a
        // reason.
        const encode::MfCaps mf = encode::queryMfCapabilities();
        std::fprintf(stderr, "  media foundation: %s%s%s\n",
                     mf.usable ? (mf.hardware ? "hardware — " : "software — ") : "unusable — ",
                     mf.usable ? mf.name.c_str() : mf.diagnostic.c_str(),
                     mf.usable && mf.codecs.size() > 1 ? " (+HEVC)" : "");

        if (mf.usable) {
            CHECK(!mf.codecs.empty());
            CHECK(!mf.name.empty());
            // H.264 is the floor and the reason the tier is worth having: a host
            // too weak to encode in hardware must not also push the client into
            // a software decoder.
            CHECK(mf.codecs.front() == Codec::H264);
        } else {
            CHECK(!mf.diagnostic.empty());
        }
    }
#endif

    SECTION("Capabilities — the log sink is optional");

    {
        // A library that writes somewhere of its own choosing cannot be
        // embedded. With no sink installed, logging must be a silent no-op.
        NativeHost::setLogSink(nullptr);
        (void)NativeHost::probe();

        int seen = 0;
        NativeHost::setLogSink([&seen](int, const std::string&) { seen++; });
        (void)NativeHost::probe();
        CHECK(seen > 0);
        // Back to the suite's sink — leaving it null silenced every test after
        // this one, session logs included, until 05/09/2026.
        installTestLogSink();
    }
}
