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

#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QSslSocket>
#include <QSslConfiguration>
#include <QNetworkInterface>
#include <QHash>
#include <QList>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <functional>
#include <limits>
#include "common/Types.h"
#include "server/ConnectionGuard.h"
#include "server/CertManager.h"
#include "server/RequestGuard.h"

class RestRouter;
class StaticFileHandler;
class AuthManager;
class QTimer;
namespace mw::localchannel {
struct Request;
struct Reply;
} // namespace mw::localchannel

class HttpServer : public QObject
{
    Q_OBJECT

public:
    explicit HttpServer(quint16 httpPort = 80, quint16 httpsPort = 443, QObject* parent = nullptr);
    ~HttpServer() override;

    /// Start servers. preferredHttpsPort is tried first, then fallback ranges.
    bool start(quint16 preferredHttpsPort = 443);
    void stop();

    RestRouter* router() const { return m_Router; }
    QSslConfiguration sslConfiguration() const { return m_Certs.publicConfig(); }

    /// Port of the local signaling WebSocket server (for WS→proxy routing).
    void setSignalingPort(quint16 port) { m_SignalingPort = port; }

    /// Port of the local stream relay WebSocket server (legacy WSS mode).
    /// The HttpServer proxies wss://host/ws/stream to this local port.
    void setStreamRelayPort(quint16 port) { m_StreamRelayPort = port; }

    /// Port of the local control-channel WebSocket server (single-tab dedup).
    /// The HttpServer proxies wss://host/ws/control to this local port.
    void setControlPort(quint16 port) { m_ControlPort = port; }

    /// Ports for a concurrent stream slot above slot 0: wss://host/wsN →
    /// signaling, wss://host/wsN/stream → relay. Slot 1 is the owner's standby
    /// (seamless quality switching); slots 2 and up belong to invited players.
    void setSlotPorts(int slot, quint16 signalingPort, quint16 streamRelayPort)
    {
        if (slot <= 0) return; // slot 0 uses setSignalingPort/setStreamRelayPort
        m_SlotPorts[slot] = {signalingPort, streamRelayPort};
    }

    /// Decide whether a WebSocket upgrade may reach a player slot's signaling.
    /// Player slots carry no MoonlightWeb session, so the generic cookie check
    /// would refuse every one of them; this hands the question to ShareManager,
    /// which answers from the mw_player cookie bound to that slot's activation.
    /// Slots with no authorizer set stay closed.
    void setPlayerSlotAuthorizer(std::function<bool(const HttpRequest&, int slot)> fn)
    {
        m_PlayerSlotAuth = std::move(fn);
    }

    /// Plain HTTP for the TVs the owner listed (issue #42, server/LanHttp.h):
    /// lan_http_clients as written (AppSettings::lanHttpClients), asked again
    /// at most every two seconds. Null: plain HTTP is for nobody.
    /// The key a stream is told apart by: a TV's mw_lan_http on its plain HTTP
    /// path (HttpRequest::lanHttp), the mw_session cookie everywhere else.
    /// Empty on that path means no key at all, never "this machine": a caller
    /// on it compares a non-empty value or nothing.
    static QString streamTokenFromRequest(const HttpRequest& req);

    /// Plain HTTP: whether a host a route names may be reached — this
    /// machine's own only (LanHttp::hostAllowed, with what the server knows of
    /// the host). Unset: none may.
    void setLanHttpHostCheck(std::function<bool(const QString& hostId)> fn)
    {
        m_LanHttpHostCheck = std::move(fn);
    }

    void setLanHttpClientsProvider(std::function<QStringList()> fn)
    {
        m_LanHttpClients = std::move(fn);
    }

    /// The router's LAN address when UPnP found it, empty otherwise: a proxy
    /// there is never taken for one of the LAN (RequestGuard::
    /// proxiedHttpsFromLan). Called on this server's thread, which must be the
    /// one that writes what it returns. Unset: no exclusion.
    void setGatewayAddressProvider(std::function<QString()> fn)
    {
        m_GatewayAddress = std::move(fn);
    }

