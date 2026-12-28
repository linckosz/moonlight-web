---
name: client-rendering
description: The browser side of video in MoonlightWeb - WebCodecs decode and its queue brakes, the four renderers, frame pacing, the upscaler and its governor, HDR routing, and how latency is measured. Load before touching decode, render, pacing or the stats card latency.
user-invocable: false
---

# Client rendering

On the DataChannel and WebSocket transports the page decodes each access unit with WebCodecs
and draws it itself; on `webrtc-media` the browser's own `<video>` does both. The rule of the
whole path is freshest frame first: a frame is shown as soon as it is decoded and an older
one still waiting is dropped. Latency wins over smoothness unless the viewer opts out.

## Map

| Where | What it owns |
|---|---|
| `frontend/js/ui/StreamView.js` | The main-thread pipeline: frame ingest, gap and stale detection, decoder configure and fallbacks, the render loop, `_hdrMode`, the stats card |
| `frontend/js/stream/VideoDecodeWorker.js` | The same decode and render in an OffscreenCanvas worker, opt-in (`video_worker: on`; `auto` means off) |
| `frontend/js/stream/DecodeBrake.js`, `DecodeQueuePolicy.js` | `queueBrake()` (decode, drop or reset on a full queue), `shouldFlushAtKeyframe()` (queue depth judged as time) |
| `frontend/js/stream/DecodeRateGovernor.js`, `DecodeQueueSignal.js` | Ask a native host for fewer frames (`clientfpscap`), tell it the queue depth (`decodequeue`) |
| `frontend/js/stream/SilentDecoderWatch.js`, `DecoderErrorTrail.js` | A decoder that takes chunks and returns nothing; what it was fed before an error |
| `frontend/js/stream/renderers/createRenderer.js` | `createVideoRenderer()` and the routing rules (`plainPicture`, `geckoPresentsOnPlainWebGl`, `iosPresentsOnPlainWebGl`, `rendererAfterFailure`, `presentsOnVsync`) |
| `frontend/js/stream/renderers/VideoRenderer.js` | The interface: `create`, `setOutputSize`, `setAlgo`, `lastDraw`, `afterDraw`, `serialDrawsOnly` |
| `frontend/js/stream/renderers/`: `Canvas2DRenderer.js`, `WebGlRenderer.js`, `WebGpuRenderer.js`, `VideoElementRenderer.js` | The four sinks; `videoSink.js` finds the track generator, `scaleRegime.js` sizes the canvas |
| `frontend/js/stream/RendererFallback.js` | Moves the plain picture between Canvas2D and WebGL2 when a draw costs too much |
| `frontend/js/stream/RenderPacing.js` | `MAX_DRAWS_IN_FLIGHT`, `drawCapFor()` |
| `frontend/js/stream/FramePacer.js` | The opt-in presentation reserve (`mw_pacing`) |
| `frontend/js/stream/JitterController.js` | `jitterBufferTarget` control on `webrtc-media` |
| `frontend/js/stream/VsyncGrid.js`, `CadenceStepper.js` | This screen's refreshes told to a native host; trial steps of a faster stream rate |
| `frontend/js/stream/renderers/MwsrShader.js`, `DeblockShader.js`, `mwsrQuadProbe.js`; `frontend/js/stream/MwsrZoneBlock.js`, `GazeZone.js` | The project's own upscaler: shader texts (WGSL and GLSL twins), debug deblocking, per-GPU probe, zones |
| `frontend/js/stream/EnhancerGovernor.js` | Steps the enhancer down when its draw no longer fits between two frames (`ENHANCER_LADDER`) |
| `frontend/js/stream/PipelineDiag.js`, `FrameLog.js`, `LatencyHeadline.js`, `LatencyProbe.js`, `ContentAgeProbe.js` | Measurement: pipeline pressure, per-frame age, the headline figure, click-to-photon, content age |
| `frontend/js/stream/FrameCrop.js` | Cuts a padded AV1 frame to the announced size before any renderer sees it |

## Invariants

- No reorder buffer. Frames are processed in arrival order; a `frameId` gap asks for a
  keyframe (or names the missing frames to a host that repairs by reference). A reorder buffer
  was tried and removed: it caused keyframe floods and added latency. Stated in the
  `StreamView.js` constructor ("frame reordering via a reorder buffer was removed") and at
  `handleVideoFrame` ("no reordering"); the video DataChannel is ordered so SCTP does the
  ordering (`_createDataChannels` in `frontend/js/api/WebRtcDataChannel.js`). The one
  exception is deliberate: a keyframe is moved to the front of `pendingFrames` right after a
  decoder configure.
- A displayed latency is built from measurements, never from an assumed constant. Each leg is
  timed inside one clock domain and the legs are summed in the stats code of `StreamView.js`
  (comment "Latency is the sum of independently measured legs"). `latencyHeadline()` then
  picks, in order: the frozen picture's age, the per-frame age from `FrameLog.js` where one
  exists (main-thread canvas path only; it puts the host's stamp on this clock through
  `frontend/js/util/ClockEstimator.js`), else the sum. The sum stops at the draw, and the
  stats card says so in its own row. Rows that are shown, not added (audio buffer, measured
  age) stay out of the total.
- `WebGpuRenderer.draw()` awaits `device.queue.onSubmittedWorkDone()`. Without that
  backpressure the GPU queue backlogs and latency grows without any leg showing it.
