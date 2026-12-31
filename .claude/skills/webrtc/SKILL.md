---
name: webrtc
description: Transports and signaling of a MoonlightWeb stream - the five transport modes and who walks the fallback chain, SignalingServer, the relays, ICE (shared ports, passive ICE-TCP, candidates), SCTP limits, the DTLS fingerprint binding, WebSocket and plain-HTTP paths. Load it before touching them.
user-invocable: false
---

# WebRTC, signaling and transports

A stream reaches the browser over one of five modes: two DataChannel rungs, two media-track
rungs, one WebSocket rung. The host builds the chain; the browser walks it. All of it is direct:
the project runs no relay server. The backend side is libdatachannel + libjuice with in-repo
patches; the browser side is the plain `RTCPeerConnection` API.

## Map

| Path | Owns |
|---|---|
| `backend/src/streaming/TransportPriorities.h` | `orderedTransports()`: the auto order, with and without Video Enhancement. |
| `backend/src/main.cpp` | Builds the chain per `/start`: codec filter, `dropUdpRungsWhenBlocked`, `wss` dropped for a tunnel arrival, `transport_dropped`. |
| `backend/src/streaming/SignalingServer.*` | Per-session WebSocket: offer out, answer and candidates in, `ice-config`, MW-BIND check of the answer, ICE configuration of the agent. |
| `backend/src/streaming/DataChannelRelay.*` | `webrtc-dc-*`: video channel id 0 (ordered, `kVideoFrameLifetimeMs`), input id 2 (reliable), audio as an RTP Opus track. Ids 3, 4, 5: bench flood, HID, ultra lab. |
| `backend/src/streaming/MediaTrackRelay.*` | `webrtc-media-*`: H.264 RTP track + Opus track, input channel id 1. |
| `backend/src/streaming/StreamRelay.*` | `wss`: everything on one WebSocket; not a `RelayBase`. |
| `backend/src/streaming/RelayBase.h` | `kIceTimeoutLocalMs` / `kIceTimeoutInternetMs`, candidate switches (`setEmitLanHostCandidate`, ...), `pairSelected`. |
| `backend/src/streaming/HostCandidates.h`, `OuterLanCopy.h`, `IcePriority.h` | Pure rules: which local candidate the browser is told, the copy at the router's address, its priority. |
| `backend/src/streaming/IceCredentials.h`, `IceUdpDrop.h`, `RelayStart.h` | Agent credentials, the `debug_ice_drop_udp` bench filter, port pinning and `sharedTcpFor`. |
| `backend/src/streaming/IceMuxClient.*`, `IceMuxHandles.*`, `MuxRefuse.h` | The worker's end of the shared ports: sockets handed or taken, feed socket, TCP hand-over. |
| `backend/src/network/IceMux*` | The server's end: binds the shared ports, routes each datagram to its agent. Port choice and router holes are `network-reachability`. |
| `backend/src/streaming/SdpFingerprint.*`, `BindRefusal.h` | DTLS fingerprint extraction for MW-BIND-v1 and the refusal codes. |
| `backend/src/streaming/SctpCounters.*`, `SctpFlood.*`, `SendBacklog.h` | usrsctp counters (process-wide), the bench flood, the time-based send backlog gate. |
| `backend/third_party/patches/` | `libjuice-*.patch`, `libdatachannel-*.patch`: ICE mux, passive ICE-TCP, credentials, DSCP. |
| `frontend/js/api/WebRtcDataChannel.js` | DataChannel client; also the `wss` client (`wssMode`). |
| `frontend/js/api/WebRtcMedia.js` | Media-track client. Same signaling flow. |
| `frontend/js/api/RtpVideo.js`, `rtpVideoTransformWorker.js`, `RtpStallWatch.js` | Video on an RTP track read by Encoded Transform (setting `rtp_video`). Not a rung: it rides the DataChannel rungs. |
| `frontend/js/api/IceServers.js`, `UdpProbe.js` | STUN list used only when no `ice-config` arrives; the "does UDP get out" probe. |
| `frontend/js/api/BackendClient.js`, `LanHttpApi.js` | REST client (`transport_index`, `udp_blocked` on start); routes of a TV on plain HTTP. |
| `frontend/js/net/tunnelBridge.js`, `lineKeeper.js` | `openSignalingSocket`: a real WebSocket, or one carried on the rendezvous data channel. |
| `frontend/js/util/RungWalk.js`, `LocalUdp.js`, `UdpMemory.js`, `SdpUtils.js` | Which rung comes next, rungs a browser cannot pair on, remembered UDP failures, stereo Opus. |

## Invariants

- **The browser owns fallback.** `/start` answers before ICE connects, so only the page sees a
  failure; it relaunches with `transport_index + 1` (`_onTransportFailed` in
  `frontend/js/app.js`). Every launch path sets auto mode, so `SignalingServer` gets
  `setAllowWsFallback(false)` and an ICE timeout ends the session. Do not add a server-side
  switch of transport.
- **Both ends run the same ICE deadline.** `SignalingServer::sendIceConfig` ships
  `iceTimeoutMs`; changing one side alone gains nothing, the earlier end still fires.