    /// Whether the TV holding the mw_lan_http token @p token may open the
    /// stream socket of @p slot: that slot streams for its session. Null:
    /// closed.
    void setLanHttpSlotAuthorizer(std::function<bool(const QString& token, int slot)> fn)
    {
        m_LanHttpSlotAuth = std::move(fn);
    }

    /// The player cookie of the seat the TV with session id @p sessionId
    /// holds on somebody else's stream (LanSeats), empty when it holds none.
    /// Added to that TV's own requests to the player routes, once every cookie
    /// it sent is gone. Null: none ever.
    void setLanHttpSeatCookie(std::function<QString(const QString& sessionId)> fn)
    {
        m_LanHttpSeatCookie = std::move(fn);
    }

    /// Whether @p address is one of lan_http_clients as the server reads it
    /// now: a TV that left the list keeps no seat.
    bool lanHttpListed(const QString& address);

    /// Slots at or above this index belong to players, not to the owner.
    void setFirstPlayerSlot(int slot) { m_FirstPlayerSlot = slot; }

    /// First "extra" slot: an independent OWNER session on a second host, handed
    /// out above the player range. Player-slot auth (the mw_player cookie) applies
    /// only to [firstPlayerSlot, firstExtraSlot); at or above this index the caller
    /// is the owner and is authenticated as such (session / local privilege), not
    /// as a player. Left at INT_MAX when unset so the range stays open-ended.
    void setFirstExtraSlot(int slot) { m_FirstExtraSlot = slot; }

    /// The port the HTTPS server actually bound to (0 if not started).
    quint16 activeHttpsPort() const { return m_ActiveHttpsPort; }

    /// The HTTP redirect server port.
    quint16 httpPort() const { return m_HttpPort; }

    /// The port the plain HTTP server actually listens on (0 if it is not up):
    /// httpPort() keeps the last port tried when every one of them failed.
    quint16 activeHttpPort() const
    {
        return m_HttpServer && m_HttpServer->isListening() ? m_HttpServer->serverPort() : 0;
    }

    /// Reload TLS configuration from cert/ directory.
    /// Called after Let's Encrypt certificate acquisition.
    bool reloadTls();

    /// Change the HTTPS port at runtime. Stops current listeners and
    /// re-binds to the new port. Returns true if the new port binds OK.
    /// All existing connections are closed during the transition.
    bool changeHttpsPort(quint16 newPort);

    /// Add a second HTTPS listener on @p port that serves the same app, without
    /// touching the primary listener. Used for port parity: when the public
    /// domain must be reached on a non-default external port (another instance
    /// owns the default on the router), we listen on that port for the domain
    /// while the primary keeps serving localhost/LAN — so the admin page never
    /// loses the origin it is currently loaded on. Idempotent: returns true when
    /// a listener on @p port is already up. @p port 0 is a no-op (false).
    bool addSecondaryHttpsListener(quint16 port);

    /// Tear down the secondary HTTPS listener, if any.
    void removeSecondaryHttpsListener();

    /// The port of the secondary HTTPS listener (0 when none).
    quint16 secondaryHttpsPort() const { return m_SecondaryHttpsPort; }

    /// Set the cert_pem value from settings (env var name or file path).
    /// When non-empty, loadCert() tries to resolve it before auto-discovering.
    void setCertPem(const QString& value) { m_Certs.setCertPem(value); }

    /// Set the cert_key value from settings (env var name or file path).
    void setCertKey(const QString& value) { m_Certs.setCertKey(value); }

    /// Set the expected CN (Common Name) for certificate matching.
    /// When set, CertManager filters certificates whose CN matches this domain.
    void setDomain(const QString& domain) { m_Certs.setDomain(domain); }

    QString domain() const { return m_Certs.domain(); }

    /// Check whether a client address (from peerAddress()) is localhost
    /// or a loopback address (127.0.0.1, ::1, or any loopback).
    static bool isLocalRequest(const QString& addr);

