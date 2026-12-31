---
name: video-codecs
description: Video compression in MoonlightWeb - codecs and profiles offered (H.264, HEVC, AV1, 4:4:4, HDR, PyroWave), how codec and bitrate are chosen, Annex-B and keyframe handling, Auto bitrate and the learned Auto ceiling. Load before touching codec choice, bitstream code or bitrate rules.
user-invocable: false
---

# Video codecs and bitrate

The host encodes (a GameStream host such as Sunshine, or the in-process native host); the
server relays access units untouched except for two Annex-B repairs; the browser decodes with
WebCodecs, or with its own `<video>` decoder on the `webrtc-media` transport. Most of the
choosing is done by the page at launch, before the host is asked.

## Map

| Where | What it owns |
|---|---|
| `backend/src/streaming/StreamConfig.h`, `.cpp` | `VideoCodec`, `ChromaSampling`, `computeVideoFormats()` (the `VIDEO_FORMAT_*` mask offered to the host), `computeColorSpace()` |
| `backend/src/backend/streambackend/MediaDescriptor.h` | `GameStreamMedia` (`serverCodecModeSupport`) and `NativeHostMedia` (`clientVideoFormats`, `hdrRequested`, `refInvalidation`, `cropsToFrame`) |
| `backend/src/main.cpp` | `/start`: `video_codec`, `chroma_444_enabled`, `ultra_codec`, `hostSupportsCodec()`, the H.264 override for a media rung |
| `backend/src/streaming/Session.cpp` | Forces H.264 on `webrtc-media`, reports `codecOverridden` and `originalCodec` |
| `backend/src/streaming/AnnexBFiller.h` | Filler NAL units stripped in place (called from `MoonlightShim.cpp`) |
| `backend/src/streaming/AnnexBNal.h` | Access unit split into length-prefixed NAL units for the RTP packetizer (`MediaTrackRelay.cpp`) |
| `backend/src/streaming/DataChannelRelay.cpp`, `.h` | Keyframe gate (`m_AwaitingIdr`), IDR cooldown (`kIdrCooldownBaseMs`, `kIdrCooldownMaxMs`), `invalidateref`, `clientbitrate` |
| `frontend/js/util/CodecAuto.js` | The Auto codec: `autoLaunchCodec()`, remembered failures, `Av1Watch` |
| `frontend/js/util/BrowserDetect.js` | Capability probes: `hdrClientCapability()`, `hdrLaunchCodec()`, `chroma444ClientCapability()`, `chroma444Codec()`, `hevcClientDecodes()` |
| `frontend/js/util/DecoderLimit.js` | `hardwareDecodeLimit()` (largest frame the hardware decodes), `decoderRefuses()` |
| `frontend/js/util/Mp4Muxer.js`, `Av1Utils.js` | Parameter sets, `avcC`/`hvcC` descriptions, exact codec strings; AV1 sequence header |
| `frontend/js/util/SliceQp.js` | Slice QP read from H.264 and HEVC headers (feeds the debug deblocking pass) |
| `frontend/js/util/PyrowaveCodec.js`, `frontend/js/stream/ultra/` | The PyroWave choice and its fallback; the page-side decoder |
| `frontend/js/util/AutoBitrate.js` | `computeAutoBitrate()`, `PRESET_BITRATE_RATIOS` |
| `frontend/js/util/AutoCeiling.js`, `frontend/js/stream/AutoCeilingMeter.js`, `AutoCeilingSession.js` | The learned Auto ceiling: rungs and memory, the per-stream verdict, one launch's dealings |
| `frontend/js/stream/GuestLadder.js` | An invited player's congestion ladder on a GameStream host |
| `frontend/js/stream/FailedRungs.js` | Transport rungs already tried, sent with the next start (transport, not codec: see `webrtc`) |
| `backend/native-host/src/encode/` | The native host's encoders and per-codec negotiation headers |

## Invariants

- The page resolves `auto` before asking the host: the host never sees it
  (`CodecAuto.js`, wired in `frontend/js/app.js`). On the server, `VideoCodec::Auto` still
  means HEVC first, H.264 as fallback (`StreamConfig.h`).
- Offer H.264 as `VIDEO_FORMAT_H264` only, never the whole `VIDEO_FORMAT_MASK_H264`. The full
  mask lets the host pick High 4:4:4, which Chrome's WebCodecs cannot decode. The 4:4:4 and
  10-bit profiles are added only for the selected codec, only when asked
  (`StreamConfig::computeVideoFormats`, pinned by `backend/tests/test_stream_config.cpp`).
- Check host codec support with the `SCM_MASK_*` values of `Limelight.h`. The older literals
  are wrong for Sunshine and make HEVC and AV1 look unsupported (`hostSupportsCodec` in
  `main.cpp`; the page keeps its own `SCM_MASK_AV1` in `CodecAuto.js`).
- `webrtc-media` carries H.264 only: its track is packetized as H.264. A HEVC or AV1 request
  on that rung is overridden and the reply says so (`codecOverridden`, `originalCodec`).
- Never call `AnnexBFiller::strip` on AV1: it has no start codes. The caller gates on the
  negotiated format (`MoonlightShim.cpp`). Only filler units go; every other byte keeps its
  order (`backend/tests/test_annexb_filler.cpp`).
