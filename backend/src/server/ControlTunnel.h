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

#include "common/Types.h"
#include "server/TunnelDiag.h"
#include "streaming/OuterLanCopy.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class AppSettings;
class AuthManager;
class HttpServer;
class RendezvousClient;
class RouterPortAllocator;
class QWebSocket;

namespace rtc {
class PeerConnection;
class DataChannel;
} // namespace rtc

/**
 * @brief The application, delivered to a browser that has no way to reach it.
 *
 * The problem this solves
 * ----------------------
 * An instance no longer publishes a name in DNS and no longer opens 80 or 443,
 * so a browser cannot make an HTTP request to it. But the interface still has
 * to come FROM this machine — serving it from the introduction server would put
 * the author's code between the user and their own desktop, which is the whole
 * thing the architecture refuses.
 *
 * So the browser loads a few kilobytes of bootstrap from the introduction
 * server, that bootstrap opens a WebRTC connection straight to this machine, and
 * everything after the first byte — the interface, the API, the streaming
 * signalling — travels over that connection. This class is the host end of it.
 *
 * What it is NOT
 * --------------
 * It is not a second web server. Requests coming off the tunnel go through
 * HttpServer::serveRequest(), the same access decision and the same router a
 * socket request goes through. A tunnel with its own copy of the pipeline would
 * drift, and the half that drifts is always the guard.
 *
 * The one deliberate difference is the arrival flag: §4.3 of the architecture
 * says a request that came through the tunnel never obtains the local exemption.
 * That rule is enforced inside serveRequest(), not here, so it cannot be
 * forgotten by a future caller.
 *
 * Binding the channel
 * -------------------
 * The signalling for this connection is relayed by the introduction server,
 * which is exactly the party MW-BIND-v1 exists to keep out of the middle. The
 * exchange here is the one from docs/design/pairing-signature.md, with one
 * difference forced by the situation: a browser arriving at the login screen has
 * no session yet, so the host cannot look its key up. It presents it instead,
 * and the host signs against the key it was shown.
 *
 * Be precise about what that buys. The signature proves the browser holds the
 * private half of the key it named, and it binds both DTLS fingerprints so the
 * relay cannot substitute either. It proves NOTHING about who that browser is —
 * authorisation is still the session cookie, established with the PIN, over this
 * channel. What the binding removes is the man in the middle, not the login.
 *
 * The first connection from a given browser trusts the host key on sight, as SSH
 * does. From then on a changed host key is refused. The host's key fingerprint
 * is printed in the log and shown on the local admin page, so the pairing can be
 * compared out of band by anyone who wants to.
 *
 * Threading: libdatachannel calls back on its own threads. Everything here hops
 * to the Qt main thread before touching state, and peers are looked up by id at
 * that point rather than captured, so a session that ended in between is a
 * missing key rather than a dangling pointer.
 */
class ControlTunnel : public QObject
{
    Q_OBJECT

public:
    ControlTunnel(HttpServer* http, AuthManager* auth, AppSettings* settings,
                  RendezvousClient* rendezvous, RouterPortAllocator* routerPorts,
                  QObject* parent = nullptr);
    ~ControlTunnel() override;

    /// How many browsers are connected through the tunnel right now.
    int peerCount() const { return static_cast<int>(m_Peers.size()); }

    /// Colon-separated SHA-256 of this host's signing key, as a browser sees it.
    /// Shown on the admin page so a user can compare what their browser trusted
    /// against what this machine actually holds — the out-of-band check that
    /// trust-on-first-use otherwise leaves them without.
    QString hostKeyFingerprint() const;

    /// Whether a request vouches for the device that sent it: a signed-in
    /// session, or an invited player's cookie. Set by main(), which holds the
    /// invitations; until then, the session alone. A tunnel that has carried
    /// one such request outlives a `close` from the server (TunnelPeerPolicy).
    void setKnownCaller(std::function<bool(const HttpRequest&)> isKnown)
    {
        m_KnownCaller = std::move(isKnown);
    }

