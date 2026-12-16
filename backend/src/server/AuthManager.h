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
#include <QDeadlineTimer>
#include <QHash>
#include <QMap>
#include <QSet>
#include <algorithm>
#include <functional>
#include <optional>
#include <QDateTime>
#include <QByteArray>
#include <QString>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>

class QTimer;
struct HttpRequest;

/// How a session came to be: set by the server where the session is made,
/// never read from a request, never changed afterwards, kept in sessions.json
/// (security review, 20/11). It decides one thing only: whether the session
/// may let a TV in for a short while (AuthManager::mayLetInShortly), which the
/// ways a person of the house signs in by may (kShortApproverOrigins), and
/// every other way may not, an unknown one or one added later included.
enum class SessionOrigin
{
    Unknown,     ///< absent or unreadable in the file: a session from before this was kept
    Certificate, ///< /api/auth/validate with a client certificate
    Pin,         ///< /api/auth/validate with this machine's PIN
    PinProof,    ///< MW-PIN-v1, the PIN proven without sending it (/api/auth/pin/finish)
    Qr,          ///< MW-PAIR-v1, a phone's QR code approved by the house
    HomeScreen,  ///< a home-screen shortcut's single-use key, through the tunnel
    HostKey,     ///< the host machine's own key
    Tv           ///< a TV on plain HTTP (createLanHttpSession)
};

/// Its name in sessions.json and the sessions list.
inline QString sessionOriginName(SessionOrigin origin)
{
    switch (origin) {
    case SessionOrigin::Certificate: return QStringLiteral("certificate");
    case SessionOrigin::Pin: return QStringLiteral("pin");
    case SessionOrigin::PinProof: return QStringLiteral("pinproof");
    case SessionOrigin::Qr: return QStringLiteral("qr");
    case SessionOrigin::HomeScreen: return QStringLiteral("homescreen");
    case SessionOrigin::HostKey: return QStringLiteral("hostkey");
    case SessionOrigin::Tv: return QStringLiteral("tv");
    case SessionOrigin::Unknown: break;
    }
    return QStringLiteral("unknown");
}

/// The origin a name stands for; Unknown for any other text, an empty one
/// included.
inline SessionOrigin sessionOriginFromName(const QString& name)
{
    for (SessionOrigin o : {SessionOrigin::Certificate, SessionOrigin::Pin, SessionOrigin::PinProof,
                            SessionOrigin::Qr, SessionOrigin::HomeScreen, SessionOrigin::HostKey,
                            SessionOrigin::Tv}) {
        if (name == sessionOriginName(o)) return o;
    }
    return SessionOrigin::Unknown;
}

/**
 * Session metadata stored server-side keyed by token.
 */
struct SessionInfo
{
    QString token; // stored value is the SHA-256 of the cookie token (opaque id),
                   // never the raw token — a stolen sessions.json cannot be replayed
    QString ip;
    QString machineName;
    QString city;
    QString country;
    qint64 createdAt = 0;   // unix timestamp (secs)
    qint64 lastSeen = 0;    // unix secs; bumped on activity (sliding expiration)
    bool streaming = false; // runtime-only: true while this session has an active stream
    bool isHost = false;    // created by redeeming the host key: this browser runs on
                            // the host machine itself (via the public domain) and is
                            // granted localhost-equivalent (admin) access
    bool isAdmin = false;   // unlocked admin access from the LAN with the remote
                            // admin password; same privileges as isHost, but this
                            // browser is on another machine

    // This host session was established THROUGH the rendezvous tunnel, by
    // redeeming the host key from a peer that passed the plausibility gate on
    // /api/auth/host-key. It is the one kind of host session honoured on that
    // path (HttpServer::serveRequest); every other one is refused there by
    // §4.3, and this flag is what keeps the refusal narrow instead of blanket.
    //
    // Recorded rather than inferred, on purpose: "this token can only have come
    // from the host machine" is a property of another route's guard, and the
    // rule exists precisely so privilege does not rest on that.
    bool viaTunnel = false;
    bool ephemeral = false; // the visitor unchecked "remember me" at login: this
                            // session is never written to sessions.json and dies
                            // after EPHEMERAL_SESSION_TTL_SECS of inactivity
                            // instead of remember_me_days (90 by default)

    // MW-BIND-v1: the SPKI (DER) public key this browser signs its half of the
    // WebRTC handshake with, so a relaying introduction server cannot swap the
    // DTLS fingerprints and put itself in the middle of the stream.
    //
    // It lives here, inside the session, on purpose: a pairing *is* a session,
    // so revoking the session in the admin page revokes the key with it, and
    // there is no second lifetime to keep in sync. Public key — nothing here is
    // secret, and it never leaves the machine anyway.
    QByteArray pairingKey;

    // The session that let this one in, by its opaque id: a device approved
    // by the QR code it showed, from that session (server/PhonePairing.h).
    // Revoking that session revokes this one too (destroySession); when it
    // logs out or runs out of time, this one stays, the administrator's. Empty
    // for every other way in, and when the host machine itself approved.
    QString approvedBy;

    // A TV on plain HTTP (issue #42, server/LanHttp.h), signed in by the QR code
    // it showed. Its token is good on that path only, from boundIp only, and
    // never as an HTTPS session: validateSession() refuses it, so whoever reads
    // it off the network gets a TV's reach and nothing more. It is never the
    // host's, never an administrator's, and never approves another device.
    bool lanHttp = false;
    QString boundIp;

    // A TV let in for a short while by a paired device of the house that is not
    // the administrator (issue #42, TVNONADM): it ends at endsAt (unix secs),
    // a bound no visit moves, and with the session that let it in (approvedBy),
    // however that one ends. A TV the administrator let in has neither.
    bool approverBound = false;
    qint64 endsAt = 0;

    SessionOrigin origin = SessionOrigin::Unknown;

