/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "HostCandidates.h"
#include "InputPolicy.h"
#include "OuterLanCopy.h"

#include <QJsonObject>
#include <QObject>
#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <cstdint>
#include <vector>

namespace rtc {
class Candidate;
class PeerConnection;
class Track;
struct Configuration;
} // namespace rtc

class IMediaEngine;
class MicUplink;

/// Abstract base class for DataChannelRelay and MediaTrackRelay.
///
/// Defines the common interface used by SignalingServer and Session.
/// Both relay types share the same lifecycle, UPnP, and signaling signals.
class RelayBase : public QObject
{
    Q_OBJECT

public:
    // ── ICE connectivity deadline ───────────────────────────────────────────
    //
    /// How long ICE may take to reach Connected after setRemoteDescription()
    /// before the transport is declared dead and the fallback chain moves on.
    ///
    /// Sized from where the peer is. A public peer has to punch through two
    /// NATs, and its checks carry STUN's retransmit backoff — 3s expired
    /// mid-handshake and killed sessions whose video was already flowing,
    /// leaving the host to tear down a stream it had just started (and, on
    /// Sunshine, to stop answering /launch for minutes afterwards).
    ///
    /// The LAN value is NOT "a couple of round trips", which is what it was
    /// sized on. Chrome publishes its host candidates as mDNS names
    /// (`<uuid>.local`), so before any check can be answered THIS side has to
    /// resolve one — a Windows LLMNR/mDNS lookup with its own retransmit
    /// timeline, seconds long the first time a name is seen and ~0 once the
    /// resolver has cached it. Measured on the ARM bench (Snapdragon 7c on
    /// Wi-Fi, 2026-09-06, nine launches): connected in 0.19–1.72s once warm,
    /// but two launches never made it inside 3s and were thrown away — each
    /// costing a full failed attempt plus a retry, about 6s of black screen,
    /// for a handshake that succeeds in under 2s when simply given the time.
    /// 8s keeps a genuinely dead LAN attempt short (a UDP-blocked LAN client
    /// still falls back to WS well inside a launch) without discarding one
    /// that is merely waiting on a name lookup.
    ///
    /// Public because the browser runs the very same deadline on its own side
    /// and must be told which one applies: whichever end fires first ends the
    /// attempt, so a host that waits 10s while the browser gives up at 3s has
    /// gained nothing. SignalingServer ships the value in its ice-config.
    static constexpr int kIceTimeoutLocalMs = 8000;
    static constexpr int kIceTimeoutInternetMs = 10000;

    explicit RelayBase(QObject* parent = nullptr)
        : QObject(parent)
    {}
    ~RelayBase() override = default;

    // ── Lifecycle ──────────────────────────────────────────────────────────────

    /// Prepare PeerConnection + DataChannels/tracks. Emits signalingSdpReady
    /// when the local SDP offer is generated.
    virtual bool prepare(const rtc::Configuration& config, bool isInternet = false) = 0;

    /// Feed remote SDP answer (from browser) back into the PeerConnection.
    virtual bool setRemoteDescription(const std::string& sdp) = 0;

    /// Feed remote ICE candidate (from browser) into the PeerConnection.
    virtual bool addRemoteCandidate(const std::string& candidate, const std::string& mid) = 0;

    /// Stop the relay, close all channels and the PeerConnection.
    virtual void stop() = 0;

    /// End the session on the signalling side's word: it saw the session fail
    /// before the PeerConnection could (SignalingServer: a browser that never
    /// came, left mid-handshake or was refused). Emits sessionEnded() once,
    /// under the same guard as the relay's own exits, so whichever side speaks
    /// first ends it and the other is a no-op.
    virtual void endFromSignaling() = 0;

    /// Notify the browser that its session was taken over by another device,
    /// so it can show a graceful "session interrupted" exit before the channels
    /// close. Sent on the control channel just before stop(); implementations
    /// flush it synchronously, since the caller tears down immediately after.
    virtual void notifyClientTakenOver() {}

    /// Notify the browser that its device access was revoked by the admin,
    /// so it can show a graceful "access revoked" exit before the channels
    /// close. Same delivery guarantee as notifyClientTakenOver().
    virtual void notifyClientRevoked() {}

    /// Notify an invited player that the owner ended the shared session, or any
    /// viewer that its stream was ended for it, so the page can explain it
    /// rather than showing a connection error. Same delivery guarantee as
    /// notifyClientTakenOver(). @p detail: why, when the stream ended because
    /// nobody used it (TakeoverNotice), added to the notice as it is; empty
    /// otherwise.
    virtual void notifyClientSessionEnded(const QJsonObject& detail = QJsonObject())
    {
        Q_UNUSED(detail);
    }

