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

#include "SignalingServer.h"
#include "common/LoopbackKey.h"
#include "RelayBase.h"
#include "DataChannelRelay.h"
#include "MediaTrackRelay.h"

extern "C" {
#include "Limelight.h"
}
#include "IMediaEngine.h"
#include "IceCredentials.h"
#include "IceMuxClient.h"
#include "IceUdpDrop.h"
#include "InputActivity.h"
#include "InputMessageCodec.h"
#include "SdpFingerprint.h"
#include "SignalingWait.h"
#include "common/ChildStdio.h"
#include "common/Edition.h"
#include "common/PairingCrypto.h"
#include "network/RouterPortPools.h"
#include "RelayStart.h"
#include "server/NetClassify.h"

#include <rtc/rtc.hpp>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDebug>
#include <QHostAddress>
#include <QThread>
#include <QMetaObject>
#include <QTimer>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QUdpSocket>
#include <QMap>
#include <memory>

// The first port of the stream block a slot's own port is in: a DEV
// identity's or the installed host's (RouterPortPools.h). Read from the port
// the server handed this stream, which knows whose ports the run walks.
static uint16_t mediaBlockBase(uint16_t own)
{
    return mw::routerports::mediaBasePort(mw::routerports::inMediaBlock(true, own));
}

// That block, as the packages' firewall rules and the log name it.
static QString mediaBlockText(uint16_t own)
{
    const uint16_t base = mediaBlockBase(own);
    return QStringLiteral("%1-%2/udp").arg(base).arg(base + mw::routerports::kMediaPortCount - 1);
}

// The port this slot's media socket pins: its own when free, else another of
// its block — still open in the firewall, where a random one would not be.
// Something else on the machine can hold one: a second instance streaming on
// the same slot, or on Linux a program that got it as an ephemeral port where
// the packages could not reserve it. The walk runs from the top of the block
// down, away from the low slots that are always in use. 0 when the whole
// block is held.
static uint16_t freeMediaPort(uint16_t own)
{
    if (mw::relaystart::udpPortFree(own)) return own;
    const uint16_t base = mediaBlockBase(own);
    for (int i = mw::routerports::kMediaPortCount - 1; i >= 0; --i) {
        const auto port = static_cast<uint16_t>(base + i);
        if (port != own && mw::relaystart::udpPortFree(port)) return port;
    }
    return 0;
}

// The Linux firewall front-end that is filtering, if any: "ufw" or "firewalld".
// Both are port-based, so they are what a pinned media port is for. Read
// without root — ufw's own switch, and systemd's view of firewalld.
static QString hostFirewallName()
{
#ifdef Q_OS_LINUX
    QFile ufw(QStringLiteral("/etc/ufw/ufw.conf"));
    if (ufw.open(QIODevice::ReadOnly | QIODevice::Text)) {
        static const QRegularExpression enabled(QStringLiteral("^\\s*ENABLED\\s*=\\s*yes\\b"),
                                                QRegularExpression::MultilineOption);
        if (enabled.match(QString::fromUtf8(ufw.readAll())).hasMatch())
            return QStringLiteral("ufw");
    }
    QProcess systemctl;
    mw::passOnlyStdio(systemctl);
    systemctl.start(
        QStringLiteral("systemctl"),
        {QStringLiteral("is-active"), QStringLiteral("--quiet"), QStringLiteral("firewalld")});
    if (systemctl.waitForFinished(1000) && systemctl.exitStatus() == QProcess::NormalExit &&
        systemctl.exitCode() == 0)
        return QStringLiteral("firewalld");
#endif
    return {};
}

SignalingServer::SignalingServer(RelayBase* relay, quint16 wsPort, const QString& serverHost,
                                 QObject* parent)
    : QObject(parent)
    , m_Relay(relay)
    , m_WsPort(wsPort)
    , m_ServerHost(serverHost)
{
    qInfo() << "[SignalingServer] Created, wsPort=" << wsPort
            << "mode=NonSecure (tunnel/Cloudflare handles TLS)";

    // Always NonSecure — TLS is terminated by HttpServer (or the external tunnel
    // in front of it). Browsers never reach this socket directly: they connect to
    // wss://<host>/ws and HttpServer proxies the upgrade here over loopback.
    m_WsServer =
        new QWebSocketServer(QString("Moonlight-Signaling"), QWebSocketServer::NonSecureMode, this);

    qInfo() << "[SignalingServer] Constructor done";
}

SignalingServer::~SignalingServer()
{
    qInfo() << "[SignalingServer] Destructor";
    stop();
}

bool SignalingServer::start()
{
    qInfo() << "[SignalingServer] Starting on port" << m_WsPort;

    // Bind with a short bounded retry. The signaling port is a fixed singleton;
    // on take-over the previous session's SignalingServer may still be releasing
    // it on its own thread when this new one binds. Retry briefly (this runs on
    // the relay thread during startup, nothing else uses it yet). Non-AddressInUse
    // errors fail immediately. Normally listen() succeeds on the first attempt.
    // Loopback only. This channel carries the SDP/ICE exchange and, once the WS
    // fallback kicks in, the keyboard and mouse events themselves — and it
    // authenticates nobody: the Origin and session checks live in HttpServer's
    // proxy (handleWebSocketUpgrade), which reaches us over 127.0.0.1. Binding
    // the wildcard address published a way around those checks to the whole LAN.
    int bindAttempts = 0;
    while (!m_WsServer->listen(QHostAddress::LocalHost, m_WsPort)) {
        if (++bindAttempts > 20) {
            qWarning() << "[SignalingServer] Failed to listen on port" << m_WsPort
                       << "error:" << m_WsServer->errorString() << "after" << bindAttempts
                       << "attempt(s)";
            return false;
        }
        qInfo() << "[SignalingServer] Port" << m_WsPort << "busy:" << m_WsServer->errorString()
                << "(take-over in progress?), retrying" << bindAttempts << "/20";
        QThread::msleep(50); // max ~1s; on the relay thread
    }

    connect(m_WsServer, &QWebSocketServer::newConnection, this,
            &SignalingServer::onNewWsConnection);

    // Connect relay signaling signals -> WS forwarding
    connect(m_Relay, &RelayBase::signalingSdpReady, this, &SignalingServer::onLocalSdp);
    connect(m_Relay, &RelayBase::signalingIceCandidate, this,
            &SignalingServer::onLocalIceCandidate);
    // Track when DataChannels/Tracks are fully open
    connect(m_Relay, &RelayBase::dataChannelsOpen, this, &SignalingServer::onDataChannelsOpen);
    // Every way signalling gives up ends the session through the relay, which
    // owns the teardown (Session::quit, the worker's exit). Until 20/10 this
    // signal went nowhere: a browser gone mid-handshake or refused by MW-BIND
    // left the session encoding for nobody until the next /start.
    connect(this, &SignalingServer::sessionEnded, m_Relay, &RelayBase::endFromSignaling);

    // ICE timeout → WebSocket fallback (when UDP is blocked)
    if (auto* dcRelay = qobject_cast<DataChannelRelay*>(m_Relay)) {
        connect(dcRelay, &DataChannelRelay::iceTimedOut, this,
                &SignalingServer::onRelayIceTimedOut);
    } else if (auto* mtRelay = qobject_cast<MediaTrackRelay*>(m_Relay)) {
        connect(mtRelay, &MediaTrackRelay::iceTimedOut, this, &SignalingServer::onRelayIceTimedOut);
    }

    qInfo() << "[SignalingServer] Listening OK";
    m_Running = true;

    // A browser that never opens this socket ends the session as well.
    mw::signaling::armClientWait(
        this, mw::signaling::kClientWaitMs,
        [this]() { return m_ClientArrived || m_Stopping.load(); },
        [this]() {
            qWarning() << "[SignalingServer] No browser opened the signalling socket within"
                       << mw::signaling::kClientWaitMs / 1000
                       << "s — ending the session (the page was closed or lost after /start)";
            emit sessionEnded();
        });

    // The router hole, if any, was claimed by the parent before this process
    // existed (RouterPortAllocator); nothing to discover here.
    if (m_UpnpExternalPort > 0)
        qInfo() << "[SignalingServer] Router forwards" << m_UpnpPublicIP << ":"
                << m_UpnpExternalPort << "to media port" << m_MediaPort;

    return true;
}

