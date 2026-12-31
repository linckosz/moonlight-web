---
name: native-host
description: The native host of MoonlightWeb - the server streaming its own machine through backend/native-host (capture, encode, input injection), its Qt adapters, the virtual display, the console-session launch and the per-OS traps. Load it before touching any of these.
user-invocable: false
---

# Native host

MoonlightWeb can stream the machine it runs on, with no GameStream host, no pairing and no
PIN: the "MoonlightWeb Host" card. The engine is a separate static library, `mw-native-host`
(`backend/native-host/`), with no Qt in it; `backend/src/` wraps it as one more stream backend
and one more media engine. External hosts are the `gamestream-hosts` skill.

## Map

| Path | Owns |
|---|---|
| `backend/native-host/include/mw/native/` | The whole public surface: `NativeHost.h`, `SessionConfig.h`, `Capabilities.h`, `EncodedFrame.h`, `StageStats.h`, `VirtualDisplay.h`. Nothing outside the module includes a header from its `src/`. |
| `backend/native-host/src/core/` | Probe, `Selector` (GPU, capture, encoder, codec), cadence, `DesktopGate`, `LinuxRouteChoice.h`, `VideoPipelineChoice.h`: pure decisions, tested on every OS. |
| `backend/native-host/src/capture/`, `convert/`, `encode/` | Per OS. Windows: `DxgiDuplication` first, `WgcCapture` as fallback; NVENC, AMF, oneVPL, Media Foundation, OpenH264. Linux: `KmsCapture`, `PortalCapture`, `X11ShmCapture`; VA-API, Vulkan Video. macOS: `SckCapture` into `VtEncoder`. |
| `backend/native-host/src/input/` | `IInputSink` and its sinks: `windows/Win32Input`, `linux/UinputInput`, `linux/EiInput` (gamescope), `macos/CgInput`; touch, pen, virtual HID. |
| `backend/native-host/src/platform/` | The per-OS session and probe (`WindowsSession.cpp`, `LinuxSession.cpp`, `MacSession.mm`), `windows/InputDesktop`, `windows/SessionLockWatch`, `SignInScreen.h`, `macos/MacVirtualDisplay.mm`. |
| `backend/native-host/cmake/boundary_check.cmake` | The licence boundary, enforced at build time. |
| `backend/src/backend/streambackend/NativeHostBackend.*` | The synthetic host: `typeName()` `native`, a fixed `hostUuid()`, one seat. `NativeProbeService` holds the probe answer; `NativeCapabilitiesJson` words it for the API. |
| `backend/src/streaming/NativeMediaEngine.*` | The Qt adapter over the engine, an `IMediaEngine`. Translates; holds no policy. |
| `backend/src/streaming/NativeBench.*`, `CaptureKey.h` | `--native-bench`, the tuning spec (`MW_NATIVE_TUNING`, the hand-added `native_tuning` setting), and the `capture=` key the launch depends on. |
| `backend/src/streaming/ConsoleSession.*`, `WorkerService.*` | Windows: where the desktop is relative to this process, and how a worker is started on it (`ConsoleProcess`, the launcher service). |
| `backend/src/streaming/RemoteDesktopReturn*` | A session left by Remote Desktop, and the sign-in screen card. `RemoteDesktopReturnPolicy.h` is the pure part. |
| `backend/src/backend/VirtualDisplay*` | "MoonlightWeb Virtual Display" on Windows (driver, elevated task, modes, guard); `VirtualDisplayJob` runs one operation at a time. |
| `backend/src/server/HostAppLauncher*` | Opens a `host_apps` entry on the desktop, as the desktop's user: `.cpp` (Windows, Linux), `Mac.mm`, `X11.cpp` (moving new windows to the virtual display). |
| `backend/src/DisplaySleep.*` | GNOME only: stop the screen blanking, offered by the setup wizard. Written for a local Sunshine; the engine's own suspend guard is `backend/native-host/src/platform/linux/SleepInhibit.h`. |

## Invariants

- **No Qt, no moonlight-common-c, no FFmpeg, no x264/x265, no `backend/src/` header inside
  `backend/native-host/`.** The module must stay separable under its own licence
  (`backend/native-host/LICENSE.md`). `boundary_check.cmake` scans every `#include` under
  `include/`, `src/` and `tests/` and fails the build; it is also the ctest `native-host-boundary`.
  A new dependency there is a licence decision: ask first.
- **The engine decides, the user picks a display.** `SessionConfig` carries what the stream
  settings already hold; encoder knobs (GOP, preset, VBV, QP) are absent on purpose. Do not add
  one as a setting; bench overrides go through the tuning spec.
- **No queue and no thread hop between the encoder and the relay.** The frame callback runs on
  the encoder's thread and the frame is valid only during the call (`NativeHost.h`);
  `NativeMediaEngine` sends before returning. A buffer added here must justify its latency.
- **`IInputSink::inject()` applies on the calling thread, is safe from any thread and never
  blocks** (`IInputSink.h`). No queue behind it: a drained queue replays stale input.
- **Latency numbers are measured.** Each stage in `StageStats.h` is the difference of two
  stamps a frame carries. `NativeMediaEngine::hostRttMs()` answers 0 because there is no host
  to reach: never fill such a gap with an estimate.
- **Only the stream worker is ever raised; the server never is.** The process that listens on
  the network keeps the user's level (`ConsoleSession.h`, `WorkerService.h`). The launcher
  service reads one line from a local pipe and starts one fixed command.