    QJsonObject toJson() const
    {
        QJsonObject obj;
        obj["token"] = token;
        obj["origin"] = sessionOriginName(origin);
        if (!pairingKey.isEmpty()) obj["pairing_key"] = QString::fromLatin1(pairingKey.toBase64());
        if (!approvedBy.isEmpty()) obj["approved_by"] = approvedBy;
        if (lanHttp) {
            obj["lan_http"] = true;
            obj["bound_ip"] = boundIp;
        }
        if (approverBound) {
            obj["approver_bound"] = true;
            obj["ends_at"] = endsAt;
        }
        obj["ip"] = ip;
        obj["machine_name"] = machineName;
        obj["city"] = city;
        obj["country"] = country;
        obj["created_at"] = createdAt;
        obj["last_seen"] = lastSeen;
        obj["streaming"] = streaming;
        obj["is_host"] = isHost;
        obj["is_admin"] = isAdmin;
        obj["via_tunnel"] = viaTunnel;
        obj["ephemeral"] = ephemeral;
        return obj;
    }
};

class AppSettings;

class AuthManager : public QObject
{
    Q_OBJECT

public:
    /// @param settings Optional AppSettings for HMAC key persistence.
    ///                 If null, a random HMAC key is generated each time.
    explicit AuthManager(AppSettings* settings = nullptr, QObject* parent = nullptr);
    ~AuthManager() override = default;

    // ── PIN management ─────────────────────────────────────────────────────
    QString generatePin();
    QString currentPin() const { return m_currentPin; }
    bool hasValidPin() const; // true if a PIN is shown and not yet used
    void clearPin();          // reset PIN to "--------" (invalid)
    void regeneratePin();     // generates new PIN + invalidates all sessions

    // ── Validation ─────────────────────────────────────────────────────────
    enum Result
    {
        Valid,
        InvalidPin,
        RateLimited
    };

    struct ValidateResult
    {
        Result result = InvalidPin; // fail-closed default
        int remainingAttempts = 0;
        int lockoutSeconds = 0;
    };

    ValidateResult validatePin(const QString& ip, const QString& pin);

    // ── The PIN proved without being sent (MW-PIN-v1, common/PinBinding.h) ──
    // A run is the attempt, counted when it begins, on the typed PIN's own bucket
    // and tiers: whatever its first round could reveal about the PIN is then no
    // cheaper to collect than wrong PINs typed one by one.

    /// POST /api/auth/pin/start: RateLimited while @p ip is locked out; else the
    /// run is admitted and counted as a failure until its proof (finishPinProof).
    ValidateResult beginPinProof(const QString& ip);

    /// POST /api/auth/pin/finish: Valid when @p confirmed and @p pinAtStart, the
    /// PIN the run was made with, is still the current one, which clears the
    /// caller's failures as a typed PIN does. Not counted again otherwise, and no
    /// lockout stops a run beginPinProof() already admitted.
    ValidateResult finishPinProof(const QString& ip, const QString& pinAtStart, bool confirmed);

    // ── Remote admin password ──────────────────────────────────────────────
    // Second door into admin access, for a LAN machine that is not the host.
    // Unlike the PIN this one is persistent and reusable: it is a password, not
    // a one-shot pairing code, so it is stored as a PBKDF2 digest and shares
    // the PIN's lockout tiers on its own per-IP counter (a wrong password must
    // not lock a legitimate user out of PIN login, and vice versa).
    //
    // There is deliberately NO built-in default password. A documented default
    // is public knowledge, and while the unlock only ever promotes a session
    // that already passed the PIN, that still means "whoever can stream can also
    // administer" on every install whose owner never changed it. So the door
    // starts closed and stays closed until a password is set:
    //   - with a desktop, from the admin page, which the owner can always open;
    //   - headless, from the terminal (`moonlightweb --set-admin-password`),
    //     which the installer prompts for since there is no page to open.
    // Until then validateAdminPassword() matches nothing at all.

    /// True when a remote admin password has been set. While false the LAN
    /// unlock door is shut: nothing can satisfy validateAdminPassword().
    bool adminPasswordSet() const;
    /// Replace the password. Rejects anything shorter than
    /// MIN_ADMIN_PASSWORD_LEN (including the empty string: use
    /// setRemoteAdminEnabled(false) to close the door, or clearAdminPassword()).
    bool setAdminPassword(const QString& password);
    /// Forget the password: back to "unset", the door opens for nobody until a
    /// new one is chosen. Revokes every unlock the old one bought.
    void clearAdminPassword();
    /// Enable or disable remote administration. Disabling revokes every unlock.
    void setRemoteAdminEnabled(bool enabled);
    /// Whether remote administration is enabled (mirrors AppSettings).
    bool remoteAdminEnabled() const;
    /// Open or close the internet side of the door (off by default). Closing
    /// it revokes every unlock: which ones the internet bought is not recorded,
    /// and a session unlocked on the LAN is honoured from anywhere afterwards.
    void setRemoteAdminInternet(bool enabled);
    /// Whether the password is also accepted from outside the LAN, through the
    /// rendezvous tunnel (mirrors AppSettings). See canUnlockAdmin().
    bool remoteAdminInternet() const;
    /// Rate-limited verification. Always InvalidPin when remote admin is off or
    /// no password has been set. An attempt from outside the LAN is also
    /// counted in one bucket shared by the whole internet, since an address is
    /// free to change there (kInternetAdminBucket).
    ValidateResult validateAdminPassword(const QString& ip, const QString& password);

    static constexpr int MIN_ADMIN_PASSWORD_LEN = 8;

    // ── Session management ─────────────────────────────────────────────────
    /// @param ephemeral The visitor declined "remember me": keep the session out
    ///                  of sessions.json and expire it after
    ///                  EPHEMERAL_SESSION_TTL_SECS of inactivity. Meant for a
    ///                  browser that is not the visitor's own (public machine).
    /// @param origin   How the session came to be (SessionOrigin), said by the
    ///                  site that makes it and by nothing else: no default, so
    ///                  that a new way in has to say what it is.
    QString createSession(SessionOrigin origin, const QString& ip,
                          const QString& machineName = QString(), bool isHost = false,
                          bool ephemeral = false, bool viaTunnel = false);
    bool validateSession(const QString& token) const;
    /** True when the raw cookie token belongs to a valid session created without
     *  "remember me". The caller must then keep the cookie session-scoped: a
     *  Max-Age on the refresh would silently promote it back to a remembered
     *  session's lifetime. */
    bool isEphemeralSession(const QString& token) const;
    /// True when the raw cookie token belongs to a valid session kept across
    /// visits ("remember me"): false for an ephemeral one, an expired one, or
    /// a token that matches none.
    bool isLastingSession(const QString& token) const;

