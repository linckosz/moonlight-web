---
name: controllers
description: Gamepads in MoonlightWeb - physical pads and their mappings, the on-screen controller and its layout editor, rumble, pad numbering for several players, HID passthrough with force feedback, and the host virtual pad drivers. Load before changing any of these.
user-invocable: false
---

# Controllers

A pad has no events: the page reads it, turns it into a W3C "standard" pad and sends JSON
snapshots on the input channel. The host sees an Xbox 360 pad (or a DualShock 4 on the native
host). A wheel, radio or stick can instead be sent "as itself" through WebHID and recreated by
MoonlightWeb's own host. Keyboard, mouse, touch and pen are the `input` skill.

## Map

| Path | Owns |
|---|---|
| `frontend/js/stream/GamepadManager.js` | Reads pads (frame loop plus a `POLL_MS` = 4 ms timer), anti-spam, repeat, `single` mode for guests, `attachVirtual`, `rumble()`. Wire messages are listed in its header |
| `frontend/js/stream/gamepadMapping.js` | `resolveMapping`: the order a pad's layout is found in, binding format (`b`/`a`/`h`), `padKey`, device kind |
| `frontend/js/stream/gamepadDb.js` | GENERATED from SDL_GameControllerDB by `frontend/scripts/update-gamepad-db.cjs` (`npm run gamepad-db`) |
| `frontend/js/util/gamepadMappingsStore.js` | The user's own mappings, localStorage key `mw-gamepad-mappings` |
| `frontend/js/ui/GamepadRemapDialog.js`, `GamepadArt.js` | Test and Remap wizard, the drawn pad |
| `frontend/js/stream/TouchPadState.js` | On-screen controller without DOM: held state, stick maths, `layoutTouchPad`, `touchPadLayouts`, `touchPadSettings`, key profile |
| `frontend/js/ui/TouchPadView.js` | Its layer: draws the layout, follows fingers by identifier |
| `frontend/js/ui/StreamViewTouchPad.js` | When it is offered, shown, plugged in and unplugged (methods copied onto `StreamView.prototype`) |
| `frontend/js/ui/TouchPadLayoutEditor.js` | The arrangement editor opened from Settings |
| `frontend/js/stream/HostPadNumber.js` | Reaction to the native Windows host's `padnumber` message (pad behind another player) |
| `frontend/js/hid/` | `HidPassthrough.js` (which devices, hold, caps), `hidWire.js` (channel and frame format), `hidppFfb.js`, `pidFfb.js` (force feedback players), `hidppRelay.js` (filtered HID++ relay) |
| `backend/src/streaming/ControllerOffset.h` | Pad number shift for a guest session; applied in `MoonlightShim::applyControllerOffset` |
| `backend/src/streaming/FeedRumble.h` | The rumble control message of a shared feed, written and read with the same bounds |
| `backend/src/streaming/HidCollectionsJson.*`, `HidParkedJson.*`, `HidParkingTransfer.*` | WebHID `collections` to engine structures; a parked device's state; its hand-over between worker and server |
| `backend/native-host/include/mw/native/HidPassthrough.h`, `backend/native-host/src/input/Hid*.{h,cpp}`, `VirtualHid.h` | Descriptor rebuild and `validate()`, PID block, evdev force feedback, FFB journal, `HidParking`, `IVirtualHid` |
| `backend/native-host/src/input/windows/VigemGamepad.*`, `VhidDevice.cpp`; `linux/UinputGamepad.*`, `UhidDevice.cpp`, `UinputWheel.cpp` | The virtual pad and the recreated HID device per OS |
| `backend/src/backend/GamepadDriver.*` | Is ViGEmBus there, and `mayOffer()`: who may be offered the install |
| `backend/src/backend/DriverPackage.*`, `VirtualHidApply.*` | Hash-pinned driver package check and the `--vhid-apply` elevated mode; `backend/native-host/drivers/vhid/` builds the package |

## Invariants

- **A guest forwards one pad, always as controller 0.** The server shifts it by the session's
  `gamepadOffset` (set per guest seat in `backend/src/main.cpp`, read in
  `backend/src/streaming/worker/StreamWorkerMain.cpp`). `ControllerOffset::apply` refuses a
  guest's second pad instead of renumbering it: two players must never share a pad number.
  `ControllerOffset::clientNumber` maps the host's number back for rumble. Pinned by
  `backend/tests/test_controller_offset.cpp` and the `single` cases of
  `frontend/test/GamepadManager.test.js`.
- **The on-screen controller is a source of `GamepadManager`, not a sender.** It goes through
  `attachVirtual` / `pokeVirtual` so it shares anti-spam, repeat, pause and teardown. Do not
  give it a send path of its own.
- **Hidden is not unplugged.** Hiding the on-screen controller leaves it plugged in, because a
  game that loses its pad pauses (`StreamViewTouchPad.js`, `UNPLUG_HOLD_MS`).
- **Buttons travel by position.** The pad style (`touch_pad_style`: Xbox, PlayStation, Switch)
  only renames labels in `TouchPadView.js`; the host is told of an Xbox pad whatever it is.
- **An unmapped pad is not forwarded.** With no mapping every button could be elsewhere; the
  caller offers the remap wizard instead (`GamepadManager.js` header).
- **User mappings stay out of `mw-streaming-settings`.** Those settings are pushed to the
  server as defaults for other browsers; a mapping belongs to the pad in hand
  (`gamepadMappingsStore.js`).
- **Only loopback is offered the ViGEmBus install.** `GamepadDriver::mayOffer` requires
  `NetClassify::Kind::Loopback`, not "private or loopback" and not `HttpRequest::isLocal`; the
  page receives `offer_install` already decided from `GET /api/system/gamepad-driver` and
  must never derive it from its URL (`GamepadDriverNotice.js`). Pinned by
  `backend/tests/test_gamepad_driver.cpp`.