void SignalingServer::stop()
{
    // Marshal onto the signaling thread when called cross-thread (main:
    // Session::quit). The QWebSocketServer/QWebSocket are bound to this thread.
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, [this]() { stop(); }, Qt::QueuedConnection);
        return;
    }

    if (m_Stopping.exchange(true, std::memory_order_acq_rel)) {
        qInfo() << "[SignalingServer::stop] Already stopping";
        return;
    }

    qInfo() << "[SignalingServer::stop] ENTER, signalingComplete=" << m_SignalingComplete
            << "dataChannelsOpen=" << m_DataChannelsOpen;
    m_Running = false;
    // On the server's shared UDP ports, this connection's agent is over.
    mw::icemuxclient::closeAgent();

    if (m_WsClient) {
        qInfo() << "[SignalingServer] Closing WS client"
                << "(state=" << m_WsClient->state() << ", error=" << m_WsClient->errorString()
                << ")";
        m_WsClient->close();
        m_WsClient->deleteLater();
        m_WsClient = nullptr;
    }

    if (m_WsServer) {
        qInfo() << "[SignalingServer] Closing WS server";
        m_WsServer->close();
    }

    // Disconnect WS fallback signal handlers (if any)
    if (m_ShimConnected && m_Shim) {
        disconnect(m_Shim, &IMediaEngine::videoFrameReady, this,
                   &SignalingServer::forwardVideoViaWs);
        disconnect(m_Shim, &IMediaEngine::audioSampleReady, this,
                   &SignalingServer::forwardAudioViaWs);
        m_ShimConnected = false;
    }
    m_WsFallbackActive = false;

    m_SignalingComplete = false;
    m_DataChannelsOpen = false;
    qInfo() << "[SignalingServer::stop] EXIT";
}

QString SignalingServer::wsUrl() const
{
    if (!m_OverrideWsUrl.isEmpty()) {
        // Override URL (e.g. from a public tunnel endpoint)
        QString url = m_OverrideWsUrl;
        // Replace https:// with wss:// for WebSocket protocol
        if (url.startsWith("https://")) url.replace(0, 8, "wss://");
        // Ensure the proxy path for the unified port
        if (!url.endsWith(m_WsPath)) url += m_WsPath;
        return url;
    }

    // LAN: WebSocket goes through the same HTTPS port (443) via HttpServer proxy.
    // The browser connects to wss://<host>[:<port>]/ws, which triggers a WebSocket
    // upgrade detection in HttpServer that proxies to the local signaling server.
    QString host = m_ServerHost;
    if (m_HttpsPort != 443) host += ":" + QString::number(m_HttpsPort);
    return QString("wss://%1%2").arg(host, m_WsPath);
}

// --- ICE configuration push to browser ---

void SignalingServer::sendIceConfig(bool needStun, int iceTimeoutMs)
{
    if (!m_WsClient || !m_WsClient->isValid()) {
        qWarning() << "[SignalingServer] Cannot send ice-config: no WS client";
        return;
    }

    // An empty list is the message, not the absence of one: it replaces the
    // browser's built-in fallback, which would otherwise ask four public STUN
    // servers where a LAN browser lives — for a connection that is going to be
    // made on host candidates either way. The browser only keeps its own list
    // when no ice-config arrives at all (an older host).
    QJsonArray iceServers;
    if (needStun) {
        QJsonObject iceServer;
        iceServer["urls"] = m_StunServerUrl;
        iceServers.append(iceServer);
    }

    QJsonObject msg;
    msg["type"] = "ice-config";
    msg["iceServers"] = iceServers;
    // The browser runs its own copy of this deadline. Ship ours so the two
    // agree: whichever end fires first ends the attempt, and a browser stuck on
    // the LAN value would keep cutting off internet handshakes the host is
    // still willing to wait for.
    msg["iceTimeoutMs"] = iceTimeoutMs;

    QJsonDocument doc(msg);
    m_WsClient->sendTextMessage(QString::fromUtf8(doc.toJson(QJsonDocument::Compact)));
    qInfo() << "[SignalingServer] Sent ice-config: stun="
            << (needStun ? m_StunServerUrl : QStringLiteral("(none — LAN)"))
            << "iceTimeoutMs=" << iceTimeoutMs;
}

// --- New WS client connected ---

void SignalingServer::onNewWsConnection()
{
    qInfo() << "[SignalingServer] onNewWsConnection, existing client=" << (m_WsClient != nullptr);

    QWebSocket* incoming = m_WsServer->nextPendingConnection();
    if (!incoming) {
        qWarning() << "[SignalingServer] nextPendingConnection returned null";
        return;
    }
    // Before anything else: what is turned away here leaves the session as it was.
    if (!mw::loopback::accepts(*incoming, mw::loopback::key())) {
        qWarning()
            << "[SignalingServer] Refusing a connection that did not come through the server";
        incoming->close(QWebSocketProtocol::CloseCodePolicyViolated);
        incoming->deleteLater();
        return;
    }
    if (m_WsClient) {
        qWarning() << "[SignalingServer] Rejecting second client";
        incoming->close(QWebSocketProtocol::CloseCodeNormal, "Single client only");
        incoming->deleteLater();
        return;
    }

    m_WsClient = incoming;
    // Bounded: Qt takes a message of up to 2 GB by default, and buffers all of
    // it before anyone sees a byte. 16 MiB is far past anything this socket
    // legitimately carries.
    m_WsClient->setMaxAllowedIncomingMessageSize(16 * 1024 * 1024);
    m_WsClient->setMaxAllowedIncomingFrameSize(16 * 1024 * 1024);
    m_ClientArrived = true;

    // MW-BIND-v1 state is per connection: nonces are single-use, and a
    // reconnect must not be able to reuse the previous exchange's material.
    m_HelloReceived = false;
    m_NonceBrowser.clear();
    m_NonceHost.clear();
    m_LocalFingerprint.clear();
    m_PendingOffer.clear();
    m_PendingCandidates.clear();

    // Where the client really is. NOT the WebSocket peer address: this server
    // sits behind the local HTTP proxy, so that address is 127.0.0.1 for every
    // client and classifying it declared a phone on 4G to be loopback — which
    // took the LAN branch of buildIceConfig() and denied the host its STUN
    // server. m_ClientKind is the browser's own address, classified by the
    // process that accepted /start and handed down to us.
    //
    // A tunnel peer (mesh VPN) still counts as "internet" here so STUN stays
    // available: if the tunnel path fails, its srflx address is the fallback.
    // Whether we may show it our internal host candidates is a separate
    // question, answered by clientIsLocal below.
    const QString peerAddrStr = m_WsClient->peerAddress().toString();
    const bool isInternet = !NetClassify::isPrivateOrLoopback(m_ClientKind);
    const bool clientIsLocal = NetClassify::isTrustedPeer(m_ClientKind) || m_ClientSameNetwork;
    qInfo() << "[SignalingServer] Client connected via" << peerAddrStr
            << "— client kind=" << NetClassify::toString(m_ClientKind)
            << "(isInternet=" << isInternet << ", same network=" << m_ClientSameNetwork << ")";

    connect(m_WsClient, &QWebSocket::textMessageReceived, this, &SignalingServer::onWsTextMessage);
    connect(m_WsClient, &QWebSocket::disconnected, this, &SignalingServer::onWsDisconnected);

    // QWebSocket::errorOccurred exists only since Qt 6.5.
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(m_WsClient, &QWebSocket::errorOccurred, [](QAbstractSocket::SocketError err) {
        qWarning() << "[SignalingServer] WS error:" << err;
    });
#else
    connect(m_WsClient, QOverload<QAbstractSocket::SocketError>::of(&QWebSocket::error),
            [](QAbstractSocket::SocketError err) {
                qWarning() << "[SignalingServer] WS error:" << err;
            });
#endif

    // Counted on the server's shared ports and on a socket of its own after
    // all: the server's answer for this socket's own hole is on its way, and
    // what the browser is told depends on it. It waits a little for it, never
    // longer (streaming/MuxRefuse.h).
    if (m_HoleAwaited) {
        const quint64 generation = ++m_IceWait.generation;
        m_IceWait.pending = true;
        m_IceWait.isInternet = isInternet;
        m_IceWait.clientIsLocal = clientIsLocal;
        qInfo() << "[SignalingServer] waiting for this stream's own router hole, at most"
                << kLateHoleWaitMs << "ms";
        QTimer::singleShot(kLateHoleWaitMs, this, [this, generation]() {
            if (!m_IceWait.pending || m_IceWait.generation != generation) return;
            m_IceWait.pending = false;
            // One wait per connection server: a browser that comes again here
            // waits no more, and the next rung's server decides for itself
            m_HoleAwaited = false;
            qInfo() << "[SignalingServer] no answer for this stream's own router hole in time:"
                    << "this connection goes on without it";
            beginIce(m_IceWait.isInternet, m_IceWait.clientIsLocal);
        });
        return;
    }
    beginIce(isInternet, clientIsLocal);
}