    /// How a request reached us.
    ///
    /// This distinction is load-bearing, not bookkeeping. The local exemption is
    /// granted on the source address, and everything arriving through the
    /// rendezvous tunnel is handed to us by a component running ON this machine
    /// — so a naive implementation would hand every visitor on the internet the
    /// privileges of the host's own desktop. That is the bug class already
    /// documented above handleWebSocketUpgrade(), and §4.3 of the architecture
    /// answers it with a rule rather than a heuristic: a request that came
    /// through the tunnel never obtains the local exemption, whatever address it
    /// appears to carry.
    ///
    /// The local channel is the third way in, and the opposite case: what
    /// arrives there was asked by a program of this install on this machine
    /// (server/LocalChannel.h), which is a fact about the door and not a guess
    /// from an address. Only the code that reads that channel passes Local;
    /// nothing in a request, on any path, can say so.
    enum class Arrival
    {
        Socket, ///< accepted on one of our listening sockets
        Tunnel, ///< carried in over a rendezvous control tunnel
        Local,  ///< asked over the local channel, by a program of this install
        /// on the plain HTTP port, from a device in lan_http_clients, under this
        /// machine's own name (server/LanHttp.h): a TV, and nothing more
        LanHttp,
    };

    /// Answer @p req and hand the response to @p respond, with no socket in
    /// sight. Runs the same access decision, the same static-file fallback and
    /// the same router as a socket request — deliberately, so the tunnel cannot
    /// drift into a second, less-guarded copy of the pipeline.
    ///
    /// @p req must already carry clientAddress; for a tunnel it is a synthetic
    /// label, since the browser's real address is known to the rendezvous server
    /// and to nobody else.
    void serveRequest(HttpRequest req, Arrival arrival, ResponseCallback respond);

    /// Answer a request asked over the local channel: the one caller of
    /// serveRequest() that passes Arrival::Local. The request is rebuilt from
    /// the channel's own shape, which has no header, and the answer goes back
    /// as a status and a body.
    void serveLocal(const mw::localchannel::Request& request,
                    std::function<void(const mw::localchannel::Reply&)> respond);

    /// Decide whether a WebSocket a tunnel peer asked for may be opened, and to
    /// which local port. Returns 0 and fills @p outError otherwise.
    ///
    /// It lives here, beside the socket path's own gate, so the two cannot drift
    /// — and it applies that gate MINUS every local exemption, for the reason
    /// spelled out on Arrival. In practice that leaves the session cookie and
    /// the player cookie: the same two credentials a remote visitor has always
    /// needed. The Origin check the socket path performs is absent because it
    /// would be theatre here: nothing but the bootstrap's own page holds the
    /// data channel these frames arrive on.
    quint16 authorizeTunnelWebSocket(const HttpRequest& req, QString* outError);

    /// The security headers every answer carries, whichever way it leaves. The
    /// tunnel needs them as much as a socket does: the page it serves IS the
    /// document, so its Content-Security-Policy is the one the browser enforces.
    /// @p hostHeader scopes connect-src to the origin the page was served from.
    static QMap<QString, QString> securityHeaders(const QString& hostHeader);

    /// Who this machine is, for a home-screen shortcut made through the tunnel:
    /// its rendezvous identifier and, for a request from a signed-in session
    /// only, the name its owner reads and the key the shortcut signs in with.
    /// Asked on each request, so a rename or a new identifier needs no restart.
    struct HomeScreenIdentity
    {
        QString hostId;
        QString machineName;
        QString handoffKey;
    };
    void setHomeScreenIdentity(std::function<HomeScreenIdentity(const HttpRequest&)> fn)
    {
        m_HomeScreenIdentity = std::move(fn);
    }

    /// Set the AuthManager for PIN-based authentication of remote requests. A
    /// TV's session that goes takes its WebSocket along (closeLanHttpSocket).
    void setAuthManager(AuthManager* am);
    /// Closes the WebSocket of the TV whose session @p sessionId went: what it
    /// sends there (ICE, input on the WebSocket fallback) is never checked
    /// again once the socket is open (security review, O2). No-op for any other
    /// session, which has no such socket.
    void closeLanHttpSocket(const QString& sessionId);

    /// Whether an address can be the host machine itself, as /api/auth/host-key
    /// judges it (plausiblyHostAddress). Asked for a host session that has yet
    /// to take the key of its rendezvous line: see AuthManager::adoptLineKey.
    void setHostAddressCheck(std::function<bool(const QString& address)> fn)
    {
        m_HostAddressPlausible = std::move(fn);
    }

