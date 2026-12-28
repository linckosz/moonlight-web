---
paths:
  - "backend/src/streaming/**"
  - "frontend/js/stream/**"
---

# Streaming rules

- Stop the media engine (`stopConnection()`) before its relay is destroyed; `deleteLater()` on
  the relay comes last. A late moonlight callback into a half-destroyed relay is a crash.
- A new stream starts only after the previous relay root or worker emitted `destroyed()`. Do
  not shortcut the deferred start in `main.cpp`.
- One teardown owner per path: do not add a second place that deletes a relay.
- A stopping worker must exit by itself: keep `RelayGraphWatch::kBoundMs` under
  `StreamWorkerHost::kStopKillMs`.
- Every keyframe request goes through the existing throttle and backoff on its side
  (`requestIdrFrame`, `_requestIdrFrame`). No direct request: a keyframe flood feeds congestion.
- No reorder buffer in the frontend. A `frameId` gap asks for repair; frames are never reordered.
- Back-pressure is judged in time, not bytes (`SendBacklog`), and the sender queue stays short.
- The main-thread decode path and `VideoDecodeWorker.js` apply the same queue rules: change both.
- `SendPacer` and `AroadPacer` are bench keys, off by default. So is `FramePacer` (`mw_pacing`).
- A twin stream is retired (`keep_host_session`), never plain-quit. The page closes its
  transport before HTTP `/quit`.
- The server never switches transport on its own; the browser walks the chain.
- JavaScript never boosts or processes audio: volume stays in 0..1.
- Code that looks like a bug may be a fix: check the "notable workarounds" table of
  `docs/wiki/05-Streaming-and-Transports.md` and the file header before cleaning up.
- Relays, shim and worker have no unit test: say what was tried by hand and what was not.

For depth, load the `streaming-pipeline` skill.