void SignalingServer::lateHole(const QString& publicIp, uint16_t externalPort)
{
    setPresetMapping(publicIp, externalPort);
    m_HoleAwaited = false;
    if (!m_IceWait.pending) return;
    m_IceWait.pending = false;
    beginIce(m_IceWait.isInternet, m_IceWait.clientIsLocal);
}

void SignalingServer::beginIce(bool isInternet, bool clientIsLocal)
{
    // The browser may have gone while this waited for the hole
    if (!m_WsClient || !m_WsClient->isValid()) return;

    // Send ICE server configuration to the browser first, so the frontend
    // knows which STUN server to use before creating its RTCPeerConnection —
    // and how long it may wait for ICE, which depends on the same peer
    // classification the relay uses below.
    const int iceTimeoutMs =
        isInternet ? RelayBase::kIceTimeoutInternetMs : RelayBase::kIceTimeoutLocalMs;
    // Same condition buildIceConfig uses below, so the two ends of the
    // connection never disagree about whether STUN is in play. A LAN-only
    // instance asks no STUN server at all, on either end (Edition.h).
    const bool lanOnly = mw::edition::lanOnly();
    sendIceConfig((isInternet || m_ForceIceTcp) && !lanOnly, iceTimeoutMs);

    // Build ICE configuration: STUN + optionally UPnP-aware fixed port
    // m_ForceIceTcp controls whether ICE-TCP candidates are generated
    // (true = UDP + TCP, false = UDP only).
    const bool hasHole = !m_UpnpPublicIP.isEmpty() && m_UpnpExternalPort > 0;
    const bool mapped = mw::relaystart::holeUsable(hasHole, m_MediaPort);
    if (hasHole && !mapped)
        qWarning() << "[SignalingServer] UDP media port" << m_MediaPort
                   << "is taken — this stream does not use the router's hole";
    rtc::Configuration config =
        buildIceConfig(isInternet, mapped, m_MediaPort, lanOnly ? QString() : m_StunServerUrl,
                       m_ForceIceTcp, m_IceTcpPassive);
    // The server's shared ports instead of a socket of our own, when it gave
    // this worker some. A rung that also listens in TCP goes there when the
    // server listens for it and can hand this worker what it takes; otherwise
    // it keeps its own socket, which is what its listener sits on. The -udp
    // rung of a browser on the Internet offers that TCP as well
    // (RelayStart.h, sharedTcpFor), and never on its own socket.
    bool muxed = false;
    const mw::relaystart::SharedTcp sharedTcp = mw::relaystart::sharedTcpFor(
        m_ForceIceTcp, isInternet, lanOnly, m_IceTcpPassive, mw::icemuxclient::tcpAvailable());
    const bool muxTcp = sharedTcp.tcp;
    if ((!m_ForceIceTcp || muxTcp) && mw::icemuxclient::available()) {
        if (auto shared = mw::icemuxclient::openAgent(muxTcp)) {
            if (muxTcp && !m_ForceIceTcp) {
                config.enableIceTcp = true;
                config.enableIceTcpPassive = true;
                qInfo() << "[SignalingServer] UDP rung: passive TCP on the shared ports too;"
                        << "a UDP pair goes ahead of a TCP one";
            }
            config.iceSharedSockets = std::move(*shared);
            // The shared ports route by the credentials openAgent() drew and
            // told the server: those are the agent's, given once
            config.iceUfrag.reset();
            config.icePwd.reset();
            muxed = true;
            qInfo() << "[SignalingServer] ICE on the server's shared"
                    << (muxTcp ? "UDP and TCP" : "UDP")
                    << "port(s): the media port named above is not bound";
        }
    }
    if (m_DebugIceDropUdp)
        qWarning() << "[SignalingServer] DEBUG debug_ice_drop_udp is ON: every UDP candidate is"
                   << "dropped, ours and the browser's — only passive ICE-TCP can connect";

    // On the shared ports, the holes are the server's: the relay announces
    // each shared port the router forwards at the public address, on its own
    // number, with the rules of a stream's own hole below (no internal
    // address to a public peer, the LAN candidate to a peer of our network).
    // None forwarded: the candidates go out as they are, as without a hole.
    // The router behind another one forwards them at its private outside
    // address: copies there too, for a browser behind that same outer router
    // only (RelayBase::setOuterLanCopies).
    m_Relay->setOuterLanCopies({}, {}, {}, {});
    if (muxed) {
        const mw::icemuxclient::Public forwarded = mw::icemuxclient::publicPorts();
        const bool any = !forwarded.ip.empty() && !forwarded.ports.empty();
        if (any)
            m_Relay->setSharedPublicPorts(forwarded.ip, forwarded.ports, forwarded.tcpPorts,
                                          sharedTcp.tcp443 ? forwarded.tcp443 : uint16_t{0});
        const mw::icemuxclient::OuterLan outer = mw::icemuxclient::outerLan();
        if (!any && !outer.ip.empty())
            m_Relay->setOuterLanCopies(outer.ip, outer.house, outer.ports, outer.tcpPorts);
        m_Relay->setForceHostCandidatePublic(any);
        m_Relay->setSuppressIPv6Candidates(any);
        m_Relay->setEmitLanHostCandidate(any && clientIsLocal);
    }

    // With a router hole, tell the relay to rewrite host candidates with the
    // public IP and EXTERNAL port so the browser sees a "host" candidate at
    // PUBLIC_IP:<external> instead of 192.168.x.x:48010. The two ports differ
    // when a neighbour on the LAN holds this slot's own number.
    // (Not on the shared ports: the hole is this slot's own port, which the
    // agent does not bind there.)
    if (mapped && !muxed) {
        m_Relay->setPublicAddress(m_UpnpPublicIP.toStdString(), m_UpnpExternalPort);
        m_Relay->setForceHostCandidatePublic(true);
        // Withhold non-global IPv6 candidates (ULA / mesh VPN / link-local) —
        // same no-leak rule as the private IPv4 host candidate. A global IPv6
        // address is still advertised: it costs nothing to offer and spares a
        // same-LAN peer the router hairpin. See RelayBase::emitLocalCandidate().
        m_Relay->setSuppressIPv6Candidates(true);
        // For a same-LAN client (incl. one on the public URL, hairpinned), also
        // let the relay advertise the private host candidate for a direct path
        // (routers rarely hairpin UDP). Never for internet clients — no LAN leak.
        m_Relay->setEmitLanHostCandidate(clientIsLocal);
        qInfo() << "[SignalingServer] UPnP: relaying host candidate as" << m_UpnpPublicIP << ":"
                << m_UpnpExternalPort;
    }

    // Prepare the PeerConnection + DataChannels
    // This will trigger signalingSdpReady with the SDP offer to send to browser
    QString why;
    if (!mw::relaystart::prepareCaught([&]() { m_Relay->prepare(config, isInternet); }, why)) {
        // The port can still go between the check above and the bind. Ending the
        // session lets the chain try the next transport, as an ICE timeout does.
        qCritical().noquote() << "[SignalingServer] The connection could not start:" << why;
        if (m_WsClient && m_WsClient->isValid()) {
            m_WsClient->close(QWebSocketProtocol::CloseCodeBadOperation,
                              QStringLiteral("connection could not start"));
        }
        emit sessionEnded();
        return;
    }

    // The connections the server takes for this agent reach it through its
    // PeerConnection, which exists from here on
    if (muxed && muxTcp) {
        const std::weak_ptr<rtc::PeerConnection> agent = m_Relay->peerConnection();
        mw::icemuxclient::setAgentOffer([agent](uintptr_t socket, const char* frame, size_t size) {
            const auto pc = agent.lock();
            return pc && pc->offerIceTcp(socket, frame, size);
        });
    }

    qInfo() << "[SignalingServer] Client connected, waiting for SDP offer from libdatachannel";
    emit clientConnected();
}