    /// The answer to POST /api/auth/owner-handoff (server/OwnerHandoff.h),
    /// given the request and whether it came on one of this server's own
    /// sockets. Asked before any other gate of the request: the trade makes
    /// every check it needs itself, and spends its nonce on a refusal, which a
    /// refusal by a gate in front of it would not. Unset: that path is 404.
    void setOwnerHandoffTrade(std::function<HttpResponse(const HttpRequest&, bool direct)> fn)
    {
        m_OwnerHandoffTrade = std::move(fn);
    }
    /// --noadmin: no request is granted admin rights, and the ones that change
    /// what the booth offers are refused (RequestGuard::lockedByNoAdmin).
    void setAdminLocked(bool locked) { m_AdminLocked = locked; }
    bool adminLocked() const { return m_AdminLocked; }
    /// share_in_booth_mode: under --noadmin, the share slots and a guest's PIN
    /// are let through (issue #40).
    void setBoothShare(bool allowed) { m_BoothShare = allowed; }
    /// multi_session_enabled: a device already signed in joins the stream
    /// someone else is watching instead of ending it (issue #68), in admin
    /// mode and under --noadmin alike. Set once, at the start; turned off, the
    /// seats a stream PIN made end with it (the idle sweep in main.cpp).
    void setMultiSession(bool on) { m_MultiSession = on; }
    bool multiSession() const { return m_MultiSession; }
    AuthManager* authManager() const { return m_AuthManager; }

    /// Check whether the request carries a valid session cookie.
    /// Returns true if no AuthManager is set (auth disabled).
    bool isAuthenticated(const HttpRequest& req) const;
    /// A session cookie carried over a tunnel whose browser key is not the one
    /// the session was paired with. The key cannot leave the browser it was
    /// made in (non-extractable), so the cookie was: copied out of the jar it
    /// lives in, and replayed from somewhere else. A session with no key bound
    /// (one older than key binding) is let through as before.
    bool tunnelKeyRefused(const HttpRequest& req) const;

    /// Extract the raw mw_session cookie token from a request ("" if absent).
    static QString sessionTokenFromRequest(const HttpRequest& req);

    /// Extract any cookie by name ("" if absent). Session sharing reads its own
    /// mw_player cookie through this.
    static QString cookieFromRequest(const HttpRequest& req, const QString& name);

    /// Count a failed credential check against @p ip. Routes that authenticate
    /// callers themselves — the player-side share routes, which are exempt from
    /// the generic session gate — feed the abuse guard through here, so a leaked
    /// share link being hammered ends in the same ban as PIN scanning.
    void reportAuthFailure(const QString& ip);

    /// Whether @p req carries the per-run admin key (X-MW-Admin-Key header),
    /// which admin writes require on top of coming from the host machine. The
    /// key is served by GET /api/admin/token to local callers only; a foreign
    /// page cannot read it (no CORS) nor send a custom header without a
    /// preflight we never answer.
    bool adminKeyMatches(const HttpRequest& req) const;

signals:
    void started(quint16 port);
    void serverError(const QString& message);

private slots:
    void onHttpConnection();
    void onReadyRead();
    void onDisconnected();

private:
    /// The sha256 of each static file as served, for /api/app/manifest, kept
    /// while the files' contentTag stays the same. The shell rewritten for the
    /// tunnel is hashed per request instead.
    QHash<QString, QString> m_ShellHashes;
    QString m_ShellHashesTag;

    /// Create (and listen on) an SslServer for @p port using the shared cert
    /// configs and socket-registration wiring. Returns nullptr if the bind
    /// fails. Used by both the primary start() path and the secondary listener.
    QTcpServer* createHttpsServer(quint16 port);

