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

#include "HttpServer.h"
#include "common/LoopbackKey.h"
#include "HttpParser.h"
#include "PortFallback.h"
#include "RequestGuard.h"
#include "RestRouter.h"
#include "StaticFileHandler.h"
#include "server/AuthManager.h"
#include "server/AppLinks.h"
#include "server/HomeScreenShell.h"
#include "server/LanHttp.h"
#include "server/LocalChannel.h"
#include "server/OwnerHandoff.h"
#include "server/SessionGate.h"
#include "common/Edition.h"
#include "common/Logger.h"
#include "common/PairingCrypto.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QNetworkInterface>
#include <QProcess>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslConfiguration>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <functional>
#include <memory>

// Request hardening caps (anti-DoS): bound how much we buffer before a complete
// request is available, so a client cannot grow our memory without limit by
// sending headers/body that never complete.
static constexpr int MAX_HEADER_BYTES = 32 * 1024;     // 32 KB of headers
static constexpr int MAX_BODY_BYTES = 8 * 1024 * 1024; // 8 MB body

// The SubjectPublicKeyInfo of the certificate a TLS socket was served, kept on
// the socket once its handshake is done and copied into each of its requests
// (HttpRequest::tlsSpki): what MW-TLS-v1 vouches for and MW-PIN-v1 binds to.
static constexpr char TLS_SPKI_PROPERTY[] = "mw_tls_spki";

// Drop anything that could end a header line early (CR, LF, NUL). Applied to
// every header we emit so no value can ever inject a header of its own.
static QString sanitizeHeaderValue(const QString& value)
{
    QString out;
    out.reserve(value.size());
    for (const QChar c : value)
        if (c.unicode() >= 0x20 && c.unicode() != 0x7F) out.append(c);
    return out;
}

// True when @p authority holds nothing but what a host[:port] is made of.
// Guards the one place a request-supplied value reaches a policy header: a Host
// of "example.com; connect-src *" would otherwise close the CSP's connect-src
// directive and open a new one.
static bool isPlainAuthority(const QString& authority)
{
    if (authority.isEmpty()) return false;
    for (const QChar c : authority) {
        const bool ok = c.isLetterOrNumber() || c == QLatin1Char('.') || c == QLatin1Char('-') ||
                        c == QLatin1Char(':') || c == QLatin1Char('[') || c == QLatin1Char(']');
        if (!ok) return false;
    }
    return true;
}

// What this machine's own address still opens by itself, with neither the
// local channel nor a host or admin session behind the request: one line per
// method and route, once per run, so that what answers this way can be counted.
// The route only: a segment of the path is kept when it reads as a word of a
// route (lower-case letters and dashes, a few of them) and becomes a star
// otherwise, whatever it is, an id, a name or a token; neither the query, the
// Host, the peer nor a header is written. Called from the one thread the
// server answers on.
static void noteAnsweredByAddress(const QString& what, const QString& path, bool session)
{
    static const QRegularExpression word(QStringLiteral("\\A[a-z-]{1,24}\\z"));
    QStringList parts = path.split(QLatin1Char('/'));
    for (QString& part : parts)
        if (!part.isEmpty() && !word.match(part).hasMatch()) part = QStringLiteral("*");
    const QString key = what + QLatin1Char(' ') + parts.join(QLatin1Char('/'));

    static QSet<QString> seen;
    if (seen.size() >= 512 || seen.contains(key)) return;
    seen.insert(key);
    Logger::info(QStringLiteral("[Local] %1 answered on this machine's own address, with %2")
                     .arg(key, session ? QStringLiteral("an ordinary session")
                                       : QStringLiteral("no session")));
}

// QTcpServer answers any accept() failure it does not class as temporary (a
// peer that reset while still in the backlog, a transient lack of buffers) with
// pauseAccepting() — for good: nothing resumes it. The event loop lives on, the
// other listener keeps answering, and the port silently fills its backlog
// until the process restarts (mw-intel's HTTPS under a burst of bench
// connections, 21/09). Log the failure and resume after a beat, which keeps a
// persistent error from turning into a busy loop.
static void keepAccepting(QTcpServer* server, const QString& label)
{
    QObject::connect(
        server, &QTcpServer::acceptError, server, [server, label](QAbstractSocket::SocketError) {
            Logger::warning(
                QString("[%1] accept failed (%2), resuming").arg(label, server->errorString()));
            QTimer::singleShot(100, server, [server]() { server->resumeAccepting(); });
        });
}

// --- SslServer: creates QSslSocket directly from native handle ----------------
// Avoids descriptor-transfer hack (get descriptor → setSocketDescriptor(-1) →
// recreate QSslSocket) which fails on Windows because QTcpSocket's
// setSocketDescriptor(-1) calls closesocket(), invalidating the handle.
//
// Supports SNI (Server Name Indication): the TLS ClientHello is peeked before
// starting encryption, the SNI hostname is extracted, and the matching SSL
// configuration is selected (public PositiveSSL/LE cert vs self-signed LAN cert).
class SslServer : public QTcpServer
{
public:
    using SslReadyCallback = std::function<void(QSslSocket*)>;

    SslServer(const QSslConfiguration& publicConfig, const QSslConfiguration& localConfig,
              SslReadyCallback onSslReady, ConnectionGuard* guard, QObject* parent = nullptr)
        : QTcpServer(parent)
        , m_PublicSslConfig(publicConfig)
        , m_LocalSslConfig(localConfig)
        , m_OnSslReady(std::move(onSslReady))
        , m_Guard(guard)
    {}

    // Update the public (SNI default) config on a running server, so new
    // connections get a replaced certificate without a full server restart.
    void setPublicSslConfig(const QSslConfiguration& cfg) { m_PublicSslConfig = cfg; }

protected:
    void incomingConnection(qintptr handle) override
    {
        QSslSocket* ssl = new QSslSocket(this);
        if (!ssl->setSocketDescriptor(handle)) {
            Logger::warning("[HTTPS] SslServer: failed to set socket descriptor");
            delete ssl;
            return;
        }

        // Drop banned / flooding peers before spending anything on the TLS
        // handshake. Exempt (loopback/LAN) addresses always pass.
        if (m_Guard && !m_Guard->allowConnection(ssl->peerAddress().toString())) {
            ssl->abort();
            ssl->deleteLater();
            return;
        }

        ssl->setPeerVerifyMode(QSslSocket::VerifyNone);

        connect(ssl, &QSslSocket::encrypted, this, [this, ssl]() {
            // DEBUG: one per connection, a quarter of the log, and the ones
            // that matter are the failures logged as warnings below.
            Logger::debug("[HTTPS] TLS connection established");
            m_OnSslReady(ssl);
        });

        connect(ssl, &QSslSocket::sslErrors, this, [ssl](const QList<QSslError>& errors) {
            for (const auto& e : errors)
                Logger::warning("[HTTPS] SSL error: " + e.errorString());
            ssl->ignoreSslErrors();
        });

        connect(ssl, &QAbstractSocket::errorOccurred, this,
                [ssl](QAbstractSocket::SocketError error) {
                    // A kept-alive connection is usually closed by the browser,
                    // between two requests: nothing went wrong.
                    if (error != QAbstractSocket::RemoteHostClosedError)
                        Logger::warning("[HTTPS] Socket error: " + ssl->errorString());
                    ssl->deleteLater();
                });

        // Non-blocking SNI selection: peek the ClientHello once it arrives (via
        // readyRead) instead of blocking the accept thread with waitForReadyRead.
        // A client that connects but never sends data no longer stalls the server
        // (slowloris). A 3s timeout falls back to the public config.
        // peek() is non-destructive — the bytes remain for OpenSSL.
        auto done = std::make_shared<bool>(false);
        auto conn = std::make_shared<QMetaObject::Connection>();

        auto begin = [this, ssl, done, conn]() {
            if (*done) return;
            *done = true;
            QObject::disconnect(*conn);

            QByteArray data = ssl->peek(4096);
            QString sni = parseSniHostname(data);
            // Default to the public cert; only use the local self-signed cert when
            // SNI explicitly names a LAN hostname.
            bool isLanSni = !sni.isEmpty() && isLanHostname(sni);
            ssl->setSslConfiguration(isLanSni ? m_LocalSslConfig : m_PublicSslConfig);
            ssl->startServerEncryption();
        };

        *conn = connect(ssl, &QSslSocket::readyRead, this, begin);
        QTimer::singleShot(3000, ssl, [begin]() { begin(); });
    }

private:
    /// Extract the SNI hostname from a raw TLS ClientHello handshake record.
    /// Returns empty string if the data is not a ClientHello or has no SNI extension.
    static QString parseSniHostname(const QByteArray& data)
    {
        // Minimum size for a ClientHello with SNI: ~50 bytes
        if (data.size() < 50) return {};

        const uchar* d = reinterpret_cast<const uchar*>(data.constData());
        int pos = 0;

        // TLS Record: ContentType (1) + Version (2) + Length (2)
        if (pos >= data.size() || d[pos++] != 0x16) // Not a Handshake record
            return {};
        pos += 4; // skip version + length
        if (pos >= data.size()) return {};

        // Handshake: Type (1) + Length (3)
        if (d[pos] != 0x01) return {}; // Not ClientHello
        pos += 4;                      // skip type + length
        if (pos >= data.size()) return {};

        // ClientHello: Version (2) + Random (32) + SessionID (1 + var)
        pos += 34; // skip version + random
        if (pos >= data.size()) return {};
        int sidLen = d[pos++];
        pos += sidLen;
        if (pos >= data.size()) return {};

        // Cipher Suites (2 + var)
        if (pos + 2 > data.size()) return {};
        int csLen = (d[pos] << 8) | d[pos + 1];
        pos += 2 + csLen;
        if (pos >= data.size()) return {};

        // Compression Methods (1 + var)
        int compLen = d[pos++];
        pos += compLen;
        if (pos >= data.size()) return {};

        // Extensions (2 + var)
        if (pos + 2 > data.size()) return {};
        int extLen = (d[pos] << 8) | d[pos + 1];
        pos += 2;
        int extEnd = pos + extLen;
        if (extEnd > data.size()) return {};

        while (pos + 4 <= extEnd) {
            int extType = (d[pos] << 8) | d[pos + 1];
            pos += 2;
            int extLen = (d[pos] << 8) | d[pos + 1];
            pos += 2;
            int extDataEnd = pos + extLen;
            if (extDataEnd > extEnd) break;

            if (extType == 0x0000) { // SNI extension
                // ServerNameList: length (2) + ServerName entries
                if (pos + 2 > extDataEnd) break;
                int listLen = (d[pos] << 8) | d[pos + 1];
                int sniEnd = pos + 2 + listLen;
                if (sniEnd > extDataEnd) break;
                pos += 2;

                // First entry: NameType (1) + NameLength (2) + Hostname
                if (pos + 3 > sniEnd) break;
                int nameType = d[pos++];
                if (nameType != 0x00) break; // Not host_name
                int nameLen = (d[pos] << 8) | d[pos + 1];
                pos += 2;
                if (pos + nameLen > sniEnd) break;

                return QString::fromUtf8(data.constData() + pos, nameLen);
            }

            pos = extDataEnd;
        }

        return {};
    }

    /// Check whether a hostname is a LAN/localhost address.
    /// Used instead of HttpServer::isLanHost because this is a static method.
    static bool isLanHostname(const QString& host)
    {
        if (host.isEmpty()) return true;
        QString h = host.toLower().trimmed();

        // Strip IPv6 brackets: "[fe80::1]" → "fe80::1"
        if (h.startsWith('[') && h.endsWith(']')) h = h.mid(1, h.length() - 2);

        if (h == "localhost" || h == "127.0.0.1" || h == "::1") return true;

        QHostAddress addr(h);
        if (addr.isNull()) return false;
        if (addr.isLoopback()) return true;

        if (addr.protocol() == QAbstractSocket::IPv4Protocol) {
            quint32 ip = addr.toIPv4Address();
            if ((ip & 0xFF000000) == 0x0A000000) return true; // 10.0.0.0/8
            if ((ip & 0xFFF00000) == 0xAC100000) return true; // 172.16.0.0/12
            if ((ip & 0xFFFF0000) == 0xC0A80000) return true; // 192.168.0.0/16
        } else if (addr.protocol() == QAbstractSocket::IPv6Protocol) {
            Q_IPV6ADDR ip6 = addr.toIPv6Address();
            if (ip6[0] == 0xFE && (ip6[1] & 0xC0) == 0x80) return true; // fe80::/10 link-local
            if ((ip6[0] & 0xFE) == 0xFC) return true;                   // fc00::/7 ULA
        }
        return false;
    }

    QSslConfiguration m_PublicSslConfig;
    QSslConfiguration m_LocalSslConfig;
    SslReadyCallback m_OnSslReady;
    ConnectionGuard* m_Guard = nullptr;
};

// --- HttpServer --------------------------------------------------------------