    /// Restrict what this session's client may send to the host. Set before
    /// the relay starts, from the share activation the player joined with (the
    /// owner's own sessions leave it unrestricted), and again whenever the
    /// owner moves the player's boxes on the sharing board.
    void setInputPolicy(const InputMsg::Policy& policy)
    {
        const bool hidMoved = m_InputPolicy.hid != policy.hid;
        const bool keyboardMouseMoved = m_InputPolicy.keyboardMouse != policy.keyboardMouse;
        const bool clipboardMoved = m_InputPolicy.unrestricted() != policy.unrestricted();
        m_InputPolicy = policy;
        if (hidMoved) onHidPolicyChanged();
        if (keyboardMouseMoved) onKeyboardMousePolicyChanged();
        if (clipboardMoved) onClipboardPolicyChanged();
    }
    const InputMsg::Policy& inputPolicy() const { return m_InputPolicy; }
    /// The signalling fallback logs a page's codec fallback through this one,
    /// so the relay's single line covers both paths.
    InputMsg::CodecFallbackLog& codecFallbackLog() { return m_CodecFallbackLog; }

    /// The viewer's microphone (MicUplink.h), already started: the audio
    /// section is then offered sendrecv and what the browser sends on it is
    /// played into this machine's virtual microphone. Set before prepare(),
    /// with the same lifetime discipline as m_ClipboardEnabled; the relay
    /// stops it with the PeerConnection.
    void setMicUplink(std::shared_ptr<MicUplink> mic) { m_Mic = std::move(mic); }

    /// The viewer's level no longer lets it send a microphone (the worker's
    /// setPolicy, MicUplink::senderRefusal): this stream's closes now and the
    /// page is told (wireMicUplink's hook). Relay thread.
    void revokeMic(const std::string& why);

    /// The micoff message every relay sends when the host refused the
    /// microphone under the running stream (issue #69): the page closes its
    /// track, so the browser's indicator goes out, and says `why`. StreamRelay
    /// sends it too, on its socket.
    static QByteArray micOffMessage(const QString& why);

    /// The clipboardcaps message every relay sends: whether the page shares the
    /// host's clipboard, or keeps Ctrl+V a key like any other.
    static QByteArray clipboardCapsMessage(bool available);

    /// Request an IDR frame from Sunshine (keyframe).
    virtual void requestIdrFrame() = 0;

    // ── UPnP NAT traversal ────────────────────────────────────────────────────

    void setPublicAddress(const std::string& publicIP, uint16_t publicPort);
    /// For a stream on the server's shared ports (network/IceMux), in place of
    /// setPublicAddress(): the public address, and the shared ports the router
    /// forwards, each to itself. A host candidate on one of them is also
    /// announced at the public address, on that port. One on a shared port the
    /// router does not forward has no such copy: it goes to a peer of our own
    /// network only (setEmitLanHostCandidate), like any internal address.
    /// A TCP candidate is judged by `tcpPorts`, the ones forwarded in TCP.
    /// `tcp443`: the one of those the router's TCP 443 leads to as well, 0 for
    /// none (server.json ice_tcp_443): the passive TCP candidate on that
    /// port has a second copy at the public address, on port 443, for a
    /// browser on a network that lets out nothing else. Last of all.
    void setSharedPublicPorts(const std::string& publicIP, std::vector<uint16_t> ports,
                              std::vector<uint16_t> tcpPorts = {}, uint16_t tcp443 = 0);
    /// For a stream on the server's shared ports when the router's outside
    /// address is a private one (it sits behind another router,
    /// streaming/OuterLanCopy.h): `routerIp`, and the shared ports it forwards.
    /// A host candidate on one of them is copied at `routerIp`, on that port,
    /// and the copies are held until the browser shows, in this negotiation, a
    /// server-reflexive candidate at `housePublicIpv4` (noteRemoteCandidate):
    /// it sits behind the same outer router. Then each goes out once. Empty
    /// arguments, a `routerIp` that is not RFC 1918 or link-local, or a
    /// `housePublicIpv4` that is not public: no such copy. Called before
    /// prepare(), on the thread that owns the relay.
    void setOuterLanCopies(const std::string& routerIp, const std::string& housePublicIpv4,
                           std::vector<uint16_t> udpHoles, std::vector<uint16_t> tcpHoles);
    /// One remote candidate line from the browser ("candidate:…" or
    /// "a=candidate:…"): opens the gate of setOuterLanCopies() when it shows
    /// this house's public address. Any thread.
    void noteRemoteCandidate(const std::string& line, const char* logTag);
    void setForceHostCandidatePublic(bool force) { m_ForceHostPublic = force; }
    void setSuppressIPv6Candidates(bool suppress) { m_SuppressIPv6 = suppress; }
    // When host candidates are rewritten to the public IP, also advertise the
    // original internal candidate — but ONLY for a peer inside a network we
    // control (loopback/RFC1918/mesh VPN, incl. NAT-hairpinned access via the
    // public URL), so the internal topology is never leaked to a public peer.
    // Lets a same-LAN client connect directly when the router doesn't hairpin
    // UDP, and keeps a tunnel peer on the tunnel.
    void setEmitLanHostCandidate(bool enable) { m_EmitLanCandidate = enable; }

