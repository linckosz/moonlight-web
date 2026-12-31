---
paths:
  - "backend/native-host/**"
  - "backend/src/streaming/Native*"
  - "backend/src/streaming/CaptureKey.h"
  - "backend/src/streaming/ConsoleSession.*"
  - "backend/src/streaming/WorkerService.*"
  - "backend/src/streaming/RemoteDesktopReturn*"
  - "backend/src/backend/VirtualDisplay*"
  - "backend/src/backend/streambackend/Native*"
  - "backend/src/server/HostAppLauncher*"
---

# Native host rules

- Inside `backend/native-host/`: no Qt, no moonlight-common-c, no FFmpeg, no x264/x265, no
  header from `backend/src/`. `backend/native-host/cmake/boundary_check.cmake` fails the
  build on it; a new dependency there is a licence decision, so ask first.
- Outside the module, include only `backend/native-host/include/mw/native/`.
- No queue, copy or thread hop between the encoder callback and the relay; the frame is
  valid only during the call.
- `IInputSink::inject()` stays non-blocking and callable from any thread.
- Encoder knobs are the engine's: no new setting for them, only the bench tuning spec.
- Never raise the server process. Only the stream worker changes level.
- `DesktopGate` fails closed: a read that failed counts as locked.
- Do not loosen `RemoteDesktopReturnPolicy.h` or the secure-desktop checks without asking.
- Host apps run as the desktop's user, never elevated.
- Linux system libraries are opened on first use (`LazyLibrary.h`), never linked as needed;
  every Xlib call goes under `XlibLock.h`.
- Keep "Virtual" in the virtual display's monitor name: the probe classifies by it.
- Per-OS capture, encode and input need a real machine: report what was not tried.

For depth, load the `native-host` skill.