HttpServer::HttpServer(quint16 httpPort, quint16 httpsPort, QObject* parent)
    : QObject(parent)
    , m_HttpServer(new QTcpServer(this))
    , m_HttpsServer(nullptr)
    , m_Router(new RestRouter(this))
    , m_HttpPort(httpPort)
    , m_HttpsPort(httpsPort)
{
    // Try compile-time frontend path first (development), fall back to
    // executable-relative path (deployment / MSI install), then to the macOS
    // app-bundle Resources dir. On macOS the frontend cannot live next to the
    // executable (Contents/MacOS): codesign treats everything there as code and
    // rejects the non-code assets, so the bundle ships it under
    // Contents/Resources/frontend (applicationDirPath is Contents/MacOS).
    QString frontendDir = QString(FRONTEND_DIR);
    if (!QDir(frontendDir).exists())
        frontendDir = QCoreApplication::applicationDirPath() + "/frontend/";
    if (!QDir(frontendDir).exists())
        frontendDir = QCoreApplication::applicationDirPath() + "/../Resources/frontend/";
    m_StaticFiles =
        new StaticFileHandler(frontendDir, QCoreApplication::applicationVersion(), this);

    // Admin key: a per-run secret the frontend fetches from /api/admin/token and
    // echoes on every admin write (see adminKeyMatches). Deliberately NOT
    // persisted — it is a CSRF barrier, not a credential, and a fresh one each
    // run means a copy that leaked into a log or a screenshot dies with the
    // process. The frontend re-fetches it transparently after a restart.
    QByteArray key(32, '\0');
    for (int i = 0; i < key.size(); ++i)
        key[i] = static_cast<char>(QRandomGenerator::securelySeeded().bounded(256));
    m_AdminKey = QString::fromLatin1(
        key.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

HttpServer::~HttpServer()
{
    stop();
}

bool HttpServer::reloadTls()
{
    // CertManager reloads the public config from its sources/dir; we then push
    // it onto the live listener so new connections use the fresh cert.
    if (!m_Certs.reloadTls()) return false;
    applyPublicSslConfig();
    return true;
}

// Push CertManager's public config onto the running SslServer as its public (SNI
// default) config. Without this, a reload only updates the config held by
// CertManager while the live server keeps serving the cert captured at
// construction time.
void HttpServer::applyPublicSslConfig()
{
    if (m_HttpsServer)
        static_cast<SslServer*>(m_HttpsServer)->setPublicSslConfig(m_Certs.publicConfig());
    if (m_SecondaryHttpsServer)
        static_cast<SslServer*>(m_SecondaryHttpsServer)->setPublicSslConfig(m_Certs.publicConfig());
}

bool HttpServer::start(quint16 preferredHttpsPort)
{
    Logger::info(QString("Qt SSL support=%1 build=%2 runtime=%3")
                     .arg(QSslSocket::supportsSsl() ? "yes" : "NO")
                     .arg(QSslSocket::sslLibraryBuildVersionString())
                     .arg(QSslSocket::sslLibraryVersionString()));

    m_HttpsPort = preferredHttpsPort;
    bool hasHttps = m_Certs.loadCert();

    // Generate the local self-signed cert with LAN SANs for SNI support.
    // When the public PositiveSSL/LE cert is loaded for public-domain clients,
    // the SslServer selects this local cert for localhost/LAN connections.
    // In the fallback case (no public cert, self-signed used as default),
    // ensureLocalSslConfig() regenerates the cert from scratch — the ~300ms
    // overhead is acceptable at startup and ensures SANs are always up-to-date.
    if (hasHttps) m_Certs.ensureLocalSslConfig();

    // If the default SSL config is a self-signed cert (no public PositiveSSL/LE
    // cert was found), sync the local config into the default config.
    // ensureLocalSslConfig() already generated the freshest cert with SANs
    // for current LAN IPs, so this gives the default config the same SANs.
    if (hasHttps && !m_Certs.publicConfig().localCertificate().isNull() &&
        m_Certs.publicConfig().localCertificate().isSelfSigned() &&
        !m_Certs.localConfig().localCertificate().isNull()) {
        m_Certs.setPublicConfig(m_Certs.localConfig());
        Logger::info("[CERT] Default config synced to local self-signed cert with SANs");
    }

    // Start HTTP server with port fallback (required for tunnels).
    // Preferred port, then the stable ladder (PortFallback), then a scan.
    {
        auto tryHttpPort = [this](quint16 port) -> bool {
            if (m_HttpServer->listen(QHostAddress::Any, port)) {
                m_HttpPort = port;
                return true;
            }
            return false;
        };

        bool httpOk = false;

        // 1. Try the preferred port
        if (tryHttpPort(m_HttpPort)) {
            httpOk = true;
        } else {
            Logger::warning("HTTP port " + QString::number(m_HttpPort) + " unavailable (" +
                            m_HttpServer->errorString() + "), scanning fallback range...");
        }

        // 2. Stable ladder: fixed low ports no outgoing connection can steal, so
        // the port persisted here is still the port bound on the next boot.
        if (!httpOk) {
            for (quint16 p : PortFallback::kHttp) {
                if (tryHttpPort(p)) {
                    httpOk = true;
                    break;
                }
            }
        }

        // 3. Last resort: scan from 49080 upward. These ports are inside the OS
        // ephemeral range, so one that is free today may be taken tomorrow —
        // good enough to answer at all when the ladder above is fully occupied.
        if (!httpOk) {
            for (quint16 p = 49080; p <= 65535; ++p) {
                if (tryHttpPort(p)) {
                    httpOk = true;
                    break;
                }
            }
        }

        if (httpOk) {
            connect(m_HttpServer, &QTcpServer::newConnection, this, &HttpServer::onHttpConnection);
            keepAccepting(m_HttpServer, "HTTP");
            Logger::info("HTTP server on port " + QString::number(m_HttpPort));
        } else {
            Logger::error("HTTP server failed: no available port in any range");
            m_HttpServer->deleteLater();
            m_HttpServer = nullptr;
        }
    }

    // Start HTTPS with port fallback
    if (hasHttps) {
        auto tryHttpsPort = [this](quint16 port) -> QTcpServer* { return createHttpsServer(port); };

        // 1. Try the preferred port (default 443, or from server.json)
        Logger::info("HTTPS attempting preferred port " + QString::number(preferredHttpsPort));
        m_HttpsServer = tryHttpsPort(preferredHttpsPort);
        if (m_HttpsServer) m_ActiveHttpsPort = m_HttpsServer->serverPort();

        // 2. Stable ladder: fixed low ports (8443, 18443, 28443) the OS never
        // hands out as ephemeral. main() persists whatever we bind here and the
        // next boot prefers it, so a port an outgoing connection can be holding
        // makes the local address drift on every restart — hence this rung
        // before the high ranges below.
        if (!m_HttpsServer) {
            for (quint16 p : PortFallback::kHttps) {
                m_HttpsServer = tryHttpsPort(p);
                if (m_HttpsServer) {
                    m_ActiveHttpsPort = p;
                    break;
                }
            }
        }

        // 3. Fallback range 1: 49443 to 65443, step 1000
        if (!m_HttpsServer) {
            for (quint16 p = 49443; p <= 65443; p += 1000) {
                m_HttpsServer = tryHttpsPort(p);
                if (m_HttpsServer) {
                    m_ActiveHttpsPort = p;
                    break;
                }
            }
        }

        // 4. Fallback range 2: 49152 to 65535, step 1
        if (!m_HttpsServer) {
            for (quint16 p = 49152; p <= 65535; ++p) {
                if ((p - 49152) % 1000 == 0)
                    Logger::info("HTTPS scanning ports starting at " + QString::number(p));
                m_HttpsServer = tryHttpsPort(p);
                if (m_HttpsServer) {
                    m_ActiveHttpsPort = p;
                    break;
                }
            }
        }

        if (m_HttpsServer) {
            Logger::info("HTTPS server started on port " + QString::number(m_ActiveHttpsPort));
        } else {
            Logger::error("HTTPS server failed: no available port in any fallback range");
        }
    }

    // Periodically purge idle ConnectionGuard entries so the per-IP table does
    // not grow unbounded under a churn of unique source addresses.
    if (!m_GuardPurgeTimer) {
        m_GuardPurgeTimer = new QTimer(this);
        connect(m_GuardPurgeTimer, &QTimer::timeout, this, [this]() { m_ConnGuard.purge(); });
        m_GuardPurgeTimer->start(60'000);
    }

    emit started(m_ActiveHttpsPort);
    return true;
}

void HttpServer::stop()
{
    if (m_HttpServer) {
        m_HttpServer->close();
    }
    if (m_HttpsServer) {
        m_HttpsServer->close();
        m_HttpsServer->deleteLater();
        m_HttpsServer = nullptr;
    }
    removeSecondaryHttpsListener();
    m_ActiveHttpsPort = 0;
    for (QTcpSocket* socket : m_Buffers.keys()) {
        socket->disconnectFromHost();
        socket->deleteLater();
    }
    m_Buffers.clear();
    m_PendingAsyncSockets.clear();
    m_RequestIds.clear();
}

QTcpServer* HttpServer::createHttpsServer(quint16 port)
{
    auto* ssl = new SslServer(
        m_Certs.publicConfig(), m_Certs.localConfig(),
        [this](QSslSocket* socket) {
            // Once per connection, and the certificate THIS one was served: the
            // SNI choice above may differ from one connection to the next.
            socket->setProperty(TLS_SPKI_PROPERTY,
                                PairingCrypto::certificateSpki(socket->localCertificate().toDer()));
            m_Buffers[socket] = QByteArray();
            connect(socket, &QSslSocket::readyRead, this, &HttpServer::onReadyRead);
            connect(socket, &QSslSocket::disconnected, this, &HttpServer::onDisconnected);
            if (socket->bytesAvailable() > 0) onReadyReadSocket(socket);
        },
        &m_ConnGuard, this);
    if (ssl->listen(QHostAddress::Any, port)) {
        keepAccepting(ssl, "HTTPS");
        return ssl;
    }
    delete ssl;
    return nullptr;
}

bool HttpServer::addSecondaryHttpsListener(quint16 port)
{
    if (port == 0) return false;
    // Already reachable on this port through the primary listener — nothing to do.
    if (port == m_ActiveHttpsPort) return true;
    if (m_SecondaryHttpsServer && m_SecondaryHttpsPort == port) return true;

    // Replace any previous secondary bound to a different port.
    removeSecondaryHttpsListener();

    QTcpServer* srv = createHttpsServer(port);
    if (!srv) {
        Logger::error(QString("Secondary HTTPS listener failed to bind port %1").arg(port));
        return false;
    }
    m_SecondaryHttpsServer = srv;
    m_SecondaryHttpsPort = port;
    Logger::info(QString("Secondary HTTPS listener on port %1 (public domain parity)").arg(port));
    return true;
}

void HttpServer::removeSecondaryHttpsListener()
{
    if (m_SecondaryHttpsServer) {
        m_SecondaryHttpsServer->close();
        m_SecondaryHttpsServer->deleteLater();
        m_SecondaryHttpsServer = nullptr;
    }
    m_SecondaryHttpsPort = 0;
}

bool HttpServer::changeHttpsPort(quint16 newPort)
{
    quint16 oldPort = m_ActiveHttpsPort;
    Logger::info(QString("Changing HTTPS port from %1 to %2...").arg(oldPort).arg(newPort));

    m_HttpsPort = newPort;
    stop();

    if (!start(newPort)) {
        Logger::error(QString("Failed to bind new HTTPS port %1, falling back to %2")
                          .arg(newPort)
                          .arg(oldPort));
        if (!start(oldPort)) {
            Logger::error("Could not restart HTTPS server on any port");
            return false;
        }
    }

    Logger::info(QString("HTTPS port changed to %1").arg(m_ActiveHttpsPort));
    return true;
}

bool HttpServer::isLanHost(const QString& host) const
{
    QString h = host.toLower().trimmed();
    if (h.isEmpty()) return true; // Missing Host header → assume LAN

    // Localhost
    if (h == "localhost" || h == "127.0.0.1" || h == "::1") return true;

    QHostAddress addr(h);
    if (addr.isNull()) return false; // Not an IP → public domain (e.g. tunnel endpoint)

    if (addr.isLoopback()) return true;

    // Private IPv4 ranges
    if (addr.protocol() == QAbstractSocket::IPv4Protocol) {
        quint32 ip = addr.toIPv4Address();
        // 10.0.0.0/8
        if ((ip & 0xFF000000) == 0x0A000000) return true;
        // 172.16.0.0/12
        if ((ip & 0xFFF00000) == 0xAC100000) return true;
        // 192.168.0.0/16
        if ((ip & 0xFFFF0000) == 0xC0A80000) return true;
    }

    return false;
}

bool HttpServer::isLocalRequest(const QString& addr)
{
    if (addr.isEmpty()) return false;
    if (addr == "127.0.0.1" || addr == "::1" || addr == "::ffff:127.0.0.1" ||
        QHostAddress(addr).isLoopback())
        return true;

    // Same-machine access via a non-loopback address (e.g. the host opening its
    // own LAN IP https://10.0.0.9:<port>): the connection's source IP is then
    // one of THIS machine's own interface addresses. A remote LAN/Internet peer
    // always presents its own distinct source IP, so matching one of our local
    // interface addresses proves the request originated on the host itself.
    QHostAddress peer(addr);
    if (peer.isNull()) return false;
    // Strip any IPv4-mapped IPv6 form (::ffff:10.0.0.9) before comparing.
    bool mappedOk = false;
    quint32 peer4 = peer.toIPv4Address(&mappedOk);
    for (const QHostAddress& local : QNetworkInterface::allAddresses()) {
        if (local.isLoopback()) continue;
        if (local == peer) return true;
        bool localOk = false;
        quint32 local4 = local.toIPv4Address(&localOk);
        if (mappedOk && localOk && local4 == peer4) return true;
    }
    return false;
}

quint16 HttpServer::authorizeTunnelWebSocket(const HttpRequest& req, QString* outError)
{
    auto refuse = [outError](const QString& why) -> quint16 {
        if (outError) *outError = why;
        return 0;
    };

    // Named before the shape test below, which would answer "not a signalling
    // path" — true, but it hides the actual reason. This channel exists so a
    // second launch on the host machine surfaces admin in the tab already open;
    // there is no such thing to surface for a browser somewhere else.
    if (req.path == QLatin1String("/ws/control"))
        return refuse(QStringLiteral("the control channel is host-local"));

    bool wsIsRelay = false;
    const int slot = slotFromWsPath(req.path, &wsIsRelay);
    if (slot < 0) return refuse(QStringLiteral("not a signalling path"));

    // The legacy WebSocket video relay is deliberately unreachable here. It
    // exists so a browser whose UDP is blocked can still receive frames over the
    // same TLS connection that serves the page — and there is no such connection
    // through a tunnel. Its replacement on this path is ICE-TCP, which the
    // stream's own peer connection negotiates. Carrying video through the
    // control channel instead would put every frame through one SCTP stream that
    // is also answering API calls.
    if (wsIsRelay) return refuse(QStringLiteral("the legacy video relay is not carried"));

    quint16 targetPort = m_SignalingPort;
    if (slot > 0) {
        targetPort = m_SlotPorts.value(slot).signaling;
        if (targetPort == 0) return refuse(QStringLiteral("no such slot"));
    }

    const bool playerSlot = slot >= m_FirstPlayerSlot && slot < m_FirstExtraSlot;
    if (playerSlot) {
        if (!m_PlayerSlotAuth || !m_PlayerSlotAuth(req, slot)) {
            m_ConnGuard.reportAuthFailure(req.clientAddress);
            return refuse(QStringLiteral("not authorised for this player slot"));
        }
        return targetPort;
    }

    // No local exemption on this path, ever — see Arrival. A session is the only
    // thing that opens it, and only on the key it was paired with.
    if (tunnelKeyRefused(req)) {
        m_ConnGuard.reportAuthFailure(req.clientAddress);
        return refuse(QStringLiteral("this session belongs to another browser"));
    }
    if (m_AuthManager && !m_AuthManager->validateSession(sessionTokenFromRequest(req))) {
        m_ConnGuard.reportAuthFailure(req.clientAddress);
        return refuse(QStringLiteral("authentication required"));
    }
    return targetPort;
}

QMap<QString, QString> HttpServer::securityHeaders(const QString& hostHeader)
{
    // The page may only open a WebSocket back to the origin it was served from.
    // Spelled out as wss://<host> rather than relying on 'self' to cover ws/wss:
    // CSP3 says it does, but WebKit has historically not honoured that, and this
    // header gates the streaming signaling channel on iOS.
    //
    // Over the rendezvous tunnel the origin is the introduction server's, and
    // that is deliberate rather than an oversight: the page really does hold one
    // WebSocket there — the signalling line — and it is the ONLY thing it may
    // open. Everything else it needs arrives through the tunnel this policy
    // travels on.
    const QString wsOrigin = RequestGuard::normalizeAuthority(hostHeader);
    const QString connectSrc = isPlainAuthority(wsOrigin)
                                   ? QStringLiteral("'self' wss://%1").arg(wsOrigin)
                                   : QStringLiteral("'self'");

    QMap<QString, QString> headers;
    // No Access-Control-Allow-Origin: the frontend is served same-origin by this
    // server, so CORS is never needed. Omitting it prevents any cross-origin page
    // from reading API responses.
    headers["X-Content-Type-Options"] = "nosniff";
    headers["X-Frame-Options"] = "DENY";
    headers["Referrer-Policy"] = "strict-origin-when-cross-origin";
    // 'wasm-unsafe-eval' allows WebAssembly compilation only (not JS eval) —
    // required by the WASM Opus decoder fallback used on iOS/WebKit.
    //
    // No font or style host but this one. The two display faces are served from
    // frontend/assets/fonts (see css/fonts.css); allowing Google's hosts here
    // was what let every viewer's address reach them, and leaving the allowance
    // behind after removing the <link> would only invite it back.
    headers["Content-Security-Policy"] =
        QStringLiteral("default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; "
                       "style-src 'self' 'unsafe-inline'; font-src 'self'; "
                       "img-src 'self' data: blob:; connect-src %1; "
                       "worker-src 'self' blob:; frame-ancestors 'none'; base-uri 'self'; "
                       "form-action 'self'; object-src 'none'")
            .arg(connectSrc);
    headers["Strict-Transport-Security"] = "max-age=31536000; includeSubDomains; preload";
    return headers;
}

QByteArray HttpServer::homeScreenIcon(const char* path) const
{
    // The served copies, so a DEV identity's shortcut wears its blue icons.
    const HttpResponse file = m_StaticFiles->serveFile(QString::fromLatin1(path));
    return file.statusCode == 200 ? file.body : QByteArray();
}

// A file's own ETag no longer describes bytes rewritten on their way out: the
// tag is taken over what is sent, and the conditional request answered on it.
static void answerRewritten(HttpResponse& resp, const QString& ifNoneMatch)
{
    const QString etag =
        QLatin1Char('"') +
        QString::fromLatin1(
            QCryptographicHash::hash(resp.body, QCryptographicHash::Sha1).toHex().left(16)) +
        QLatin1Char('"');
    resp.headers["ETag"] = etag;
    resp.headers.remove("Last-Modified");
    if (!ifNoneMatch.isEmpty() && ifNoneMatch.contains(etag)) {
        resp.statusCode = 304;
        resp.body.clear();
    }
}

void HttpServer::personaliseForHomeScreen(const HttpRequest& req, HttpResponse& resp,
                                          const QString& ifNoneMatch, const QString& appLink) const
{
    const HomeScreenIdentity who = m_HomeScreenIdentity(req);
    const QString title = mw::homescreen::title(mw::edition::displayName(), who.machineName);
    const auto icon = [this](const char* path) { return homeScreenIcon(path); };

    if (resp.contentType.startsWith(QLatin1String("application/manifest+json")))
        resp.body = mw::homescreen::manifest(resp.body, title, who.hostId, who.handoffKey,
                                             icon("/assets/icon-192.png"),
                                             icon("/assets/icon-512.png"), appLink);
    else if (resp.contentType.startsWith(QLatin1String("text/html")))
        // The manifest link is left on the file. The phone reads the manifest
        // while its share sheet is up, with the page's scripts paused behind
        // it — a request the service worker's cache can answer, and one it
        // sends to the page cannot (it waits out the worker's timeout, then the
        // shortcut is made with nothing). So the signed-in page fetches
        // /api/app/web-manifest itself and writes it over the cached file.
        resp.body = mw::homescreen::shell(resp.body, title, icon("/assets/icon-180.png"));
    else
        return;

    answerRewritten(resp, ifNoneMatch);
}

void HttpServer::personaliseForAppIcon(const HttpRequest& req, HttpResponse& resp, bool shell,
                                       const QString& ifNoneMatch) const
{
    // The names the page that makes the icon wrote into the request (n=, s=),
    // never looked up: given back as the icon's names, each when it holds as
    // one. A key given twice counts as not given (security review, I63SHORT).
    const QString n = QStringLiteral("n");
    const QString s = QStringLiteral("s");
    const mw::homescreen::AppIconNames name = mw::homescreen::appIconNamesAsked(
        req.queryParams.value(n), req.repeatedQueryKeys.contains(n), req.queryParams.value(s),
        req.repeatedQueryKeys.contains(s));
    if (shell) {
        resp.body = mw::homescreen::appIconShell(
            resp.body, req.queryParams.value(QStringLiteral("icon")), name);
        // The page's address carries the alias until its first script takes
        // it off: nothing it loads before that says where it came from.
        resp.headers["Referrer-Policy"] = "no-referrer";
    } else {
        // This origin is the machine, as for /api/app/web-manifest off the
        // tunnel: its own "/", the link, the icons inlined, and no machine, no
        // key — nothing a request without a session may not read — and no
        // names but the ones the request gave.
        resp.body = mw::homescreen::manifest(resp.body, QString(), QString(), QString(),
                                             homeScreenIcon("/assets/icon-192.png"),
                                             homeScreenIcon("/assets/icon-512.png"),
                                             req.queryParams.value(QStringLiteral("go")), name);
        // Words a third party may choose, under this origin: read as a
        // manifest and as nothing else (I63NAME C8).
        resp.headers["X-Content-Type-Options"] = "nosniff";
    }
    // Made for the one icon being added, never kept for the next page.
    resp.headers["Cache-Control"] = "no-store";
    answerRewritten(resp, ifNoneMatch);
}

QString HttpServer::cookieFromRequest(const HttpRequest& req, const QString& name)
{
    QString cookie = req.headers.value("cookie");
    if (cookie.isEmpty()) return {};

    const QString prefix = name + QLatin1Char('=');
    // Cookies are separated by "; " or ";"
    QStringList cookies = cookie.split(";");
    for (const QString& c : cookies) {
        QString trimmed = c.trimmed();
        if (trimmed.startsWith(prefix, Qt::CaseInsensitive)) return trimmed.mid(prefix.length());
    }
    return {};
}

QString HttpServer::sessionTokenFromRequest(const HttpRequest& req)
{
    return cookieFromRequest(req, QStringLiteral("mw_session"));
}

QString HttpServer::streamTokenFromRequest(const HttpRequest& req)
{
    if (req.lanHttp) return LanHttp::tokenFromCookieHeader(req.headers.value("cookie"));
    return sessionTokenFromRequest(req);
}

void HttpServer::reportAuthFailure(const QString& ip)
{
    m_ConnGuard.reportAuthFailure(ip);
}

int HttpServer::slotFromWsPath(const QString& path, bool* outIsRelay)
{
    // "/ws" and "/ws/stream" are slot 0; "/ws3" and "/ws3/stream" are slot 3.
    // Anything else (including "/ws/control") is not a stream socket.
    QString rest = path;
    if (!rest.startsWith(QLatin1String("/ws"))) return -1;
    rest = rest.mid(3);

    bool isRelay = false;
    if (rest.endsWith(QLatin1String("/stream"))) {
        isRelay = true;
        rest.chop(7);
    }
    if (outIsRelay) *outIsRelay = isRelay;

    if (rest.isEmpty()) return 0;
    bool ok = false;
    const int slot = rest.toInt(&ok);
    return (ok && slot > 0) ? slot : -1;
}

bool HttpServer::tunnelKeyRefused(const HttpRequest& req) const
{
    if (!req.viaTunnel && req.tunnelKey.isEmpty()) return false;
    if (!m_AuthManager) return false;
    const QString token = sessionTokenFromRequest(req);
    if (token.isEmpty()) return false;
    return RequestGuard::tunnelKeyRefused(req.viaTunnel, req.tunnelKey,
                                          m_AuthManager->sessionPairingKey(token));
}

bool HttpServer::isAuthenticated(const HttpRequest& req) const
{
    if (!m_AuthManager) return true; // No auth manager = auth disabled

    QString token = sessionTokenFromRequest(req);
    return !token.isEmpty() && m_AuthManager->validateSession(token);
}

bool HttpServer::adminKeyMatches(const HttpRequest& req) const
{
    const QByteArray given = req.headers.value(QStringLiteral("x-mw-admin-key")).toUtf8();
    const QByteArray expected = m_AdminKey.toUtf8();
    // Constant-time, and closed on an empty key (RequestGuard::secretMatches).
    return RequestGuard::secretMatches(given, expected);
}

// --- Abuse mitigation -------------------------------------------------------

bool HttpServer::rejectIfAbusive(QTcpSocket* socket)
{
    if (m_ConnGuard.allowConnection(socket->peerAddress().toString())) return false;
    socket->abort();
    socket->deleteLater();
    return true;
}

// A proxy that relays plain HTTP without reporting HTTPS is told what to add,
// within the limits of m_ProxyHints (RequestGuard::ProxyHintLimiter).
void HttpServer::logProxyHint(const HttpRequest& req)
{
    static QElapsedTimer clock;
    if (!clock.isValid()) clock.start();
    switch (m_ProxyHints.take(req.clientAddress, clock.elapsed())) {
    case RequestGuard::ProxyHintLimiter::Verdict::Write:
        Logger::warning(
            RequestGuard::proxyHintText(req.clientAddress, req.headers, req.repeatedHeaders));
        break;
    case RequestGuard::ProxyHintLimiter::Verdict::Suppressed:
        Logger::warning(QStringLiteral("[HttpServer] Further proxy hints suppressed for 10 min"));
        break;
    case RequestGuard::ProxyHintLimiter::Verdict::Silent: break;
    }
}

// A request from this machine under a name that is not ours: a tunnel or a
// reverse proxy on this PC (cloudflared, Tailscale Serve, ngrok, nginx...)
// forwards every visitor from loopback, or a rebinding page tries its luck.
// Either way the request was already refused the host machine's privilege by
// RequestGuard and goes on as a remote one; this only says so, once per name
// within the limits of m_ForeignHosts, not once per request.
void HttpServer::logForeignHost(const HttpRequest& req)
{
    static QElapsedTimer clock;
    if (!clock.isValid()) clock.start();
    const QString host = RequestGuard::hostName(req.headers.value(QStringLiteral("host")));
    switch (m_ForeignHosts.take(host, clock.elapsed())) {
    case RequestGuard::ProxyHintLimiter::Verdict::Write:
        Logger::info(QStringLiteral("[HttpServer] Requests from this machine under the name '%1' "
                                    "(a tunnel or proxy on this PC, or another page): treated as "
                                    "remote, without this machine's rights")
                         .arg(host));
        break;
    case RequestGuard::ProxyHintLimiter::Verdict::Suppressed:
        Logger::info(QStringLiteral("[HttpServer] Further names from this machine not logged for "
                                    "10 min"));
        break;
    case RequestGuard::ProxyHintLimiter::Verdict::Silent: break;
    }
}

// --- HTTP redirect ----------------------------------------------------------

void HttpServer::onHttpConnection()
{
    if (!m_HttpServer) return;
    while (QTcpSocket* socket = m_HttpServer->nextPendingConnection()) {
        // Drop banned / flooding peers immediately (cheap close, no parsing).
        if (rejectIfAbusive(socket)) continue;
        // Non-encrypted HTTP server: process requests directly (no redirect to HTTPS).
        // This allows external tunnels (cloudflared etc.) to connect via HTTP
        // (they use http://localhost:<port> as the origin).
        // External TLS access goes through the separate HTTPS listener.
        m_Buffers[socket] = QByteArray();
        connect(socket, &QTcpSocket::readyRead, this, &HttpServer::onReadyRead);
        connect(socket, &QTcpSocket::disconnected, this, &HttpServer::onDisconnected);
    }
}

// --- Shared request handling ------------------------------------------------

void HttpServer::onReadyRead()
{
    QTcpSocket* socket = qobject_cast<QTcpSocket*>(sender());
    if (!socket) return;
    onReadyReadSocket(socket);
}

void HttpServer::onReadyReadSocket(QTcpSocket* socket)
{
    m_Buffers[socket].append(socket->readAll());

    // One request at a time on a connection: what a client sends before its
    // answer waits in the buffer, and sendResponse() picks it up.
    if (m_PendingAsyncSockets.contains(socket)) return;

    QByteArray& buffer = m_Buffers[socket];
    int headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd == -1) {
        // Headers still incomplete: bail until more data — but cap the wait so a
        // client dripping bytes without ever ending the headers can't grow memory.
        if (buffer.size() > MAX_HEADER_BYTES) {
            sendResponse(socket, HttpResponse::error(431, "Request Header Fields Too Large"));
        }
        return;
    }

    QString headerPart = QString::fromUtf8(buffer.left(headerEnd));

    // WebSocket upgrade: proxy the connection to the local signaling server.
    // This allows both HTTPS and WebSocket signaling to share the same port 443,
    // which is required for the tunnel to expose the full UI.
    if (headerPart.contains("Upgrade: websocket", Qt::CaseInsensitive)) {
        handleWebSocketUpgrade(socket, buffer);
        return;
    }

    int contentLength = 0;
    const QStringList headerLines = headerPart.split("\r\n");

    bool haveContentLength = false;
    bool haveTransferEncoding = false;
    for (const QString& line : headerLines) {
        if (!haveContentLength && line.startsWith("Content-Length:", Qt::CaseInsensitive)) {
            contentLength = line.mid(15).trimmed().toInt();
            haveContentLength = true;
        } else if (line.startsWith("Transfer-Encoding:", Qt::CaseInsensitive)) {
            const QString coding = line.section(QLatin1Char(':'), 1).trimmed();
            if (coding.compare(QLatin1String("identity"), Qt::CaseInsensitive) != 0)
                haveTransferEncoding = true;
        }
    }

    // Bodies are framed by Content-Length alone — chunked coding is not
    // implemented. Two cases must not be waved through:
    //
    //   Both headers present: the framing is ambiguous, and a front-end proxy
    //   that honours Transfer-Encoding while we honour Content-Length is exactly
    //   the disagreement request smuggling is built on. Nothing legitimate sends
    //   both.
    //
    //   Transfer-Encoding alone on a request that carries a body: we would read
    //   a zero-length body and hand the handler a truncated request. It has
    //   never worked; say so rather than misparse it.
    //
    // A bodyless GET/HEAD carrying a stray Transfer-Encoding is left alone: some
    // tunnels add it blanket-style, and there is no body for us to get wrong.
    if (haveTransferEncoding) {
        const QString method = headerPart.section(QLatin1Char(' '), 0, 0).trimmed().toUpper();
        const bool bodyExpected = method != QLatin1String("GET") && method != QLatin1String("HEAD");
        if (haveContentLength) {
            sendResponse(socket, HttpResponse::error(400, "Ambiguous message framing"));
            return;
        }
        if (bodyExpected) {
            sendResponse(socket, HttpResponse::error(501, "Transfer coding not supported"));
            return;
        }
    }

    // Reject oversized or malformed bodies before buffering them.
    if (contentLength < 0 || contentLength > MAX_BODY_BYTES) {
        sendResponse(socket, HttpResponse::error(413, "Payload Too Large"));
        return;
    }

    int totalSize = headerEnd + 4 + contentLength;
    if (buffer.size() < totalSize) return;

    QByteArray requestData = buffer.left(totalSize);
    buffer.remove(0, totalSize);
    processRequest(socket, requestData);
}

void HttpServer::onDisconnected()
{
    QTcpSocket* socket = qobject_cast<QTcpSocket*>(sender());
    if (socket) {
        bool wasPending = m_PendingAsyncSockets.contains(socket);
        m_Buffers.remove(socket);
        m_PendingAsyncSockets.remove(socket);
        m_RequestIds.remove(socket);
        if (wasPending) {
            qWarning() << "[HttpServer] onDisconnected — socket had pending async request!"
                       << "peer=" << socket->peerAddress().toString() << ":" << socket->peerPort()
                       << "bytesToWrite=" << socket->bytesToWrite();
        }
        socket->deleteLater();
    }
}

void HttpServer::processRequest(QTcpSocket* socket, const QByteArray& requestData)
{
    HttpRequest req = HttpParser::parse(requestData);
    req.clientAddress = socket->peerAddress().toString();
    // Both ends of the connection, from the socket and from nothing the
    // request says: who holds the far one is read by them (OwnerHandoff).
    req.clientPort = socket->peerPort();
    req.serverAddress = socket->localAddress().toString();
    req.serverPort = socket->localPort();
    req.serverTls = qobject_cast<QSslSocket*>(socket) != nullptr;
    // Empty on plain HTTP: no such property there.
    req.tlsSpki = socket->property(TLS_SPKI_PROPERTY).toByteArray();

    // A request target carrying control characters is refused before anything
    // reads it: the redirect below puts the path in a Location header, and a
    // smuggled CR/LF would let the caller append headers of their own.
    if (req.malformed) {
        Logger::warning(QString("[HttpServer] Malformed request target refused from %1")
                            .arg(req.clientAddress));
        m_ConnGuard.reportAuthFailure(req.clientAddress);
        sendResponse(socket, HttpResponse::error(400, "Bad Request"));
        return;
    }

    const bool peerLocal = isLocalRequest(req.clientAddress);

    // HTTP→HTTPS redirect for plain HTTP connections.
    //
    // Redirect HTTP requests to HTTPS so LAN/public access is always encrypted.
    //
    // Exception 1: skip redirect when the client is localhost AND the Host
    // header is a public domain — this indicates a TLS-terminating tunnel
    // (e.g. cloudflared, nport TLS mode) that forwards decrypted traffic
    // to our HTTP port. In that case the browser is already on HTTPS at
    // the tunnel edge, and redirecting would create a loop.
    //
    // Exception 2: skip redirect for this machine reaching itself on loopback,
    // and only that (RequestGuard::loopbackOnly): a loopback peer, a loopback
    // Host, no proxy on the way. Serving it over plain HTTP is safe (traffic
    // never leaves the machine) and lets the first-run setup wizard open
    // without a self-signed-cert warning (which some browsers, notably
    // Ubuntu's snap Firefox, render as a blank page; and which an app catalogue
    // that screenshots a first launch reads as an error). The page keeps
    // nothing there and does nothing but the wizard (app.js). A LAN caller
    // that writes "localhost" in Host is sent to HTTPS like everyone else, and
    // so is a reverse proxy here or on the LAN unless it reports HTTPS for its
    // browser (RequestGuard::plainArrival). A request through the
    // rendezvous tunnel never comes this way: ControlTunnel hands it to
    // serveRequest() as Arrival::Tunnel, without a socket.
    //
    // The redirect URL omits the port when it is the standard 443, so
    // http://domain → https://domain (clean URL without :443).
    //
    // It lives here rather than in serveRequest() because it is a property of
    // the socket the request arrived on, not of the request: a tunnel carries no
    // scheme of its own, and there is nowhere for it to redirect to.
    //
    // A TV the owner listed is the one caller that stays on plain HTTP (issue
    // #42, server/LanHttp.h): its address is in lan_http_clients and it asked
    // under this machine's own name. What it may then do is decided in
    // serveLanHttp(), and is little.
    const bool plainSocket = !qobject_cast<QSslSocket*>(socket);
    const QString lanHttpHost = plainSocket ? lanHttpArrival(req) : QString();
    req.lanHttpHost = lanHttpHost;
    if (plainSocket && m_ActiveHttpsPort > 0) {
        QString host = req.headers.value("host");
        int portSep = host.lastIndexOf(':');
        QString hostname = (portSep >= 0) ? host.left(portSep) : host;

        // A listed TV keeps its own path first. Then it is served behind a
        // TLS-terminating tunnel (localhost client + public Host header), for
        // this machine on loopback, or behind a reverse proxy here or on the
        // LAN that took the browser's HTTPS: sent to HTTPS, that browser would
        // leave the proxy. Rights are evaluate()'s: a proxied request has no
        // local privilege (forwardedByProxy). The router's address is read on
        // this thread, the one the allocator writes it on
        // (setGatewayAddressProvider).
        const bool tunnelEdge = peerLocal && !isLanHost(hostname);
        const QString gateway = m_GatewayAddress ? m_GatewayAddress() : QString();
        if (RequestGuard::plainArrival(!lanHttpHost.isEmpty(), tunnelEdge, req.clientAddress, host,
                                       req.headers, req.repeatedHeaders,
                                       gateway) == RequestGuard::PlainArrival::Redirected) {
            if (RequestGuard::proxyHintWanted(req.clientAddress, req.headers, req.repeatedHeaders))
                logProxyHint(req);
            QString portPart;
            if (m_ActiveHttpsPort != 443) portPart = QString(":%1").arg(m_ActiveHttpsPort);

            QString location = QString("https://%1%2%3").arg(hostname).arg(portPart).arg(req.path);
            HttpResponse resp;
            resp.statusCode = 307;
            resp.headers["Location"] = location;
            sendResponse(socket, resp);
            return;
        }
    }

    // Keep the connection for the browser's next request unless it asked to
    // close. Until 09/10/2026 every response closed its connection, so a page
    // load cost ~128 TLS connections, one per file; from DualRTX's Chrome, one
    // of them to mw-mac (Wi-Fi) regularly never opened, and the module it
    // carried stopped the whole page, blank. A kept-alive page needs ~6.
    // HTTP/1.0 closes by default and is answered so.
    const int lineEnd = requestData.indexOf("\r\n");
    const bool http11 = requestData.left(lineEnd).trimmed().endsWith("HTTP/1.1");
    const bool keepAlive =
        http11 && !req.headers.value("connection").contains("close", Qt::CaseInsensitive);

    const QString hostHeader = req.headers.value("host");
    const quint64 requestId = ++m_NextRequestId;
    m_RequestIds[socket] = requestId;
    stopIdleClose(socket);
    m_PendingAsyncSockets.insert(socket);
    QTimer::singleShot(ASYNC_TIMEOUT_MS, socket, [this, socket, requestId]() {
        if (m_PendingAsyncSockets.contains(socket) && m_RequestIds.value(socket) == requestId) {
            qWarning() << "[HttpServer] Async timeout for" << socket
                       << "peer=" << socket->peerAddress().toString();
            m_PendingAsyncSockets.remove(socket);
            sendResponse(socket, HttpResponse::error(504, "Gateway Timeout"));
        }
    });

    serveRequest(
        std::move(req), lanHttpHost.isEmpty() ? Arrival::Socket : Arrival::LanHttp,
        [this, socket, hostHeader, requestId, keepAlive, lanHttpHost](const HttpResponse& resp) {
            if (m_PendingAsyncSockets.contains(socket) && m_RequestIds.value(socket) == requestId) {
                m_PendingAsyncSockets.remove(socket);
                sendResponse(socket, resp, hostHeader, keepAlive, lanHttpHost);
            } else {
                // This request was answered by the timeout (which closes),
                // or the socket disconnected mid-request: onDisconnected() did
                // socket->deleteLater(), so by the time this async response
                // arrives the QTcpSocket is a FREED QObject. Stream its
                // ADDRESS as a plain void* — never the QObject* itself,
                // because QDebug::operator<<(const QObject*) dereferences it
                // (className/objectName) and would crash on the dangling
                // object (the UAF that took the whole server down on
                // browser-close double /quit).
                qWarning() << "[HttpServer] Respond called but socket no longer pending "
                              "— response discarded"
                           << "socket=" << static_cast<const void*>(socket)
                           << "status=" << resp.statusCode;
            }
        });
}

void HttpServer::serveRequest(HttpRequest req, Arrival arrival, ResponseCallback respond)
{
    // ── Access decision ───────────────────────────────────────────────────────
    // The local privilege below is granted on the source IP alone, and a browser
    // running on the host lends that IP to every page it has open: without these
    // checks any website could drive the whole admin API through the victim's
    // browser (no CORS header of ours is involved — the response being
    // unreadable does not stop the request from taking effect). The rules live
    // in RequestGuard::evaluate so they can be tested as a unit.
    //
    // A tunnel request is handed to us by code running on this machine, so every
    // signal that says "local" would say so for a visitor on the other side of
    // the world. peerLocal is therefore forced shut here unconditionally —
    // §4.3 of the architecture, and the reason it is a rule and not a
    // heuristic: the address is ours, never the browser's.
    //
    // The two session signals are not blanket, and both exceptions are
    // deliberate rather than an erosion. Redeeming the host key THROUGH the
    // tunnel is a supported way in — it is how the owner reaches an admin page
    // without a certificate warning — so a session created that way is honoured
    // on the path that created it, and only that one. Every other host session
    // is still refused here: a token minted on a socket says nothing about who
    // is holding it at the far end of a tunnel. An admin session is honoured on
    // both paths, because unlike a host session it cannot exist without having
    // already proved where it sits (see below).
    //
    // What guards the exceptions is not this file. /api/auth/host-key refuses
    // redemption unless the peer could plausibly BE the host machine, and
    // /api/auth/admin-unlock refuses the password from anywhere but this LAN —
    // and on this path the address both judge is the one ICE actually settled
    // on, not anything the browser claimed. A stranger with the link arrives
    // from a public address that is neither the host's nor private, and is
    // turned away; what is inside the boundary is the host's own LAN and
    // whatever shares its public address.
    //
    // Everything else reachable from the tunnel is what remote access has always
    // been: a session established with the PIN.
    const bool viaTunnel = (arrival == Arrival::Tunnel);
    req.viaTunnel = viaTunnel;

    // A listed TV on plain HTTP: said by the socket path alone, once it has
    // checked, and never by anything a request carries.
    req.lanHttp = arrival == Arrival::LanHttp && !req.lanHttpHost.isEmpty();
    if (!req.lanHttp) req.lanHttpHost.clear();
    if (arrival == Arrival::LanHttp && !req.lanHttp) {
        respond(HttpResponse::error(404, "Not Found"));
        return;
    }

    // A target carrying control characters is refused before anything reads it,
    // and so is a method that is not a word of capitals or a header that holds
    // one. The socket path already catches this at parse time; the tunnel builds
    // its requests itself, so the check belongs here too rather than resting on
    // the caller having done it.
    if (!HttpParser::mayBeServed(req)) {
        Logger::warning(QString("[HttpServer] Malformed request target refused from %1")
                            .arg(req.clientAddress));
        m_ConnGuard.reportAuthFailure(req.clientAddress);
        respond(HttpResponse::error(400, "Bad Request"));
        return;
    }

    // The owner's link traded for its nonce (server/OwnerHandoff.h), ahead of
    // every gate below and whichever way it came: the trade checks for itself
    // all that it needs, and a refusal spends the nonce, which a gate that
    // refused first would leave waiting.
    if (req.path == QLatin1String(OwnerHandoff::kTradePath)) {
        respond(m_OwnerHandoffTrade ? m_OwnerHandoffTrade(req, arrival == Arrival::Socket)
                                    : HttpResponse::error(404, "Not Found"));
        return;
    }

    // A TV on plain HTTP takes a path of its own from here: none of what
    // follows reads its requests, and none of its privileges are a TV's.
    if (req.lanHttp) {
        serveLanHttp(std::move(req), std::move(respond));
        return;
    }

    // A session cookie on another browser's tunnel is refused whole, before
    // any route or privilege reads it: see tunnelKeyRefused. 401, which sends
    // the page to its PIN screen, the one way to a session of its own.
    if (viaTunnel && tunnelKeyRefused(req)) {
        Logger::warning(QString("[HttpServer] Session refused on a tunnel whose browser key is not "
                                "the session's: %1 %2 from %3")
                            .arg(req.method, req.path, req.clientAddress));
        m_ConnGuard.reportAuthFailure(req.clientAddress);
        QJsonObject obj;
        obj["error"] = "session_key_mismatch";
        respond(HttpResponse::json(obj, 401));
        return;
    }

    // The local channel: a program of this install asked, through a door of
    // this machine. It reaches the routes named for it and no other — not a
    // page, not a stream, not a session — and it carries no cookie: whatever
    // such a request holds, none is read.
    //
    // Who asks comes first, whatever it asks (RequestGuard::localChannelGate):
    // read by the channel from the caller's own token, never from the request.
    const bool viaLocal = (arrival == Arrival::Local);
    req.localChannel = viaLocal;
    if (viaLocal) {
        const RequestGuard::LocalVerdict verdict =
            mw::localchannel::verdictOf(req.localCaller, req.localChannelService);
        switch (RequestGuard::localChannelGate(req.method, req.path, verdict)) {
        case RequestGuard::LocalGate::Forbidden: {
            using Kind = mw::localchannel::RefusalLog::Kind;
            const Kind kind = verdict == RequestGuard::LocalVerdict::Sandboxed ? Kind::Sandboxed
                              : verdict == RequestGuard::LocalVerdict::Unreadable
                                  ? Kind::Unreadable
                                  : Kind::StandardAccount;
            const QString line = mw::localchannel::refusals().note(kind);
            if (!line.isEmpty()) Logger::info(line);
            respond(HttpResponse::json(QJsonObject{{"error", "forbidden"}}, 403));
            return;
        }
        case RequestGuard::LocalGate::NotFound:
            respond(HttpResponse::error(404, "Not Found"));
            return;
        case RequestGuard::LocalGate::Pass:
            mw::localchannel::logAdmitted(req.localCallerLabel, req.method, req.path);
            break;
        }
    }

    const bool peerLocal = arrival == Arrival::Socket && isLocalRequest(req.clientAddress);
    const QString sessionToken = viaLocal ? QString() : sessionTokenFromRequest(req);

    // The single exception, computed once so the two lines below cannot drift
    // apart: a host session that was itself created on this path, by redeeming
    // the key through the tunnel from a peer the host accepted as its own.
    const bool tunnelHost =
        viaTunnel && m_AuthManager && m_AuthManager->isTunnelHostSession(sessionToken);

    RequestGuard::Context ctx;
    ctx.peerLocal = peerLocal;
    ctx.hostSession =
        m_AuthManager && m_AuthManager->isHostSession(sessionToken) && (!viaTunnel || tunnelHost);
    ctx.adminSession = m_AuthManager && m_AuthManager->isAdminSession(sessionToken);
    // The admin key has to follow the two sessions that carry admin rights
    // through the tunnel, or they would be read-only: admin WRITES require it,
    // so an admin page that loads and then refuses every change is worse than
    // one that never loads. It costs nothing to grant here — the key is a CSRF
    // token, handed out only to a caller that already holds the session, and
    // unreadable to a cross-origin page either way. What it is not, and never
    // was, is a second proof of location: adminSession is only ever set by the
    // password unlock, which judged that on the ICE address before promoting.
    ctx.adminKeyOk = (!viaTunnel || tunnelHost || ctx.adminSession) && adminKeyMatches(req);
    ctx.publicDomain = m_Certs.domain();
    ctx.adminLocked = m_AdminLocked;
    ctx.localChannel = viaLocal;

    const RequestGuard::Decision decision =
        RequestGuard::evaluate(RequestGuard::describe(req), ctx);

    if (decision.outcome != RequestGuard::Outcome::Allow) {
        if (decision.outcome == RequestGuard::Outcome::BlockCrossSite) {
            Logger::warning(QString("[HttpServer] Cross-site request refused: %1 %2 (origin='%3')")
                                .arg(req.method, req.path, req.headers.value("origin")));
            m_ConnGuard.reportAuthFailure(req.clientAddress);
        }
        QJsonObject obj;
        obj["error"] = RequestGuard::blockError(decision.outcome);
        respond(HttpResponse::json(obj, RequestGuard::blockStatus(decision.outcome)));
        return;
    }
    if (decision.hostUntrusted) logForeignHost(req);

    // A host session made through a line by an earlier version, without a
    // browser key: it takes the key of this line, once, on its first request
    // from an address that can be this machine. Here and not sooner: the cookie
    // is one no other key holds (tunnelKeyRefused) and the request is admitted.
    if (tunnelHost) {
        m_AuthManager->adoptLineKey(sessionToken, req.tunnelKey, [this, &req]() {
            return m_HostAddressPlausible &&
                   m_HostAddressPlausible(AuthManager::cleanClientAddress(req.clientAddress));
        });
    }

    if (m_AdminLocked && RequestGuard::lockedByNoAdmin(req.method, req.path, m_BoothShare)) {
        QJsonObject obj;
        obj["error"] = "admin_locked";
        respond(HttpResponse::json(obj, 403));
        return;
    }

    const bool localPrivilege = decision.localPrivilege;
    if (localPrivilege && !viaLocal && !ctx.hostSession && !ctx.adminSession &&
        req.path.startsWith(QLatin1String("/api/")))
        noteAnsweredByAddress(req.method, req.path, isAuthenticated(req));
    req.adminLocked = m_AdminLocked;
    req.boothShare = m_AdminLocked && m_BoothShare;
    req.multiSession = m_MultiSession;
    req.isLocal = decision.adminPrivilege;
    req.isHostMachine = decision.hostMachine;
    // This machine and nothing else: hostMachine also counts a host-key
    // session over the public domain, which is a browser elsewhere.
    req.isThisMachine = decision.localPrivilege;
    req.hostTrusted = decision.hostTrusted;

    // The frontend fetches the admin key here. Handled inline rather than as a
    // route so it can never be reached without the checks above.
    if (req.path == QLatin1String("/api/admin/token")) {
        QJsonObject obj;
        HttpResponse resp;
        switch (RequestGuard::adminTokenReply(decision, ctx, isAuthenticated(req))) {
        case RequestGuard::AdminTokenReply::Grant:
            obj["token"] = m_AdminKey;
            resp = HttpResponse::json(obj);
            break;
        case RequestGuard::AdminTokenReply::Empty:
            // A valid session that simply has no admin rights (a remote client
            // that has not unlocked with the admin password). Answer plainly
            // with no key — and do NOT count it as an auth failure, or
            // ConnectionGuard would ban a legitimate remote user from their own
            // server after AUTHFAIL_MAX page loads.
            resp = HttpResponse::json(obj);
            break;
        case RequestGuard::AdminTokenReply::Deny:
            m_ConnGuard.reportAuthFailure(req.clientAddress);
            obj["error"] = "forbidden";
            resp = HttpResponse::json(obj, 403);
            break;
        }
        resp.headers["Cache-Control"] = "no-store";
        respond(resp);
        return;
    }

    // The set of files that make up the application, for a browser that has to
    // pull all of them through a data channel before it can start. Answered
    // inline, before the session gate, because every file it names is already
    // served to anyone who asks — the list adds no reach, only the ability to
    // fetch them in one pass instead of discovering them one redirect at a time.
    if (req.path == QLatin1String("/api/app/manifest")) {
        QJsonArray files;
        // Beside the paths rather than in them: a bootstrap of before v0.4.1 reads
        // `files` as a list of strings, and one of now still meets older hosts
        // that send no sizes.
        QJsonArray sizes;
        // And what each one hashes to (sha256, hex), as this very request would
        // be served it — the shell rewritten for the tunnel included. The
        // bootstrap checks its cached copy against these on every start: every
        // machine's interface shares one origin, so a page of another machine
        // could have rewritten that cache, and this list, fetched from THIS
        // machine over a channel its key signed, is what tells (R1, 26/10/2026).
        // Empty where the copy legitimately differs: the web manifest, which
        // carries a key of its own and which the signed-in page writes over.
        QJsonArray hashes;
        const QStringList paths = m_StaticFiles->listFiles();
        if (m_ShellHashesTag != m_StaticFiles->contentTag()) {
            m_ShellHashes.clear();
            m_ShellHashesTag = m_StaticFiles->contentTag();
        }
        for (const QString& p : paths) {
            files.append(p);
            sizes.append(m_StaticFiles->servedSize(p));
            const bool rewritten =
                viaTunnel && m_HomeScreenIdentity && p == QLatin1String("/index.html");
            if (p == QLatin1String("/manifest.webmanifest")) {
                hashes.append(QString());
                continue;
            }
            if (!rewritten) {
                auto known = m_ShellHashes.constFind(p);
                if (known != m_ShellHashes.constEnd()) {
                    hashes.append(*known);
                    continue;
                }
            }
            HttpResponse file = m_StaticFiles->serveFile(p);
            if (rewritten && file.statusCode == 200) personaliseForHomeScreen(req, file, QString());
            const QString digest =
                file.statusCode == 200
                    ? QString::fromLatin1(
                          QCryptographicHash::hash(file.body, QCryptographicHash::Sha256).toHex())
                    : QString();
            if (!rewritten) m_ShellHashes.insert(p, digest);
            hashes.append(digest);
        }

        // App version + a fingerprint of the served bytes. The bootstrap uses
        // this string alone to decide whether its cached copy of the whole
        // application is still current, so the app version cannot carry it on
        // its own: a frontend edit under an unchanged build would leave every
        // bootstrapped browser pinned to the old files with no way to notice
        // (the service worker serves that shelf without revalidating).
        //
        // Through the tunnel the shell and the manifest also carry this machine's
        // name and identifier (see below), so those join the fingerprint: a
        // rename has to reach a cached copy the same way an edited file does.
        QString version =
            QCoreApplication::applicationVersion() + QLatin1Char('-') + m_StaticFiles->contentTag();
        if (viaTunnel && m_HomeScreenIdentity) {
            // Bumped whenever the rewrite itself changes what it writes, so a
            // shell cached under the previous rewrite is fetched again.
            static const QString kShellShape = QStringLiteral("2|");
            const HomeScreenIdentity who = m_HomeScreenIdentity(req);
            version +=
                QLatin1Char('-') +
                QString::fromLatin1(
                    QCryptographicHash::hash(
                        (kShellShape + who.hostId + QLatin1Char('|') + who.machineName).toUtf8(),
                        QCryptographicHash::Md5)
                        .toHex()
                        .left(8));
        }
        HttpResponse manifest = HttpResponse::json(QJsonObject{{QStringLiteral("version"), version},
                                                               {QStringLiteral("files"), files},
                                                               {QStringLiteral("sizes"), sizes},
                                                               {QStringLiteral("sha256"), hashes}});
        manifest.headers["Cache-Control"] = "no-store";
        respond(manifest);
        return;
    }

    // The manifest a home-screen shortcut is made from, for a page reached
    // through the tunnel (see the shell rewrite below). Before the session gate
    // because a page that is not signed in still gets a shortcut — one that asks
    // for the PIN — and nothing in this answer is sensitive but the key, which
    // only a signed-in session's own request is given.
    //
    // ?go=<alias> makes it the manifest of a link straight to one app (issue
    // #63), on the tunnel and off it. The alias is checked for its shape and
    // for nothing else: whether it exists is not this answer's to say, and the
    // answer is the same either way. It names no app and shows no app's icon —
    // the browser fetches a manifest without the session.
    if (req.path == QLatin1String("/api/app/web-manifest")) {
        const bool linkAsked = req.queryParams.contains(QStringLiteral("go"));
        const QString appLink = req.queryParams.value(QStringLiteral("go"));
        if (req.method != QLatin1String("GET") ||
            (!linkAsked && (!viaTunnel || !m_HomeScreenIdentity))) {
            respond(HttpResponse::error(404, "Not Found"));
            return;
        }
        if (linkAsked && !mw::applinks::validAlias(appLink)) {
            respond(HttpResponse::error(400, "Bad Request"));
            return;
        }
        HttpResponse resp = m_StaticFiles->serveFile(QStringLiteral("/manifest.webmanifest"));
        if (resp.statusCode == 200) {
            if (viaTunnel && m_HomeScreenIdentity)
                personaliseForHomeScreen(req, resp, QString(), appLink);
            else
                // This origin is the machine: its own "/", the link, the icons
                // inlined (relative to this route they would point nowhere),
                // and the edition's name — no machine's, no app's.
                resp.body =
                    mw::homescreen::manifest(resp.body, QString(), QString(), QString(),
                                             homeScreenIcon("/assets/icon-192.png"),
                                             homeScreenIcon("/assets/icon-512.png"), appLink);
        }
        resp.headers.remove("ETag");
        resp.headers.remove("Last-Modified");
        resp.headers["Cache-Control"] = "no-store";
        respond(resp);
        return;
    }

    if (!req.path.startsWith("/api/")) {
        respond(staticFileAnswer(req, arrival));
        return;
    }

    // ── Auth check for API routes ──────────────────────────────────────────
    // Exemptions: localhost, /api/auth/*, /api/health, and /api/server/hostname
    // for whoever may know this machine's name without a session (this LAN, the
    // host machine: AuthManager::mayKnowMachineName); /api/server/status (ports)
    // requires a session. /api/share/player/* is the one other public surface: a
    // player has no MoonlightWeb session and never gets one — those routes
    // authenticate the device from its own mw_player cookie and report their
    // own failures.
    const bool hostnameWithoutSession = req.path == QLatin1String("/api/server/hostname") &&
                                        AuthManager::mayKnowMachineName(req, false);
    if (m_AuthManager && !localPrivilege && !SessionGate::openWithoutSession(req.path) &&
        !hostnameWithoutSession && !isAuthenticated(req)) {
        // Unauthenticated remote API hit = credential scanning; feed the guard
        // so repeated failures ban the source IP.
        m_ConnGuard.reportAuthFailure(req.clientAddress);
        QJsonObject obj;
        obj["error"] = "authentication_required";
        respond(HttpResponse::json(obj, 401));
        return;
    }

    m_Router->dispatchAsync(req, [respond](const HttpResponse& resp) {
        // API answers are per-session state (host list, sessions, settings)
        // and several are privilege-dependent — the very same URL returns
        // less to a remote client than to the host. Nothing may keep a copy:
        // no-store also keeps them out of the browser's on-disk cache, where
        // they would outlive the session that was allowed to see them.
        // Handlers that set their own policy keep it.
        HttpResponse out = resp;
        if (!out.headers.contains("Cache-Control")) out.headers["Cache-Control"] = "no-store";
        respond(out);
    });
}

void HttpServer::serveLocal(const mw::localchannel::Request& request,
                            std::function<void(const mw::localchannel::Reply&)> respond)
{
    serveRequest(mw::localchannel::httpRequestFor(request), Arrival::Local,
                 [respond = std::move(respond)](const HttpResponse& response) {
                     respond(mw::localchannel::replyFor(response));
                 });
}

void HttpServer::handleWebSocketUpgrade(QTcpSocket* clientSocket, const QByteArray& requestData)
{
    const HttpRequest up = HttpParser::parse(requestData);
    const QString peerAddr = clientSocket->peerAddress().toString();

    // Same refusal as the REST path: a control character in the target means the
    // handshake was crafted, and it is forwarded verbatim to the WS server below.
    if (!HttpParser::mayBeServed(up)) {
        Logger::warning(QString("[HttpServer] Malformed WebSocket upgrade target refused from %1")
                            .arg(peerAddr));
        m_ConnGuard.reportAuthFailure(peerAddr);
        sendResponse(clientSocket, HttpResponse::error(400, "Bad Request"));
        return;
    }

    // A listed TV on plain HTTP: a gate of its own (upgradeLanHttp), never the
    // exemptions below.
    if (!qobject_cast<QSslSocket*>(clientSocket)) {
        HttpRequest probe = up;
        probe.clientAddress = peerAddr;
        const QString lanHttpHost = lanHttpArrival(probe);
        if (!lanHttpHost.isEmpty()) {
            upgradeLanHttp(clientSocket, requestData, up, peerAddr, lanHttpHost);
            return;
        }
    }

    // ── Origin check ──────────────────────────────────────────────────────────
    // WebSockets are not subject to the same-origin policy: any page may open
    // one to any host, and no CORS negotiation stands in the way. Since a local
    // peer skips the session check below, a page open in the host's browser
    // would otherwise reach the signaling channel directly — which relays
    // keyboard and mouse events to the streamed desktop. Browsers always send
    // Origin on the handshake and a page cannot alter it.
    if (!RequestGuard::isWebSocketOriginAllowed(up.headers.value("origin"),
                                                up.headers.value("host"))) {
        Logger::warning(QString("[HttpServer] WebSocket upgrade refused: origin '%1' does not "
                                "match host '%2'")
                            .arg(up.headers.value("origin"), up.headers.value("host")));
        m_ConnGuard.reportAuthFailure(peerAddr);
        QJsonObject obj;
        obj["error"] = "cross_site_request_blocked";
        sendResponse(clientSocket, HttpResponse::json(obj, 403));
        return;
    }

    // Parse the WebSocket path from the upgrade request to determine the target.
    //   GET /ws          → proxy to m_SignalingPort (WebRTC signaling, slot 0)
    //   GET /ws/stream   → proxy to m_StreamRelayPort (legacy WSS, slot 0)
    //   GET /ws/control  → proxy to m_ControlPort (single-tab dedup channel)
    //   GET /wsN         → proxy to slot N's signaling (1 = owner standby,
    //   GET /wsN/stream  → proxy to slot N's legacy relay   2.. = players)
    QString firstLine = QString::fromUtf8(requestData.left(requestData.indexOf("\r\n")));
    QString path = firstLine.section(' ', 1, 1);

    bool wsIsRelay = false;
    const int wsSlot = slotFromWsPath(path, &wsIsRelay);
    // Player slots are the bounded range [firstPlayerSlot, firstExtraSlot): those
    // callers hold an mw_player cookie and nothing else. An "extra" slot at or
    // above firstExtraSlot is the OWNER streaming a second host, so it must be
    // authenticated as the owner (session / local privilege), NOT gated behind a
    // player cookie it will never have — which otherwise 401s its /wsN upgrade.
    const bool playerSlot = wsSlot >= m_FirstPlayerSlot && wsSlot < m_FirstExtraSlot;

    quint16 targetPort = m_SignalingPort;
    if (path == QLatin1String("/ws/control")) {
        targetPort = m_ControlPort;
    } else if (wsSlot == 0) {
        targetPort = wsIsRelay ? m_StreamRelayPort : m_SignalingPort;
    } else if (wsSlot > 0) {
        const SlotPorts ports = m_SlotPorts.value(wsSlot);
        targetPort = wsIsRelay ? ports.relay : ports.signaling;
        if (targetPort == 0) {
            Logger::warning(
                QString("[HttpServer] WebSocket upgrade for unconfigured slot %1").arg(wsSlot));
            sendResponse(clientSocket, HttpResponse::error(404, "Not Found"));
            return;
        }
    }

    // ── Auth check: validate the caller before proxying the WS upgrade ────
    // Same Host requirement as the REST path: a rebound name must not inherit
    // the local peer's exemption, and neither must the public domain — behind a
    // TLS-terminating tunnel every visitor arrives from loopback under it, and
    // this channel carries keyboard and mouse. The host machine reaching itself
    // through the domain still passes: it holds a host-key session.
    //
    // A player's slot is the exception: those callers have no MoonlightWeb
    // session and never will, so the mw_player cookie bound to that slot's
    // activation is what opens it — and nothing else, not even a local peer.
    const bool localPrivilege = HttpServer::isLocalRequest(peerAddr) &&
                                RequestGuard::isLocalHostName(up.headers.value("host")) &&
                                !RequestGuard::forwardedByProxy(up.headers);
    if (playerSlot) {
        if (!m_PlayerSlotAuth || !m_PlayerSlotAuth(up, wsSlot)) {
            m_ConnGuard.reportAuthFailure(peerAddr);
            QJsonObject obj;
            obj["error"] = "authentication_required";
            sendResponse(clientSocket, HttpResponse::json(obj, 401));
            return;
        }
    } else if (m_AuthManager && !localPrivilege) {
        if (!m_AuthManager->validateSession(sessionTokenFromRequest(up))) {
            m_ConnGuard.reportAuthFailure(peerAddr);
            QJsonObject obj;
            obj["error"] = "authentication_required";
            HttpResponse resp = HttpResponse::json(obj, 401);
            sendResponse(clientSocket, resp);
            return;
        }
    } else if (m_AuthManager) {
        const QString token = sessionTokenFromRequest(up);
        if (!m_AuthManager->isHostSession(token) && !m_AuthManager->isAdminSession(token))
            noteAnsweredByAddress(QStringLiteral("WebSocket"), path,
                                  m_AuthManager->validateSession(token));
    }

    qInfo() << "[HttpServer] WebSocket upgrade detected, path=" << path
            << "targetPort=" << targetPort;
    proxyWebSocket(clientSocket, requestData, targetPort);
}

void HttpServer::proxyWebSocket(QTcpSocket* clientSocket, const QByteArray& requestData,
                                quint16 targetPort, int delayMs)
{
    // Copy the upgrade request BEFORE removing from m_Buffers.  requestData is a
    // const reference to the QByteArray inside m_Buffers — remove() destroys it.
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization) — copy is required.
    QByteArray upgradeRequest = mw::loopback::stampUpgrade(requestData, mw::loopback::key());

    // Remove from our tracking — HttpServer should no longer manage this socket.
    m_Buffers.remove(clientSocket);
    m_PendingAsyncSockets.remove(clientSocket);
    m_RequestIds.remove(clientSocket);
    // A kept-alive connection may upgrade after other requests: its idle close
    // must not cut the WebSocket it has become.
    stopIdleClose(clientSocket);

    // Disconnect HttpServer's handlers from this socket so they don't interfere
    // with the bidirectional proxy.
    QObject::disconnect(clientSocket, &QTcpSocket::readyRead, this, &HttpServer::onReadyRead);
    QObject::disconnect(clientSocket, &QTcpSocket::disconnected, this, &HttpServer::onDisconnected);

    // Target socket: connects to the local WebSocket server (signaling or stream relay).
    QTcpSocket* target = new QTcpSocket(this);

    // Guard flag: cleanup is called at most once, regardless of which signal
    // fires first (client disconnect, target disconnect, target error). A
    // shared_ptr (not a raw new/delete) is required because the socket
    // destructors triggered by deleteLater() below emit disconnected() again
    // *from inside ~QAbstractSocket* — that re-entrant emission still reaches
    // this lambda (connections are only severed later, in ~QObject). With a raw
    // guard that had already been deleted, the re-entrant call read freed memory
    // and then dereferenced the half-destroyed socket via state() → SIGSEGV
    // (observed on macOS during WSS transport churn). The shared_ptr keeps the
    // flag alive for the lifetime of every connection that captured it, so the
    // re-entrant call sees *guard == true and returns immediately.
    auto guard = std::make_shared<bool>(false);

    auto cleanup = [clientSocket, target, guard]() {
        if (*guard) return;
        *guard = true;
        if (clientSocket->state() == QAbstractSocket::ConnectedState)
            clientSocket->disconnectFromHost();
        if (target->state() == QAbstractSocket::ConnectedState) target->disconnectFromHost();
        target->deleteLater();
        clientSocket->deleteLater();
    };

    // Pre-connect cleanup: if client disconnects before target connects,
    // this handler ensures the target socket is not left dangling.
    QObject::connect(clientSocket, &QTcpSocket::disconnected, cleanup);

    QObject::connect(
        target, &QTcpSocket::connected, [clientSocket, target, upgradeRequest, guard]() {
            // Late connection after cleanup: tear down and return.
            if (*guard) {
                target->disconnectFromHost();
                return;
            }

            // Forward the initial HTTP upgrade request to the signaling server.
            // This includes all headers (Upgrade, Sec-WebSocket-Key, etc.).
            target->write(upgradeRequest);

            // Bidirectional forwarding: client <-> signaling server.
            QObject::connect(clientSocket, &QTcpSocket::readyRead,
                             [clientSocket, target]() { target->write(clientSocket->readAll()); });
            QObject::connect(target, &QTcpSocket::readyRead,
                             [clientSocket, target]() { clientSocket->write(target->readAll()); });
        });

    // Post-connect cleanup: when either side disconnects or errors out.
    QObject::connect(target, &QTcpSocket::disconnected, cleanup);
    QObject::connect(target, &QAbstractSocket::errorOccurred,
                     [target, cleanup](QAbstractSocket::SocketError) {
                         qWarning() << "[HttpServer] WebSocket proxy: connection error:"
                                    << target->errorString();
                         cleanup();
                     });

    // Later when the socket it replaces has to be let go of first: the server
    // behind takes one client at a time.
    if (delayMs > 0) {
        QTimer::singleShot(delayMs, target, [target, targetPort]() {
            target->connectToHost(QHostAddress::LocalHost, targetPort);
        });
        return;
    }
    target->connectToHost(QHostAddress::LocalHost, targetPort);
}

void HttpServer::sendResponse(QTcpSocket* socket, const HttpResponse& response,
                              const QString& hostHeader, bool keepAlive, const QString& lanHttpHost)
{
    // Only log failures — per-request logging floods the console with the
    // periodic /api/hosts polling.
    if (response.statusCode >= 400) {
        qInfo() << "[HttpServer] sendResponse, status=" << response.statusCode
                << "bodySize=" << response.body.size() << "socket=" << socket
                << "peer=" << (socket ? socket->peerAddress().toString() : "null")
                << "state=" << (socket ? socket->state() : -1);
    }

    QByteArray respData;
    QString statusText;
    switch (response.statusCode) {
    case 200: statusText = "OK"; break;
    case 201: statusText = "Created"; break;
    case 204: statusText = "No Content"; break;
    case 304: statusText = "Not Modified"; break;
    case 307: statusText = "Temporary Redirect"; break;
    case 400: statusText = "Bad Request"; break;
    case 401: statusText = "Unauthorized"; break;
    case 403: statusText = "Forbidden"; break;
    case 404: statusText = "Not Found"; break;
    case 405: statusText = "Method Not Allowed"; break;
    case 413: statusText = "Payload Too Large"; break;
    case 415: statusText = "Unsupported Media Type"; break;
    case 429: statusText = "Too Many Requests"; break;
    case 431: statusText = "Request Header Fields Too Large"; break;
    case 500: statusText = "Internal Server Error"; break;
    case 501: statusText = "Not Implemented"; break;
    case 504: statusText = "Gateway Timeout"; break;
    default: statusText = "Unknown"; break;
    }

    // Defaults first, then the handler's own headers on top: a handler that sets
    // Cache-Control or a stricter policy wins, and neither can be emitted twice.
    QMap<QString, QString> headers = securityHeaders(hostHeader);
    // A TV on plain HTTP: its page may open ws:// to the name it was served
    // under, built from the validated value and not from the header, and HSTS
    // has no business on an answer that is not HTTPS.
    if (!lanHttpHost.isEmpty()) {
        headers["Content-Security-Policy"] = LanHttp::securityPolicy(lanHttpHost);
        headers.remove("Strict-Transport-Security");
    }
    keepAlive = keepAlive && socket->state() == QAbstractSocket::ConnectedState;
    if (keepAlive) {
        headers["Connection"] = "keep-alive";
        headers["Keep-Alive"] = QString("timeout=%1").arg(KEEPALIVE_IDLE_MS / 1000);
    } else {
        headers["Connection"] = "close";
    }

    for (auto it = response.headers.cbegin(); it != response.headers.cend(); ++it)
        headers[it.key()] = it.value();

    respData.append("HTTP/1.1 " + QByteArray::number(response.statusCode) + " " +
                    statusText.toUtf8() + "\r\n");
    // 304 Not Modified carries no body and no content type (the browser reuses
    // its cached representation); other responses always describe their body.
    if (!response.contentType.isEmpty())
        respData.append("Content-Type: " + sanitizeHeaderValue(response.contentType).toUtf8() +
                        "\r\n");
    respData.append("Content-Length: " + QByteArray::number(response.body.size()) + "\r\n");

    // Last barrier against header injection: whatever a handler put in a header
    // value, it cannot end the line and start one of its own. The request path is
    // already refused at parse time, so this only ever fires on a bug.
    for (auto it = headers.cbegin(); it != headers.cend(); ++it)
        respData.append(sanitizeHeaderValue(it.key()).toUtf8() + ": " +
                        sanitizeHeaderValue(it.value()).toUtf8() + "\r\n");

    respData.append("\r\n");
    respData.append(response.body);

    socket->write(respData);
    socket->flush();
    if (!keepAlive) {
        socket->disconnectFromHost();
        return;
    }

    armIdleClose(socket);
    // A request that came in behind this one waited in the buffer (pipelining);
    // take it up from the event loop rather than from inside this answer.
    if (!m_Buffers.value(socket).isEmpty()) {
        QTimer::singleShot(0, socket, [this, socket]() {
            if (m_Buffers.contains(socket) && !m_PendingAsyncSockets.contains(socket))
                onReadyReadSocket(socket);
        });
    }
}

void HttpServer::armIdleClose(QTcpSocket* socket)
{
    auto* idle =
        socket->findChild<QTimer*>(QStringLiteral("mw-keepalive-idle"), Qt::FindDirectChildrenOnly);
    if (!idle) {
        idle = new QTimer(socket);
        idle->setObjectName(QStringLiteral("mw-keepalive-idle"));
        idle->setSingleShot(true);
        idle->setInterval(KEEPALIVE_IDLE_MS);
        connect(idle, &QTimer::timeout, socket, [this, socket]() {
            if (!m_PendingAsyncSockets.contains(socket)) socket->disconnectFromHost();
        });
    }
    idle->start();
}

void HttpServer::stopIdleClose(QTcpSocket* socket)
{
    if (auto* idle = socket->findChild<QTimer*>(QStringLiteral("mw-keepalive-idle"),
                                                Qt::FindDirectChildrenOnly))
        idle->stop();
}

HttpResponse HttpServer::staticFileAnswer(const HttpRequest& req, Arrival arrival) const
{
    const bool viaTunnel = arrival == Arrival::Tunnel;

    // Static assets answer reads and nothing else. Every write verb on them
    // was already a no-op that returned the app shell with 200; saying 405
    // states the contract instead of implying the request did something.
    if (req.method != QLatin1String("GET") && req.method != QLatin1String("HEAD")) {
        HttpResponse notAllowed = HttpResponse::error(405, "Method Not Allowed");
        notAllowed.headers["Allow"] = "GET, HEAD";
        return notAllowed;
    }

    // /version.json is synthesised from the running app version (single
    // source of truth: MW_VERSION, baked in at build from the git tag) so
    // it never needs hand-bumping. The frontend's VersionGuard polls it and
    // reloads when it changes, pulling a fresh app after every update.
    if (req.path == "/version.json") {
        HttpResponse resp;
        resp.statusCode = 200;
        resp.contentType = "application/json";
        resp.body = "{\"version\":\"" + QCoreApplication::applicationVersion().toUtf8() + "\"}\n";
        resp.headers["Cache-Control"] = "no-cache, must-revalidate";
        return resp;
    }

    // The page a link of this machine opens first (server/OwnerHandoff.h),
    // under a policy of its own: its files and nothing else, no referrer, and
    // nothing of it kept.
    if (req.path == QLatin1String(OwnerHandoff::kPagePath) ||
        req.path == QLatin1String(OwnerHandoff::kPageFile)) {
        HttpResponse resp = m_StaticFiles->serveFile(QLatin1String(OwnerHandoff::kPageFile));
        resp.headers.remove(QStringLiteral("ETag"));
        resp.headers.remove(QStringLiteral("Last-Modified"));
        resp.headers["Content-Security-Policy"] = QLatin1String(OwnerHandoff::kPagePolicy);
        resp.headers["Referrer-Policy"] = "no-referrer";
        resp.headers["Cache-Control"] = "no-store";
        if (req.method == QLatin1String("HEAD")) resp.body.clear();
        return resp;
    }

    const QString lastSegment = req.path.section(QLatin1Char('/'), -1);
    const bool looksLikeFile = lastSegment.contains(QLatin1Char('.'));

    // What a home-screen shortcut is made of, rewritten for a page reached
    // through the introduction server (HomeScreenShell.h has the why). The
    // file's own ETag no longer describes those bytes, so the conditional
    // request is answered after the rewrite rather than by the file.
    const bool homeScreen = viaTunnel && m_HomeScreenIdentity &&
                            (!looksLikeFile || req.path == QLatin1String("/index.html") ||
                             req.path == QLatin1String("/manifest.webmanifest"));
    // A link straight to one app made into a home-screen icon (issue #63),
    // only for a request that came the direct way in, and only for an alias's
    // shape: the shell that names its manifest, and that manifest
    // (HomeScreenShell.h appIconPart). Decided here and nowhere else, by
    // equality with that one arrival: any other way in — the tunnel, a TV on
    // plain HTTP, one added later — gets the ordinary files.
    const mw::homescreen::IconReach iconReach = arrival == Arrival::Socket
                                                    ? mw::homescreen::IconReach::DirectToHost
                                                    : mw::homescreen::IconReach::Elsewhere;
    const mw::homescreen::AppIconPart appIcon =
        mw::homescreen::appIconPart(req.path, req.queryParams.value(QStringLiteral("icon")),
                                    req.queryParams.value(QStringLiteral("go")), iconReach);
    const bool appIconAsked = appIcon != mw::homescreen::AppIconPart::None;
    const QString ifNoneMatch = req.headers.value("if-none-match");
    const QString fileIfNoneMatch = (homeScreen || appIconAsked) ? QString() : ifNoneMatch;

    HttpResponse resp = m_StaticFiles->serveFile(req.path, fileIfNoneMatch);
    // SPA fallback: a path with no file extension is a frontend route
    // (/admin, /settings) and gets index.html so the History API can pick it
    // up on reload. A path that names a file is a genuine miss and must say
    // so — answering 200 with the app shell for /settings.json or /.git/config
    // makes every probe look like a hit, both to a scanner and to a reader
    // trying to tell a real leak from the fallback.
    if (resp.statusCode == 404 && !looksLikeFile)
        resp = m_StaticFiles->serveFile("/", fileIfNoneMatch);
    if (homeScreen && resp.statusCode == 200) personaliseForHomeScreen(req, resp, ifNoneMatch);
    if (appIconAsked && resp.statusCode == 200)
        personaliseForAppIcon(req, resp, appIcon == mw::homescreen::AppIconPart::Shell,
                              ifNoneMatch);
    // HEAD is the same response without the representation.
    if (req.method == QLatin1String("HEAD")) resp.body.clear();
    return resp;
}

// --- Plain HTTP for the listed TVs (issue #42) -------------------------------

namespace {

/// A value of the file or of a header, as a log line may show it: short, and
/// with nothing that could start a line of its own.
QString shownForLog(const QString& value)
{
    QString text = value.left(64);
    for (QChar& c : text)
        if (c.unicode() < 0x20 || c.unicode() == 0x7F) c = QLatin1Char('?');
    return text;
}

} // namespace

void HttpServer::setAuthManager(AuthManager* am)
{
    if (m_AuthManager) disconnect(m_AuthManager, nullptr, this, nullptr);
    m_AuthManager = am;
    // Revoked, expired on a fixed bound, replaced, or gone with the device that
    // let it in: announced once its row is out of the file. A row the hourly
    // purge drops on a sliding bound is not announced (O3): its socket stays
    // open then, as its stream runs on, and that is meant.
    if (am) connect(am, &AuthManager::sessionDestroyed, this, &HttpServer::closeLanHttpSocket);
}

void HttpServer::closeLanHttpSocket(const QString& sessionId)
{
    const QPointer<QTcpSocket> socket = m_LanHttpSockets.take(sessionId);
    if (!socket || socket->state() != QAbstractSocket::ConnectedState) return;
    socket->disconnectFromHost();
    Logger::info(QString("[LanHttp] %1's connection closed with its session")
                     .arg(LanHttp::normalizePeer(socket->peerAddress().toString())));
}

void HttpServer::refreshLanHttpView()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_LanHttpReadAt != 0 && now - m_LanHttpReadAt < 2000) return;
    m_LanHttpReadAt = now;

    // The administrator's setting, also when written by hand in server.json:
    // turned off, the TVs let in for a short while go (S6). The admin page's
    // switch does it at once (SystemRoutes); this, and the hourly purge, catch
    // the file.
    if (m_AuthManager && !m_AuthManager->shortApprovalAllowed())
        m_AuthManager->endShortLanHttpSessions();

    // This machine's own addresses: never "a TV", and the only names a TV may
    // ask under.
    m_OwnAddresses.clear();
    m_OwnIpv4.clear();
    for (const QHostAddress& a : QNetworkInterface::allAddresses()) {
        m_OwnAddresses.insert(a.toString());
        if (a.protocol() == QAbstractSocket::IPv4Protocol && !a.isLoopback())
            m_OwnIpv4.insert(a.toString());
    }
    const QString machine = QSysInfo::machineHostName().section(QLatin1Char('.'), 0, 0).toLower();
    m_LocalName = machine.isEmpty() ? QString() : machine + QStringLiteral(".local");

    QStringList dropped;
    m_LanHttpUsable = LanHttp::usableClients(m_LanHttpClients ? m_LanHttpClients() : QStringList(),
                                             m_OwnAddresses, &dropped);
    for (const QString& entry : std::as_const(dropped)) {
        if (m_LanHttpDroppedSaid.contains(entry)) continue;
        m_LanHttpDroppedSaid.insert(entry);
        Logger::warning(
            QString("[LanHttp] lan_http_clients: '%1' is not the private IPv4 address of "
                    "another device: ignored")
                .arg(shownForLog(entry)));
    }
}