- **Nothing the host asks is written raw to the real device.** Force feedback arrives as
  neutral `hidffb` operations, any other `hidrequest` is counted and not written, and the
  HID++ relay for a Linux host (`hidppRelay.js`) lets only its `ALLOWED` features through:
  a host must not reprogram a wheel. Do not widen that list without a security review.
- **The host validates before it creates.** The descriptor is rebuilt from the page's
  collections and passes `hid::validate()` (game usages only, bounded sizes) before any
  backend sees it; device names are cleaned by `deviceNameFromJson`. Slots are capped
  (`kMaxSlots` on the host, `HID_MAX_SLOTS` in `hidWire.js`, both 8: change both or neither).
- **Rumble bounds are checked on both ends.** `feedrumble::message` and `feedrumble::read`
  share `inRange` (pad below `kMaxPadsPerSubscriber`, motors 0 to 65535); pinned in
  `backend/tests/test_feed_replay.cpp`.
- **A driver package is installed only after its files match the hashes compiled into the
  executable**, and the signer is trusted for the duration of the install only
  (`DriverPackage.h`, `backend/tests/test_driver_package.cpp`). See `security-checklist`.
- **No proprietary dependency because it is easier.** `docs/design/gamepad-dependencies.md`
  lists what is used, under which licence, and what was rejected. Ask before adding one.

## Known traps

- The three relays each handle `gamepadconnect` / `gamepaddisconnect`
  (`StreamRelay.cpp`, `DataChannelRelay.cpp`, `MediaTrackRelay.cpp`). A fix made in one and
  not the others left a pad plugged in on one transport (comment in `StreamRelay.cpp`).
  Change all three; removal is its own message, not an empty state.
- Pad limits differ by layer: `ControllerOffset::kMaxPads` is 16 (the GameStream wire),
  `VigemGamepad::kMaxPads` and `UinputGamepad::kMaxPads` are 4, a feed subscriber has 4. The
  note in `docs/design/gamepad-virtual.md` section 11 predates the 16 of `ControllerOffset.h`.
- Layout storage: `touch_pad_layout` inside the `mw-streaming-settings` localStorage object,
  `{preset, landscape, portrait}` with each moved control as `{x, y, s}` shares of the layer.
  `touchPadLayouts()` drops anything else, so a new control id must be added to
  `TOUCH_PAD_CONTROLS` or its saved place is silently lost. With no preset and nothing moved
  the layout must stay exactly the default: the layout tests measure it.
- In the keyboard and mouse profile (`touch_pad_profile: 'kbm'`) the host is told of no pad
  at all; `attachVirtual` is never called.
- Chrome on Windows flattens HID collections, so `hasNativePid()` is false there and a PID
  wheel gets no force feedback from a Windows client (`pidFfb.js`).
- On Linux a `uhid` device gets no kernel force feedback, hence `UinputWheel.cpp` and
  `HidEvdev.h`. Parking a device between streams is Windows only (`HidParkingTransfer.h`).
- `gamepadDb.js` is generated, never edited by hand. The design documents are in French.

## Before you change it

- Frontend tests: `GamepadManager.test.js`, `gamepadMapping.test.js`,
  `gamepadMappingsStore.test.js`, `gamepadRemapWizard.test.js`, `gamepadRemapTouchPad.test.js`,
  `hostPadNumber.test.js`, `TouchPadState.test.js`, `TouchPadView.test.js`,
  `TouchPadLayoutEditor.test.js`, `streamViewTouchPad.test.js`, `SettingsTouchPad.test.js`,
  `touchPadBackgrounds.test.js`, `HidPassthrough.test.js`, `hidWire.test.js`,
  `hidppFfb.test.js`, `hidppRelay.test.js`, `HidHelpDialog.test.js` (all in `frontend/test/`).
- Backend tests in `backend/tests/`: `test_controller_offset.cpp`, `test_gamepad_driver.cpp`,
  `test_driver_package.cpp`, `test_hid_collections_json.cpp`, `test_hid_parked_json.cpp`,
  `test_feed_replay.cpp`.
- Native host tests in `backend/native-host/tests/` (target `mw-native-tests`):
  `test_ds4_mapping.cpp`, `test_hid_descriptor.cpp`, `test_hid_passthrough.cpp`,
  `test_hid_pid.cpp` (also holds the parking suite), `test_hid_evdev.cpp`.
- A real pad, a phone's touch screen, a wheel with force feedback, the Windows drivers and a
  game's reaction cannot be unit-tested. Say which device, browser and host were tried, and
  report the rest as not tested.
- New visible text: `i18n`. Dialog conventions: `frontend-ui`.

## Read more

- `docs/wiki/04-Frontend.md`: "4.8 Controller compatibility" (with "On-screen controller")
  and "4.9 Wheels and radios as themselves".
- `docs/wiki/05-Streaming-and-Transports.md`: the input bullets ("Pads are read at 250 Hz").
- `docs/wiki/07-Settings-Reference.md`: section 7.4, keys `mw-streaming-settings`
  (`touch_pad_*`), `mw-gamepad-mappings`, `mw_player_prefs`.
- `docs/wiki/08-REST-API.md`: `POST /api/share/slots/:n/permissions` (`gamepad`, `hid`).
- `docs/design/`: `gamepad-virtual.md`, `gamepad-dependencies.md`, `hid-passthrough-study.md`.
- Skills: `input`, `multisession-sharing` (guest rights), `native-host`, `packaging-installers`.