    // ── Status ────────────────────────────────────────────────────────────────

    virtual bool isConnected() const = 0;

    /// The session ended because the link to a connected browser went (ICE
    /// disconnected, failed or closed under a stream), not the host, a stop or
    /// a failed start. The server holds what the stream had for its page.
    bool linkLost() const { return m_LinkLost.load(); }

    /// The engine producing this session's media, for an explicit
    /// stopConnection() before cleanup. A relay only ever sees the interface:
    /// whether the frames come from a remote GameStream host or from this
    /// machine's own screen is not its concern.
    virtual IMediaEngine* mediaEngine() const = 0;

    /// The connection to the browser, once prepare() made it.
    virtual std::shared_ptr<rtc::PeerConnection> peerConnection() const = 0;

signals:
    /// Local SDP description (offer) ready to send to the browser.
    void signalingSdpReady(const std::string& sdp);

    /// Local ICE candidate to forward to the browser.
    void signalingIceCandidate(const std::string& candidate, const std::string& mid);

    /// All DataChannels/tracks are open and ready for data.
    void dataChannelsOpen();

    /// ICE settled on a pair: over TCP or not. Emitted on a libdatachannel
    /// thread; carries nothing else (no address, no port).
    void pairSelected(bool tcp);

    /// Session ended (disconnect / error).
    void sessionEnded();

protected:
    /// Set once, before sessionEnded(), by a relay whose browser link went.
    std::atomic<bool> m_LinkLost{false};

    /// The HID passthrough was given or taken under a running stream. Runs on
    /// the thread that set the policy, after it is in place. The relays tell
    /// the page again (hidcaps) and, when it was taken, remove the devices
    /// already recreated: dropping their reports alone would leave them
    /// plugged in on the host, at rest. Also runs for the policy set before
    /// the start, where there is no page and nothing attached yet.
    virtual void onHidPolicyChanged() {}

    /// The keyboard and mouse were given or taken under a running stream. The
    /// relays tell the page (inputcaps), which shows its own pointer over the
    /// picture while its mouse reaches nothing. Same thread as
    /// onHidPolicyChanged().
    virtual void onKeyboardMousePolicyChanged() {}

    /// The clipboard goes with every input (Policy::unrestricted). The relays
    /// that share it tell the page (clipboardcaps). Same thread as
    /// onHidPolicyChanged().
    virtual void onClipboardPolicyChanged() {}

    /// The devices one page may have recreated at once (slots 0..7 of
    /// hidattach), mw::native::HidPassthrough::kMaxSlots on the host side.
    static constexpr int kHidSlots = 8;

    /// The hidcaps message both relays send: whether this host recreates WebHID
    /// devices for this player (`available`, else `why`), with force feedback
    /// (`ffb`) and the Linux HID++ relay (`hidpp`).
    static QJsonObject hidCapsMessage(const InputMsg::Policy& policy, IMediaEngine& engine);

    /// The inputcaps message both relays send: whether this player's keyboard
    /// and mouse reach the host (`keyboardMouse`), and whether their pen does,
    /// as a pen (`pen`: the mouse's rights, on a host that takes one).
    static QByteArray inputCapsMessage(const InputMsg::Policy& policy, const IMediaEngine* engine);

    /// Sends micOffMessage on the input channel. On the relay's thread.
    virtual void sendMicOff(const QString& why) { Q_UNUSED(why); }

    /// Apply the UPnP host-candidate rewrite and the IPv6 suppression, then
    /// emit signalingIceCandidate. Both relays call this from their
    /// onLocalCandidate handler; the logic used to be duplicated verbatim in
    /// each and had already drifted in its logging.
    ///
    /// @param logTag prefix for this relay's log lines, e.g. "[MediaTrackRelay]".
    ///
    /// The rule is mw::ice::hostCandidateVerdict (HostCandidates.h), the same
    /// for every transport. A copy at the public address goes out once per
    /// transport and port, however many of the host's addresses copy to it.
    /// Called on libdatachannel's thread.
    void emitLocalCandidate(const rtc::Candidate& candidate, const char* logTag);