QString HttpServer::lanHttpArrival(const HttpRequest& req)
{
    // Nothing to compare with and nobody to sign in: plain HTTP is for nobody.
    if (!m_LanHttpClients || !m_AuthManager) return {};
    // A request passed along by a proxy is not the TV's own: whatever it says
    // about where it comes from, the socket's address is the proxy's.
    if (RequestGuard::forwardedByProxy(req.headers)) return {};
    refreshLanHttpView();
    if (m_LanHttpUsable.isEmpty()) return {};
    if (!LanHttp::admits(req.clientAddress, m_LanHttpUsable, m_OwnAddresses)) return {};
    return LanHttp::validatedHost(req.headers.value("host"), m_OwnIpv4, m_LocalName, m_HttpPort);
}

namespace {

/// What a TV's key is worth, asked from @p peer (LanHttp::Key).
LanHttp::Key keyOf(const AuthManager* auth, const QString& token, const QString& peer)
{
    if (token.isEmpty() || !auth) return LanHttp::Key::None;
    if (auth->validateLanHttpSession(token, peer)) return LanHttp::Key::Valid;
    const QString bound = auth->lanHttpBoundIp(token);
    if (!bound.isEmpty() && bound != LanHttp::normalizePeer(peer))
        return LanHttp::Key::OtherAddress;
    return LanHttp::Key::Expired;
}

} // namespace

