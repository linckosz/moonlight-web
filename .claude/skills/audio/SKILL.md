---
name: audio
description: Sound both ways in MoonlightWeb - host audio to the browser (Opus on an RTP track, or decoded in the page on the WebSocket transport), the viewer microphone uplink, the audio source choice, and where volume is applied. Load before touching audio relay, playback, microphone or volume.
user-invocable: false
---

# Audio

The host's sound always travels as encoded Opus, never PCM: the server forwards the packets
and the browser decodes them. On both WebRTC transports it is a real RTP track that the
browser plays itself; only the WebSocket transport decodes in the page. The viewer's
microphone rides the same audio section the other way, into a virtual microphone on the host.

## Map

| Where | What it owns |
|---|---|
| `backend/src/streaming/RelayBase.cpp`, `.h` | The audio section's Opus `fmtp`, and the sendrecv offer when a microphone is granted |
| `backend/src/streaming/DataChannelRelay.cpp`, `MediaTrackRelay.cpp` | The audio track itself (packetizer, NACK responder), the RTP clock (`m_AudioRtpTs`) |
| `backend/src/streaming/StreamRelay.cpp` | Opus over the WebSocket; `onWsBinaryMessage` hands microphone frames to `MicUplink` |
| `backend/src/streaming/StreamConfig.h` | `kAudioChannels`, `kAudioChannelMask`, `kAudioPacketDuration`, `muteHostAudio`, `audioSource` |
| `backend/src/streaming/HostAudioSink.h`, `.cpp` | `ensureFullVolume()`: Sunshine's virtual sinks put back to 100 % at stream start |
| `backend/src/streaming/AudioPathLog.h` | Per-packet timing through the host, bench only |
| `backend/src/streaming/MicUplink.h`, `.cpp` | The uplink: who may send (`senderRefusal`), the host's switch (`hostAllows`), Opus decode, `revoke` |
| `backend/src/streaming/MicRtp.h` | RTP parsing, RTCP told apart (`isRtcp`), the SDP answer (`readAudioAnswer`), the socket framing |
| `backend/src/streaming/MicJitter.h` | `JitterRing` between the network and the device |
| `backend/src/streaming/MicOutput.h`, `MicOutputWindows.cpp`, `MicOutputPipeWire.cpp`, `MicOutputNone.cpp`, `MicCable.h` | Where the voice comes out per OS, and which Windows devices are allowed |
| `backend/src/server/AudioApps.h`, `.cpp` | The apps with sound, for `GET /api/audio/apps` (`backend/src/server/routes/SystemRoutes.cpp`) |
| `backend/native-host/src/audio/` | Native host capture and encode: `AudioPacer.h`, `PacedOpusSink`, `OpusEncoder`, per-OS capture and `HostMute` |
| `frontend/js/api/WebRtcDataChannel.js`, `WebRtcMedia.js` | `pc.ontrack` to an `<audio>` element, `forceOpusStereo()` on the answer |
| `frontend/js/audio/AudioPipeline.js`, `audio-decode-worker.js`, `opusWasm.js`, `audio-processor.js` | WebSocket transport only: Opus decode (WebCodecs, WASM fallback) and the AudioWorklet jitter buffer |
| `frontend/js/audio/iosAudioUnlock.js`, `frontend/js/util/audioAutoplay.js` | Mobile gesture unlock and the iOS silent switch; desktop autoplay retry |
| `frontend/js/audio/streamVolume.js` | The stream's level and mute (module state, survives a view swap) |
| `frontend/js/audio/MicUplink.js`, `MicSocketSender.js`, `mic-capture-processor.js` | The page's side of the microphone, per transport |
| `frontend/js/stream/AudioStats.js`, `frontend/js/util/AudioJitter.js` | NetEq counters per interval; the optional `jitterBufferTarget` |
| `frontend/js/ui/audioSourceOptions.js` | The options of Settings, "Stream audio from" |

## Invariants

- Never boost or process the stream's sound in JavaScript. Volume is the header control
  only, a level from 0 to 1: `StreamView._applyVolume()` sets `<audio>.volume` on the RTP
  paths and `AudioPipeline.setVolume()` on the WebSocket path, whose `GainNode` is clamped
  to 1. A stream that sounds quiet is a host-side sink problem, which
  `HostAudioSink::ensureFullVolume()` handles, not something to compensate in the page.
- Do not route the RTP track through Web Audio. `iosAudioUnlock.js` says why: a
  `createMediaStreamSource` stage overloads WebKit's single thread and freezes video decode.
- On WebRTC, audio is an RTP track, never a DataChannel. An ordered channel head-of-line
  blocked on loss and produced periodic dropouts.
- The audio RTP timestamp advances by the negotiated frame size (`audioSamplesPerFrame()`),
  never by arrival time. An arrival-time clock makes the browser time-stretch the sound.