- **WebSocket URLs come from `window.location.host`.** The page keeps only the path the host
  sent (`_streamWsUrl` in `frontend/js/app.js`); a router-owned external port breaks any
  host-built URL. Through the tunnel only the path matters (`openSignalingSocket`).
- **The answer is verified before it reaches the PeerConnection.** With a paired key, a missing
  fingerprint or signature is a refusal (`abortSignaling`), never a skip. What is signed is the
  extracted fingerprint, never the SDP text: both ends rewrite SDP.
- **Negotiated channel ids and options match on both sides.** `DataChannelRelay.cpp` and
  `WebRtcDataChannel.js` (`MediaTrackRelay.cpp` and `WebRtcMedia.js`) change together.
- **The video channel is ordered with a lifetime**, not unordered and not a retransmit count:
  unordered delivery turned retransmits into false gaps, a count replayed stale frames.
- **A LAN host candidate goes only to a peer inside the network.** `HostCandidates.h` decides;
  never leak a private address to an Internet peer. The copy at a private outer address waits
  for proof the browser is behind the same box (`OuterLanCopy.h`).
- **The shared-port reader answers nothing and reads nothing while no agent is registered**
  (`IceMux.h`). The passive TCP listener keeps nothing that has not authenticated with the
  session's ICE credentials, and closes when ICE ends.
- **An empty `ice-config` list is a message**: it stops a LAN browser from asking public STUN
  servers. Do not "fix" it into an absent field.

## Known traps

- `SignalingServer` still carries a `fallback-ws` path (media over the signaling socket). It is
  unreachable while every launch sets auto mode; it is not the `wss` rung.
- usrsctp counters are per process, not per association: valid only because one worker is one
  session. Set the stream scheduler after the peer connection exists (`SctpCounters.h`).
- `SctpFlood`, `FloodCounter.js`, `UltraSink.js`, `IceUdpDrop.h`: bench code, inert without
  its key on both sides. Leave the keys off by default.
- Changing `libjuice-ice-mux.patch` or `libdatachannel-ice-mux.patch` breaks every already
  configured tree; `docs/design/ice-mux.md`, "Changing one of the mux patches", says how to
  say so in the commit and what each tree must do.
- Chrome publishes host candidates as mDNS names; the first resolution takes seconds. That is
  why the LAN deadline is 8 s (`RelayBase.h`), not "a couple of round trips".
- The browser's PLIs on a media track only arrive because the track declares its SSRC; on the
  RTP video road they are ignored on purpose (`RtpStallWatch.js`).
- `frontend/js/net/` also holds link-key and app-link code that is not transport
  (`linkKey.js`, `appLink.js`, `appIcon.js`): see `server-api` and `network-reachability`.

## Before you change it

- Read wiki 05 section 5.1 whole, then `docs/design/ice-mux.md` or
  `docs/design/ice-tcp-passive.md` for the ICE piece you touch, then the file header.
- Backend suites: `test_ice_credentials.cpp`, `test_ice_priority.cpp`,
  `test_outer_lan_copy.cpp`, `test_ice_udp_drop.cpp`, `test_relay_start.cpp`,
  `test_mux_refuse.cpp`, `test_bind_refusal.cpp`, `test_pairing_binding.cpp`,
  `test_ice_mux_core.cpp`, `test_ice_mux_handles.cpp`, `test_ice_mux_ports.cpp`,
  `test_ice_mux_sockets.cpp`, `test_ice_mux_tcp.cpp`, `test_ice_mux_tcp_core.cpp`,
  `test_ice_mux.c`, `test_ice_tcp_passive.c`, `test_send_backlog.cpp`, `test_stream_path.cpp`,
  `test_lan_http.cpp`, `test_lan_http_routes.cpp`.
- Frontend suites: `rungWalk.test.js`, `failedRungs.test.js`, `localUdp.test.js`,
  `noLocalCandidate.test.js`, `udpMemory.test.js`, `UdpProbe.test.js`, `SdpUtils.test.js`,
  `BackendClient.test.js`, `WebRtcDataChannelRecovery.test.js`, `transportExitNotice.test.js`,
  `RtpVideo.test.js`, `rtpVideoTransformWorker.test.js`, `RtpStallWatch.test.js`,
  `webrtcLimitLaunch.test.js`, `tunnelIce.test.js`, `TvPlainHttp.test.js`.
- `SignalingServer`, the relays and `TransportPriorities` have no suite. A change is proven by
  hand, per rung, from a LAN browser and from another network, and from a network with no UDP
  for the `-tcp` rungs. Chrome, Firefox and Safari differ here: name the ones not tried.
- A change to candidates, ports or the listener gets the `security-checklist` skill.

## Read more

- `docs/wiki/05-Streaming-and-Transports.md`: 5.1 (the five modes, the fallback chain, networks
  that let no UDP out, one port for every stream), 5.7 Notable workarounds catalog.
- `docs/wiki/02-Architecture.md` section 2.2, `docs/wiki/06-Security.md` section 6.6 (MW-BIND-v1).
- `docs/design/ice-mux.md`, `docs/design/ice-tcp-passive.md`, `docs/design/pairing-signature.md`,
  `docs/design/ultra-lan-poc.md`.
- Skills: `streaming-pipeline`, `network-reachability`, `audio`, `multisession-sharing`.