void HttpServer::serveLanHttp(HttpRequest req, ResponseCallback respond)
{
    // A page of another site, and a body that is not JSON, are refused as on
    // HTTPS, with none of its privileges in the context.
    RequestGuard::Context ctx;
    ctx.publicDomain = m_Certs.domain();
    ctx.adminLocked = m_AdminLocked;
    const RequestGuard::Decision decision =
        RequestGuard::evaluate(RequestGuard::describe(req), ctx);

    // The rest is LanHttp::gate's to decide, without a socket, and tested as it
    // is: the routes named one by one, an Origin on every write, the key.
    const QString token = LanHttp::tokenFromCookieHeader(req.headers.value("cookie"));
    const LanHttp::Gate gate =
        LanHttp::gate(req.method, req.path, req.headers, req.lanHttpHost,
                      keyOf(m_AuthManager, token, req.clientAddress),
                      decision.outcome != RequestGuard::Outcome::Allow, m_LanHttpHostCheck);
    if (gate.counted) m_ConnGuard.reportAuthFailure(req.clientAddress);
    if (gate.verdict != LanHttp::Verdict::Serve) {
        if (gate.verdict != LanHttp::Verdict::NotFound)
            Logger::warning(QString("[LanHttp] Refused %1 %2 from %3 (%4)")
                                .arg(req.method, LanHttp::pathForLog(req.path), req.clientAddress,
                                     gate.verdict == LanHttp::Verdict::Forbidden
                                         ? QStringLiteral("another page")
                                     : gate.verdict == LanHttp::Verdict::OtherHost
                                         ? QStringLiteral("not this machine's own host")
                                         : QStringLiteral("not signed in")));
        HttpResponse refused;
        switch (gate.verdict) {
        case LanHttp::Verdict::Forbidden:
            refused = HttpResponse::json(
                QJsonObject{{"error", decision.outcome != RequestGuard::Outcome::Allow
                                          ? RequestGuard::blockError(decision.outcome)
                                          : QStringLiteral("cross_site_request_blocked")}},
                decision.outcome != RequestGuard::Outcome::Allow
                    ? RequestGuard::blockStatus(decision.outcome)
                    : 403);
            break;
        case LanHttp::Verdict::Unauthorized:
            refused = HttpResponse::json(QJsonObject{{"error", "authentication_required"}}, 401);
            break;
        case LanHttp::Verdict::OtherHost:
            refused = HttpResponse::json(QJsonObject{{"error", "plain_http_this_pc_only"}}, 403);
            break;
        default: refused = HttpResponse::error(404, "Not Found"); break;
        }
        respond(refused);
        return;
    }

    // Its one key, and nothing of the HTTPS side: the request goes on carrying
    // the mw_lan_http cookie alone, so that no route down the line can read a
    // mw_session or a mw_player a client sent in clear. And it is never this
    // machine, never its owner's browser, never an administrator.
    req.headers.remove("cookie");
    // The seat this TV holds on somebody else's stream, if it holds one: its
    // player cookie, which the server keeps for it, on the player routes only
    // (LanSeats). The key was proved above; nothing the TV sent is kept.
    QString cookieHeader = gate.cookieHeader;
    if (m_LanHttpSeatCookie && m_AuthManager && LanHttp::seatRoute(req.path)) {
        const QString sessionId = m_AuthManager->lanHttpSessionId(token, req.clientAddress);
        if (!sessionId.isEmpty())
            cookieHeader =
                LanHttp::withSeatCookie(cookieHeader, req.path, m_LanHttpSeatCookie(sessionId));
    }
    if (!cookieHeader.isEmpty()) req.headers["cookie"] = cookieHeader;
    req.isLocal = false;
    req.isHostMachine = false;
    req.isThisMachine = false;
    req.hostTrusted = false;
    req.viaTunnel = false;
    req.tunnelKey.clear();
    req.adminLocked = m_AdminLocked;
    req.boothShare = false;
    // Several devices on one stream, as on HTTPS: the multi-session gate
    // decides its starts and its stops, and it may join a stream somebody
    // else is watching. Its session stands for the key proof it cannot make
    // (JoinRoutes).
    req.multiSession = m_MultiSession;

    if (m_AdminLocked && RequestGuard::lockedByNoAdmin(req.method, req.path, false)) {
        QJsonObject obj;
        obj["error"] = "admin_locked";
        respond(HttpResponse::json(obj, 403));
        return;
    }

    if (!req.path.startsWith(QLatin1String("/api/"))) {
        respond(staticFileAnswer(req, Arrival::LanHttp));
        return;
    }

    m_Router->dispatchAsync(req, [respond](const HttpResponse& resp) {
        HttpResponse out = resp;
        if (!out.headers.contains("Cache-Control")) out.headers["Cache-Control"] = "no-store";
        // A seat's player cookie stays with the server: a TV is never given
        // one, whichever route made it.
        if (LanHttp::setsSeatCookie(out.headers.value("Set-Cookie")))
            out.headers.remove("Set-Cookie");
        respond(out);
    });
}