- The offer carries `stereo=1;sprop-stereo=1` and the page forces the same on its answer
  (`forceOpusStereo`, `frontend/test/SdpUtils.test.js`). Without both, the browser builds a
  mono decoder and downmixes.
- The stream is stereo (`kAudioChannels = 2`, front left and right). No surround layout is
  offered.
- The microphone is granted by the session, not by the page: the host must be this machine,
  and `MicUplink::senderRefusal` decides from who sends. An invited player never gets one,
  nor does a page on plain HTTP. The worker reads the rule again whatever the server passed.
  `viewer_mic_allowed` is a state: a refusal revokes running instances, and a revoked
  instance stays revoked.
- No second track and no renegotiation for the microphone: the same `m=audio` section is
  offered sendrecv. Every stream starts with the microphone closed; `getUserMedia` is called
  only on the viewer's click or shortcut.
- A standby view holds its microphone until promoted, or the host hears the voice twice.
- The microphone never plays into a real output, the default output, or a device the stream
  captures (`MicCable.h`). The Linux link is made by hand so it cannot fall back to speakers.
- `audio_source` with no matching app is silence, never a fallback to the whole mix.

## Known traps

- The audio buffer row of the stats card is shown and never added to the video total: no
  video frame waits for audio.
- `jitterBufferTarget` is a minimum in libwebrtc, not a target. The default is none
  (`AUDIO_JITTER_TARGET_MS`); `mw_audio_target` sets one for a bench.
- Browsers do not echo `stereo=1` in their answer; that is why the answer is munged.
- Playback can be blocked by autoplay policy several async hops after the click. Mobile
  blesses one `<audio>` element inside the launch gesture; desktop arms a retry on the next
  gesture.
- libdatachannel hands the track's RTCP to `Track::onMessage` as plain binary, and routes RTP
  by SSRC alone: an answer without `a=ssrc` delivers nothing. `MicRtp.h` covers both.
- On the WebSocket transport the microphone sequence continues across senders; a restart at
  0 would be dropped as late.
- The mute is kept for the page's life only, the level in `localStorage`: a stream that opens
  silent a day later would read as broken.
- A client running on the host loops the stream's own playback into the capture: a bench
  artifact, not a bug.
- SCTP stream id 1 is reserved and unused, a leftover of the old audio DataChannel.
- No in-band FEC on the native host's 5 ms frames; loss is covered by the browser's
  concealment and the NACK responder.

## Before you change it

1. Read wiki 05 section 5.4 in full and wiki 04 section 4.5.
2. Backend suites in `backend/tests/`: `test_mic_uplink.cpp` (RTP parsing, the session gate,
   who may send, revocation, the Linux feed name), `test_audio_path_log.cpp`.
   Native host, in `backend/native-host/tests/`:
   `test_audio_pacer.cpp`, `test_audio_interleave.cpp`, `test_audio_focus_target.cpp`,
   `test_host_mute.cpp`.
3. Frontend suites in `frontend/test/`: `MicUplink.test.js`, `joinedMic.test.js`,
   `StreamViewMicRefused.test.js`, `SettingsMicList.test.js`, `micButtonPlace.test.js`,
   `AudioStats.test.js`, `AudioJitter.test.js`, `audioAutoplay.test.js`,
   `audioSourceOptions.test.js`, `SdpUtils.test.js`, `muteShortcut.test.js`.
4. `AudioPipeline.js`, the worklets and `iosAudioUnlock.js` have no unit test. A change there
   is checked by ear on a real stream.
5. Run the gates of `AGENTS.md`.
6. Say what was heard and where: host system, browser, device, transport (the WebSocket path
   is a different pipeline), speaker or headset. Crackle, drift, echo, the iOS silent switch
   and the microphone device on each OS cannot be asserted from tests: report them as not
   tested unless you listened.

## Read more

- `docs/wiki/05-Streaming-and-Transports.md`: "5.4 Audio path", and the audio rows of
  "5.7 Notable workarounds catalog".
- `docs/wiki/04-Frontend.md`: "4.5 Audio pipeline".
- `docs/wiki/07-Settings-Reference.md`: `mute_host_audio`, `audio_source`,
  `audio_time_stretch`, `mic_device`, `viewer_mic_allowed`, `packet_marking`; in 7.4,
  `mw-mic-device`.
- `docs/design/network-latency-findings.md` for packet priority measurements;
  `docs/design/native-capture-encoder.md` (in French) for the native host's audio capture
  and host mute.
- Skills: `streaming-pipeline` (relays and their lifecycle), `webrtc` (SDP, tracks, packet
  marking), `multisession-sharing` (who is an owner, a joined device, a guest),
  `native-host`, `frontend-ui` (the header's volume and microphone buttons).