- Each NAL unit travels in its own RTP payload. `AnnexBNal::toLengthPrefixed` splits at both
  start-code lengths (3 and 4 bytes) and drops trailing zero bytes
  (`backend/tests/test_annexb_nal.cpp`).
- After `configure()`, the first chunk a decoder gets is a keyframe. While a keyframe is
  awaited, the relay drops deltas (`m_AwaitingIdr` is sticky until a keyframe is sent).
- Keyframe requests are throttled on both sides, and the two throttles are tuned together:
  the page's base interval (`IDR_THROTTLE_MS` in `frontend/js/api/WebRtcDataChannel.js`) is
  longer than the relay's base cooldown, and both back off exponentially. Removing either
  brings back keyframe storms on a congested link.
- HDR is 4:2:0 only and PyroWave is 8-bit SDR 4:2:0: `applyPyrowaveChoice()` drops 4:4:4, and
  an HDR launch falls back to the codec `PYROWAVE_FALLBACK` names.
- An earned ceiling rung serves the next launch, never the running stream
  (`AutoCeilingSession.js`). Nothing of the ceiling is sent to the server.

## Known traps

- A CBR encoder may put a filler NAL ahead of the IDR slice; some decoders then refuse the
  keyframe. That is why the strip exists; it is not an optimization to remove.
- `VideoDecoder.isConfigSupported` without `hardwareAcceleration: 'prefer-hardware'` can say
  yes to a size the hardware then fails on at the first frame (`DecoderLimit.js`).
- A browser "smooth" answer from `MediaCapabilities` proves little; `decoderRefuses()` hears
  only an outright no.
- Auto prefers AV1 over H.264 after a HEVC failure only where AV1 decodes in hardware or
  already ran well; a software AV1 that falls behind fails without an error, which is what
  `Av1Watch` catches. Failures are remembered per browser for `HEVC_FAILED_DAYS`.
- The frame rate hardly moves the Auto bitrate; the pixel count, HDR, the preset and whether
  the viewer is on the host's network do. Do not "fix" a 120 fps stream that gets the 60 fps
  bitrate.
- A native host can heal a lost frame with a delta (`invalidateref`) instead of a keyframe,
  when `/start` said `ref_invalidation`; the page then keeps decoding through the gap.
- An encoder may pad AV1 frames past the picture; the page crops them only when `/start` said
  so (`frontend/js/stream/FrameCrop.js`).
- Source comments quote benchmark machines and dates; treat the numbers as measurements, not
  as tunables.

## Before you change it

1. Read wiki chapter 05 sections 5.2 and 5.3, and chapter 16 or 17 for a bitrate or ceiling
   change. The constants in `AutoBitrate.js` and `AutoCeiling.js` come from those benches.
2. Backend suites: `test_stream_config.cpp`, `test_annexb_filler.cpp`, `test_annexb_nal.cpp`,
   `test_guest_profile.cpp`, `test_reference_repairs.cpp` in `backend/tests/`. Native host:
   `test_h264_negotiation.cpp`, `test_hevc_negotiation.cpp`, `test_encoder_configs.cpp`,
   `test_rate_control.cpp`, `test_parameter_sets.cpp` in `backend/native-host/tests/`.
3. Frontend suites in `frontend/test/`: `CodecAuto.test.js`, `autoAv1Hardware.test.js`,
   `autoHevcFailed.test.js`, `performanceH264.test.js`, `chroma444.test.js`,
   `DecoderLimit.test.js`, `Mp4Muxer.test.js`, `Av1Utils.test.js`, `SliceQp.test.js`,
   `SettingsPyrowave.test.js`, `AutoBitrate.test.js`, `AutoBitrateLan.test.js`,
   `AutoCeiling.test.js`, `AutoCeilingMeter.test.js`, `AutoCeilingSession.test.js`,
   `GuestLadder.test.js`, `failedRungs.test.js`.
4. Run the gates of `AGENTS.md`.
5. Whether a real browser decodes a profile, whether a real encoder honours a setting, and
   any picture-quality or latency claim need a device and a stream. Unit tests do not show
   them: report them as not tested unless you ran the stream.

## Read more

- `docs/wiki/05-Streaming-and-Transports.md`: "5.2 Video path", "5.3 HDR - support and
  limitations", "5.7 Notable workarounds catalog".
- `docs/wiki/07-Settings-Reference.md`: `video_codec`, `stream_bitrate`,
  `stream_bitrate_auto`, `chroma_444_enabled`, `hdr_enabled`, `max_allowed_bitrate`.
- `docs/wiki/15-Client-Presentation-Benchmarks.md` (15.6 for 4:4:4),
  `docs/wiki/16-Auto-Bitrate-Benchmarks.md`, `docs/wiki/17-Learned-Auto-Ceiling.md`.
- `docs/design/native-capture-encoder.md` (in French): section 7 encoding, section 8 colour
  conversion and 4:4:4, 9.9 bitrate follows the link, 9.10 repair by delta, 9.13 the Auto
  ceiling and pixel budget, section 16 HDR.
- `docs/design/ultra-lan-poc.md` for PyroWave.
- Skills: `streaming-pipeline` (relay lifecycle and pacing), `webrtc` (transports and the
  fallback chain), `client-rendering` (decode and presentation), `native-host`.