// --- WS text message received (SDP answer or ICE candidate from browser) ---

void SignalingServer::onWsTextMessage(const QString& message)
{
    QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8());
    if (!doc.isObject()) {
        qWarning() << "[SignalingServer] Invalid JSON:" << message.left(100);
        return;
    }

    QJsonObject msg = doc.object();
    QString type = msg["type"].toString();

    // In WS fallback mode, text messages from the browser carry input commands
    // (keydown, mousemove, etc.) instead of signaling (sdp, ice).
    if (m_WsFallbackActive) {
        handleWsFallbackInput(message);
        return;
    }

    static int msgCount = 0;
    msgCount++;
    if (msgCount <= 3) {
        qInfo() << "[SignalingServer] WS msg #" << msgCount << "type=" << type;
    }

    if (type == "hello") {
        // MW-BIND-v1 step 0: the browser announces which key it will sign with
        // and the nonce our signature must cover.
        if (m_HelloReceived) {
            abortSignaling(QStringLiteral("a second hello on the same connection"));
            return;
        }

        const QString claimedKeyId = msg["key_id"].toString();
        const QString expectedKeyId = PairingCrypto::keyId(m_BrowserSpki);
        const auto refusal =
            mw::bind::forHello(!m_BrowserSpki.isEmpty(), claimedKeyId, expectedKeyId);
        if (refusal == mw::bind::Refusal::NoKey) {
            // The browser could not read its own pairing key, and says so
            // rather than staying silent. Refused at once instead of after the
            // hello timeout; why is one word of a fixed list, never the text
            // that came.
            abortSignaling(QStringLiteral("the browser cannot read its pairing key (%1)")
                               .arg(mw::bind::helloWhy(msg["why"].toString())),
                           refusal);
            return;
        }
        if (refusal == mw::bind::Refusal::OtherKey) {
            // The browser is offering to sign with a key this session is not
            // paired with. Refusing here rather than at the answer keeps the
            // failure legible instead of surfacing as a bad signature.
            abortSignaling(QStringLiteral("hello announced key %1, session is paired with %2")
                               .arg(claimedKeyId.left(12), expectedKeyId.left(12)),
                           refusal);
            return;
        }

        m_NonceBrowser = QByteArray::fromBase64(msg["nonce"].toString().toUtf8());
        if (!m_BrowserSpki.isEmpty() && m_NonceBrowser.size() < PairingCrypto::MIN_NONCE_BYTES) {
            abortSignaling(QStringLiteral("hello nonce is too short to be single-use"));
            return;
        }

        m_HelloReceived = true;
        qInfo() << "[SignalingServer] MW-BIND-v1 hello accepted, key=" << claimedKeyId.left(12);

        // The offer may already be waiting on this.
        sendSignedOffer();
        return;
    }

    if (type == "sdp") {
        QString sdp = msg["sdp"].toString();
        qInfo() << "[SignalingServer] Received SDP answer, length=" << sdp.size();

        // MW-BIND-v1 step 4 — verify BEFORE the answer reaches the
        // PeerConnection. Everything below fails closed: a missing signature is
        // a failure, never a skip.
        //
        // The one case that skips verification is a session with no paired key
        // at all, which happens only for a browser paired before this mechanism
        // shipped. That is server-side state an attacker cannot influence — they
        // cannot make us forget a key — so it is not a downgrade path. It also
        // costs them nothing to exploit, since holding such a session's cookie
        // already grants a stream.
        if (!m_BrowserSpki.isEmpty()) {
            const QString remoteFingerprint = SdpFingerprint::extract(sdp);
            if (remoteFingerprint.isEmpty()) {
                abortSignaling(
                    QStringLiteral("the SDP answer does not commit to one sha-256 fingerprint"),
                    mw::bind::Refusal::BadSig);
                return;
            }

            const QByteArray sig = QByteArray::fromBase64(msg["sig"].toString().toUtf8());
            if (sig.isEmpty()) {
                abortSignaling(QStringLiteral("the SDP answer carries no signature"),
                               mw::bind::Refusal::BadSig);
                return;
            }

            const QByteArray signed_ = PairingCrypto::browserDigestInput(
                m_HostId, m_NonceHost, m_LocalFingerprint, remoteFingerprint);
            if (!PairingCrypto::verify(m_BrowserSpki, signed_, sig)) {
                abortSignaling(QStringLiteral("the SDP answer's signature does not verify"),
                               mw::bind::Refusal::BadSig);
                return;
            }

            qInfo() << "[SignalingServer] MW-BIND-v1: answer fingerprint verified";
        }

        // Feed the answer into libdatachannel PeerConnection
        const std::string answer =
            m_DebugIceDropUdp ? mw::ice::stripUdpCandidates(sdp.toStdString()) : sdp.toStdString();
        if (!m_Relay->setRemoteDescription(answer)) {
            qWarning() << "[SignalingServer] Failed to set remote SDP description";
        } else {
            m_SignalingComplete = true;
            qInfo() << "[SignalingServer] SDP answer set successfully";
            // The candidates the answer carries, if any, are the browser's
            // too (RelayBase::noteRemoteCandidate)
            size_t from = 0;
            while (from < answer.size()) {
                size_t end = answer.find('\n', from);
                if (end == std::string::npos) end = answer.size();
                if (answer.compare(from, 12, "a=candidate:") == 0)
                    m_Relay->noteRemoteCandidate(answer.substr(from, end - from),
                                                 "[SignalingServer]");
                from = end + 1;
            }
        }
    } else if (type == "ice") {
        QString candidate = msg["candidate"].toString();
        QString mid = msg["mid"].toString();
        // Print what the browser actually offered, not just how many. When a
        // handshake dies on the ICE deadline this is the only record of the
        // peer's side of the pairing: a phone that offered nothing but IPv6, or
        // nothing but a host address behind carrier NAT, explains the timeout
        // that the host's own candidate list never can.
        qInfo() << "[SignalingServer] Received ICE candidate, mid=" << mid << ":"
                << candidate.left(120);
        if (m_DebugIceDropUdp && mw::ice::isUdpCandidate(candidate.toStdString())) {
            qInfo() << "[SignalingServer] DEBUG remote UDP candidate dropped";
            return;
        }

        m_Relay->addRemoteCandidate(candidate.toStdString(), mid.toStdString());
        // A browser behind the same outer router shows it here
        m_Relay->noteRemoteCandidate(candidate.toStdString(), "[SignalingServer]");
    } else if (type == "fallback-ws-request") {
        if (m_WsFallbackActive) {
            qWarning()
                << "[SignalingServer] Fallback WS already active, ignoring duplicate request";
            return;
        }
        if (!m_AllowWsFallback) {
            qWarning() << "[SignalingServer] Auto mode: ignoring browser fallback-ws-request,"
                       << "letting auto chain decide next transport";
            return;
        }
        // A paired browser has signed its answer by the time its ICE can fail.
        if (!m_BrowserSpki.isEmpty() && !m_SignalingComplete) {
            qWarning() << "[SignalingServer] Ignoring fallback-ws-request before a verified answer";
            return;
        }
        qWarning() << "[SignalingServer] Browser requested WS fallback (ICE disconnected/failed "
                      "before connected)";
        // The browser detected ICE failure before ever reaching "connected"
        // (UDP blocked by corporate firewall). Transition to WS fallback
        // immediately — don't wait for the libdatachannel ICE timeout.
        startWsFallback();
    } else {
        qWarning() << "[SignalingServer] Unknown message type:" << type;
    }
}

