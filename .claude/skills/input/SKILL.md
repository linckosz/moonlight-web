---
name: input
description: Keyboard, mouse, touch, pen and clipboard in MoonlightWeb - browser capture, the JSON input messages, the per-viewer input policy, the held-input watchdog, native touch and pen on the host, and a guest's input on a shared feed. Load it before changing how an input reaches the host.
user-invocable: false
---

# Input: keyboard, mouse, touch, pen, clipboard

The page turns browser events into JSON messages on the stream's input channel. The stream
worker checks each one against the viewer's input policy, then either encodes it for a
GameStream host or hands it to the native host's input sink. Gamepads and the HID passthrough
ride the same channel and the same policy, and are covered by the `controllers` skill.

## Map

| Where | What it owns |
|---|---|
| `frontend/js/ui/StreamView.js` | Mouse handlers, the `inputstate` heartbeat, the `paste` listener and `clipboardpaste`, `_sendToHost` |
| `frontend/js/ui/StreamViewKeyboard.js` | Key events, the stream's own shortcuts, the soft keyboard and its special-keys bar |
| `frontend/js/ui/StreamViewTouch.js` | Fingers as a trackpad or as Touch Screen Mode's mouse |
| `frontend/js/ui/StreamViewNativeTouch.js`, `frontend/js/stream/TouchInput.js` | Native touch: the view glue, and the pure `touch` message builder (`MAX_CONTACTS`, `TOUCH_MODES`) |
| `frontend/js/ui/StreamViewPen.js`, `frontend/js/stream/PenInput.js` | The pen: the view glue, and the pure pointer-samples-to-pen-events logic |
| `frontend/js/stream/PinchZoom.js`, `WheelSource.js` | A trackpad pinch as Ctrl+wheel; telling a notched wheel from a continuous device |
| `frontend/js/stream/HostPointer.js`, `RemotePointer.js` | Drawing the host's pointer on request (`cursorfollow`); a TV remote's arrows as a mouse |
| `frontend/js/stream/InputUplink.js` | Measuring the way up of an input (`stamp` / `inputstamp`, the `uprobe` bench); not the sender |
| `frontend/js/util/KeyMapping.js`, `frontend/js/ui/KeyMappingDialog.js` | The per-browser key mapping (`mw-keyboard-mapping`) and its dialog |
| `backend/src/streaming/InputPolicy.h`, `InputPolicyConfig.h` | `InputMsg::Policy`, `allowed()`, `allowedPlainHttp()`, `penCaps()`, `touchCaps()`, `policyFromConfig()` |
| `backend/src/streaming/InputMessageCodec.h` | Shared decoding for the three relays: `resolveKey`, `sendKey`, `readPen`, `readTouch`, `readHeldState`, `filterHeldState`, `planText` |
| `backend/src/streaming/InputWatchdog.h` | The dead-man switch that releases held input when the client goes silent |
| `backend/src/streaming/InputEncoder.h`, `InputCrypto.h` | JSON to GameStream input packets; AES-128-GCM for those packets |
| `backend/src/streaming/PenInput.h`, `TouchInput.h`, `NativeTouch.h` | Pen and touch events as the wire carries them, and the state that keeps a stroke whole |
| `backend/src/streaming/ClipboardBridge.h`, `ClipboardSensitivity.h` | Text clipboard sync with the host; the "keep this copy private" marks |
| `backend/src/streaming/FeedInputUplink.h`, `FeedInputReplay.h` | A guest's input sent up a shared feed, and played into the feed's one session |
| `backend/native-host/src/input/` | Injection on the native host: `IInputSink.h`, `PenTrack.h`, `TouchTrack.h`, `windows/Win32Input.cpp`, `windows/WinPen.cpp`, `windows/WinTouch.cpp`, `linux/UinputInput.cpp`, `linux/UinputPen.h`, `linux/UinputTouch.h`, `linux/EiInput.cpp`, `macos/CgInput.mm` |

## Invariants

- **The policy is enforced in the worker, never in the page.** The page belongs to someone
  else and can send any JSON. Every input switch starts with `InputMsg::allowed(type, policy)`:
  `DataChannelRelay.cpp`, `MediaTrackRelay.cpp`, `StreamRelay.cpp`, and the WebSocket fallback
  in `SignalingServer.cpp`. A new entry point for input messages needs the same first line.
- **Refused messages are dropped in silence.** Answering "forbidden" would tell a probing
  client which rights it has (`InputPolicy.h`).
- **A new message type is refused on plain HTTP until it is named.** `allowedPlainHttp()` is a
  white list; `secureattention`, `unblockinput`, `clipboardpaste` and the HID passthrough are
  left out on purpose. Do not turn it into a deny list.
- **A missing grant grants nothing.** `policyFromConfig()` gives a right only for a JSON
  `true` under `inputPolicy`; the server names every grant, the owner's included.
- **`inputstate` passes `allowed()` and is filtered field by field** by `filterHeldState()`,
  so a viewer's heartbeat cannot re-press keys the policy just dropped.
- **Pen and touch are sent only after the relay said so.** The page waits for `inputcaps.pen`
  / `inputcaps.touch`; the relay computes them with `penCaps()` / `touchCaps()` (the mouse's
  rights, a host that takes them, never on plain HTTP). Before that the pen stays the
  mouse and the fingers stay the trackpad or Touch Screen Mode.
- **Key decoding is shared by the three transports.** Change `InputMessageCodec.h`, not one
  relay's switch: three copies drift.
