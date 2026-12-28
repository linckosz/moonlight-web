---
name: streaming-pipeline
description: Server-side life of a MoonlightWeb stream - session, relays, the moonlight-common-c shim, stream worker processes, frame sending, pacing, start and stop order, keyframe request discipline - and who owns what in frontend/js/stream. Load it before changing how a stream starts, runs or ends.
user-invocable: false
---

# Streaming pipeline

One `/start` builds one relay graph: a media engine (the GameStream shim or the native engine)
feeding one relay, which carries video, audio and input to one browser. By default the graph
lives in its own `--stream-worker` child process; the web server only holds a handle to it.
Which wire the relay speaks (ICE, SCTP, signaling) is the `webrtc` skill.

## Map

| Path | Owns |
|---|---|
| `backend/src/streaming/Session.cpp` | `StreamSession`: launch or resume on the host, builds the graph, answers `/start`, `quit()` teardown. `spawnRelayThread` puts relay + signaling + engine on one thread. |
| `backend/src/streaming/IMediaEngine.h` | The contract every relay sees: `stopConnection()`, `requestIdrFrame()`, input entry points. |
| `backend/src/streaming/MoonlightShim.*` | The `moonlight-common-c` bridge. Process-global (`s_Instance`), `LiStartConnection` on a thread of its own, host encoder wake-up, input watchdog sink. |
| `backend/src/streaming/RelayBase.h` | Shared contract of `DataChannelRelay` and `MediaTrackRelay`; ICE deadline constants. `StreamRelay` (the `wss` rung) does not inherit it. |
| `backend/src/streaming/FrameSender.*`, `FrameChunks.h` | Sender thread of the DataChannel relay; the 17-byte chunk header the browser reads in `_onVideoChunk`. |
| `backend/src/streaming/SendBacklog.h` | Back-pressure measured in time, not bytes (`kToleranceMs`). |
| `backend/src/streaming/SendPacer.h`, `AroadPacer.*` | Token-bucket pacing. Bench keys only (`pace=`, `aroadpace=`), off in the product; the headers say what was measured. |
| `backend/src/streaming/StreamWorkerHost.*` | Parent-side handle of one worker: JSON lines over stdin/stdout, launch levels, `kStopKillMs`. |
| `backend/src/streaming/worker/StreamWorkerMain.cpp` | Child entry point; `teardownAndExit` is the worker's only way out. |
| `backend/src/streaming/worker/RelayGraphWatch.h` | When a stopping worker may exit: graph gone, or `kBoundMs`. |
| `backend/src/streaming/WorkerService.*` | Windows launcher service that starts a worker above the server's own rights. |
| `backend/src/streaming/StreamEnds.h`, `StreamPath.h`, `StartChoice.h`, `SignalingWait.h` | Pure rules: how a stream ended, which rung won, launch vs resume, how long a session waits for its browser. |
| `backend/src/main.cpp` | Composition root: take-over, `/quit`, revocation teardown, deferred start, transport chain. |
| `frontend/js/api/WebRtcDataChannel.js` | Chunk reassembly, `frameId` gap detection, `_requestIdrFrame` throttle. |
| `frontend/js/ui/StreamView.js`, `frontend/js/stream/VideoDecodeWorker.js` | The two decode paths (main thread, worker). Both must apply the same queue rules. |
| `frontend/js/stream/DecodeQueuePolicy.js`, `DecodeBrake.js`, `DecodeQueueSignal.js`, `DecodeRateGovernor.js` | Decode queue: flush at a keyframe, stop feeding, tell a native host to skip, ask it for a lower rate. |
| `frontend/js/stream/FramePacer.js`, `RenderPacing.js`, `JitterController.js` | Presentation reserve (opt-in, `mw_pacing`), draws in flight, jitter target of the media-track rung. |
| `frontend/js/stream/PeriodicStallDetector.js`, `SilentDecoderWatch.js`, `StallTest.js` | Stall detectors and the debug stall player. |
| `frontend/js/stream/CrashRelaunch.js`, `LinkRejoin.js`, `FailedRungs.js` | What the page does when its link goes: relaunch, take the stream back, report failed rungs. |

## Invariants

- **Stop the engine before the relay is destroyed.** `stopConnection()` must have run while the
  relay is fully alive; `deleteLater()` comes after. Otherwise a late moonlight callback hits a
  half-destroyed relay. Enforced in `StreamSession::quit()`, `teardownAndExit` in
  `StreamWorkerMain.cpp`, and every teardown lambda of `main.cpp` (take-over, `/quit`,
  revocation). `~MoonlightShim` falls back on `blockingStopConnection()`: a safety net, not a path.
- **`LiStopConnection` runs exactly once.** `finishCleanup()` is guarded by `m_CleanupDone`;
  `stopConnection()` is re-entrant-safe through `m_Stopping` and marshals itself to its thread.
- **A new start waits for `destroyed()`** of the previous relay root or worker (`readyThenStart`
  in `main.cpp`). The signaling port and the moonlight singleton are free only then.