void SignalingServer::onWsDisconnected()
{
    QString closeReasonStr;
    QWebSocketProtocol::CloseCode closeCode = QWebSocketProtocol::CloseCodeNormal;
    if (m_WsClient) {
        closeCode = m_WsClient->closeCode();
        closeReasonStr = m_WsClient->closeReason();
        qInfo() << "[SignalingServer::onWsDisconnected] WS closed: code="
                << static_cast<int>(closeCode) << "reason=" << closeReasonStr
                << "error=" << m_WsClient->errorString();
    }

    qInfo() << "[SignalingServer::onWsDisconnected] ENTER, m_Running=" << m_Running
            << "m_Stopping=" << m_Stopping << "m_SignalingComplete=" << m_SignalingComplete
            << "m_DataChannelsOpen=" << m_DataChannelsOpen;

    if (m_WsClient) {
        m_WsClient->deleteLater();
        m_WsClient = nullptr;
    }

    bool wasComplete = m_SignalingComplete;
    m_SignalingComplete = false;

    qInfo() << "[SignalingServer::onWsDisconnected] Emitting clientDisconnected";
    emit clientDisconnected();

    // Only emit sessionEnded if signaling was NOT yet complete AND
    // DataChannels were NOT yet open.  Once the SDP answer has been
    // received (m_SignalingComplete) OR the DataChannels are established
    // (m_DataChannelsOpen), the signaling WS is no longer needed — the
    // browser intentionally closes it after all 3 DataChannels are open.
    // Emitting sessionEnded in that case would terminate the streaming
    // session prematurely.
    bool dcReady = wasComplete || m_DataChannelsOpen;
    if (m_Stopping.load()) {
        qInfo() << "[SignalingServer::onWsDisconnected] Stopping — the session is already ending";
    } else if (!dcReady) {
        qInfo() << "[SignalingServer::onWsDisconnected] Signaling NOT complete & DCs NOT open — "
                   "emitting sessionEnded";
        emit sessionEnded();
    } else {
        qInfo() << "[SignalingServer::onWsDisconnected] Signaling complete or DCs open — NOT "
                   "emitting sessionEnded (expected WS close)";
    }

    qInfo() << "[SignalingServer::onWsDisconnected] EXIT";
}

// ── WS Fallback — ICE timeout → WebSocket data transport ──────────────────────

void SignalingServer::onRelayIceTimedOut()
{
    if (m_Stopping.load() || m_WsFallbackActive) {
        qInfo() << "[SignalingServer] onRelayIceTimedOut ignored: stopping=" << m_Stopping.load()
                << "fallbackActive=" << m_WsFallbackActive;
        return;
    }

    // This rung's agent is over, whatever comes next (the next rung, or the
    // WebSocket fallback): on the shared ports, its TCP window shuts now
    // rather than when the session ends.
    mw::icemuxclient::closeAgent();

    // The one cause of a LAN ICE timeout this machine can name. Signaling
    // worked, so the browser reached our TCP port; what did not arrive is its
    // UDP connectivity checks, and a port-based firewall is the usual reason.
    const QString firewall = hostFirewallName();
    if (!firewall.isEmpty())
        qWarning().noquote() << "[SignalingServer]" << firewall
                             << "is active on this host: it must let" << mediaBlockText(m_MediaPort)
                             << "through (the packages open it), or no stream reaches this "
                                "machine over UDP";

    if (!m_AllowWsFallback) {
        // Auto mode: WS fallback is disabled so the auto fallback chain
        // can try the next transport. sessionEnded() triggers relay tracking
        // which calls tryNext().
        qWarning() << "[SignalingServer] ICE timeout — WS fallback disabled (auto mode),"
                   << "emitting sessionEnded for fallback chain";
        emit sessionEnded();
        return;
    }

    qWarning() << "[SignalingServer] ICE timeout — starting WebSocket fallback";
    startWsFallback();
}

void SignalingServer::startWsFallback()
{
    if (m_PlainHttp) {
        qWarning() << "[SignalingServer] plain HTTP: no WebSocket fallback, the session ends";
        emit sessionEnded();
        return;
    }
    if (!m_WsClient || !m_WsClient->isValid() || !m_Shim) {
        qWarning() << "[SignalingServer] Cannot start WS fallback:"
                   << "WS client valid=" << (m_WsClient && m_WsClient->isValid())
                   << "Shim set=" << (m_Shim != nullptr);
        // If we can't fallback, end the session
        emit sessionEnded();
        return;
    }

    qInfo() << "[SignalingServer] === STARTING WS FALLBACK ===";
    qInfo() << "[SignalingServer] ICE failed — routing video/audio over signaling WebSocket";

    m_WsFallbackActive = true;

    // Step 1: Save any buffered keyframe BEFORE stopping the relay.
    // DataChannelRelay buffers the initial IDR from Sunshine (arrives before
    // DataChannels open). When stop() is called, the buffer is cleared. If we
    // don't save it here, the fallback WS starts with delta frames and the
    // browser's VideoDecoder can never configure → permanent black screen.
    QByteArray savedKeyframe;
    if (auto* dcRelay = qobject_cast<DataChannelRelay*>(m_Relay)) {
        savedKeyframe = dcRelay->takeBufferedKeyframe();
        if (!savedKeyframe.isEmpty()) {
            qInfo() << "[SignalingServer] Saved buffered keyframe for WS fallback, size="
                    << savedKeyframe.size();
        }
    }

    // Step 2: Stop the DataChannelRelay (sets m_Stopping, its signal handlers
    // become no-ops but remain connected to avoid Qt disconnect issues).
    m_Relay->stop();

    // Step 3: Connect the media engine's video/audio signals to WS forwarding slots.
    // These fire in ADDITION to DataChannelRelay's slots (which are no-ops now).
    if (!m_ShimConnected) {
        connect(m_Shim, &IMediaEngine::videoFrameReady, this, &SignalingServer::forwardVideoViaWs);
        connect(m_Shim, &IMediaEngine::audioSampleReady, this, &SignalingServer::forwardAudioViaWs);
        m_ShimConnected = true;
    }

    // Step 4: If we saved a buffered keyframe, send it as the first WS frame
    // immediately (before any delta frames from the shim). This guarantees the
    // browser's NAL parser extracts SPS/PPS and VideoDecoder configures on the
    // very first frame, even if the shim is currently in a delta-only window.
    if (!savedKeyframe.isEmpty()) {
        qInfo() << "[SignalingServer] Sending saved keyframe as first WS fallback frame";
        forwardVideoViaWs(savedKeyframe, 1, 0); // frameType=1 = keyframe
    }

    // Step 5: Send fallback notification to browser — tells the frontend to
    // repurpose this WS for data transport (binary frames arrive immediately).
    QJsonObject fallbackMsg;
    fallbackMsg["type"] = "fallback-ws";
    QJsonDocument doc(fallbackMsg);
    m_WsClient->sendTextMessage(QString::fromUtf8(doc.toJson(QJsonDocument::Compact)));
    qInfo() << "[SignalingServer] Sent fallback-ws notification to browser";

    // Step 6: Emit dataChannelsOpen — signals StreamView that the transport
    // is ready (same as when WebRTC DataChannels open normally).
    // This triggers the browser to start rendering.
    onDataChannelsOpen();

    qInfo() << "[SignalingServer] === WS FALLBACK ACTIVE ===";
    qInfo() << "[SignalingServer] Video frames and audio samples will now be"
            << "sent as binary WebSocket messages";
}

// ── WS Fallback: fragment video/audio and send as binary WS frames ────────────
//
// Uses the same fragmentation format as DataChannelRelay (17-byte header + payload),
// with an additional 1-byte channel prefix:
//   [channel:1][frag_header:17][payload...]
//
// Channel byte: 0x01 = video, 0x02 = audio
//
// The frontend strips the channel byte and dispatches to the existing
// _onVideoChunk / _onAudioChunk reassembly logic (unchanged format).
//
// We don't use backpressure here — WebSocket over TCP handles buffering
// transparently (unlike SCTP DataChannels with limited send buffers).