    /// Days a remembered session lasts without a visit: remember_me_days as read
    /// at startup (AppSettings::rememberMeDays), 90 without settings.
    int rememberMeDays() const { return m_rememberMeDays; }
    /// The Max-Age, in seconds, for the cookie of the session a raw token
    /// belongs to: its own lifetime (ttlFor), so a host session opened through
    /// the tunnel gets its shorter one. A remembered session's lifetime when the
    /// token matches none. Only for a remembered cookie: sessionCookie() leaves
    /// an ephemeral one without Max-Age whatever this says.
    qint64 cookieMaxAgeFor(const QString& token) const;
    /** Destroy the session a raw cookie token belongs to — the visitor logging
     *  themselves out. Unlike destroySession() this takes the raw token, so a
     *  browser can only ever end its own session. The sessions it let in stay,
     *  the administrator's from now on: leaving is not a revocation. Returns
     *  false when the token matches none. */
    bool logoutSession(const QString& token);
    /** True when the raw cookie token belongs to a valid *host* session (created
     *  by redeeming the host key — the browser runs on the host machine). */
    bool isHostSession(const QString& token) const;

    /** Whether this host session was established through the rendezvous tunnel.
     *  Only meaningful alongside isHostSession(); see SessionInfo::viaTunnel. */
    bool isTunnelHostSession(const QString& token) const;
    /** True when the raw cookie token belongs to a session that unlocked admin
     *  access with the remote admin password. Orthogonal to isHostSession:
     *  same privileges, different proof. */
    bool isAdminSession(const QString& token) const;
    /// The device name a valid session was paired under ("Bruno's iPhone"),
    /// empty when there is none or the session is not valid. For an audit
    /// line; never a credential.
    QString sessionMachineName(const QString& token) const;
    /// The same for a TV's live session (liveLanHttpAddress): the name it was
    /// let in under, or the one given it in the devices' list.
    QString lanHttpMachineName(const QString& token) const;

    // ── TVs on plain HTTP (issue #42) ──────────────────────────────────────
    /// A TV's session, once an administrator approved the code it showed
    /// (server/LanHttpPairing.h). Bound to @p peer, which must be a usable
    /// address (LanHttp::normalizePeer); empty when it is not. @p approverId is
    /// the approving session's opaque id, empty when the host machine itself
    /// approved: revoking that session revokes the TV too. The raw token is
    /// returned for the mw_lan_http cookie and never logged.
    QString createLanHttpSession(const QString& peer, const QString& machineName,
                                 const QString& approverId);
    /// Whether a raw mw_lan_http token is a TV's live session, asked from the
    /// address it is bound to: within its 30 days without a visit, and within
    /// remember_me_days of its approval however often it came back (LH3).
    bool validateLanHttpSession(const QString& token, const QString& peer) const;
    /// Bump a TV's lastSeen, when validateLanHttpSession() holds.
    void touchLanHttpSession(const QString& token, const QString& peer);
    /// The Max-Age of a TV's cookie: what is left of its sliding 30 days or of
    /// its time since approval, whichever ends first.
    qint64 lanHttpCookieMaxAge(const QString& token) const;
    /// The opaque id of a TV's live session, empty when the token is not one.
    QString lanHttpSessionId(const QString& token, const QString& peer) const;
    /// The address a TV's session is bound to, live or not; empty when the
    /// token is no TV's. Tells "another address" from "ran out" (LanHttp::Key).
    QString lanHttpBoundIp(const QString& token) const;
    /// The address the TV whose session id is @p id is bound to, while that
    /// session holds as lanHttpSessionId() would say; empty otherwise.
    QString liveLanHttpAddress(const QString& id) const;

    /// Days without a visit after which a TV on plain HTTP is signed out (D3).
    static constexpr qint64 LAN_HTTP_SESSION_TTL_SECS = 30LL * 24 * 3600;

    // ── A TV let in for a short while (issue #42, TVNONADM) ────────────────
    /// The longest a TV is let in for by a paired device that is not the
    /// administrator, whatever the setting or the file says (Bruno, TVNA-D1 C).
    static constexpr int SHORT_TV_MAX_HOURS = 12;
    static constexpr qint64 SHORT_TV_MAX_SECS = SHORT_TV_MAX_HOURS * 3600LL;
    /// Wrong codes a device may type, across the TVs it lets in, before it
    /// may let none in for SHORT_APPROVER_BLOCK_SECS (security review, S3).
    static constexpr int SHORT_APPROVER_MAX_WRONG = 3;
    static constexpr qint64 SHORT_APPROVER_WINDOW_SECS = 15 * 60;
    static constexpr qint64 SHORT_APPROVER_BLOCK_SECS = 15 * 60;

