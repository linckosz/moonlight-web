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

#include "RequestGuard.h"
#include "LanHttp.h"

#include <QHostAddress>
#include <QStringList>
#include <QUrl>

#include <iterator>

namespace RequestGuard {

namespace {

struct Authority
{
    QString host; // lowercased, IPv6 unbracketed
    QString port; // empty when absent or the scheme's default
};

Authority splitAuthority(const QString& value)
{
    const QString v = value.trimmed();
    if (v.isEmpty()) return {};

    QString host;
    QString port;

    // Accept both a full origin ("https://example.com:443") and a bare
    // authority ("example.com:443", "[::1]:80") — Origin is the former, Host
    // the latter.
    if (v.contains(QLatin1String("://"))) {
        const QUrl url(v);
        host = url.host(); // already unbracketed and lowercased by QUrl
        if (url.port() > 0) port = QString::number(url.port());
    } else if (v.startsWith(QLatin1Char('['))) {
        // IPv6 literal: the port, if any, follows the closing bracket.
        const int close = v.indexOf(QLatin1Char(']'));
        if (close < 0) return {v.toLower(), QString()}; // malformed; compare as-is
        host = v.mid(1, close - 1);
        const QString rest = v.mid(close + 1);
        if (rest.startsWith(QLatin1Char(':'))) port = rest.mid(1);
    } else {
        // A single colon separates host from port. Several means an unbracketed
        // IPv6 literal, which has no port to split off ("fe80::443" is an
        // address, not host "fe80:" on port 443).
        const int colon = v.lastIndexOf(QLatin1Char(':'));
        if (colon >= 0 && v.indexOf(QLatin1Char(':')) == colon) {
            host = v.left(colon);
            port = v.mid(colon + 1);
        } else {
            host = v;
        }
    }

    // Drop the scheme's default port so "example.com" and "example.com:443"
    // compare equal. A TLS-terminating tunnel forwards Host without the port
    // while the browser's Origin carries the implicit 443 (or vice versa), and
    // rejecting that pair would break every tunnelled deployment. Same-host
    // different-port is "same site" anyway — an attacker who owns another port
    // on our own hostname has already won.
    if (port == QLatin1String("80") || port == QLatin1String("443")) port.clear();

    return {host.toLower(), port};
}

} // namespace

QString normalizeAuthority(const QString& value)
{
    const Authority a = splitAuthority(value);
    if (a.host.isEmpty()) return {};
    return a.port.isEmpty() ? a.host : a.host + QLatin1Char(':') + a.port;
}

Initiator classifyInitiator(const QMap<QString, QString>& headers)
{
    // Sec-Fetch-Site is set by the browser itself and is unreachable from page
    // JavaScript, so a malicious page cannot forge it. Every engine that can run
    // a CSRF attack today sends it.
    //   same-origin → our own frontend
    //   none        → user-initiated navigation (address bar, bookmark)
    //   same-site   → a sibling subdomain; not us, treat as hostile
    //   cross-site  → another site entirely
    const QString site = headers.value(QStringLiteral("sec-fetch-site")).trimmed().toLower();
    if (!site.isEmpty()) {
        if (site == QLatin1String("same-origin") || site == QLatin1String("none"))
            return Initiator::SameOrigin;
        return Initiator::CrossSite;
    }

    // Fallback for engines that predate Sec-Fetch-Site: compare Origin (which
    // browsers always attach to cross-origin requests) against the Host we were
    // addressed as.
    const QString origin = headers.value(QStringLiteral("origin")).trimmed();
    if (origin.isEmpty()) return Initiator::Unknown; // curl, scripts, tunnels

    // "null" is what a sandboxed iframe or a cross-origin redirect produces.
    // An attacker can force it deliberately, so it never counts as ours.
    if (origin.compare(QLatin1String("null"), Qt::CaseInsensitive) == 0)
        return Initiator::CrossSite;

    const QString host = normalizeAuthority(headers.value(QStringLiteral("host")));
    if (host.isEmpty()) return Initiator::Unknown;

    return normalizeAuthority(origin) == host ? Initiator::SameOrigin : Initiator::CrossSite;
}

bool isCrossSite(const QMap<QString, QString>& headers)
{
    return classifyInitiator(headers) == Initiator::CrossSite;
}

bool isWebSocketOriginAllowed(const QString& origin, const QString& hostHeader)
{
    // WebSockets are exempt from the same-origin policy: any page may open one
    // to any host, and the handshake carries no CORS negotiation. The Origin
    // header is therefore the only thing standing between a malicious page and
    // the signaling channel (which relays keyboard and mouse events to the
    // host). Browsers always send it; non-browser clients never do.
    if (origin.trimmed().isEmpty()) return true;
    if (origin.compare(QLatin1String("null"), Qt::CaseInsensitive) == 0) return false;

    const QString host = normalizeAuthority(hostHeader);
    if (host.isEmpty()) return true; // no Host to compare against (HTTP/1.0)

    return normalizeAuthority(origin) == host;
}

bool isLocalHostName(const QString& hostHeader)
{
    // Port-insensitive on purpose: what matters is whether the NAME addresses
    // this machine. We routinely answer on a non-default HTTPS port (44729 and
    // friends after a port-parity rebind), and the port says nothing about who
    // the caller thinks they are talking to.
    const QString host = splitAuthority(hostHeader).host;

    // No Host header at all: HTTP/1.0 or a raw socket client. A browser always
    // sends one, so this cannot be a rebinding attack.
    if (host.isEmpty()) return true;

    if (host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1") ||
        host == QLatin1String("::1"))
        return true;

    const QHostAddress addr(host);
    if (!addr.isNull()) {
        // An IP literal: trusted when it is loopback or one of the private
        // ranges we serve the LAN on. A public IP literal is not — nothing in
        // the product addresses us that way, and honouring it would hand the
        // local privilege to whoever reaches the forwarded port.
        if (addr.isLoopback()) return true;
        if (addr.protocol() == QAbstractSocket::IPv4Protocol) {
            const quint32 ip = addr.toIPv4Address();
            if ((ip & 0xFF000000) == 0x0A000000) return true; // 10.0.0.0/8
            if ((ip & 0xFFF00000) == 0xAC100000) return true; // 172.16.0.0/12
            if ((ip & 0xFFFF0000) == 0xC0A80000) return true; // 192.168.0.0/16
        }
        if (addr.isLinkLocal()) return true; // 169.254/16, fe80::/10
        if (addr.protocol() == QAbstractSocket::IPv6Protocol) {
            // Unique local addresses (fc00::/7) are the IPv6 equivalent of
            // RFC 1918 and are what a v6-only LAN hands out.
            const Q_IPV6ADDR raw = addr.toIPv6Address();
            if ((raw[0] & 0xFE) == 0xFC) return true;
        }
        return false;
    }

    // An mDNS name is only resolvable by a machine on the same link, and cannot
    // be registered by an outsider.
    return host.endsWith(QLatin1String(".local"));
}

bool isTrustedHost(const QString& hostHeader, const QString& publicDomain)
{
    if (isLocalHostName(hostHeader)) return true;

    // Our own domain also speaks for this machine — the host reaches itself
    // that way through hairpin NAT, and every remote client arrives under it.
    // This is what stops DNS rebinding: attacker.example re-pointed at
    // 127.0.0.1 still carries its own name in Host and is refused.
    const QString host = splitAuthority(hostHeader).host;
    const QString domain = splitAuthority(publicDomain).host;
    return !domain.isEmpty() && host == domain;
}

QString hostName(const QString& hostHeader)
{
    // What a browser can send in Host: letters, digits, dots, hyphens, colons
    // (an IPv6 literal), underscores. Anything else is not written to the log
    // as it came, nor anything longer than a DNS name may be.
    static constexpr int kMax = 253;
    const QString host = splitAuthority(hostHeader).host;
    if (host.isEmpty()) return QStringLiteral("(none)");
    if (host.size() > kMax) return QStringLiteral("(not a name)");
    for (const QChar c : host) {
        const bool plain = (c >= QLatin1Char('a') && c <= QLatin1Char('z')) ||
                           (c >= QLatin1Char('0') && c <= QLatin1Char('9')) ||
                           c == QLatin1Char('.') || c == QLatin1Char('-') ||
                           c == QLatin1Char(':') || c == QLatin1Char('_');
        if (!plain) return QStringLiteral("(not a name)");
    }
    return host;
}

bool forwardedByProxy(const QMap<QString, QString>& headers)
{
    // One list for every caller: the ICE plan, the PIN proof and the access
    // decision must agree on what a proxied request looks like.
    static const char* const kProxyHeaders[] = {
        "x-forwarded-for",
        "x-forwarded-host",
        "x-forwarded-proto",
        "x-forwarded-server",
        "forwarded",
        "x-real-ip",
        "via",
        "cf-connecting-ip",
        "cf-ray",
        "cf-visitor",
        "true-client-ip",
        "x-client-ip",
        "x-cluster-client-ip",
        "fastly-client-ip",
        "tailscale-funnel-request",
        "x-original-url",
        "x-arr-ssl",
    };
    for (const char* name : kProxyHeaders)
        if (headers.contains(QLatin1String(name))) return true;
    return false;
}

namespace {

/// A loopback address, IPv4 mapped into IPv6 included ("::ffff:127.0.0.1").
bool isLoopbackAddress(const QString& text)
{
    const QHostAddress addr(text);
    if (addr.isNull()) return false;
    if (addr.isLoopback()) return true;
    bool mapped = false;
    const quint32 v4 = addr.toIPv4Address(&mapped);
    return mapped && QHostAddress(v4).isLoopback();
}

} // namespace

bool loopbackOnly(const QString& peer, const QString& hostHeader,
                  const QMap<QString, QString>& headers)
{
    if (!isLoopbackAddress(peer)) return false;
    // A Host is required here, unlike isLocalHostName: every browser sends one,
    // and a request without one has no loopback name to be served under.
    const QString host = splitAuthority(hostHeader).host;
    if (host.isEmpty()) return false;
    if (host != QLatin1String("localhost") && !isLoopbackAddress(host)) return false;
    return !forwardedByProxy(headers);
}

bool proxySaysHttps(const QMap<QString, QString>& headers, const QSet<QString>& repeatedHeaders)
{
    const QLatin1String xfp("x-forwarded-proto");
    const QLatin1String fwd("forwarded");
    if (!headers.contains(xfp) && !headers.contains(fwd)) return false;
    // A header given twice keeps only its last line in the map: its other
    // values are unknown, so it counts as a no.
    if (repeatedHeaders.contains(xfp) || repeatedHeaders.contains(fwd)) return false;
    const auto isHttps = [](QString v) {
        v = v.trimmed();
        if (v.size() >= 2 && v.startsWith(QLatin1Char('"')) && v.endsWith(QLatin1Char('"')))
            v = v.mid(1, v.size() - 2);
        return v.compare(QLatin1String("https"), Qt::CaseInsensitive) == 0;
    };
    if (headers.contains(xfp)) {
        for (const QString& item : headers.value(xfp).split(QLatin1Char(',')))
            if (!isHttps(item)) return false;
    }
    if (headers.contains(fwd)) {
        // Forwarded (RFC 7239): elements split by ',', pairs by ';'. Every
        // element must carry proto=https.
        for (const QString& element : headers.value(fwd).split(QLatin1Char(','))) {
            int protos = 0;
            for (const QString& pair : element.split(QLatin1Char(';'))) {
                const int eq = pair.indexOf(QLatin1Char('='));
                if (eq <= 0) continue;
                if (pair.left(eq).trimmed().compare(QLatin1String("proto"), Qt::CaseInsensitive) !=
                    0)
                    continue;
                if (!isHttps(pair.mid(eq + 1))) return false;
                ++protos;
            }
            if (protos != 1) return false;
        }
    }
    return true;
}

bool proxiedHttpsOnLoopback(const QString& peer, const QMap<QString, QString>& headers,
                            const QSet<QString>& repeatedHeaders)
{
    return isLoopbackAddress(peer) && proxySaysHttps(headers, repeatedHeaders);
}

namespace {

/// The peer as a private IPv4 of the local network (LanHttp::isPrivateIpv4,
/// "::ffff:" taken off), empty otherwise: loopback, CGNAT, public, IPv6.
QString lanPeer(const QString& peer)
{
    const QString v4 = LanHttp::normalizePeer(peer);
    return !v4.isEmpty() && LanHttp::isPrivateIpv4(v4) ? v4 : QString();
}

} // namespace

bool proxiedHttpsFromLan(const QString& peer, const QMap<QString, QString>& headers,
                         const QSet<QString>& repeatedHeaders, const QString& gateway)
{
    const QString v4 = lanPeer(peer);
    if (v4.isEmpty()) return false;
    // The router: a port forward with source NAT shows an Internet visitor
    // under its address, with headers of the visitor's own.
    const QString box = LanHttp::normalizePeer(gateway);
    if (!box.isEmpty() && box == v4) return false;
    return proxySaysHttps(headers, repeatedHeaders);
}

bool proxyHintWanted(const QString& peer, const QMap<QString, QString>& headers,
                     const QSet<QString>& repeatedHeaders)
{
    if (!isLoopbackAddress(peer) && lanPeer(peer).isEmpty()) return false;
    const bool proxied = forwardedByProxy(headers) ||
                         headers.contains(QLatin1String("x-forwarded-ssl")) ||
                         headers.contains(QLatin1String("front-end-https"));
    return proxied && !proxySaysHttps(headers, repeatedHeaders);
}

PlainArrival plainArrival(bool listedTv, bool tunnelEdge, const QString& peer,
                          const QString& hostHeader, const QMap<QString, QString>& headers,
                          const QSet<QString>& repeatedHeaders, const QString& gateway)
{
    // A TV the owner listed keeps its own path first, whatever it carries.
    if (listedTv) return PlainArrival::LanHttp;
    if (tunnelEdge) return PlainArrival::Served;
    if (loopbackOnly(peer, hostHeader, headers)) return PlainArrival::Served;
    if (proxiedHttpsOnLoopback(peer, headers, repeatedHeaders)) return PlainArrival::Served;
    if (proxiedHttpsFromLan(peer, headers, repeatedHeaders, gateway)) return PlainArrival::Served;
    return PlainArrival::Redirected;
}

QString proxyHintText(const QString& peer, const QMap<QString, QString>& headers,
                      const QSet<QString>& repeatedHeaders)
{
    // Names only: what a proxy writes in them is not ours to log.
    static const char* const kNames[] = {
        "x-forwarded-for", "x-forwarded-host", "x-forwarded-proto", "x-forwarded-ssl",
        "front-end-https", "forwarded",        "x-real-ip",         "via",
    };
    QStringList seen;
    for (const char* name : kNames)
        if (headers.contains(QLatin1String(name))) seen << QLatin1String(name);
    QStringList twice;
    for (const char* name : {"x-forwarded-proto", "forwarded"})
        if (repeatedHeaders.contains(QLatin1String(name))) twice << QLatin1String(name);
    QString text = QString("[HttpServer] A proxy at %1 relays plain HTTP").arg(peer);
    if (!seen.isEmpty()) text += QString(" (%1)").arg(seen.join(QStringLiteral(", ")));
    if (!twice.isEmpty())
        text += QString(" with %1 given more than once").arg(twice.join(QStringLiteral(" and ")));
    else
        text += QStringLiteral(" without saying the browser is on HTTPS");
    text += QStringLiteral(": redirected to HTTPS. Have it send X-Forwarded-Proto: https (or "
                           "Forwarded: proto=https) once, e.g. nginx: proxy_set_header "
                           "X-Forwarded-Proto $scheme;");
    return text;
}

ProxyHintLimiter::Verdict ProxyHintLimiter::take(const QString& peer, qint64 nowMs)
{
    // The global window: kGlobalMax lines per kWindowMs, then one line saying
    // the rest is held back, then silence until the window ends.
    if (m_WindowStart < 0 || nowMs - m_WindowStart >= kWindowMs) {
        m_WindowStart = nowMs;
        m_InWindow = 0;
        m_SuppressedSaid = false;
    }
    // Per peer: once per kWindowMs, the kMaxPeers most recent kept.
    for (int i = 0; i < m_Peers.size(); ++i) {
        if (m_Peers[i].first != peer) continue;
        if (nowMs - m_Peers[i].second < kWindowMs) return Verdict::Silent;
        m_Peers.removeAt(i);
        break;
    }
    if (m_InWindow >= kGlobalMax) {
        if (m_SuppressedSaid) return Verdict::Silent;
        m_SuppressedSaid = true;
        return Verdict::Suppressed;
    }
    ++m_InWindow;
    m_Peers.append({peer, nowMs});
    while (m_Peers.size() > kMaxPeers)
        m_Peers.removeFirst();
    return Verdict::Write;
}

bool isBodyContentTypeAllowed(const QString& contentType, qsizetype bodySize)
{
    if (bodySize <= 0) return true; // nothing to parse

    // Every API handler parses the body as JSON, so requiring the matching
    // content type costs us nothing — and it is a CSRF barrier in its own
    // right: application/json is not a CORS-safelisted value, so a cross-origin
    // fetch carrying it must pass a preflight, which we never answer.
    //
    // An absent content type is rejected too: `fetch(url, {method: 'POST',
    // body: new Blob([json])})` sends exactly that, with no preflight.
    const QString type = contentType.section(QLatin1Char(';'), 0, 0).trimmed().toLower();
    return type == QLatin1String("application/json");
}

Request describe(const HttpRequest& req)
{
    Request out;
    out.method = req.method;
    out.path = req.path;
    out.headers = req.headers;
    out.bodySize = req.body.size();
    return out;
}

int blockStatus(Outcome outcome)
{
    switch (outcome) {
    case Outcome::BlockCrossSite: return 403;
    case Outcome::BlockContentType: return 415;
    case Outcome::Allow: break;
    }
    return 0;
}

QString blockError(Outcome outcome)
{
    switch (outcome) {
    case Outcome::BlockCrossSite: return QStringLiteral("cross_site_request_blocked");
    case Outcome::BlockContentType: return QStringLiteral("unsupported_media_type");
    case Outcome::Allow: break;
    }
    return {};
}

Decision evaluate(const Request& req, const Context& ctx)
{
    Decision d;

    const bool isApi = req.path.startsWith(QLatin1String("/api/"));

    // Only the API grants privileges or changes state; static files are public
    // by design and must keep loading from anywhere (a bookmarked page, an
    // iframe on the user's own dashboard).
    if (isApi && isCrossSite(req.headers)) {
        d.outcome = Outcome::BlockCrossSite;
        return d;
    }
    if (isApi && !isBodyContentTypeAllowed(req.headers.value(QStringLiteral("content-type")),
                                           req.bodySize)) {
        d.outcome = Outcome::BlockContentType;
        return d;
    }
    d.outcome = Outcome::Allow;

    // The local channel is this machine by construction: a program of this
    // install asked, through a door no address and no name opens. Nothing is
    // read from Host here, and nothing from the peer; there is no admin key to
    // show either, for a caller that is not a browser another page could drive.
    // --noadmin still leaves nobody administering.
    if (ctx.localChannel) {
        d.hostTrusted = true;
        d.localPrivilege = true;
        d.hostMachine = true;
        d.adminPrivilege = !ctx.adminLocked;
        return d;
    }

    // The Host must be a name we own. This is the one check a rebinding attack
    // cannot dodge: it makes the attacker's page same-origin with us (so the
    // cross-site test above passes, and the attacker can READ our responses),
    // but the browser still sends the attacker's own name in Host.
    const QString hostHeader = req.headers.value(QStringLiteral("host"));
    d.hostTrusted = isTrustedHost(hostHeader, ctx.publicDomain);
    d.hostUntrusted = ctx.peerLocal && !d.hostTrusted;

    // Being reached from this machine is only worth something when the name we
    // were reached under could not have come from outside. Under the public
    // domain it could: a TLS-terminating tunnel runs here and forwards every
    // visitor from loopback, so the pair (local peer, our domain) describes the
    // whole internet just as well as it describes the host.
    // Nor when a proxy forwarded the request: the local peer is then the proxy,
    // and the caller is whoever reached it.
    d.localPrivilege =
        ctx.peerLocal && isLocalHostName(hostHeader) && !forwardedByProxy(req.headers);

    // Two ways to be the host machine: reach us from the machine itself, or
    // prove it with the host key over the public domain.
    d.hostMachine = d.localPrivilege || ctx.hostSession;

    // Admin writes need the admin key on top of the address check. Reads do
    // not: the admin page has to load and fetch that key in the first place.
    const bool mutating = req.method != QLatin1String("GET") && req.method != QLatin1String("HEAD");
    // A LAN machine that unlocked with the remote admin password gets the same
    // privileges as the host. Note that its *unlock* is gated separately (LAN
    // peer, trusted Host, rate limit) — by the time adminSession is set, that
    // check has already passed.
    d.adminPrivilege =
        !ctx.adminLocked && (d.hostMachine || ctx.adminSession) && (!mutating || ctx.adminKeyOk);

    return d;
}

namespace {

// Exact paths, exact verbs: what main.cpp's command-line verbs, tray client
// and second launch call, and the two reads a script of this machine asks
// besides (--local-request): what this machine can capture and encode, and
// the state of its virtual display (read only: changing it is a session's).
const LocalRoute kRoutes[] = {
    {"GET", "/api/health"},
    {"GET", "/api/native/status"},
    {"GET", "/api/native/virtual-display"},
    {"GET", "/api/server/status"},
    {"GET", "/api/server/remote-link"},
    {"GET", "/api/server/stream-activity"},
    {"GET", "/api/setup/status"},
    {"GET", "/api/auth/status"},
    {"GET", "/api/internet/status"},
    {"GET", "/api/internet/upnp-probe"},
    {"POST", "/api/internet/enable"},
    {"GET", "/api/settings/streaming"},
    {"POST", "/api/settings/streaming"},
    {"POST", "/api/admin/pin/generate"},
    // The stream join PIN's command-line verbs (JoinPinRoutes).
    {"GET", "/api/admin/join-pin"},
    {"POST", "/api/admin/join-pin"},
    {"POST", "/api/admin/join-pin/regenerate"},
    {"POST", "/api/admin/password"},
    {"POST", "/api/system/restart"},
    {"POST", "/api/system/quit"},
    // The tray's Disconnect (issue #42): the icon of a server that runs as
    // a service asks it this way. Never a script's (LocalRequest).
    {"POST", "/api/server/stream-disconnect"},
    {"POST", "/api/local/focus"},
};

} // namespace

bool localChannelRoute(const QString& method, const QString& path)
{
    for (const LocalRoute& route : kRoutes)
        if (method == QLatin1String(route.method) && path == QLatin1String(route.path)) return true;
    return false;
}

QList<LocalRoute> localChannelRoutes()
{
    return QList<LocalRoute>(std::begin(kRoutes), std::end(kRoutes));
}

LocalVerdict localCallerVerdict(bool service, const QString& serverSid,
                                const QString& administratorsSid, const LocalCaller& caller)
{
    if (!caller.readable || caller.sid.isEmpty() || serverSid.isEmpty())
        return LocalVerdict::Unreadable;
    // Before any account: a sandbox of the server's own account, or of an
    // administrator's, is still a sandbox.
    if (caller.integrityRid < kMediumIntegrity || caller.appContainer || caller.restricted)
        return LocalVerdict::Sandboxed;
    if (caller.sid == serverSid) return LocalVerdict::Admit;
    if (!service || administratorsSid.isEmpty()) return LocalVerdict::StandardAccount;
    for (const TokenGroup& group : caller.groups)
        if (group.sid == administratorsSid &&
            (group.attributes & (kGroupEnabled | kGroupDenyOnly)) != 0)
            return LocalVerdict::Admit;
    return LocalVerdict::StandardAccount;
}

LocalGate localChannelGate(const QString& method, const QString& path, LocalVerdict verdict)
{
    if (verdict != LocalVerdict::Admit) return LocalGate::Forbidden;
    return localChannelRoute(method, path) ? LocalGate::Pass : LocalGate::NotFound;
}

ServerVerdict serverVerdict(const ServerFacts& facts, const QString& accountSid,
                            const QString& administratorsSid)
{
    const QString system = QLatin1String(kSystemSid);
    const QString& owner = facts.pipeOwnerSid;
    if (owner.isEmpty()) return ServerVerdict::Unreadable;
    const bool ownerMine = !accountSid.isEmpty() && owner == accountSid;
    const bool ownerAdmins = !administratorsSid.isEmpty() && owner == administratorsSid;
    const bool ownerSystem = owner == system;
    if (!ownerMine && !ownerAdmins && !ownerSystem) return ServerVerdict::OtherOwner;

    if (facts.ownImage.isEmpty()) return ServerVerdict::Unreadable;
    // The server's executable, when it can be read, is this one.
    if (!facts.image.isEmpty() && facts.image.compare(facts.ownImage, Qt::CaseInsensitive) != 0)
        return ServerVerdict::OtherProgram;

    const QString& user = facts.tokenUserSid;
    // This account's own server, run as it is or elevated: its executable is
    // always this account's to read.
    if (!user.isEmpty() && !accountSid.isEmpty() && user == accountSid && user != system) {
        if (facts.image.isEmpty()) return ServerVerdict::Unreadable;
        return ownerMine || ownerAdmins ? ServerVerdict::Ours : ServerVerdict::OtherOwner;
    }
    // A service: the system's token, or none to read and the system's pipe.
    // A standard account may open neither its token nor its process, so it is
    // known from the pipe alone: the system's, served from session 0, by this
    // install, whose folder only the system and administrators may write to.
    if (user == system || (user.isEmpty() && ownerSystem)) {
        if (!ownerSystem) return ServerVerdict::OtherOwner;
        if (!facts.sessionRead || facts.sessionId != 0) return ServerVerdict::NotSessionZero;
        if (!facts.installDirLocked) return ServerVerdict::NotLocked;
        return ServerVerdict::Ours;
    }
    if (facts.image.isEmpty()) return ServerVerdict::Unreadable;
    return ServerVerdict::OtherAccount;
}

ServerVerdict unixServerVerdict(const UnixServerFacts& facts)
{
    if (facts.socketOwner < 0) return ServerVerdict::Unreadable;
    if (facts.machine) {
        if (!facts.folderLocked || facts.folderOwner < 0) return ServerVerdict::NotLocked;
        if (facts.socketOwner != facts.folderOwner) return ServerVerdict::OtherOwner;
        if (facts.peerUid < 0) return ServerVerdict::Unreadable;
        if (facts.peerUid != facts.folderOwner) return ServerVerdict::OtherAccount;
        return ServerVerdict::Ours;
    }
    if (facts.ownUid < 0) return ServerVerdict::Unreadable;
    if (facts.socketOwner != facts.ownUid && facts.socketOwner != 0)
        return ServerVerdict::OtherOwner;
    if (!facts.folderLocked) return ServerVerdict::NotLocked;
    if (facts.peerUid < 0) return ServerVerdict::Unreadable;
    if (facts.peerUid != facts.ownUid) return ServerVerdict::OtherAccount;
    if (facts.peerExe.isEmpty() || facts.ownExe.isEmpty()) return ServerVerdict::Unreadable;
    if (facts.peerExe != facts.ownExe) return ServerVerdict::OtherProgram;
    return ServerVerdict::Ours;
}

QString serverVerdictText(ServerVerdict verdict)
{
    switch (verdict) {
    case ServerVerdict::Ours: return QString();
    case ServerVerdict::Unreadable:
        return QStringLiteral("the program on the channel cannot be identified");
    case ServerVerdict::OtherOwner: return QStringLiteral("the channel belongs to another account");
    case ServerVerdict::OtherProgram:
        return QStringLiteral("the program on the channel is not this one");
    case ServerVerdict::OtherAccount:
        return QStringLiteral("the program on the channel runs as another account");
    case ServerVerdict::NotSessionZero:
        return QStringLiteral("the program on the channel is not a service");
    case ServerVerdict::NotLocked:
        return QStringLiteral("the channel, or the program on it, is where others may write");
    }
    return QStringLiteral("the program on the channel cannot be identified");
}

AdminTokenReply adminTokenReply(const Decision& decision, const Context& ctx, bool authenticated)
{
    // The host machine keeps its place without a session, it just holds no key.
    if (ctx.adminLocked)
        return authenticated || decision.hostMachine ? AdminTokenReply::Empty
                                                     : AdminTokenReply::Deny;
    if (decision.hostMachine || ctx.adminSession) return AdminTokenReply::Grant;
    if (authenticated) return AdminTokenReply::Empty;
    return AdminTokenReply::Deny;
}

bool lockedByNoAdmin(const QString& method, const QString& path, bool shareAllowed)
{
    const QStringList seg = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (method == QLatin1String("GET") || method == QLatin1String("HEAD")) return false;

    if (seg.size() < 2 || seg[0] != QLatin1String("api")) return false;
    const QString& area = seg[1];

    if (area == QLatin1String("system")) return true;
    if (area == QLatin1String("update")) return true;
    // The stream join PIN is changed by its administrator only, never in a
    // booth (its routes refuse it too: JoinPinRoutes).
    if (area == QLatin1String("admin") && seg.size() >= 3 && seg[2] == QLatin1String("join-pin"))
        return true;
    // The tray's Disconnect (issue #42): the icon greys it under --noadmin,
    // and the channel that carries it is refused it as well.
    if (path == QLatin1String("/api/server/stream-disconnect")) return true;
    // A link straight to an app (issue #63) is kept on this machine for good:
    // not a booth visitor's to make. Following one is a read, and stays open.
    if (area == QLatin1String("app-links")) return true;
    if (area == QLatin1String("auth")) {
        static const QStringList doors = {QStringLiteral("validate"),
                                          QStringLiteral("admin-unlock"),
                                          QStringLiteral("regenerate")};
        // A device asking in by the QR code it shows, and the page's answer to
        // it, are the PIN's door by another way (PhonePairing.h).
        if (seg.size() >= 3 && seg[2] == QLatin1String("pair-request")) return true;
        // The PIN proved without being sent (MW-PIN-v1) is the PIN login's other
        // door: both of its rounds, and whatever comes under it later.
        if (seg.size() >= 3 && seg[2] == QLatin1String("pin")) return true;
        return seg.size() == 3 && doors.contains(seg[2]);
    }
    if (area == QLatin1String("share")) {
        if (shareAllowed) return false;
        if (seg.size() >= 3 && seg[2] == QLatin1String("slots")) return true;
        return seg.size() == 4 && seg[2] == QLatin1String("player") &&
               seg[3] == QLatin1String("pin");
    }
    if (area == QLatin1String("hosts")) {
        if (seg.size() == 3) return true; // scan, manual, DELETE /api/hosts/:id
        // What a booth still does with a host it was given: wake it, play on it,
        // join someone's stream on it (it answers only with
        // multi_session_enabled on), see and draw again that stream's own PIN,
        // make a device its owner, set its level and stop its stream (these four
        // only with multi_session_pin_mode "stream"), and sign those for the
        // browser its session was paired with (LaunchGate). An allow-list, so a
        // route added later is locked until it says otherwise.
        static const QStringList play = {
            QStringLiteral("wol"),          QStringLiteral("start"),
            QStringLiteral("quit"),         QStringLiteral("stop-session"),
            QStringLiteral("launch-proof"), QStringLiteral("quit-ticket"),
            QStringLiteral("join"),         QStringLiteral("stream-pin"),
            QStringLiteral("stream-owner"), QStringLiteral("stream-stop"),
            QStringLiteral("stream-level")};
        // What the owner of a booth's stream does with the devices that join
        // it (JoinRoutes): these shapes exactly, nothing else under it. The
        // last one answers there only where each stream has a PIN of its own.
        if (seg.size() >= 4 && seg[3] == QLatin1String("joined")) {
            static const QStringList one = {QStringLiteral("level"), QStringLiteral("send-away")};
            const bool forAll = seg.size() == 5 && seg[4] == QLatin1String("level");
            const bool forOne = seg.size() == 6 && isSeatNumber(seg[4]) && one.contains(seg[5]);
            return !forAll && !forOne;
        }
        return seg.size() != 4 || !play.contains(seg[3]);
    }
    return false;
}

bool isSeatNumber(const QString& segment)
{
    if (segment.isEmpty() || segment.size() > 2) return false;
    for (const QChar c : segment)
        if (c < QLatin1Char('0') || c > QLatin1Char('9')) return false;
    return segment.size() == 1 || segment.at(0) != QLatin1Char('0');
}

bool tunnelKeyRefused(bool viaTunnel, const QByteArray& tunnelKey, const QByteArray& boundKey)
{
    if (!viaTunnel && tunnelKey.isEmpty()) return false;
    return !boundKey.isEmpty() && boundKey != tunnelKey;
}

bool secretMatches(const QByteArray& given, const QByteArray& expected)
{
    if (expected.isEmpty()) return false;
    const int n = qMax(given.size(), expected.size());
    quint8 diff = given.size() == expected.size() ? 0 : 1;
    for (int i = 0; i < n; ++i) {
        const quint8 a = i < given.size() ? static_cast<quint8>(given[i]) : 0;
        const quint8 b = i < expected.size() ? static_cast<quint8>(expected[i]) : 0;
        diff |= static_cast<quint8>(a ^ b);
    }
    return diff == 0;
}

} // namespace RequestGuard
