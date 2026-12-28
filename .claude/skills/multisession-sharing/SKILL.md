---
name: multisession-sharing
description: Several people on one stream in MoonlightWeb - share links and the sharing board, devices that join a running stream, guest seats and levels, the guests' shared feed, the guest quality ladder, and a TV joining over plain HTTP. Load it before touching a share, join, seat or feed file.
user-invocable: false
---

# Multi-session and sharing

One stream, several people. Three ways in, all landing on the same seven guest seats (worker
slots 2 to 8; 0 and 1 are the owner's): an **invitation** (link + PIN, `mw_player` cookie), a
signed-in **device that joins** a running stream (`multi_session_enabled`), and a **TV on plain
HTTP** (`lan_http_clients`). On the native host and on a plain GameStream host the guests can
watch one **shared feed** instead of an encode each.

## Map

| Path | Owns |
|---|---|
| `backend/src/server/ShareManager.h` | Activations (token, PIN, cookie as digests), slots, lifetimes, lockout tiers, `share.json`. Pure Qt Core. |
| `backend/src/server/routes/ShareRoutes.cpp` | `/api/share/*`: owner routes (board) and player routes (`/api/share/player/*`). |
| `backend/src/server/OwnerProof.h` | The board's signed, single-use proof for requests that hand out or change a guest's way in. |
| `backend/src/server/routes/JoinRoutes.h`, `JoinPinRoutes.h` | `POST /api/hosts/:id/join`, `/api/hosts/:id/joined*`, `/api/admin/join-pin*`; dependencies injected as functions. |
| `backend/src/server/MultiSessionGate.h`, `MultiSessionEnd.h` | Pure verdicts: start, join or refuse where someone else streams; what a Stop does to the app. |
| `backend/src/server/MultiSessionPin.h` | Tries at the stream join PIN: three buckets, time handed in. |
| `backend/src/server/SharedStream.h` | Size and frame-rate caps of a stream with several devices, and the delays between changes. |
| `backend/src/server/JoinedLevels.h`, `SeatClaims.h`, `StreamOwner.h` | Level of joined devices (booth mode), who a MultiSeat seat belongs to, who started a stream. |
| `backend/src/server/GuestProfile.h` | A guest's picture: rung (720/1080/1440), Auto from its screen, bitrate. |
| `backend/src/streaming/SharedFeed.h`, `SharedFeedRules.h` | When the `feed` worker runs, for which host types, with which rights. |
| `backend/src/streaming/FeedPublisher.h`, `FeedSubscriber.h` | The local pipe between the feed worker and each guest's worker. |
| `backend/src/streaming/FeedInfo.h`, `FeedCursor.h`, `FeedSubscriberCount.h` | The feed's `info` message, the pointer shape sent beside the picture, the device count. |
| `backend/src/streaming/InputPolicy.h` | `InputMsg::allowed`: the guest's permissions applied to every input message. |
| `backend/src/server/LanHttp.h`, `LanHttpPairing.h`, `LanSeats.h`, `routes/LanHttpRoutes.cpp` | Plain HTTP for listed TVs: who, which routes, the approval code, the seat kept server-side. |
| `frontend/js/ui/ShareBoard.js`, `ShareMenu.js`, `SharePresence.js` | Owner's board, its launcher and count, join/leave toasts. |
| `frontend/js/ui/PlayerJoinView.js`, `frontend/js/stream/GuestLadder.js` | The whole guest app (pin, join, stream, ended), and its congestion ladder. |
| `frontend/js/ui/MultiSessionJoinDialog.js`, `MultiSessionText.js`, `JoinedPeople.js` | Join / start / share PIN window, its texts, the People window. |
| `frontend/js/ui/TvSignInView.js`, `TvPairApproveDialog.js`, `frontend/js/api/LanHttpApi.js` | TV sign-in by QR and code, and the approval page. |

## Invariants

- **A link is never a credential alone.** Token and PIN are minted together per activation;
  token, PIN and cookie are stored as SHA-256 digests and compared in constant time. The clear
  pair stays in memory; `share.json` gets digests only (`test_share_manager.cpp`,
  `test_clear_secrets_are_memory_only`).
- **One device per activation** (`ShareManager::kMaxCookiesPerActivation`). A right PIN from a
  second device is `already_bound`, shown on the board, and must not count as a failure.
- **`mw_player` is not a session.** It opens `/api/share/player/*` and its own slot's WebSocket
  only. `/info` and `/join` resolve the slot from the token, then require the cookie to resolve
  to the same slot. Never read the slot off the cookie alone.
- **Nothing is revealed before the PIN**, not even the machine name; wrong PIN, unknown token
  and expired token answer alike.
- **Permissions are enforced in the worker, not in the page** (`InputMsg::allowed`), and follow
  the board live (`ShareManager::permissionsChanged`, then `setPolicy` to the worker). A
  demotion releases held inputs. Owner slots carry no policy and no share route reaches them.
- **Nobody's stream is ended, replaced or taken by someone else's request.** Keep
  `MultiSessionGate` and `MultiSessionEnd` pure and decide there, not in the routes
  (`test_multi_session_gate.cpp`, `test_multi_session_end.cpp`).
- **Links and joined devices share the same seven seats** (`ShareManager::kSlotCount`), first
  come first served; a started link holds its seat until Stop, Delete or its lifetime.
- **Who is on the LAN, who owns a stream, which seat is whose: the server's own reading of the
  request**, never a field the page sends (`SharedStream.h`, `StreamOwner.h`, `SeatClaims.h`).
- **A guest never raises the picture.** No field asks above 1440 lines or names a bitrate; the
  ladder's `degrade` only lowers. C++ and JavaScript are held to one table,
  `frontend/test/fixtures/guest-profile-cases.json` (`test_guest_profile.cpp`,
  `guestProfileCases.test.js`): change both sides or neither.
- **The feed pipe admits a subscriber only after `hello` with its slot's token**; nothing is
  sent before. The feed never draws the pointer into its picture (`FeedCursor.h`).
- **A TV on plain HTTP gets a closed list of routes** (`LanHttp.h`): a new route is not
  reachable until it is named there. It never holds `mw_player`: the cookie is `Secure`, so the
  server keeps the seat in `LanSeats` and adds it to that session's own requests.
- **No PIN, token or session token in a log or a URL.** Requests carry the PIN in the body.

## Known traps

- `ShareManager.h` and `SharedFeed.h` still say "up to four Players" / "up to three" guests in
  their header comments. The constants and the wiki say seven; trust `kSlotCount`.
- `ShareManager::kSessionSharingEnabled` is a build-time switch: off, every share route
  answers 404. Not a user setting.
- `ShareManager` copies the lockout tiers of the PIN login on purpose, in its own bucket: a
  burst on a share PIN must not lock the owner out. Do not merge them.
- `OwnerHandoff.h` and `frontend/js/ownerHandoff.js` are not about sharing: they open the
  owner's link on this machine's loopback. The join proof is `OwnerProof.h`.
- "Booth" is the old name of joining under `--noadmin`; it survives in the proof action
  `booth_join`, in `joined_booth` and in test names. The 0.5.0 `/api/booth/*` routes answer 404.
- `SeatClaims` is about hosts where each device has a session of its own (MultiSeat), not the
  board's guest seats; such hosts answer a join with `multi_session_unsupported`.
- `sharedfeedrules::opensFor`: native and plain GameStream hosts only, with
  `shared_feed_enabled` (and the `MW_SHARED_FEED` safety net); other providers keep a session
  per guest. On the shared feed a guest's rung and Auto are ignored and there is no ladder.
- A browser with no HEVC decode turns the whole feed to H.264, once, for everyone.
- Changes are deliberately asymmetric (`SharedStream.h`: shared at once, back to solo after
  `kBackToSoloMs`; restarts limited by `kRestartWindowMs`). Shortening them makes a reloading
  page restart everyone's picture.
- The board's overlay must stay listed in `StreamView.isLocalKeyboardTarget`
  (`frontend/js/ui/StreamView.js`), or typing a guest's name goes to the host.
- While `hasActiveShare()` holds, the owner's automatic quality ladder is suspended and Stop
  first asks Leave or Stop everything.
- A device or guest name comes from another machine: set it as text, never as markup.

## Before you change it

- Read `docs/wiki/06-Security.md` sections 6.4b, 6.4c, 6.4d and 6.5b, and
  `docs/wiki/08-REST-API.md` section 8.3b. Update them with any behaviour change.
- Backend suites: `test_share_manager.cpp`, `test_owner_proof.cpp`, `test_join_routes.cpp`,
  `test_join_pin_routes.cpp`, `test_multi_session_gate.cpp`, `test_multi_session_end.cpp`,
  `test_multi_session_pin.cpp`, `test_shared_stream.cpp`, `test_seat_claims.cpp`,
  `test_guest_profile.cpp`, `test_input_policy.cpp`, `test_owner_feed.cpp`, `test_feed_ipc.cpp`,
  `test_shared_feed_sunshine.cpp`, `test_lan_http.cpp`, `test_lan_http_pairing.cpp`,
  `test_lan_http_routes.cpp`. Most are also called from `backend/tests/security_main.cpp`; a
  new suite in this area goes there too.
- Frontend suites: `ShareBoard.test.js`, `SharePresence.test.js`, `shareOwnerProof.test.js`,
  `boothShare.test.js`, `multiSession.test.js`, `multiSessionViews.test.js`,
  `joinPrompt.test.js`, `joinedPeople.test.js`, `GuestLadder.test.js`,
  `PlayerGuestAuto.test.js`, `PlayerSharedFeed.test.js`, `sharedFeedCodec.test.js`,
  `ownerFeedSwitch.test.js`, `TvPairApproveDialog.test.js`, `TvPlainHttp.test.js`,
  `lanHttpFlowRoutes.test.js`.
- A new refusal goes through the pure class and its test first, then the route.
- Not provable by unit tests, say "not tested" unless done on real devices: two or more
  browsers on one stream, a guest through the rendezvous, the shared feed under load, a real
  TV browser on plain HTTP, administrator windows on a Windows host.

## Read more

- `docs/wiki/06-Security.md` 6.4b to 6.4d, 6.5b; `docs/wiki/08-REST-API.md` 8.3b;
  `docs/wiki/04-Frontend.md` ("Sharing", "Several devices on one stream");
  `docs/wiki/03-Backend.md` (the `SharedFeed` row); `docs/wiki/07-Settings-Reference.md`
  (`multi_session_*`, `shared_feed_enabled`, `share_guests_admin_windows`, `lan_http_*`).
- `docs/design/pairing-signature.md` for the pairing key the proofs are signed with.
- Skills: `server-api` (sessions, login PIN, REST conventions), `input` (guest input on the
  wire), `controllers` (pad numbering per guest), `streaming-pipeline` (worker lifecycle),
  `webrtc`, `network-reachability`, `native-host` (the feed's encode), `security-checklist`.