    /// Whether the session of the raw cookie @p token may let a TV in for a
    /// short while: an HTTPS session that is live, remembered, neither the host
    /// machine's nor the administrator's, made by a way a person of the house
    /// signs in (kShortApproverOrigins), with its pairing key bound, while the
    /// administrator allows it (lan_http_short_approval), and not held back by
    /// its wrong codes. What the request itself must be is the route's to say
    /// (LanHttpRoutes.cpp).
    bool mayLetInShortly(const QString& token) const;
    /// mayLetInShortly in three answers: Allowed when it holds;
    /// ReappairNeeded when every condition holds but the origin, which is
    /// SessionOrigin::Unknown exactly (a device paired before v0.5.0, which
    /// must pair again); Refused for anything else. The route tells
    /// ReappairNeeded apart only after the device's signature is checked.
    enum class ShortApproval
    {
        Allowed,
        ReappairNeeded,
        Refused
    };
    ShortApproval shortApprovalState(const QString& token) const;
    /// Why shortApprovalState() refuses the valid session @p token, as a fixed
    /// code the page words: "setting_off", "temporary", "no_key", "held",
    /// "origin". Empty when it does not refuse, or for a session that is not
    /// valid (never told why).
    QString shortApprovalRefusal(const QString& token) const;
    /// Whether the administrator lets paired devices let TVs in for a short
    /// while (lan_http_short_approval; off without settings), and for how
    /// many hours (lan_http_short_hours, at most SHORT_TV_MAX_HOURS).
    bool shortApprovalAllowed() const;
    int shortApprovalHours() const;
    /// When a TV let in now by the session @p approverId would have to go:
    /// shortApprovalHours() from now, never past that session's own end. 0
    /// for no live session.
    qint64 shortApprovalEndsAt(const QString& approverId) const;
    /// A TV's session let in for a short while by the session @p approverId
    /// (mayLetInShortly held for it): bound to @p peer, ending at
    /// shortApprovalEndsAt() and with its approver, however that one ends. It
    /// replaces the TV this approver let in before, and any TV let in for a
    /// short while at that address. Empty when it cannot be made.
    QString createShortLanHttpSession(const QString& peer, const QString& machineName,
                                      const QString& approverId);
    /// A wrong code typed by the session @p approverId on its way to letting a
    /// TV in: counted by session id, never by address (R4). Returns whether
    /// that session is now held back.
    bool countShortApproverWrongCode(const QString& approverId);

    /// Wrong short codes (a device's QR request, a TV on plain HTTP), counted
    /// over an hour in two buckets: this host's, and the one of the device that
    /// asked (its key id, or a TV's address). The host's is the real limit: a
    /// requester chooses its own key, so the device's, lower, only keeps one
    /// noisy device from using up everyone's hour. A success resets neither. Seconds
    /// until either bucket takes codes again, 0 when both do.
    int codeLockSeconds(const QString& device);
    /// One wrong code, for this host and for @p device (empty: the host's only).
    void countCodeFailure(const QString& device);
    static constexpr int CODE_FAILURES_PER_HOUR = 10; ///< this host's, all devices together
    /// One device's: below the host's, or it would never be the one that holds.
    static constexpr int CODE_FAILURES_PER_DEVICE_HOUR = 5;
    static constexpr qint64 CODE_WINDOW_SECS = 3600;
    /// Devices remembered at most; the expired go first, then the oldest.
    static constexpr int CODE_DEVICE_BUCKETS_MAX = 1024;
    /// How many devices are remembered (tests).
    int codeDeviceBuckets() const { return int(m_codeDevices.size()); }

    /// Every TV let in for a short while goes now, its stream with it: the
    /// administrator turned the setting off (S6). Returns how many.
    int endShortLanHttpSessions();

    /// A TV let in for a short while, as the tray tells it once (seq grows by
    /// one each time): for information, nothing to answer (Q3). The device's
    /// name is here and in the sessions list only, never in the log (S7).
    struct ShortNotice
    {
        int seq = 0;
        qint64 at = 0; ///< when, in seconds since the epoch
        QString tvAddress;
        QString approverName;
        qint64 endsAt = 0;
    };
    static constexpr int MAX_SHORT_NOTICES = 8;
    /// The latest ones, oldest first.
    QList<ShortNotice> shortNotices() const { return m_shortNotices; }
    /** Grant admin access to an existing session (after the password checked
     *  out). Takes the raw cookie token. Returns false for unknown sessions. */
    bool promoteSessionToAdmin(const QString& token);
    /** Drop the admin flag from every password-unlocked session. Used when the
     *  password is changed or removed, so the old secret stops granting access
     *  to the machines that already used it. Returns the number cleared. */
    int demoteAdminSessions();
    /** Bump a session's lastSeen on activity (sliding expiration). Takes the raw
     *  cookie token. No-op for unknown/empty tokens. */
    void touchSession(const QString& token);

    // ── MW-BIND-v1 pairing keys ────────────────────────────────────────────
    // See docs/design/pairing-signature.md. The key is bound to a session, so
    // destroySession() revokes it and no separate revocation path exists.

    /** Bind @p spkiDer (a browser's P-256 public key, DER) to the session the
     *  raw cookie @p token belongs to.
     *
     *  Returns false for an unknown session, an unparseable key, or an attempt
     *  to replace a key that is already bound to a *different* value. That last
     *  rule is what keeps a stolen cookie from being upgraded into a pairing:
     *  whoever holds the cookie could otherwise swap in their own key and then
     *  satisfy every signature check that follows. Re-binding the same key is
     *  allowed and idempotent, so a browser replaying its registration after a
     *  reconnect is not treated as an attack. */
    bool bindSessionKey(const QString& token, const QByteArray& spkiDer);

    /** The SPKI public key bound to the session a raw cookie @p token belongs
     *  to, or empty when there is none (or no such session). */
    QByteArray sessionPairingKey(const QString& token) const;

    // ── Host sessions made before a session took its key at creation ───────
    // A host session made through a rendezvous line by an earlier version
    // holds no browser key. It takes the key of the line it next comes by,
    // once: after that it is a session like any other, on that key only.

    /** Sessions created before @p secs are the ones adoptLineKey looks at
     *  (AppSettings::hostSessionRepairBefore). 0, the default, is none. */
    void setHostSessionRepairBefore(qint64 secs) { m_hostSessionRepairBefore = secs; }

    enum class LineKeyAdoption
    {
        NotConcerned, ///< not such a session, or no key on the line: nothing done
        Deferred,     ///< such a session, from an address that cannot be this machine
        Bound,        ///< the session now holds the line's key
    };