static constexpr int kFallbackFragHeaderSize = 17;
static constexpr int kFallbackMaxPayloadSize = 14000;
static constexpr std::byte kChannelVideo{0x01};
static constexpr std::byte kChannelAudio{0x02};

void SignalingServer::forwardVideoViaWs(const QByteArray& data, int frameType, int)
{
    if (m_Stopping.load() || !m_WsFallbackActive || !m_WsClient || !m_WsClient->isValid()) return;
    if (data.isEmpty()) return;

    static int fallbackFrameCount = 0;
    fallbackFrameCount++;

    int totalSize = data.size();
    int totalChunks = (totalSize + kFallbackMaxPayloadSize - 1) / kFallbackMaxPayloadSize;
    uint32_t backendTs = static_cast<uint32_t>(QDateTime::currentMSecsSinceEpoch() & 0xFFFFFFFF);

    // Generate a monotonic frame ID for this frame (same scheme as DataChannelRelay)
    // Use a static counter scoped to this function
    static uint32_t wsFrameId = 0;
    uint32_t frameId = wsFrameId++;

    for (int chunkIdx = 0; chunkIdx < totalChunks; chunkIdx++) {
        int offset = chunkIdx * kFallbackMaxPayloadSize;
        int payloadSize = std::min(kFallbackMaxPayloadSize, totalSize - offset);

        // Total message: 1 (channel) + 17 (frag header) + payload
        QByteArray msg(1 + kFallbackFragHeaderSize + payloadSize, Qt::Uninitialized);

        // Channel byte (1 byte)
        msg[0] = static_cast<char>(kChannelVideo);

        // Frame ID (4 bytes, big endian)
        msg[1] = static_cast<char>((frameId >> 24) & 0xFF);
        msg[2] = static_cast<char>((frameId >> 16) & 0xFF);
        msg[3] = static_cast<char>((frameId >> 8) & 0xFF);
        msg[4] = static_cast<char>(frameId & 0xFF);

        // Chunk index (2 bytes, big endian)
        uint16_t chunkIdx16 = static_cast<uint16_t>(chunkIdx);
        msg[5] = static_cast<char>((chunkIdx16 >> 8) & 0xFF);
        msg[6] = static_cast<char>(chunkIdx16 & 0xFF);

        // Total chunks (2 bytes, big endian)
        uint16_t totalChunks16 = static_cast<uint16_t>(totalChunks);
        msg[7] = static_cast<char>((totalChunks16 >> 8) & 0xFF);
        msg[8] = static_cast<char>(totalChunks16 & 0xFF);

        // Is keyframe (1 byte)
        bool isKeyframe = (frameType == 1);
        msg[9] = static_cast<char>(isKeyframe ? 0x01 : 0x00);

        // Payload size (4 bytes, big endian)
        uint32_t payloadSize32 = static_cast<uint32_t>(payloadSize);
        msg[10] = static_cast<char>((payloadSize32 >> 24) & 0xFF);
        msg[11] = static_cast<char>((payloadSize32 >> 16) & 0xFF);
        msg[12] = static_cast<char>((payloadSize32 >> 8) & 0xFF);
        msg[13] = static_cast<char>(payloadSize32 & 0xFF);

        // Backend timestamp (4 bytes, big endian)
        msg[14] = static_cast<char>((backendTs >> 24) & 0xFF);
        msg[15] = static_cast<char>((backendTs >> 16) & 0xFF);
        msg[16] = static_cast<char>((backendTs >> 8) & 0xFF);
        msg[17] = static_cast<char>(backendTs & 0xFF);

        // Payload
        if (payloadSize > 0) {
            memcpy(msg.data() + 1 + kFallbackFragHeaderSize, data.constData() + offset,
                   static_cast<size_t>(payloadSize));
        }

        try {
            m_WsClient->sendBinaryMessage(msg);
        } catch (const std::exception& e) {
            qWarning() << "[SignalingServer] WS fallback send error:" << e.what();
            return;
        }
    }

    if (fallbackFrameCount <= 3 || fallbackFrameCount % 300 == 0) {
        qInfo() << "[SignalingServer] Fallback video frame #" << fallbackFrameCount
                << "size=" << totalSize << "chunks=" << totalChunks
                << "keyframe=" << (frameType == 1);
    }
}

void SignalingServer::forwardAudioViaWs(const QByteArray& data)
{
    if (m_Stopping.load() || !m_WsFallbackActive || !m_WsClient || !m_WsClient->isValid()) return;
    if (data.isEmpty()) return;

    static int fallbackAudioCount = 0;
    fallbackAudioCount++;

    int totalSize = data.size();
    int totalChunks = (totalSize + kFallbackMaxPayloadSize - 1) / kFallbackMaxPayloadSize;
    uint32_t backendTs = static_cast<uint32_t>(QDateTime::currentMSecsSinceEpoch() & 0xFFFFFFFF);

    static uint32_t wsFrameId = 0;
    uint32_t frameId = wsFrameId++;

    for (int chunkIdx = 0; chunkIdx < totalChunks; chunkIdx++) {
        int offset = chunkIdx * kFallbackMaxPayloadSize;
        int payloadSize = std::min(kFallbackMaxPayloadSize, totalSize - offset);

        QByteArray msg(1 + kFallbackFragHeaderSize + payloadSize, Qt::Uninitialized);

        // Channel byte: audio
        msg[0] = static_cast<char>(kChannelAudio);

        // Frame ID (4 bytes, big endian)
        msg[1] = static_cast<char>((frameId >> 24) & 0xFF);
        msg[2] = static_cast<char>((frameId >> 16) & 0xFF);
        msg[3] = static_cast<char>((frameId >> 8) & 0xFF);
        msg[4] = static_cast<char>(frameId & 0xFF);

        // Chunk index (2 bytes, big endian)
        uint16_t chunkIdx16 = static_cast<uint16_t>(chunkIdx);
        msg[5] = static_cast<char>((chunkIdx16 >> 8) & 0xFF);
        msg[6] = static_cast<char>(chunkIdx16 & 0xFF);

        // Total chunks (2 bytes, big endian)
        uint16_t totalChunks16 = static_cast<uint16_t>(totalChunks);
        msg[7] = static_cast<char>((totalChunks16 >> 8) & 0xFF);
        msg[8] = static_cast<char>(totalChunks16 & 0xFF);

        // Is keyframe: always 0 for audio
        msg[9] = static_cast<char>(0x00);

        // Payload size (4 bytes, big endian)
        uint32_t payloadSize32 = static_cast<uint32_t>(payloadSize);
        msg[10] = static_cast<char>((payloadSize32 >> 24) & 0xFF);
        msg[11] = static_cast<char>((payloadSize32 >> 16) & 0xFF);
        msg[12] = static_cast<char>((payloadSize32 >> 8) & 0xFF);
        msg[13] = static_cast<char>(payloadSize32 & 0xFF);

        // Backend timestamp (4 bytes, big endian)
        msg[14] = static_cast<char>((backendTs >> 24) & 0xFF);
        msg[15] = static_cast<char>((backendTs >> 16) & 0xFF);
        msg[16] = static_cast<char>((backendTs >> 8) & 0xFF);
        msg[17] = static_cast<char>(backendTs & 0xFF);

        // Payload
        if (payloadSize > 0) {
            memcpy(msg.data() + 1 + kFallbackFragHeaderSize, data.constData() + offset,
                   static_cast<size_t>(payloadSize));
        }

        try {
            m_WsClient->sendBinaryMessage(msg);
        } catch (const std::exception& e) {
            qWarning() << "[SignalingServer] WS fallback audio send error:" << e.what();
            return;
        }
    }

    if (fallbackAudioCount <= 3) {
        qInfo() << "[SignalingServer] Fallback audio #" << fallbackAudioCount
                << "size=" << totalSize << "chunks=" << totalChunks;
    }
}