    /// A new connection's candidates: the copies at the public address go out
    /// anew. Both relays call it from prepare(), before the connection exists.
    void forgetPublicCopies();
    /// True the first time `key` (mw::ice::publicCopyKey) is asked for since
    /// forgetPublicCopies()
    bool firstPublicCopy(uint32_t key);

    /// Log the candidate pair ICE actually nominated, once the PeerConnection
    /// reaches Connected. Nothing else in the logs says which path the media
    /// took: with the UPnP rewrite in emitLocalCandidate() above, a same-LAN
    /// peer and a peer on the far side of the internet are both offered the
    /// public address, so a session hairpinning through the router looks
    /// exactly like a direct one until its throughput collapses (2026-08-30:
    /// a 19s SCTP stall that could not be attributed either way).
    ///
    /// @param logTag prefix for this relay's log lines, e.g. "[MediaTrackRelay]".
    void logSelectedCandidatePair(rtc::PeerConnection& pc, const char* logTag);

    /// Hands what the browser sends on the audio track to m_Mic. The track
    /// holds a weak reference only: the relay's stopMic() ends the uplink,
    /// whatever libdatachannel still holds of the track afterwards.
    void wireMicUplink(rtc::Track& audioTrack, const char* logTag);

    /// As the page's input channel opens: a microphone revoked before it could
    /// carry the micoff message is told now.
    void sendMicOffIfRevoked();

    /// What the browser's answer made of the microphone, in one line: whether
    /// it sends on the audio section, and with the SSRC libdatachannel needs
    /// to route that RTP to the track at all.
    void logMicAnswer(const std::string& sdp, const char* logTag) const;

    /// Closes the microphone's device. Both relays call it from stop().
    void stopMic();

    /// The audio section's Opus parameters. stereo=1;sprop-stereo=1 keep the
    /// browser's decoder stereo (see the relays). With a microphone, the
    /// section also says what this side takes from the browser: up to 128
    /// kbit/s, which Chrome and Firefox use as their encoder's target where
    /// they would otherwise speak at 32–64; the page sets the rate it wants
    /// below that per quality (MicUplink.js).
    std::string micOpusFmtp() const;

    /// Written once on the main thread before the relay moves to its own
    /// thread, read-only afterwards — same lifetime discipline as
    /// m_ClipboardEnabled.
    InputMsg::Policy m_InputPolicy;

    /// A page's codec fallback, logged once in the relay's life.
    InputMsg::CodecFallbackLog m_CodecFallbackLog;

    /// See setMicUplink. Null: no microphone, the audio section sendonly.
    std::shared_ptr<MicUplink> m_Mic;

    // ── ICE connectivity deadline ───────────────────────────────────────────
    /// Set by prepare() from the peer classification; read by
    /// setRemoteDescription() when it arms the timer.
    int m_IceTimeoutMs = kIceTimeoutLocalMs;

    // ── UPnP NAT traversal ──────────────────────────────────────────────────
    std::string m_PublicIP;    ///< Public IP discovered via UPnP (or empty)
    uint16_t m_PublicPort = 0; ///< Mapped port from UPnP (0 = not mapped)
    /// See setSharedPublicPorts(): on the shared ports, the ones the router
    /// forwards. m_PublicPort is not used then.
    bool m_OnSharedPorts = false;
    std::vector<uint16_t> m_SharedHoles;
    std::vector<uint16_t> m_SharedTcpHoles;
    /// The shared port the router's TCP 443 leads to, 0 for none.
    uint16_t m_Tcp443LeadsTo = 0;
    bool m_ForceHostPublic = false;
    ///< Withhold NON-GLOBAL IPv6 candidates (ULA, mesh VPN, link-local) when
    ///< UPnP is active. A global IPv6 address goes out: it is public anyway, and
    ///< it is the only candidate that lets a same-LAN peer avoid hairpinning
    ///< through the router. See emitLocalCandidate().
    bool m_SuppressIPv6 = false;
    bool m_EmitLanCandidate = false; ///< Also emit the internal host candidate

    /// The copies at the public address already sent for this connection
    /// (mw::ice::publicCopyKey), on libdatachannel's thread
    std::mutex m_CopiesLock;
    std::set<uint32_t> m_CopiesSent;

    /// See setOuterLanCopies(); written before prepare(), read-only after
    std::string m_OuterLanIp;
    std::string m_HousePublicIpv4;
    mw::ice::OuterLanView m_OuterLanView;
    /// The copies at that address, held until the browser shows this house's
    /// address; under m_CopiesLock
    mw::ice::outerlan::Gate m_OuterLanGate;
    void offerOuterLanCopy(const rtc::Candidate& candidate, const mw::ice::LocalCandidate& local,
                           const char* logTag);
};