    /** Bind @p lineKey, the browser key a rendezvous line presented and
     *  proved, to the session of the raw cookie @p token, when that session is
     *  a valid host session made through a line, holds no key, and is older
     *  than setHostSessionRepairBefore. @p plausibleAddress says whether the
     *  request comes from an address that can be this machine (the check of
     *  /api/auth/host-key); it is only asked for such a session. */
    LineKeyAdoption adoptLineKey(const QString& token, const QByteArray& lineKey,
                                 const std::function<bool()>& plausibleAddress);
    /** Revoke a session by its opaque id (the value exposed in sessions()/toJson,
     *  i.e. the token hash), NOT the raw cookie token. Every session it let in
     *  (SessionInfo::approvedBy) goes with it, and theirs in turn. */
    void destroySession(const QString& token);
    /** Rename a session by its opaque id (the token hash exposed in toJson),
     *  NOT the raw cookie token. No-op for unknown ids. Returns true on success. */
    bool renameSession(const QString& token, const QString& machineName);
    void destroyAllSessions();
    /** Drop the sessions that have run out of time (expired). Called hourly.
     *  One that reached a fixed bound (endedOnFixedBound) goes as a revoked one
     *  does, its streams with it; one past a sliding bound only loses its row,
     *  its stream left to run (the comment in the .cpp says why). */
    void purgeExpiredSessions();
    /// A session whose approver is gone by expiry, not by revocation, keeps
    /// going without one, the administrator's to revoke (logoutSession does the
    /// same for the sessions it let in): returns how many. The sessions in
    /// @p ending are about to go, and count as gone already.
    int keepDevicesOfEndedApprovers(const QSet<QString>& ending = {});

    /** Store geolocation data for a session after async lookup completes. */
    void setSessionGeo(const QString& token, const QString& city, const QString& country);

    /** Refresh a session's source IP on reconnection. If the IP changed since
     *  the session was created (or last seen), it is updated and the stale
     *  geolocation is cleared. Returns true when the IP changed so the caller
     *  can re-run the async geolocation lookup. */
    bool updateSessionAddress(const QString& token, const QString& ip);

    /** Flag a session as actively streaming (or not). When set true, any other
     *  session's streaming flag is cleared first (single active stream). */
    void setSessionStreaming(const QString& token, bool streaming);

    /**
     * Returns detailed session info for all active sessions, newest first.
     * Used by the admin UI to display the sessions table — the order must not
     * depend on the hash layout, or rows shuffle between two refreshes.
     */
    QList<SessionInfo> sessions() const;

    /** The session behind raw cookie @p token — RAW, like the other lookups
     *  above, because that is what the stream slots carry. Returns a
     *  default-constructed SessionInfo (empty token) when it matches none.
     *
     *  The tray reads it to name the device in "X started streaming this
     *  screen", and to tell a visitor from this machine's own browser. */
    SessionInfo sessionForToken(const QString& token) const;

    /** The opaque id (the value carried in sessions()/toJson and expected by
     *  destroySession/renameSession) of the session a raw cookie token belongs
     *  to, or an empty string when the token matches none. Lets the admin UI
     *  point at the row that is the caller's own device. */
    QString sessionIdForToken(const QString& token) const;

    /** Whether raw cookie @p token is the one behind session id @p sessionId,
     *  the session still there or not (a revoked one, for its streams).
     *  Never for an empty side. */
    static bool isTokenOf(const QString& token, const QString& sessionId);

    /** Record that the session behind raw cookie @p token was let in by the
     *  session whose opaque id is @p approverId (SessionInfo::approvedBy).
     *  Returns false when the token matches none. */
    bool setSessionApprover(const QString& token, const QString& approverId);

    /** True when @p id (an opaque id, as sessions() gives it) names a session
     *  that has not expired. */
    bool hasLiveSession(const QString& id) const;

    // ── Home-screen handoff ─────────────────────────────────────────────────
    // A shortcut added to an iPhone's home screen runs in a storage of its own,
    // apart from Safari's: no cookie, no pairing key, no list of machines. The
    // one thing Safari hands it is the address it opens, and the manifest this
    // host serves through the tunnel writes that address. So a signed-in page's
    // manifest carries a key in the fragment (#k=), and the shortcut spends it
    // on its first start for a session of its own — no PIN a second time.
    //
    // In memory only: a restart spends every outstanding key, and the shortcut
    // then asks for the PIN, as it did before this existed.

    /// Marks a home-screen key apart from the host key that shares #k=.
    static constexpr const char* HOME_SCREEN_KEY_PREFIX = "hs-";
    /// How long a key stays good. Long, because iOS reads the manifest when
    /// the page loads, not when "Add to Home Screen" is tapped.
    static constexpr qint64 HOME_SCREEN_KEY_TTL_SECS = 24 * 3600;

    /** The key a shortcut made from the session behind raw cookie @p token
     *  would open with, or empty for no session or a temporary one (a visitor
     *  who declined "remember me" is not handing out a second session). The
     *  same key is returned while it has more than half its life left, so every
     *  page load does not mint a new one. */
    QString homeScreenKey(const QString& token, qint64 nowSecs = 0);

    /** The machines the browser behind @p token knows, handed to the shortcut
     *  made from it. Names and identifiers, no secret. */
    void setHomeScreenInstances(const QString& token, const QJsonArray& instances);

    struct HomeScreenHandoff
    {
        QString machineName; ///< the session the key came from
        QJsonArray instances;
    };
    /** Spend @p key. Single-use; refused once expired, or once the session it
     *  came from has been revoked or has expired. */
    std::optional<HomeScreenHandoff> redeemHomeScreenKey(const QString& key, qint64 nowSecs = 0);

    /** Returns true if the PIN was auto-regenerated after being consumed
     *  (i.e. a remote client validated it). When true, the admin UI should
     *  display "--------" to force explicit manual generation. */
    bool isPinConsumed() const { return m_pinConsumed; }

    // ── Auto-regenerate ─────────────────────────────────────────────────────
    /** Called after a successful PIN validation to auto-generate a new PIN. */
    void autoRegeneratePin();

    // ── Certificate Authentication ──────────────────────────────────────────

    /** Generate a 64-byte random certificate token and persist it via AppSettings.
     *  Returns the token as a Base64 string. */
    QString generateCertificateToken();

    /** Return the stored certificate token (from AppSettings), or empty if not set. */
    QString certificateToken() const;

    /** Validate an uploaded certificate against the stored token.
     *  Returns true if the content matches the stored token. */
    bool validateCertificate(const QString& uploadedContent) const;

    /** Whether certificate authentication is enabled. */
    bool certAuthEnabled() const;

    /** Enable or disable certificate authentication. */
    void setCertAuthEnabled(bool enabled);