    /// This house's public IPv4 as this host's STUN query sees it
    /// (InternetAccessManager::publicIp), never a signalling address. A browser
    /// whose server-reflexive candidate shows it sits behind the same outer
    /// router, and may get the copies at a private router address
    /// (streaming/OuterLanCopy.h). Unset: no such browser.
    void setHousePublicIpv4(std::function<QString()> housePublicIpv4)
    {
        m_HousePublicIpv4 = std::move(housePublicIpv4);
    }

    /// A TCP connection that came in on the streams' shared port and whose
    /// first frame names one of this tunnel's ICE agents (network/IceMuxTcp,
    /// by the router's TCP 443: server.json ice_tcp_443): it is taken out
    /// of the listener and offered to that agent, in this process, whose own
    /// gate decides as for a connection to its own listener. On the main
    /// thread. One for a peer that is gone is closed.
    void takeSharedConnection(quint32 feed, quint32 number);

    /// Internet Access was turned off (server/InternetAccessOff.h): every
    /// browser goes, its channel open or not, kept after a `close` or not, and
    /// its router hole with it. From the moment the switch is off, the tunnel
    /// takes no browser and goes on with none (mw::internetoff::tunnelAdmits).
    void dropAllPeers(const QString& why);

    // The wire format lives in server/TunnelFrame.h, on its own and free of
    // libdatachannel — its other half is JavaScript on a machine we will never
    // see, so it is the one part of this that has to be testable in isolation.

private slots:
    void onSessionOpened(const QString& sessionId);
    void onSessionClosed(const QString& sessionId);
    void onSignal(const QString& sessionId, const QJsonObject& payload);

private:
    /// One browser, from the moment the introduction server announces it to the
    /// moment its line drops.
    struct Peer
    {
        QString sessionId;

        std::shared_ptr<rtc::PeerConnection> pc;
        std::shared_ptr<rtc::DataChannel> dc;
        /// Which peer connection of this session `pc` is: a pinned port that
        /// will not bind is followed by a second one on an ephemeral port, and
        /// what the first says after it has been replaced is not about this
        /// session any more. See buildPeerConnection().
        int attempt = 0;

        /// The router hole this connection listens behind, or 0 when there is
        /// none and ICE is left to an ephemeral port. See takeTunnelPort().
        uint16_t port = 0;
        /// No hole was free when this browser arrived and one is being claimed
        /// on its behalf; the peer connection is built once it lands, or once
        /// the wait runs out. See onSessionOpened().
        bool awaitingPort = false;
        /// The public host candidate is one address, and this machine has as
        /// many local ones as it has adapters — a laptop with Hyper-V and WSL
        /// easily reaches eight. Rewriting each of them would send the browser
        /// eight identical candidates to check in turn.
        bool publicCandidateSent = false;
        bool publicTcpCandidateSent = false; // the passive listener's, ice_tcp_passive
        /// The copies at a private router address of this connection, for a
        /// browser behind the same outer router only (streaming/OuterLanCopy.h).
        /// New with each peer connection (`attempt`).
        mw::ice::outerlan::Gate outerLan;
        /// The copy of that one on the router's TCP 443 (ice_tcp_443), and the
        /// number this connection's agent is known under where such a
        /// connection comes in (IceMuxTcp::openHere()); 0 when none is
        /// expected there.
        bool public443CandidateSent = false;
        quint32 sharedFeed = 0;
        /// This browser said it needs the router's TCP 443 (needs443 in its
        /// hello, or a failure report): only such a browser is offered the copy
        /// on 443, and its saying so is what may have 443 asked for
        /// (RouterPortAllocator::need443(), mw::tcp443::Asker::Rendezvous).
        bool wants443 = false;
        /// That copy, made as the listener's candidate came, and kept until
        /// it may be sent: 443 may be held only seconds after the browser
        /// asked (tcp443Changed()). With its media line.
        std::string by443Candidate;
        std::string by443Mid;
        /// A connection by the shared port was taken by this connection's
        /// agent; and, once it connected so, it is counted as a browser on 443
        /// (RouterPortAllocator::peer443()) until it goes.
        bool tookBy443 = false;
        bool countedOn443 = false;
        /// The bench switch debug_ice_drop_udp, read when the connection was
        /// built: no UDP candidate crosses either way (mw::ice::isUdpCandidate).
        bool dropUdp = false;