- **The input channel is ordered and reliable, so a stall delays releases.** `InputWatchdog`
  releases what is held after `kStaleMs` (250), or `kStaleHoldMs` (3000) for gaming-mode
  holds and for Shift, Ctrl, Alt and the Windows key. The short period must stay under the
  host's typematic delay. The client's heartbeat runs only while something is held.
- **Scroll amounts are integers in units of 120 to a notch.** The page normalises the
  browser's deltas and carries the fraction; the backend reads the value as an integer.
  `MoonlightShim::quantizeScroll` runs only for a host believed to drop sub-notch amounts.
- **Clipboard sync is on only when the host is this machine and the policy is unrestricted**
  (`Session.cpp`, `ClipboardBridge::isSelfAddress`). A copy marked private by its program
  (`ClipboardSensitivity::markedPrivate`) stays on the host; an unreadable mark counts as
  private. All `QClipboard` access is on the Qt main thread.
- **Pen and touch readers are white lists** (`readPen`, `readTouch`); on the native host
  `PenTrack` and `TouchTrack` refuse whole an event outside the wire's ranges. Logs carry
  counts, never a position or a pressure.

## Known traps

- `InputEncoder.h` and `PenInput.h` / `TouchInput.h` hold values that must match
  moonlight-common-c's `Limelight.h`; `MoonlightShim.cpp` checks the pen and touch ones.
- The file-top comment of `InputPolicy.h` says the policy is fixed for the life of the worker.
  It is not: a `setPolicy` command on the worker's stdin swaps it live
  (`backend/src/streaming/worker/StreamWorkerMain.cpp`), except on plain HTTP and on the sign-in screen.
- Input messages are JSON on purpose; the cost was measured (wiki 05, section 5.5). Do not
  replace them with a binary format for speed.
- With the pen on, the browser still makes up mouse and touch events from it.
  `StreamViewPen.js` takes them out (`_penOwnsMouseEvent`, `_touchesBesidePen`); without that
  the host gets every stroke twice. `StreamViewNativeTouch.js` does the same for fingers
  (`_touchesBesideNative`).
- A pen's tip can arrive as a `pointermove`, not a `pointerdown`. `PenInput.js` derives the
  stroke from each sample's buttons alone; keep it that way.
- Chrome reports a trackpad pinch as wheel events with `ctrlKey` set while no Control key is
  down; Safari sends gesture events and no wheel (`PinchZoom.js`). `WheelSource.js` relies on
  browser-specific `wheelDelta` identities that hold at any page zoom.
- The key mapping rewrites the event before the stream reads it, but the stream's own
  shortcuts and the `paste` event read the real keystroke (`KeyMapping.js`), so no mapping
  can lock a viewer out.
- Lock keys: `locksync` reads the real host state only when the host is this machine;
  otherwise the default is NumLock on. That default matters on Linux hosts (wiki 05, 5.5).
- iOS and Gboard soft keyboards send unreliable key events; `StreamViewKeyboard.js` diffs
  `input` events against a sentinel. It looks odd and is the fix (wiki 05, section 5.7).
- On a shared feed towards a remote host, a guest's worker presses nothing itself:
  `FeedInputUplink` sends records up (`backend/native-host/include/mw/native/FeedInput.h`)
  and drops a malformed one before sending, since the feed would cut the guest for it.
  `FeedInputReplay` checks the policy once more, keeps held keys per subscriber (a key two
  guests hold stays down until both let go), and lets one pen down at a time.

## Before you change it

- Read wiki 05 section 5.5 whole, and the file-top comment of each file you touch.
- Backend suites: `test_input_policy.cpp`, `test_input_watchdog.cpp`, `test_input_encoder.cpp`,
  `test_input_crypto.cpp`, `test_input_pen.cpp`, `test_input_touch.cpp`,
  `test_keyboard_layout.cpp`, `test_clipboard_sensitivity.cpp`, `test_feed_input.cpp` (also
  run from `security_main.cpp`), all in `backend/tests/`.
- Native host suites in `backend/native-host/tests/`: `test_pen_track.cpp`,
  `test_touch_track.cpp`, `test_win_pen.cpp`, `test_win_touch.cpp`, `test_uinput_pen.cpp`,
  `test_uinput_touch.cpp`, `test_wheel_carry.cpp`, `test_win_text_keys.cpp`.
- Frontend suites in `frontend/test/`: `touchInput.test.js`, `penInput.test.js`,
  `streamViewPen.test.js`, `streamViewNativeTouch.test.js`, `pinchZoom.test.js`,
  `wheelSource.test.js`, `wheelScroll.test.js`, `hostPointer.test.js`,
  `RemotePointer.test.js`, `InputUplink.test.js`, `keyMapping.test.js`, `keyRepeat.test.js`,
  `keyboardLayoutFidelity.test.js`, `lockSyncApple.test.js`.
- A new message type: decide its right in `allowed()`, decide whether plain HTTP may send it,
  add it to all transports through the shared codec, and extend `test_input_policy.cpp`.
- Real injection (a pen on Windows Ink, touch in a host browser, uinput under X11 or KDE, an
  iOS soft keyboard) needs real devices. Say what was tried and what was not.

## Read more

- `docs/wiki/05-Streaming-and-Transports.md`, sections 5.5 "Input path" and 5.7.
- `docs/wiki/04-Frontend.md`, section 4.3; `docs/wiki/07-Settings-Reference.md`, 7.2
  (`keyboard_layout_fidelity`, `keyboard_debug`) and 7.4 (per-browser keys).
- `docs/wiki/06-Security.md`, sections 6.4b, 6.4c and 6.5b for what a guest or a TV may send.
- Skills: `controllers`, `multisession-sharing`, `native-host`, `webrtc`, `streaming-pipeline`.