- **One teardown owner per path.** On a disconnect, `StreamSession::quit()` deletes the relay;
  `main.cpp`'s `sessionEnded` handler only tells the host. Teardown lambdas run in `qApp`
  context because `StreamSession` deletes itself once streaming runs.
- **A worker exits by itself before it is killed.** `RelayGraphWatch::kBoundMs` (3 s) plus a
  margin stays under `StreamWorkerHost::kStopKillMs` (5 s); a `static_assert` in
  `StreamWorkerHost.cpp` pins it.
- **Keyframe requests converge on one throttle per side.** Backend: `kIdrCooldownBaseMs` to
  `kIdrCooldownMaxMs` with doubling while a request yields no keyframe, and no request while the
  backlog gate drops (`m_IdrWaitsForDrain`, then `requestIdrOnDrain`). Frontend:
  `IDR_THROTTLE_MS` doubling to `IDR_BACKOFF_MAX_MS`. Never add a direct request that bypasses
  them: a keyframe flood feeds the congestion that caused it.
- **No reorder buffer in the frontend.** The video channel is ordered; a `frameId` gap asks for
  repair, it is never reordered. A reorder buffer was tried and removed (note in
  `frontend/js/ui/StreamView.js`; channel options in `WebRtcDataChannel.js`).
- **The sender thread never waits on the wire, and its queue stays short**
  (`FrameSender::kDefaultMaxQueued`, `kGameStreamQueuedDeltas`). A deeper queue is hidden latency.
- **A twin stream is retired, never plain-quit.** `quit({retire:true})` sends
  `keep_host_session`; a host-side cancel would kill the surviving leg.
- **The frontend closes its transport before HTTP `/quit`** (`markStopping()`, then `close()`,
  in `StreamView._quitTeardown`).

## Known traps

- `StreamSession::quit()` stops the relay first and the engine second; the worker and `main.cpp`
  stop the engine first. Both satisfy the invariant, which is about destruction. Do not
  "align" one on the other without reading the comment block in `Session.cpp`.
- A relay's own `QPointer` clears before its children are deleted, so it says nothing about the
  engine. `RelayGraphWatch` watches the root, the engine and the thread for that reason.
- A still host screen never produces the requested keyframe: Sunshine encodes on damage only.
  `MoonlightShim::maybeWakeHostEncoder` exists for that deadlock; it is not dead code.
- The native engine calls the relay on its capture thread (direct frame sink), GameStream
  engines through queued signals. Shared state in `DataChannelRelay` is under `m_VideoMutex`.
- `SendPacer` and `AroadPacer` measured worse or neutral on Wi-Fi. Turning them on by default
  repeats a known dead end.
- A `/start` that yields no session is a verdict on the host, not on the transport: it does not
  cost a rung. `NvHTTP::LAUNCH_TIMEOUT_MS` is deliberately shorter than the browser's timeout.
- The latency headline is not a plain sum any more: `frontend/js/stream/LatencyHeadline.js`
  orders frozen, measured (`FrameLog.js`), then the sum of legs.
- The "notable workarounds" table of wiki chapter 05 lists more code that looks wrong and is a fix.

## Before you change it

- Read wiki 05, sections 5.2 and 5.6 (ordering rules), and the header of each file you touch:
  the constraint and the measurement behind it are written there.
- Backend suites: `test_relay_graph_watch.cpp`, `test_send_backlog.cpp`, `test_send_pacer.cpp`,
  `test_relay_start.cpp`, `test_relay_frame_log.cpp`, `test_stream_ends.cpp`,
  `test_stream_path.cpp`, `test_start_choice.cpp`, `test_signaling_wait.cpp`,
  `test_link_loss.cpp`, `test_link_freeze_log.cpp`, `test_stream_config.cpp`.
- Frontend suites: `DecodeQueuePolicy.test.js`, `av1DecodeBrake.test.js`,
  `DecodeQueueSignal.test.js`, `DecodeRateGovernor.test.js`, `FramePacer.test.js`,
  `RenderPacing.test.js`, `JitterController.test.js`, `PeriodicStallDetector.test.js`,
  `SilentDecoderWatch.test.js`, `StallTest.test.js`, `crashRelaunch.test.js`,
  `linkRejoin.test.js`, `failedRungs.test.js`, `streamQuit.test.js`,
  `seamlessStandbyFails.test.js`, `WebRtcDataChannelRecovery.test.js`.
- No suite covers `Session`, the relays, `MoonlightShim`, `FrameSender` or the worker's
  teardown. A change there is proven by hand on a development instance (`dev-instance`): start,
  stop, take-over, relaunch on the next rung, a second slot. Say which were not tried.
- New policy goes in a pure header or module with its test, as the files above do; see `testing`.

## Read more

- `docs/wiki/05-Streaming-and-Transports.md`: 5.2 Video path, 5.6 Session lifecycle and
  teardown discipline, 5.7 Notable workarounds catalog.
- `docs/wiki/02-Architecture.md` sections 2.2 and 2.5, `docs/wiki/03-Backend.md`
  section 3.3.
- Skills: `webrtc`, `video-codecs`, `client-rendering`, `audio`, `input`, `controllers`,
  `multisession-sharing`, `native-host`, `gamestream-hosts`.