        // ── MW-BIND-v1, per connection ──────────────────────────────────────
        bool helloSeen = false;
        bool answerVerified = false;
        /// This browser has sent its one failure report (handleDiag).
        bool diagSeen = false;
        QByteArray browserSpki; ///< as presented in the hello, never assumed paired
        QString browserKeyId;
        QByteArray nonceBrowser;
        QByteArray nonceHost;
        QString localFingerprint;
        std::string pendingOffer;

        /// Requests handed to the router and not yet answered. Bounded so one
        /// browser cannot make the host queue work without limit.
        int inFlight = 0;

        /// Streaming signalling sockets this browser opened through us, by the
        /// id it gave them.
        QHash<quint32, QPointer<QWebSocket>> sockets;

        /// Queued outbound frames, drained as the channel makes room.
        QList<QByteArray> outbox;
        bool draining = false;

        /// A request on this tunnel has vouched for its device (setKnownCaller).
        bool known = false;
        /// The server has said `close` and the tunnel stayed up: the server no
        /// longer counts it, and nothing is sent to it about this session.
        bool detached = false;
        /// When it was detached, in m_DetachSeq order: the ceiling's clock.
        quint64 detachOrder = 0;
    };

    Peer* peer(const QString& sessionId);
    void dropPeer(const QString& sessionId, const QString& why);

    /// The channel is open: the tunnel no longer needs the server at all.
    static bool channelOpen(const Peer& p);
    /// Remember that a request on this tunnel vouched for its device.
    void noteCaller(Peer& p, const HttpRequest& req);
    /// The line to the server dropped: a handshake still under way can never
    /// finish, so it goes now, with its router hole.
    void dropUnfinishedPeers();
    /// Hold detached tunnels to TunnelPeerPolicy::kMaxDetached.
    void enforceDetachedCap();

    /// Where this browser actually is, as ICE settled it — or a label while
    /// there is no selected pair yet. Never a claim the browser made.
    QString peerAddress(const Peer& p) const;

    void handleHello(Peer& p, const QJsonObject& msg);
    void handleAnswer(Peer& p, const QJsonObject& msg);
    void handleIce(Peer& p, const QJsonObject& msg);
    /// One copy at a private router address, to this browser.
    void sendOuterLanCopy(Peer& p, const mw::ice::outerlan::Copy& copy);
    void handleDiag(Peer& p, const QJsonObject& msg);
    /// Say how many failure reports the past hour ignored, once that hour is over.
    void closeDiagWindow();
    void sendSignedOffer(Peer& p);

    /// Refuse this connection and take it down. The peer is DESTROYED — every
    /// caller must return immediately afterwards.
    void abort(Peer& p, const QString& why);
    /// This peer's agent is expected where a connection by the router's TCP
    /// 443 comes in, from now on and for as long as an agent checks: true
    /// when it is (it was already, or the listener of the shared ports took
    /// it). False when 443 leads nowhere of this host's, or it cannot be.
    bool expectBy443(Peer& p);
    /// It expects none there any more: connected, or gone.
    void endBy443(Peer& p, bool connected);
    /// The copy on 443 this browser asked for goes, once: when 443 leads here
    /// and its agent is expected where such a connection comes in.
    void offerBy443(Peer& p);
    /// The router's 443 leads here from now on, or no longer does: the
    /// browsers that asked for it and wait are offered the copy.
    void onTcp443Changed(quint16 leadsTo);
    /// This browser no longer counts as one on 443 (it goes, or is rebuilt).
    void uncount443(Peer& p);
    /// This browser said it needs 443, through the introduction server: it is
    /// offered the copy on 443 when 443 leads here, and 443 is asked for
    /// within the bounds of such an ask (mw::tcp443::Asker::Rendezvous).
    void want443(Peer& p);

    void onChannelMessage(const QString& sessionId, const QByteArray& message);
    void handleRequestFrame(Peer& p, quint32 id, const QByteArray& payload);
    void handleWsOpen(Peer& p, quint32 id, const QByteArray& payload);
    void handleWsText(Peer& p, quint32 id, const QString& text);
    void closeWs(Peer& p, quint32 id, const QString& reason);