    void processRequest(QTcpSocket* socket, const QByteArray& requestData);
    void onReadyReadSocket(QTcpSocket* socket);
    /// Write @p response, then close, or with @p keepAlive leave the connection
    /// open for the browser's next request. @p hostHeader is the request's Host,
    /// used to scope the CSP's connect-src to the origin the page was served
    /// from; leave it empty for responses that are never a document (errors,
    /// early refusals).
    /// @p lanHttpHost, for an answer to a TV on plain HTTP: the name it asked
    /// under, validated; its policy then allows ws:// to that name, and no HSTS
    /// goes with it.
    void sendResponse(QTcpSocket* socket, const HttpResponse& response,
                      const QString& hostHeader = QString(), bool keepAlive = false,
                      const QString& lanHttpHost = QString());
    /// Close @p socket once it has sat KEEPALIVE_IDLE_MS between two requests.
    void armIdleClose(QTcpSocket* socket);
    void stopIdleClose(QTcpSocket* socket);
    void handleWebSocketUpgrade(QTcpSocket* clientSocket, const QByteArray& requestData);
    /// The rest of a WebSocket upgrade once it is allowed: the bridge to the
    /// local server on @p targetPort, connected after @p delayMs.
    void proxyWebSocket(QTcpSocket* clientSocket, const QByteArray& requestData, quint16 targetPort,
                        int delayMs = 0);
    /// A static file's answer, the same for every way in that serves them, but
    /// for what @p arrival decides: the tunnel's home-screen shell and manifest,
    /// and the icon of a link straight to one app the direct way in only.
    HttpResponse staticFileAnswer(const HttpRequest& req, Arrival arrival) const;
    /// Plain HTTP for a listed TV (issue #42): the validated Host when @p req
    /// arrives as one, empty otherwise.
    QString lanHttpArrival(const HttpRequest& req);
    /// Logs proxyHintText() for @p req within the limits of m_ProxyHints.
    void logProxyHint(const HttpRequest& req);
    /// Says once per name (m_ForeignHosts) that a local request came under a
    /// name that is not this machine's, and was treated as remote.
    void logForeignHost(const HttpRequest& req);
    /// This machine's addresses and name, and the list, read again when two
    /// seconds have passed.
    void refreshLanHttpView();
    /// Answer a TV on plain HTTP: its routes, its key, nothing else.
    void serveLanHttp(HttpRequest req, ResponseCallback respond);
    /// A TV's stream socket: its own slot's signalling, nothing else.
    void upgradeLanHttp(QTcpSocket* clientSocket, const QByteArray& requestData,
                        const HttpRequest& up, const QString& peer, const QString& lanHttpHost);
    bool isLanHost(const QString& host) const;

    /// Push CertManager's public config onto the live SslServer as its public
    /// (SNI default) config. Called after a TLS reload so new connections use the
    /// freshly issued certificate without restarting the server.
    void applyPublicSslConfig();

    /// Rewrite a shell or manifest @p resp for a home-screen shortcut and answer
    /// @p ifNoneMatch against the rewritten bytes. See HomeScreenShell.h. A
    /// manifest opens the link straight to one app @p appLink, when given.
    void personaliseForHomeScreen(const HttpRequest& req, HttpResponse& resp,
                                  const QString& ifNoneMatch,
                                  const QString& appLink = QString()) const;

    /// Off the tunnel, rewrite the shell (@p shell) or the manifest a link
    /// straight to one app is made into a home-screen icon from (issue #63; see
    /// HomeScreenShell.h appIconPart), never stored, and answer @p ifNoneMatch
    /// against the rewritten bytes.
    void personaliseForAppIcon(const HttpRequest& req, HttpResponse& resp, bool shell,
                               const QString& ifNoneMatch) const;

    /// The bytes of a file this server serves, for an icon a home-screen
    /// shortcut carries inlined; empty when there is no such file.
    QByteArray homeScreenIcon(const char* path) const;

    QTcpServer* m_HttpServer;
    QTcpServer* m_HttpsServer;

    /// Optional second HTTPS listener (port parity for the public domain). Serves
    /// the same app as the primary; the primary keeps serving localhost/LAN.
    QTcpServer* m_SecondaryHttpsServer = nullptr;
    quint16 m_SecondaryHttpsPort = 0;

    /// Owns all TLS certificate discovery / loading / renewal / self-signed
    /// generation. Produces the public + local (SNI) SSL configurations.
    CertManager m_Certs;

    RestRouter* m_Router;
    StaticFileHandler* m_StaticFiles;
    std::function<HomeScreenIdentity(const HttpRequest&)> m_HomeScreenIdentity;
    std::function<bool(const QString& address)> m_HostAddressPlausible;
    std::function<HttpResponse(const HttpRequest&, bool direct)> m_OwnerHandoffTrade;
    quint16 m_HttpPort;
    quint16 m_HttpsPort;
    quint16 m_ActiveHttpsPort = 0;