    // ── Rate limit info ────────────────────────────────────────────────────
    int remainingAttempts(const QString& ip) const;
    int lockoutSeconds(const QString& ip) const;
    bool isRateLimited(const QString& ip) const;
    /** Count a failed device pairing against @p ip, on the PIN's own counter: a
     *  claim the device's key did not sign, a request the administrator refused,
     *  one request more than an address may hold (PhonePairing.h). The two ways
     *  in share one count, so neither is a way around the other's lockout. */
    ValidateResult countPairingFailure(const QString& ip);

    // ── Address helpers ────────────────────────────────────────────────────
    /** Strip IPv4-mapped IPv6 prefix (e.g. "::ffff:192.168.1.5" -> "192.168.1.5") */
    static QString cleanClientAddress(const QString& ip);
    /** Returns "Local" for private IPs (10.x, 172.16-31.x, 192.168.x, 127.x, ::1), else "Remote" */
    static QString isPrivateIP(const QString& ip);
    /** True when @p ip can only be reached from this LAN: loopback, an RFC 1918
     *  range, a link-local address, or an IPv6 unique-local address (fc00::/7).
     *  Unlike isPrivateIP this understands IPv6, which matters because it gates
     *  the admin password unlock. */
    static bool isLanAddress(const QString& ip);
    /** True when a caller may spend the remote admin password: the door is the
     *  LAN's, and the internet's only when the owner opened it (@p internet,
     *  remote_admin_internet, off by default).
     *
     *  From the internet, only through the rendezvous tunnel: the caller holds
     *  a session it earned with the PIN over that link, and the password comes
     *  on top. A direct connection from a public address stays refused, since a
     *  proxy on this machine (Tailscale Funnel, cloudflared) is exactly what
     *  forwards the whole internet here.
     *
     *  On the LAN, what the second condition is worth depends on how the
     *  request arrived, which is why @p viaTunnel is part of the question:
     *
     *    socket  the peer address alone is not enough — a TLS-terminating
     *            tunnel running on this machine forwards every visitor on earth
     *            from 127.0.0.1 — so the Host header must also name us
     *            (@p hostTrusted). Neither check alone survives a deployment we
     *            support: a hairpin-NAT LAN client arrives under the public
     *            domain, so the Host check alone would pass for the internet.
     *    tunnel  @p hostTrusted can never be true: the browser is on the
     *            rendezvous server's name, not ours. It is also not needed —
     *            the address here is the one ICE actually settled on, where our
     *            own stack is sending packets rather than anything the browser
     *            claimed, and a peer that is not on this LAN cannot make a
     *            connectivity check to a private address succeed. This is the
     *            same statement /api/auth/host-key already trusts on this path.
     */
    static bool canUnlockAdmin(const QString& ip, bool hostTrusted, bool viaTunnel,
                               bool internet = false);
    /** Rate-limit bucket key for an address: the raw IPv4, or the /64 prefix for
     *  IPv6 (a single client trivially owns a whole /64, so per-/128 buckets are
     *  pointless against guessing). */
    static QString rateLimitKey(const QString& ip);
    /** The address a PIN or password attempt is counted against.
     *
     *  The socket peer, except behind a reverse proxy on THIS machine
     *  (Tailscale Funnel, cloudflared): there every visitor on earth arrives
     *  from 127.0.0.1, so one of them spending the attempts would lock out all
     *  the others — the owner included. For a loopback peer only, the address
     *  the proxy passed along is used instead: CF-Connecting-IP, else the LAST
     *  X-Forwarded-For entry, else the last Forwarded `for=` — the rightmost
     *  one is written by the proxy next to us, anything left of it by whoever
     *  sent the request. Never for a LAN or internet peer: one of those could
     *  forge the header and buy a fresh counter with every guess.
     *
     *  @p headers are the request's, with lower-case names. */
    static QString attemptAddress(const QString& peer, const QMap<QString, QString>& headers);
    /** Whether @p req comes from this machine's LAN: the one rule for what is
     *  given to this LAN alone (routes/PairRequestRoutes.cpp, which narrows it
     *  to this host's own links: a device asks to pair by its QR code;
     *  routes/AuthStatusRoute.cpp: this machine's name).
     *
     *  On a line, by the address ICE settled on: a peer elsewhere cannot make a
     *  connectivity check to a private address succeed. On a socket, by the
     *  caller's address (the visitor a proxy on this machine names, see
     *  attemptAddress) under a Host naming this machine, and from loopback only
     *  under a name that cannot come from outside (RequestGuard::isLocalHostName):
     *  a proxy here forwards the internet from loopback, under a public name. */
    static bool fromThisLan(const HttpRequest& req);
    /** Whether @p req may be told what this machine is called (GET /api/health's
     *  `name`, GET /api/server/hostname): a caller on this LAN (fromThisLan),
     *  the host machine itself (HttpRequest::isHostMachine), or one with a
     *  session (@p signedIn). Anyone else learns it once signed in. */
    static bool mayKnowMachineName(const HttpRequest& req, bool signedIn);

    // ── Session persistence ───────────────────────────────────────────────────
    /** Save active sessions to disk (app data directory). */
    void saveSessions();
    /** Load active sessions from disk, discarding expired (>24h). */
    void loadSessions();

    // ── Stats ──────────────────────────────────────────────────────────────
    int activeSessionCount() const { return m_sessions.size(); }
    int failedAttemptCount(const QString& ip) const;

    /// The clock of the attempt counters and lockouts, in seconds since the
    /// epoch. For tests; empty puts back the wall clock.
    void setRateClockForTesting(std::function<qint64()> nowSecs)
    {
        m_rateClock = std::move(nowSecs);
    }

    /// When the session @p id was created and last seen, in seconds since the
    /// epoch, as if time had passed. For tests; no-op for an unknown id.
    void setSessionTimesForTesting(const QString& id, qint64 createdAt, qint64 lastSeen)
    {
        auto it = m_sessions.find(id);
        if (it == m_sessions.end()) return;
        it->createdAt = createdAt;
        it->lastSeen = lastSeen;
    }