void SignalingServer::handleWsFallbackInput(const QString& message)
{
    // A TV on plain HTTP sends input on its stream's data channel and nowhere
    // else (setPlainHttp).
    if (m_Stopping.load() || !m_Shim || m_PlainHttp) return;

    QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8());
    if (!doc.isObject()) {
        qWarning() << "[SignalingServer] Fallback input: invalid JSON";
        return;
    }

    QJsonObject msg = doc.object();
    QString type = msg["type"].toString();

    // The fallback path bypasses the relay's own switch, so it has to apply the
    // same policy — read from the relay so the two can never drift apart.
    if (m_Relay && !InputMsg::allowed(type, m_Relay->inputPolicy())) return;
    // Somebody using the stream, for the idle timeout (InputActivity).
    InputActivity::noteIfActivity(type);

    // A page coming back in another codec says which: the relay's one line in
    // the log, and nothing else done with it.
    if (type == QLatin1String("codec_fallback")) {
        if (m_Relay) {
            if (const auto line = m_Relay->codecFallbackLog().take(msg))
                qInfo().noquote() << "[SignalingServer] Page codec fallback:" << *line;
        }
        return;
    }

    // Same input handling as DataChannelRelay::onInputMessage
    if (type == "keydown" || type == "keyup") {
        bool down = (type == "keydown");
        // The shared codec, like the other three transports: this copy used to
        // reimplement the international-key rules by hand and would have missed
        // the client's keyboard layout entirely.
        InputMsg::sendKey(*m_Shim, msg, down, /*withHold=*/false);
    } else if (type == "mousemove") {
        short dx = static_cast<short>(msg["dx"].toInt(0));
        short dy = static_cast<short>(msg["dy"].toInt(0));
        m_Shim->sendMouseMove(dx, dy);
    } else if (type == "mousedown" || type == "mouseup") {
        bool down = (type == "mousedown");
        int button = msg["button"].toInt(1);
        m_Shim->sendMouseButton(down, button);
    } else if (type == "mousewheel") {
        short delta = static_cast<short>(msg["delta"].toInt(0));
        m_Shim->sendMouseScroll(delta);
    } else if (type == "mousehwheel") {
        short delta = static_cast<short>(msg["delta"].toInt(0));
        m_Shim->sendMouseHScroll(delta);
    } else if (type == "locksync") {
        // Align the host's toggle locks (Num/Caps/Scroll) with the client's,
        // sent once per session on the browser's first real keyboard event.
        m_Shim->syncLockKeys(msg["numLock"].toBool(false), msg["capsLock"].toBool(false),
                             msg["scrollLock"].toBool(false));
    } else if (type == "requestidr") {
        qInfo() << "[SignalingServer] Fallback input: requesting IDR frame";
        m_Shim->requestIdrFrame();
    } else {
        static int unknownInputCount = 0;
        if (++unknownInputCount <= 5) {
            qWarning() << "[SignalingServer] Fallback input: unknown type:" << type;
        }
    }
}

// --- DataChannelRelay signals forwarded to WS client ---

// ── MW-BIND-v1 ─────────────────────────────────────────────────────────────────
// docs/design/pairing-signature.md. Two signatures, each verifiable before its
// recipient creates any DTLS state, so that an introduction server relaying this
// exchange cannot swap the fingerprints and end up in the middle of a session
// that carries keyboard and mouse input.

void SignalingServer::setPairingIdentity(const QString& hostId, const QByteArray& hostKeyPem,
                                         const QByteArray& browserSpki)
{
    m_HostId = hostId;
    m_HostKeyPem = hostKeyPem;
    m_BrowserSpki = browserSpki;
}

void SignalingServer::abortSignaling(const QString& reason, mw::bind::Refusal refusal)
{
    qCritical() << "[SignalingServer] MW-BIND-v1 refused the connection:" << reason;

    // Close before anything reaches the PeerConnection. The whole point of
    // verifying ahead of setRemoteDescription is that on this path no DTLS
    // state was ever created, so there is nothing to tear down.
    if (m_WsClient && m_WsClient->isValid()) {
        // Said first, on the same socket, so the page ends its launch with the
        // right words instead of reading the close as a dropped connection and
        // trying its next transport. Only for a session with a key.
        const QJsonObject said = mw::bind::message(!m_BrowserSpki.isEmpty(), refusal);
        if (!said.isEmpty())
            m_WsClient->sendTextMessage(
                QString::fromUtf8(QJsonDocument(said).toJson(QJsonDocument::Compact)));
        m_WsClient->close(QWebSocketProtocol::CloseCodePolicyViolated,
                          QStringLiteral("pairing verification failed"));
    }
    emit sessionEnded();
}

void SignalingServer::sendSignedOffer()
{
    if (m_PendingOffer.empty()) return;
    if (!m_WsClient || !m_WsClient->isValid()) {
        qWarning() << "[SignalingServer] No WS client to send SDP offer";
        return;
    }

    QJsonObject msg;
    msg["type"] = "sdp";
    msg["sdp"] = QString::fromStdString(m_PendingOffer);

    if (!m_BrowserSpki.isEmpty()) {
        m_NonceHost = PairingCrypto::generateNonce();
        if (m_NonceHost.isEmpty()) {
            abortSignaling(QStringLiteral("no secure random available for the host nonce"));
            return;
        }

        const QByteArray toSign = PairingCrypto::hostDigestInput(
            m_HostId, PairingCrypto::keyId(m_BrowserSpki), m_NonceBrowser, m_LocalFingerprint);
        const QByteArray sig = PairingCrypto::sign(m_HostKeyPem, toSign);
        if (sig.isEmpty()) {
            // Sending the offer unsigned would train the browser to accept
            // unsigned offers, which is exactly the downgrade this protocol
            // exists to prevent. Fail instead.
            abortSignaling(QStringLiteral("could not sign the SDP offer with the host key"));
            return;
        }

        msg["protocol"] = QString::fromLatin1(PairingCrypto::PROTOCOL);
        msg["host_id"] = m_HostId;
        msg["nonce"] = QString::fromLatin1(m_NonceHost.toBase64());
        msg["sig"] = QString::fromLatin1(sig.toBase64());
    }

    qInfo() << "[SignalingServer] Forwarding SDP offer to browser, length=" << m_PendingOffer.size()
            << "signed=" << !m_BrowserSpki.isEmpty();

    QJsonDocument doc(msg);
    m_WsClient->sendTextMessage(QString::fromUtf8(doc.toJson(QJsonDocument::Compact)));
    m_PendingOffer.clear();

    // Now the candidates that were gathered behind it. ICE gathering does not
    // wait for the MW-BIND hello, so on a fast link every host candidate is
    // ready before the offer is allowed out.
    if (!m_PendingCandidates.empty()) {
        qInfo() << "[SignalingServer] Flushing" << m_PendingCandidates.size()
                << "ICE candidate(s) held behind the offer";
        auto held = std::move(m_PendingCandidates);
        m_PendingCandidates.clear();
        for (const auto& [candidate, mid] : held)
            sendIceCandidate(candidate, mid);
    }
}

void SignalingServer::onLocalSdp(const std::string& sdp)
{
    m_PendingOffer = m_DebugIceDropUdp ? mw::ice::stripUdpCandidates(sdp) : sdp;

    // Extract our own fingerprint from the offer we are about to make. Both
    // signatures cover it, so an SDP we cannot read a single sha-256 fingerprint
    // out of is one we must not send.
    m_LocalFingerprint = SdpFingerprint::extract(QString::fromStdString(sdp));
    if (!m_BrowserSpki.isEmpty() && m_LocalFingerprint.isEmpty()) {
        abortSignaling(QStringLiteral("our own SDP offer carries no single sha-256 fingerprint"));
        return;
    }

    // The host's signature covers the browser's nonce, so the offer waits for
    // the hello that carries it. This is the ordering that lets the browser
    // verify us *before* it touches setRemoteDescription — see §4 of the design.
    // Without a paired key there is nothing to sign and nothing to wait for.
    if (!m_BrowserSpki.isEmpty() && !m_HelloReceived) {
        qInfo() << "[SignalingServer] Holding the SDP offer until the browser's hello arrives";
        // Never hold forever. A browser paired with this session is running a
        // frontend that speaks MW-BIND-v1, so the hello should be immediate; if
        // it is not — a page cached from before the upgrade, say — fail with a
        // message instead of leaving the user watching a spinner.
        QTimer::singleShot(kHelloTimeoutMs, this, [this]() {
            if (m_HelloReceived || m_PendingOffer.empty()) return;
            if (!m_WsClient || !m_WsClient->isValid()) return;
            abortSignaling(
                QStringLiteral(
                    "the browser never announced its pairing key — reload the page to update it"),
                mw::bind::Refusal::NoHello);
        });
        return;
    }

    sendSignedOffer();
}