    quint16 m_SignalingPort = 48001;
    quint16 m_StreamRelayPort = 48002;
    quint16 m_ControlPort = 48003;

    /// Signaling + relay ports of the concurrent stream slots above slot 0,
    /// keyed by slot: 1 = owner standby, 2.. = invited players.
    struct SlotPorts
    {
        quint16 signaling = 0;
        quint16 relay = 0;
    };
    QMap<int, SlotPorts> m_SlotPorts;

    /// Player-slot gate (see setPlayerSlotAuthorizer). Null = closed.
    std::function<bool(const HttpRequest&, int slot)> m_PlayerSlotAuth;
    /// Plain HTTP for the listed TVs (see setLanHttpClientsProvider).
    std::function<QStringList()> m_LanHttpClients;
    /// The router's address (setGatewayAddressProvider).
    std::function<QString()> m_GatewayAddress;
    /// How often a proxy is told what to add (logProxyHint).
    RequestGuard::ProxyHintLimiter m_ProxyHints;
    /// How often a foreign name on a local request is logged (logForeignHost).
    RequestGuard::ProxyHintLimiter m_ForeignHosts;
    /// And the one host they reach (see setLanHttpHostCheck).
    std::function<bool(const QString& hostId)> m_LanHttpHostCheck;
    std::function<bool(const QString& token, int slot)> m_LanHttpSlotAuth;
    std::function<QString(const QString& sessionId)> m_LanHttpSeatCookie;
    QSet<QString> m_LanHttpUsable;
    QSet<QString> m_OwnAddresses;
    QSet<QString> m_OwnIpv4;
    QString m_LocalName;
    qint64 m_LanHttpReadAt = 0;
    QSet<QString> m_LanHttpDroppedSaid;
    /// The stream socket each TV holds, by session id: a new one closes it.
    QHash<QString, QPointer<QTcpSocket>> m_LanHttpSockets;
    int m_FirstPlayerSlot = 2;
    /// Upper bound of the player-slot range (exclusive). Slots at or above this
    /// index are owner "extra" sessions, not players. INT_MAX = no extra range.
    int m_FirstExtraSlot = std::numeric_limits<int>::max();

    /// Parse "/wsN" or "/wsN/stream" into its slot and whether it targets the
    /// legacy relay. Returns -1 for a path that is not a stream socket.
    static int slotFromWsPath(const QString& path, bool* outIsRelay);

    QMap<QTcpSocket*, QByteArray> m_Buffers;
    QSet<QTcpSocket*> m_PendingAsyncSockets;
    /// The request a socket is answering. A kept-alive connection carries one
    /// request after another: a response or a timeout that comes back late
    /// must find its own request still there, never the next one. The ids run
    /// across all sockets, so a socket allocated where a freed one was cannot
    /// inherit its late answers either.
    QHash<QTcpSocket*, quint64> m_RequestIds;
    quint64 m_NextRequestId = 0;

    /// PIN-based authentication manager (nullable — auth disabled when null).
    AuthManager* m_AuthManager = nullptr;
    bool m_AdminLocked = false;
    bool m_BoothShare = false;
    bool m_MultiSession = false;

    /// Per-run secret required on admin writes (see adminKeyMatches). Generated
    /// in the constructor, never written to disk.
    QString m_AdminKey;

    /// Per-IP abuse mitigation (connection-flood + auth-failure ban). Checked at
    /// accept() time for both HTTP and HTTPS listeners.
    ConnectionGuard m_ConnGuard;
    QTimer* m_GuardPurgeTimer = nullptr;

    /// Reject a freshly accepted socket when its peer IP is banned or floods.
    /// Returns true when the connection was rejected (socket scheduled to close).
    bool rejectIfAbusive(QTcpSocket* socket);

    static constexpr int ASYNC_TIMEOUT_MS = 30000;
    /// How long a kept-alive connection may wait for its next request. Chrome
    /// keeps idle connections longer and opens a new one when this closes it.
    static constexpr int KEEPALIVE_IDLE_MS = 15000;
};