    /// The end of the TV @p id let in for a short while, as if time had
    /// passed: @p endsAt on the wall clock, and @p steadyMs from now on the
    /// steady one (negative: left as it is). The timer is armed again. For
    /// tests; no-op for an id that is not such a TV.
    void setShortEndForTesting(const QString& id, qint64 endsAt, qint64 steadyMs)
    {
        auto it = m_sessions.find(id);
        if (it == m_sessions.end() || !it->approverBound) return;
        it->endsAt = endsAt;
        if (steadyMs >= 0) m_shortDeadlines[id] = QDeadlineTimer(steadyMs);
        armShortTimer();
    }
    /// What the timer does when it fires: ends the TVs whose time is up. For tests.
    void endShortTvsDueForTesting() { endShortTvsDue(); }
    /// Milliseconds before that timer fires, -1 while it is stopped. For tests.
    int shortTimerRemainingForTesting() const
    {
        return m_shortTimer && m_shortTimer->isActive() ? m_shortTimer->remainingTime() : -1;
    }

    /// How one session ended, as sessionEnded says it.
    enum class SessionEnd
    {
        Expired, ///< it reached a bound: the purge, a short approval's time
        Ended,   ///< anything else: revoked, logged out, replaced, the setting
    };

signals:
    void pinChanged(const QString& newPin);
    void sessionCreated(const QString& ip, const QString& machineName);
    void sessionDestroyed(const QString& token);
    /** Emitted for each session that ends one by one, with how it ended:
     *  with sessionDestroyed, and also for a row the purge drops on its
     *  sliding bound, which nothing else announces and whose streams run on.
     *  Not by destroyAllSessions, which streamingSessionRevoked tells with an
     *  empty id. Ends nothing by itself. */
    void sessionEnded(const QString& sessionId, AuthManager::SessionEnd how);
    /** Emitted when a session goes (revoked, logged out, replaced): the
     *  stream lifecycle owner (main.cpp) ends that session's streams at once,
     *  and no one else's. @p sessionId is its id (isTokenOf matches a cookie
     *  to it); empty when every session went at once (destroyAllSessions),
     *  and then every stream ends. Emitted whether or not the session is
     *  flagged as streaming: the flag follows one stream only. */
    void streamingSessionRevoked(const QString& sessionId);
    /** Emitted when session list changes (created or destroyed) */
    void sessionsChanged();

private:
    struct RateLimitEntry
    {
        int failures = 0;
        // One failure is forgiven per RATE_DECAY_SECS without a new one,
        // counted from here: the last failure, then each step forgiven.
        qint64 decayFromEpoch = 0;
        long long lockoutUntilEpoch = 0;
    };
    static constexpr qint64 RATE_DECAY_SECS = 600;
    std::function<qint64()> m_rateClock; // tests only; the wall clock otherwise
    qint64 rateNow() const;

    AppSettings* m_settings = nullptr;
    QString m_currentPin;
    bool m_pinConsumed = false;
    QByteArray m_hmacKey;
    QHash<QString, RateLimitEntry> m_rateLimits; // rate-limit key -> entry
    /// One hour of wrong short codes, from the first one (codeLockSeconds).
    struct CodeWindow
    {
        qint64 from = 0;
        int failures = 0;
    };
    CodeWindow m_codeHost;
    QHash<QString, CodeWindow> m_codeDevices; // device (key id or TV address) -> window
    QHash<QString, SessionInfo> m_sessions;   // token hash (id) -> SessionInfo
    qint64 m_hostSessionRepairBefore = 0;     // see setHostSessionRepairBefore
    QSet<QString> m_lineKeyDeferredSaid;      // session ids already logged as Deferred

    /// bindSessionKey, with @p note appended to the line it logs.
    bool bindKey(const QString& token, const QByteArray& spkiDer, const QString& note);

    struct HomeScreenKey
    {
        QString key;
        qint64 issuedAt = 0;
    };
    QHash<QString, HomeScreenKey> m_homeScreenKeys;   // session id -> key
    QHash<QString, QJsonArray> m_homeScreenInstances; // session id -> machines
    QTimer* m_purgeTimer = nullptr;

    // TVs let in for a short while: the steady clock's view of each one's end,
    // which a wall clock set back does not move (S5), and the one timer that
    // ends the next one due (armShortTimer).
    QHash<QString, QDeadlineTimer> m_shortDeadlines; // session id -> its end
    QTimer* m_shortTimer = nullptr;
    struct ShortApproverFailures
    {
        int wrong = 0;
        qint64 windowFrom = 0;
        qint64 heldUntil = 0;
    };
    QHash<QString, ShortApproverFailures> m_shortApproverFailures; // session id -> its count
    QList<ShortNotice> m_shortNotices;
    int m_shortNoticeSeq = 0;
    /// Whether the TV @p id let in for a short while has reached its end, by
    /// either clock.
    bool shortTimeUp(const QString& id, qint64 now) const;
    /// (Re)arms m_shortTimer for the next end among the TVs let in for a short
    /// while; stops it when there are none.
    void armShortTimer();
    /// Ends the TVs whose short approval is over, their streams with them.
    void endShortTvsDue();

    QString generatePinInternal();
    QByteArray generateHmac(const QString& data) const;
    void cleanupExpired();
    static QByteArray generateRandomKey();

    // ── Rate limiting, shared by the PIN and the admin password ────────────
    // Each secret gets its own bucket key so a burst against one never locks
    // the other out. @p bucket is a key into m_rateLimits, not an address.

    /// Seconds of lockout remaining on @p bucket; 0 when an attempt is allowed.
    int bucketLockout(const QString& bucket) const;
    /// Record the outcome of an attempt and build the caller's reply. @p what
    /// names the secret in the log line ("PIN", "admin password").
    ValidateResult recordAttempt(const QString& bucket, bool matched, const QString& ip,
                                 const QString& what);
    /// Attempts left before the next lockout tier on @p bucket.
    int bucketRemainingAttempts(const QString& bucket) const;

    /// PBKDF2-SHA256 digest of @p password with a fresh random salt, encoded as
    /// "pbkdf2-sha256$<iterations>$<b64 salt>$<b64 key>".
    static QString encodePassword(const QString& password);
    /// Constant-time check of @p password against an encodePassword() string.
    static bool passwordMatches(const QString& digest, const QString& password);

