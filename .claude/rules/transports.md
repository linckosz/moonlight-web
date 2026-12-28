---
paths:
  - "backend/src/streaming/SignalingServer.*"
  - "backend/src/streaming/*Relay*"
  - "backend/src/streaming/Ice*"
  - "backend/src/streaming/Sctp*"
  - "backend/src/streaming/SdpFingerprint.*"
  - "backend/src/streaming/HostCandidates.h"
  - "backend/src/streaming/OuterLanCopy.h"
  - "backend/src/streaming/TransportPriorities.h"
  - "backend/src/network/IceMux*"
  - "backend/third_party/patches/lib*.patch"
  - "frontend/js/api/**"
  - "frontend/js/net/**"
---

# Transport rules

- The browser owns transport fallback: it relaunches on the next rung. The server ends a
  failed session; it never switches transport itself.
- Build WebSocket URLs from `window.location.host`, keeping only the path the host sent.
- Both ends run the same ICE deadline (`iceTimeoutMs` in `ice-config`): change them together.
- Negotiated DataChannel ids and options are a contract between the relay and its JS client.
- The video channel stays ordered with a lifetime. Not unordered, not a retransmit count.
- Verify the SDP answer's signed fingerprint before it reaches the PeerConnection; fail closed.
- Never tell an Internet peer a private host candidate (`HostCandidates.h`, `OuterLanCopy.h`).
- The shared-port reader answers nothing; the passive TCP listener keeps only what authenticated.
- An empty `ice-config` server list is deliberate. No relay server is used anywhere.
- Bench code (`SctpFlood`, `IceUdpDrop.h`, `FloodCounter.js`, `UltraSink.js`) stays off by default.
- A change to a mux patch must say so in its commit (`docs/design/ice-mux.md`, last sections).
- Not unit-tested as a whole: report per rung, browser and network what was tried by hand.

For depth, load the `webrtc` skill.