void SignalingServer::onLocalIceCandidate(const std::string& candidate, const std::string& mid)
{
    if (!m_WsClient || !m_WsClient->isValid()) return;
    if (m_DebugIceDropUdp && mw::ice::isUdpCandidate(candidate)) {
        qInfo() << "[SignalingServer] DEBUG local UDP candidate dropped:"
                << QString::fromStdString(candidate);
        return;
    }

    // Logged like the browser's: when ICE fails, the port on each side is what
    // tells a host firewall from an unreachable address.
    qInfo() << "[SignalingServer] Local ICE candidate, mid=" << QString::fromStdString(mid) << ":"
            << QString::fromStdString(candidate);

    // The offer is still waiting for the browser's hello (see onLocalSdp). A
    // candidate sent now reaches a PeerConnection with no remote description,
    // where addIceCandidate() throws and the browser drops it — permanently.
    // That cost every session its host candidates (2026-08-30: five rejected
    // per stream, leaving the browser to rediscover our address peer-reflexively
    // and, on the DataChannel transport, to settle for the router's hairpin).
    if (!m_PendingOffer.empty()) {
        m_PendingCandidates.emplace_back(candidate, mid);
        return;
    }

    sendIceCandidate(candidate, mid);
}

void SignalingServer::sendIceCandidate(const std::string& candidate, const std::string& mid)
{
    if (!m_WsClient || !m_WsClient->isValid()) return;

    QJsonObject msg;
    msg["type"] = "ice";
    msg["candidate"] = QString::fromStdString(candidate);
    msg["mid"] = QString::fromStdString(mid);
    QJsonDocument doc(msg);
    m_WsClient->sendTextMessage(QString::fromUtf8(doc.toJson(QJsonDocument::Compact)));
}

void SignalingServer::onDataChannelsOpen()
{
    qInfo() << "[SignalingServer] DataChannels are open (SCTP established)";
    m_DataChannelsOpen = true;

    // The browser side will close the signaling WS once it detects
    // all DCs are open.  From this point on, WS closure is expected
    // and should NOT trigger sessionEnded.
    //
    // If the browser side never closes the WS (e.g. because its
    // _closeSignalingWs wasn't triggered), the WS stays open and
    // is harmless — it will be cleaned up when the session ends.
}

// --- Private helpers ---

// ── UPnP NAT traversal ─────────────────────────────────────────────────────────

rtc::Configuration SignalingServer::buildIceConfig(bool isInternet, bool mapped, uint16_t mediaPort,
                                                   const QString& stunServerUrl, bool forceIceTcp,
                                                   bool iceTcpPassive)
{
    // What the log lines below name: the port the socket binds, which is the
    // one the router forwards to when there is a mapping.
    const uint16_t upnpMappedPort = mapped ? mediaPort : 0;
    rtc::Configuration config;
    config.iceTransportPolicy = rtc::TransportPolicy::All;
    // The agent's credentials, drawn here for each connection (IceCredentials.h)
    const mw::ice::Credentials credentials = mw::ice::newCredentials();
    config.iceUfrag = credentials.ufrag;
    config.icePwd = credentials.pwd;

    // forceMediaTransport defaults to false (libdatachannel default).
    // When true, it forces DTLS-SRTP (media transport) even for
    // DataChannel-only connections. The browser's answer has no media
    // tracks, so the SRTP-specific DTLS handshake would fail, causing
    // the PeerConnection to transition to "Failed" immediately after
    // ICE connectivity is established.
    //
    // Both relay types work correctly with the default:
    //   - DataChannelRelay: libdatachannel creates DTLS for SCTP automatically
    //   - MediaTrackRelay: the video track triggers SRTP negotiation implicitly
    // config.forceMediaTransport is NOT set here.

    // With a router hole, force libdatachannel to bind to the media port the
    // router forwards to, in ALL modes (not just TCP or WAN). Without this,
    // libdatachannel picks an ephemeral port that the router's mapping cannot
    // reach, and the host candidate rewrite will point to a port nobody is
    // listening on.
    if (mapped) {
        config.portRangeBegin = mediaPort;
        config.portRangeEnd = mediaPort;
    } else if (const uint16_t pinned = freeMediaPort(mediaPort)) {
        // Without a router hole too, pin a port of the media block. An
        // ephemeral port cannot be allowed through a port-based firewall: ufw
        // and firewalld on Linux — which the packages open the block in — and
        // the port rules of --dev test builds on Windows
        // (scripts/dev-firewall-allow.ps1). The installed Windows and macOS
        // rules are program-scoped and take either.
        config.portRangeBegin = pinned;
        config.portRangeEnd = pinned;
        if (pinned == mediaPort)
            qInfo() << "[SignalingServer] Pinned UDP media port" << pinned;
        else
            qWarning() << "[SignalingServer] UDP media port" << mediaPort << "is taken — pinned"
                       << pinned << "from the same block instead";
    } else {
        // The whole block is held: an ephemeral port still works wherever the
        // firewall is program-scoped or off.
        qWarning().noquote() << "[SignalingServer] UDP media ports" << mediaBlockText(mediaPort)
                             << "are all taken — using an ephemeral port, which a "
                                "port-based firewall will block";
    }

    if (forceIceTcp) {
        // TCP mode: enable ICE-TCP candidates so the browser has a TCP
        // fallback path if UDP is blocked by a restrictive firewall.
        // STUN is included to discover srflx addresses as well.
        config.enableIceTcp = true;
        // Our ICE-TCP only dials, and a browser only dials too: without a
        // listener the two never pair, and UDP-blocked means no path at all.
        // The listener shares the media port, whose TCP side the router hole
        // already forwards; the relay rewrites its candidate like the UDP one.
        config.enableIceTcpPassive = iceTcpPassive;
        if (!stunServerUrl.isEmpty()) config.iceServers.emplace_back(stunServerUrl.toStdString());

        qInfo() << "[SignalingServer] ICE config: TCP mode"
                << (iceTcpPassive ? "(listening)" : "(dialling only)")
                << (upnpMappedPort > 0 ? "+ UPnP port=" + QString::number(upnpMappedPort) : "")
                << stunServerUrl;
    } else if (isInternet) {
        // UDP-only mode on WAN: no ICE-TCP. The auto fallback chain will
        // retry with TCP mode (forceIceTcp=true) if UDP-only fails.
        // STUN discovers the public srflx address.
        config.enableIceTcp = false;

        // Empty on a LAN-only instance: host candidates only.
        if (!stunServerUrl.isEmpty()) config.iceServers.emplace_back(stunServerUrl.toStdString());

        if (upnpMappedPort > 0) {
            qInfo() << "[SignalingServer] Internet ICE (UDP-only): UPnP port=" << upnpMappedPort
                    << " + STUN";
        } else {
            qInfo() << "[SignalingServer] Internet ICE (UDP-only): STUN only (no UPnP)";
        }
    } else {
        // LAN: no STUN, no ICE-TCP. Host candidates are sufficient for
        // loopback/LAN connectivity. ICE-TCP is unnecessary and was found
        // to cause PeerConnection failures in some libdatachannel versions.
        config.enableIceTcp = false;
        if (upnpMappedPort > 0) {
            qInfo() << "[SignalingServer] LAN ICE: UPnP port=" << upnpMappedPort
                    << "(no STUN, no ICE-TCP)";
        } else {
            qInfo() << "[SignalingServer] LAN ICE: no STUN, no UPnP, no ICE-TCP";
        }
    }

    return config;
}