- **A desktop-only stream fails closed.** With `SessionConfig::defaultDesktopOnly`, `DesktopGate`
  starts closed, lets no picture out and no input in until the session reads unlocked and the
  input desktop is the user's; a failed read counts as locked (`DesktopGate.h` under
  `backend/native-host/src/core/`, test `backend/native-host/tests/test_desktop_gate.cpp`).
- **The return to the console and the sign-in screen card obey `RemoteDesktopReturnPolicy.h`**:
  only the caller's own session, never over somebody signed in on the PC, and behind the
  `kReturnOffered` / `kSignInOffered` switches. Change the policy with its test,
  `backend/tests/test_remote_desktop_return.cpp`.
- **A host app runs as the user at the desktop**, never as what the server or worker was raised
  to (`HostAppLauncher.h`).
- **Nothing installs or removes the virtual display over REST.** The installer does;
  `GET /api/native/virtual-display` reports, and a start on its app card turns it on.

## Known traps

- **Windows, session 0.** A service has no desktop: Desktop Duplication has nothing to copy and
  `SendInput` reaches no window. `ConsoleSession::launchesElsewhere()` decides once; the probe
  is then a snapshot from a `--native-probe` process (`NativeProbeService`), not a live call.
- **Windows, secure desktop.** The UAC prompt, the lock screen and the sign-in screen are
  another desktop that nothing below SYSTEM opens. Which worker a launch gets (launcher
  service, elevated task, plain user) is chosen per launch in `StreamWorkerHost`. A capture
  refused there is worded by `ScreenLocked.h` (the module's Windows platform folder), not
  shown as a raw HRESULT.
- **`capture=wgc` changes how the worker is launched.** Windows.Graphics.Capture has no
  instance for a SYSTEM process, so that worker starts on the user's token and gives up the
  secure desktop (`CaptureKey.h`, `backend/tests/test_capture_key.cpp`).
- **WGC is the fallback on purpose.** Desktop Duplication wakes on the present and stamps it;
  WGC is a pool behind the compositor, has no pointer and no "nothing changed" answer
  (`WgcCapture.h`). A mode change arrives as `Lost` and is healed by `start()` again.
- **Ctrl+Alt+Del cannot be injected.** It goes through the launcher service (`InputDesktop.h`).
- **The virtual display's monitor name must keep the word "Virtual"**: the probe classifies it
  by name (`nameLooksVirtual` in `Capabilities.h`).
- **Windows and macOS make the virtual display differently.** Windows: a driver handled by an
  elevated helper above the module (`--vdisplay-apply`, exit code 3010 = reboot needed;
  `--vdisplay-guard` restores the other screens if the server dies). macOS: created in-process
  and gone with the process (the module's public `VirtualDisplay.h`).
- **macOS permissions.** Screen Recording applies only to a process started after the grant;
  without Accessibility every posted event is accepted and dropped in silence. Modifiers are
  flags the sender stamps on each event, and double clicks are declared (`CgInput.h`).
- **Linux input is uinput**, below X11 and Wayland alike; an app in its own gamescope takes
  libei instead (`EiInput.h`), because gamescope opens no input device.
- **Linux capture has three routes.** KMS first, the ScreenCast portal where the scanout may
  not be read, and `X11ShmCapture` (experimental) only for a local X server KMS cannot read.
- **Linux system libraries are opened on first use** (`LazyLibrary.h`): linked the ordinary
  way, a machine without libpipewire or libva could not start the server at all.
- **Every Xlib call is made under `XlibLock.h`**, a module's own lock first, never the reverse.
  Both headers are in `backend/native-host/src/platform/linux/`.
- **`native_host_enabled` false spawns no probe at all.** It hides the card; it is not a
  capability verdict (`NativeHostBackend.h`).

## Before you change it

- Read the header you touch from the top: constraints and the measurements behind them are
  written there, not in the `.cpp`.
- Engine tests are Qt-free: `backend/native-host/tests/test_*.cpp`, built as `mw-native-tests`
  when `MW_BUILD_TESTS` is on, ctest name `native-host`. Follow a neighbour
  (`test_selector.cpp`, `test_linux_route_choice.cpp`, `test_desktop_gate.cpp`).
- Server-side suites in `backend/tests/`: `test_virtual_display.cpp`,
  `test_remote_desktop_return.cpp`, `test_capture_key.cpp`,
  `test_native_capabilities_json.cpp`, `test_launcher_detect.cpp` (also `HostAppLauncher`).
- Frontend: `frontend/test/AdminNativeHost.test.js`, `SetupNativeHost.test.js`,
  `SettingsNativeHostSection.test.js`, `HostListVirtualDisplay.test.js`,
  `AdminHostApps.test.js`.
- Capture, encode, injection, the secure desktop, the virtual display and every permission
  dialog need a real machine of that OS and GPU vendor: report the untried ones as "not tested".

## Read more

- `docs/wiki/02-Architecture.md`; `docs/wiki/05-Streaming-and-Transports.md`, "5.5 Input path"
  and "Stream worker processes & the two slots"; `docs/wiki/06-Security.md`, "6.4c Invited
  players and administrator windows"; `docs/wiki/07-Settings-Reference.md` (`native_host_enabled`,
  `native_video_pipeline`, `host_apps`, `virtual_display*`); `docs/wiki/08-REST-API.md`
  (`/api/native/status`, `/api/host-apps`); `docs/wiki/09-Installers-and-Packaging.md`, "9.2"
  for the macOS permissions; `docs/wiki/18-Command-Line.md`.
- `docs/design/native-capture-encoder.md`: the full record, very long; search it by heading.
- Skills: `streaming-pipeline`, `video-codecs`, `audio`, `input`, `controllers`,
  `multisession-sharing` (the guests' shared feed), `packaging-installers`.