    static constexpr int PBKDF2_ITERATIONS = 210000; // OWASP 2023 floor for SHA-256
    static constexpr int PBKDF2_SALT_BYTES = 16;
    static constexpr int PBKDF2_KEY_BYTES = 32;
    /// SHA-256 (base64url) of a raw session token — the value stored/looked up.
    static QString hashToken(const QString& token);
    /// Length-independent, constant-time string comparison (anti timing-attack).
    static bool constantTimeEquals(const QString& a, const QString& b);

    static constexpr int MAX_LOCKOUT_FAILURES = 3;
    static constexpr int LOCKOUT_SHORT_MS = 30000;
    static constexpr int LOCKOUT_MEDIUM_MS = 120000;
    static constexpr int LOCKOUT_LONG_MS = 600000;

    // Sliding session lifetime: a session inactive for this long is purged and the
    // user must re-enter a PIN. Activity (any authenticated request that touches
    // the session) resets the clock, so active users are never prompted again.
    // The owner sets it in days (remember_me_days, issue #60); this is the
    // default, and the ceiling of a privileged session (below).
    static constexpr qint64 SESSION_TTL_SECS = 90LL * 24 * 3600; // 90 days

    // A session that administers this machine never outlives the default,
    // however long the owner lets the other devices stay: one unlocked with the
    // remote admin password (isAdmin, which can come from the internet through
    // the tunnel, canUnlockAdmin), and a host session opened through the tunnel.
    // Lifting that is a decision of its own, not a side effect of
    // remember_me_days. The whole session ends then, not only its admin flag.
    static constexpr qint64 PRIVILEGED_SESSION_TTL_SECS = SESSION_TTL_SECS;

    // Same sliding rule, much shorter, for a session the visitor asked not to be
    // remembered — typically a browser they do not own. The cookie is already
    // session-scoped (it dies with the browser process), but a public machine is
    // rarely closed: this is what actually ends an abandoned session there.
    static constexpr qint64 EPHEMERAL_SESSION_TTL_SECS = 8LL * 3600; // 8 hours

    /// remember_me_days as read at startup, and the same in seconds, in qint64
    /// like every timestamp it is compared with.
    int m_rememberMeDays = 90;
    qint64 m_rememberTtlSecs = SESSION_TTL_SECS;

    /// Inactivity budget of a session, which depends on whether it is remembered,
    /// and on whether it administers this machine from elsewhere.
    qint64 ttlFor(const SessionInfo& s) const
    {
        if (s.lanHttp) return LAN_HTTP_SESSION_TTL_SECS;
        if (s.ephemeral) return EPHEMERAL_SESSION_TTL_SECS;
        if (s.isAdmin || (s.isHost && s.viaTunnel))
            return std::min(m_rememberTtlSecs, PRIVILEGED_SESSION_TTL_SECS);
        return m_rememberTtlSecs;
    }

    /// Whether a session has ended by time: its inactivity budget (ttlFor) is
    /// spent, or, for a TV on plain HTTP, remember_me_days have passed since it
    /// was approved, however often it came back (LH3: a TV is approved again).
    bool expired(const SessionInfo& s, qint64 now) const
    {
        const qint64 last = s.lastSeen > 0 ? s.lastSeen : s.createdAt;
        if (now - last > ttlFor(s)) return true;
        return endedOnFixedBound(s, now);
    }

    /// Whether a session has reached a bound that no visit moves: a TV on
    /// plain HTTP approved remember_me_days ago, or let in for a short while
    /// until a time now past. What the hourly purge ends with its streams
    /// (purgeExpiredSessions).
    bool endedOnFixedBound(const SessionInfo& s, qint64 now) const
    {
        if (s.approverBound && (s.endsAt <= 0 || now >= s.endsAt)) return true;
        return s.lanHttp && now - s.createdAt > m_rememberTtlSecs;
    }

    /// A session taken out of the map, with what it was, until it is announced.
    struct EndedSession
    {
        QString id;
        SessionInfo info;
        bool timeUp = false; ///< a TV let in for a short while, at its end (shortTimeUp)
        /// Replaced by a newer approval at its own address: the same TV
        /// again, which sessionEnded tells as an expiry, not an end.
        bool sameTvAgain = false;
    };
    /// Why sessions end, for the log lines only (the stream history says
    /// "Admin" for all of them, main.cpp).
    enum class EndReason
    {
        Revoked,   ///< destroySession: the administrator, a log-out
        Expired,   ///< a fixed bound: the hourly purge, a short approval's end
        Replaced,  ///< a TV let in for a short while, by a newer approval
        SettingOff ///< TVs let in for a short while, by the administrator's setting
    };
    /// Takes the session @p id out of the map, with its home-screen keys and
    /// the sessions it let in, theirs in turn, appending each to @p out. No-op
    /// for an id no longer there. Emits nothing and saves nothing: the caller
    /// saves, then announces (announceEnded), so that the file holds the
    /// revocation before any listener acts on it (security review, 20/11).
    void takeSession(const QString& id, QList<EndedSession>& out);
    /// Ends the TVs let in for a short while by the sessions other than @p id
    /// that hold the pairing key @p key (the same browser, paired again);
    /// how many went.
    int endTvsOfEarlierSessions(const QString& id, const QByteArray& key);
    /// Tells of the sessions @p ended, once each, in order: sessionDestroyed,
    /// the log lines, and streamingSessionRevoked, which ends their streams.
    void announceEnded(const QList<EndedSession>& ended, EndReason reason);
    /// A TV's session at @p bound, let in by @p approverId (empty: the host
    /// machine): for remember_me_days when @p endsAt is 0, until @p endsAt
    /// otherwise (approverBound). The TVs it replaces (one short approval per
    /// device and per address) go into @p replaced, announced once the file
    /// holds the change. Returns the raw token.
    QString insertLanHttpSession(const QString& bound, const QString& machineName,
                                 const QString& approverId, qint64 endsAt,
                                 QList<EndedSession>& replaced);

    /// A fresh raw token for a session about to be stored; its opaque id is
    /// hashToken() of it.
    QString newToken(const QString& cleanIp);
};