- At most `MAX_DRAWS_IN_FLIGHT` draws overlap, and a renderer with `serialDrawsOnly` gets
  one. Canvas2D and the `<video>` sink set it, and WebGPU does once it has to copy frames
  in: an older frame could otherwise land last.
- A renderer owns its canvas context. A canvas holds one context type for life, so never call
  `getContext` outside a renderer; the WebGPU probe requests adapter and device before
  touching the canvas so that Canvas2D can still take it.
- Consult `decoder.decodeQueueSize` before `decode()`. A burst is decoded through; a queue
  full for `QUEUE_STALL_MS` drops deltas until a keyframe; `QUEUE_RESET_MS` rebuilds the
  decoder. H.264 and HEVC have the rule in line (`decodeFrame`), AV1 takes it from
  `queueBrake()` (`decodeAv1Frame`).
- `FramePacer` at target 0 must behave exactly like the immediate path. Its target is the
  p95 of the late tail; `noteUnderrun()` may reach that quantile sooner, never exceed it, and
  must not reset the decay clock.
- The worker path and the main-thread path share the codec helpers and the brakes. A fix to
  one decode path is checked against the other.

## Known traps

- Canvas2D on the main thread is the measured default for a plain SDR picture; the comment at
  the top of `createRenderer.js` still calls WebGPU "preferred". The caller decides
  (`opts.webgpu`), from the enhancer, HDR and codec.
- Firefox presents the plain picture on WebGL2 (its 2D `drawImage(VideoFrame)` is a slow
  synchronous copy); iOS does too, for pinch zoom. Both are routing rules, not accidents.
- Every HDR path needs WebGPU or the `<video>` sink. On Chromium a canvas import tone-maps a
  PQ frame to SDR; WebKit hands back raw PQ values. The five routes are in wiki 5.3.
- `VideoElementRenderer` is the slowest presenter measured and exists for HDR without the
  enhancer and for TVs. Its writer can stall: a draw gives up after `READY_WAIT_MS`.
- The enhancer pass is skipped at exactly 1:1 (`isIdentityScale`); a 0.98 scale is a resample
  and keeps the pass.
- `mwsr` has WGSL, GLSL and HLSL texts written from the same tables of constants. Change the
  tables, not one text; `MwsrShader.test.js` reads all three.
- `EnhancerGovernor` and the learned Auto ceiling both remember verdicts in `localStorage`.
  A "stuck low" report is often that memory, not a regression.
- The fps shown is the decoded rate. A pipeline presenting two thirds of what it decodes
  still reads full rate; `PipelineDiag` is where the difference shows.
- Workers have no `requestAnimationFrame`: the worker renders on decoder output.
- Bench switches live in `localStorage` and are read when a stream starts: `mw_pacing`,
  `mw_force_2d`, `mw_drop_test`, `mw_jitter_auto`, and the `mw_hdr_*` keys of wiki 7.4.

## Before you change it

1. Read wiki 04 sections 4.3 and 4.4, wiki 05 sections 5.2 and 5.3, and the decision in wiki 15
   that covers the default you are about to move. Each default there was measured.
2. Pure-logic suites in `frontend/test/`: `DecodeQueuePolicy.test.js`,
   `av1DecodeBrake.test.js`, `DecodeRateGovernor.test.js`, `DecodeQueueSignal.test.js`,
   `SilentDecoderWatch.test.js`, `DecoderErrorTrail.test.js`, `createRenderer.test.js`,
   `RendererFallback.test.js`, `RenderPacing.test.js`, `FramePacer.test.js`,
   `JitterController.test.js`, `VsyncGrid.test.js`, `CadenceStepper.test.js`,
   `EnhancerGovernor.test.js`, `EnhancerGovernorQuality.test.js`, `MwsrShader.test.js`,
   `scaleRegime.test.js`, `LatencyHeadline.test.js`, `LatencyProbe.test.js`,
   `FrameLog.test.js`, `PipelineDiag.test.js`, `frameCrop.test.js`.
3. Renderer suites with mocked contexts: the `WebGpuRenderer*.test.js` and
   `WebGlRenderer*.test.js` files, `videoElementRenderer.test.js`, `tvSink.test.js`,
   `immediatePumpRace.test.js`, `opaqueHdrFrames.test.js`.
4. A new pure module joins `coverage.include` in `frontend/vitest.config.js` with its test.
5. Run `cd frontend && npm test` and `npm run check`.
6. No unit test draws a pixel. Any claim about a picture, a frame rate, HDR, a GPU or a
   latency figure needs a real browser on a real stream: name the browser, the device, the
   codec and the transport you tried, and say which you did not.

## Read more

- `docs/wiki/04-Frontend.md`: "4.3 StreamView", "4.4 Renderers".
- `docs/wiki/05-Streaming-and-Transports.md`: "5.2 Video path", "5.3 HDR".
- `docs/wiki/15-Client-Presentation-Benchmarks.md`: decisions 1 to 5, and "15.7 What ships".
- `docs/wiki/07-Settings-Reference.md`: `video_enhancement`, `video_enhancement_algo`, and
  "7.4 Browser-side preferences".
- `docs/design/upscaler-mwsr.md` and its `-p0` to `-p4` and `-b` companions (in French): the
  upscaler's design, measurements and zones.
- `docs/design/glass-to-glass.md` and `docs/design/click-waits.md` (in French): the
  measurement protocol and the click-to-photon benches behind `LatencyProbe.js`.
- Skills: `video-codecs` (what is decoded), `streaming-pipeline` (server pacing), `webrtc`
  (transports), `frontend-ui` (the stream view's controls), `testing`.