bool HttpServer::lanHttpListed(const QString& address)
{
    if (!m_LanHttpClients) return false;
    refreshLanHttpView();
    return LanHttp::admits(address, m_LanHttpUsable, m_OwnAddresses);
}

void HttpServer::upgradeLanHttp(QTcpSocket* clientSocket, const QByteArray& requestData,
                                const HttpRequest& up, const QString& peer,
                                const QString& lanHttpHost)
{
    // LanHttp::webSocketGate's to decide: the Origin, required and exact; a
    // slot's signalling socket, never the legacy video relay nor the control
    // channel; the key; and the slot, this TV's own stream's.
    const QString firstLine = QString::fromUtf8(requestData.left(requestData.indexOf("\r\n")));
    const QString path = firstLine.section(QLatin1Char(' '), 1, 1);
    const QString token = LanHttp::tokenFromCookieHeader(up.headers.value("cookie"));
    const LanHttp::WsGate gate = LanHttp::webSocketGate(
        up.headers.value("origin"), lanHttpHost, path, keyOf(m_AuthManager, token, peer),
        [this, &token](int slot) { return m_LanHttpSlotAuth && m_LanHttpSlotAuth(token, slot); });
    const quint16 targetPort = gate.status != 0 ? quint16(0)
                               : gate.slot == 0 ? m_SignalingPort
                                                : m_SlotPorts.value(gate.slot).signaling;
    if (gate.status != 0 || targetPort == 0) {
        if (gate.counted) m_ConnGuard.reportAuthFailure(peer);
        const int status = gate.status != 0 ? gate.status : 404;
        if (status != 404)
            Logger::warning(QString("[LanHttp] WebSocket refused from %1 (%2): %3")
                                .arg(peer, LanHttp::pathForLog(path))
                                .arg(status));
        sendResponse(
            clientSocket,
            HttpResponse::json(QJsonObject{{"error", status == 401   ? "authentication_required"
                                                     : status == 403 ? "forbidden"
                                                                     : "not_found"}},
                               status),
            QString(), false, lanHttpHost);
        return;
    }

    // One socket per TV: a new one closes the old, so that a page reloaded is
    // not turned away by the signalling server, which takes one client.
    const QString sessionId = m_AuthManager->lanHttpSessionId(token, peer);
    int delayMs = 0;
    const QPointer<QTcpSocket> old = m_LanHttpSockets.value(sessionId);
    if (old && old != clientSocket && old->state() == QAbstractSocket::ConnectedState) {
        old->disconnectFromHost();
        delayMs = 300;
        Logger::info(QString("[LanHttp] %1 opened a new connection; the previous one was closed")
                         .arg(LanHttp::normalizePeer(peer)));
    }
    m_LanHttpSockets.insert(sessionId, clientSocket);
    proxyWebSocket(clientSocket, requestData, targetPort, delayMs);
}