    void sendFrame(Peer& p, const QByteArray& frame);
    /// @p mayDeflate: the page asked for a deflated body and the request is one
    /// that may have it (TunnelFrame::mayDeflate).
    void sendResponse(const QString& sessionId, quint32 id, const HttpResponse& response,
                      const QString& hostHeader, bool mayDeflate = false);
    void drain(Peer& p);

    // ── The router holes this tunnel connects through ───────────────────────
    //
    // Why the tunnel needs its own, when the stream path already has one: they
    // are two different peer connections on two different sockets. The stream's
    // is bound to a UPnP-mapped port and advertised as a public host candidate;
    // this one used to take an ephemeral port and offer nothing but a server
    // reflexive address, which only works where the router forwards packets
    // from a peer it has never sent one to. Plenty of routers do not, and then
    // the browser's checks vanished and the tunnel never came up — while a
    // stream to the same machine, over the mapped port, connected fine.
    //
    // The holes themselves come from RouterPortAllocator, which is also what
    // keeps two MoonlightWeb hosts on one LAN out of each other's entries. One
    // is claimed when the rendezvous line comes up, so the first browser is
    // served at once; the next ones are claimed as browsers arrive, up to
    // mw::routerports::kTunnelPortCap, and kept for reuse until this process
    // ends — a browser leaving hands its hole to the next one, never back to
    // the router.

    /// The gateway answered: learn the public address and claim the first hole.
    void onGatewayReady(const QString& publicIp);
    /// Ask the allocator for one more hole, unless one is already on its way
    /// or the cap is reached. Waiting browsers are served as it lands.
    void requestTunnelPort();
    /// Hand free holes to the browsers waiting for one, in arrival order.
    void serveWaitingPeers();
    /// No hole is coming: every waiting browser gets an ephemeral port now.
    void giveUpWaiting(const QString& why);
    /// Renewal found one of our holes aimed at another machine.
    void onPortLost(int purpose, int slot, quint16 port, const QString& owner);

    /// Build the peer connection for a browser, on its hole or without one.
    /// The half of onSessionOpened() that has to wait for the allocator. A
    /// port that will not bind is given back and tried again ephemeral; a
    /// connection that cannot be built at all refuses the session, never the
    /// process.
    void createPeerConnection(Peer& p);
    /// The construction itself; throws what libdatachannel throws.
    void buildPeerConnection(Peer& p);
    /// Stop waiting (if it was) and build the connection with whatever hole is
    /// free right now, or none.
    void startPeer(Peer& p);

    /// A mapped port for one connection, or 0 when none is free — in which case
    /// the connection falls back to an ephemeral port and its reflexive
    /// candidate, exactly as it behaved before any of this existed.
    uint16_t takeTunnelPort();
    void releaseTunnelPort(uint16_t port);

    HttpServer* m_Http = nullptr;
    AuthManager* m_Auth = nullptr;
    AppSettings* m_Settings = nullptr;
    RendezvousClient* m_Rendezvous = nullptr;
    RouterPortAllocator* m_Ports = nullptr;

    /// This machine's address as the router reports it, for the host candidate
    /// rewrite. Empty when there is no IGD, which disables the rewrite.
    std::string m_PublicIP;
    /// Holes held by this host and not in use by a connection. The allocator
    /// knows the full set; this is the idle subset.
    QList<uint16_t> m_FreePorts;
    /// Browsers waiting for a hole, in arrival order.
    QStringList m_WaitingPeers;

    /// Peers are held behind pointers so a reference into one stays valid while
    /// another connects: Qt 6's QHash moves its values when it grows.
    QHash<QString, std::shared_ptr<Peer>> m_Peers;

    std::function<bool(const HttpRequest&)> m_KnownCaller;
    std::function<QString()> m_HousePublicIpv4; ///< setHousePublicIpv4()
    quint64 m_DetachSeq = 0;

    /// Failure reports written per hour, all sessions together (TunnelDiag).
    TunnelDiag::Limiter m_DiagLimiter;
    bool m_DiagWindowTimer = false;
};
