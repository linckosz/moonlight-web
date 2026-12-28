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

#include "server/StreamOwner.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

class QTimer;

/**
 * Session sharing — the owner invites up to four Players into a stream, each
 * as viewer, gamepad-only, desktop or full control.
 *
 * Every share is an *activation*: opening a Player row mints a fresh link token
 * AND a fresh 6-digit PIN, both valid for that row's chosen lifetime and for
 * that opening only. Opening again mints a new pair and kills the old one. The
 * link is expected to travel over Discord, SMS, anything — so it is never a
 * credential on its own: joining needs the token (in the URL) *and* the PIN
 * (sent separately). What the player's browser keeps afterwards is a cookie
 * bound to that activation, so a reload does not ask for the PIN again.
 *
 * One activation binds exactly one device (kMaxCookiesPerActivation). A correct
 * PIN offered from a second device is not a failure — it is the interesting
 * event, the one that tells an owner their invitation was forwarded — so it is
 * answered AlreadyBound, recorded for the board to show, and costs the
 * legitimate holder none of their PIN attempts.
 *
 * Nothing here is stored in the clear: token, PIN and cookies live as SHA-256
 * digests and are compared in constant time, the same policy AuthManager
 * applies to session cookies.
 *
 * Deliberately free of AuthManager, HttpServer and Sunshine: the whole state
 * machine is pure logic over Qt Core, so tests/test_share_manager.cpp covers it
 * on every platform. The rate-limit tiers below are a copy of AuthManager's on
 * purpose — a burst against a share PIN must never lock the owner out of their
 * own PIN login, so the two cannot share a bucket.
 */
class ShareManager : public QObject
{
    Q_OBJECT

public:
    /// Feature flag. OFF makes every share route answer 404 and hides the UI —
    /// the code stays shipped, the feature disappears. Developer switch, not a
    /// user setting.
    static constexpr bool kSessionSharingEnabled = true;

    /// Player slots map 1:1 onto stream worker slots: 0 and 1 belong to the
    /// owner (primary + standby), 2..8 to the guests — invited players and
    /// devices that joined the stream (issue #68): 8 on a stream with its
    /// owner, about what one GeForce encodes at once.
    static constexpr int kFirstSlot = 2;
    static constexpr int kSlotCount = 7;
    static constexpr int kLastSlot = kFirstSlot + kSlotCount - 1;
    /// The board's invitation rows: every guest seat. A link and a device that
    /// joins take the same seats, first come first served: a link holds its
    /// seat from START, opened or not, until Stop, Delete or its lifetime ends,
    /// and a device that joins takes the highest free one. Seven links that
    /// nobody opened therefore close the stream to devices that would join.
    static constexpr int kInviteSlotCount = kSlotCount;
    static constexpr int kLastInviteSlot = kFirstSlot + kInviteSlotCount - 1;

    /// Default lifetime of an activation, and the choices the board offers.
    /// 0 means unlimited: only an owner action ends it. Anything not on this
    /// list is refused — the lifetime arrives from a browser.
    static constexpr qint64 kTtlSecs = 8 * 3600;
    static bool isValidTtl(qint64 secs);

    /// The height of the picture a native host's guests watch: Auto, one for
    /// every guest since they share one feed, following their screens
    /// (SharedFeed) and never above the host's own display.
    static constexpr int kFeedAuto = 0;

    /// Between two relaunches of one guest's ladder (issue #67, step 2): the
    /// page waits longer than this between its own steps, so only a page that
    /// does not is ever refused.
    static constexpr qint64 kLadderStepGapMs = 60000;

    /// Wrong PINs before the activation is destroyed outright. Whoever holds a
    /// leaked link can therefore kill the share, never brute-force into it.
    static constexpr int kMaxPinFailures = 10;

    /// Devices per activation. One, so that "Binded" means what it says on the
    /// board: this invitation answers to a single machine. The cost is that a
    /// guest changing browser needs a fresh link; the gain is that forwarding
    /// the link *and* the PIN no longer buys a second seat.
    static constexpr int kMaxCookiesPerActivation = 1;

    /// Longest a name may be. It is typed by the owner and shown back to them.
    static constexpr int kMaxNameLength = 32;

    enum class State
    {
        Off,    ///< no live activation
        Shared, ///< link alive, PIN not consumed yet
        Binded  ///< the PIN was consumed: this link answers to one device now
    };

    /// Why a player's session is being ended — drives the message they see.
    enum class EndReason
    {
        OwnerToggle, ///< owner clicked the player row
        OwnerStop,   ///< owner stopped the stream / the app went away
        Expired,     ///< the eight hours ran out
        PinAbuse,    ///< too many wrong PINs on this activation
        GuestLeft,   ///< a device that joined the stream left
        StreamEnded, ///< the stream a device joined ended for everyone
        IdleTimeout  ///< nobody used the stream for the idle time
    };
    Q_ENUM(EndReason)

    struct Permissions
    {
        bool gamepad = false;
        bool keyboardMouse = false;
        /// The HID passthrough: a wheel, radio or joystick the guest's
        /// browser sends as itself (WebHID), recreated on the host. Only ever
        /// with the gamepad, since it is one too as far as the game is
        /// concerned; fromJson() drops it otherwise. Not part of the badge.
        bool hid = false;

        bool operator==(const Permissions& o) const
        {
            return gamepad == o.gamepad && keyboardMouse == o.keyboardMouse && hid == o.hid;
        }
        bool operator!=(const Permissions& o) const { return !(*this == o); }

        /// The badge the board shows. A real table over both flags: keyboard
        /// and mouse without a gamepad is "desktop", not "full" — the two are
        /// different promises, and calling them the same misled the owner.
        ///
        ///   ✗ ✗ → "viewer"   ✓ ✗ → "gamer"
        ///   ✗ ✓ → "desktop"  ✓ ✓ → "full"
        QString accessLevel() const;
        QJsonObject toJson() const;
        static Permissions fromJson(const QJsonObject& obj);
    };

    /// A device that spent the PIN. The owner sees these on the board, which is
    /// the whole point: an invitation that was forwarded stops being invisible.
    struct BoundDevice
    {
        qint64 boundAt = 0;
        QString userAgent; ///< raw UA, trimmed; the board turns it into "Chrome · Windows"
    };

    struct SlotStatus
    {
        int slot = 0;
        State state = State::Off;
        QString name; ///< owner-given label, empty means "Player N"
        Permissions permissions;
        bool streaming = false; ///< orthogonal to state: a Binded row may be idle
        qint64 ttlSecs = kTtlSecs;
        qint64 expiresAt = 0; ///< unix secs; 0 when Off or unlimited
        QList<BoundDevice> devices;
        /// Which opening of the row this is: a new value each time the row is
        /// opened again, empty when Off. The board keeps the link and PIN it
        /// was given under it and lets them go when it changes, since the row
        /// may have been closed and opened again from another of the owner's
        /// devices between two looks. Derived from the activation, so it tells
        /// nothing about the activation's own id.
        QString opening;

        /// Last time a correct PIN arrived from a device that was not the bound
        /// one. 0 when it never happened. The board surfaces it verbatim.
        qint64 lastRefusedAt = 0;
        QString lastRefusedAgent;

        /// Opened by a booth's stream PIN (activateBound) rather than by the
        /// board: its name is the joining machine's, and it ends with its stream.
        bool booth = false;
        /// A joined seat a TV on plain HTTP holds (markPlainHttp).
        bool plainHttp = false;
    };

    explicit ShareManager(QObject* parent = nullptr);
    ~ShareManager() override;

    static bool isPlayerSlot(int slot) { return slot >= kFirstSlot && slot <= kLastSlot; }
    static bool isInviteSlot(int slot) { return slot >= kFirstSlot && slot <= kLastInviteSlot; }
    /// Whether the board lists @p row: an invitation row always, and a seat a
    /// joined device holds.
    static bool onBoard(const SlotStatus& row) { return isInviteSlot(row.slot) || row.booth; }
    /// Whether @p slot is one of the board's rows at this moment, for the
    /// owner's routes to answer about (a joined seat, to be refused).
    bool boardRow(int slot) { return isInviteSlot(slot) || (isPlayerSlot(slot) && isBooth(slot)); }

    // ── Owner side ──────────────────────────────────────────────────────────

    /// Every player slot, always kSlotCount entries, lowest slot first.
    QList<SlotStatus> status();

    /// Mint a new activation on @p slot, revoking any previous one. @p hostUuid
    /// (and @p appId) is the host this invitation is bound to — either the one
    /// the owner is streaming right now, or the one they picked when opening the
    /// row cold. A player is only ever routed there, never to whatever other host
    /// happens to be up when they join. @p ttlSecs must be one of the offered
    /// lifetimes (0 = unlimited). Returns false for a slot outside the
    /// invitation rows or held by a joined device, an empty @p hostUuid
    /// (nothing to bind to), or an unlisted lifetime.
    bool activate(int slot, const QString& hostUuid, int appId, qint64 ttlSecs, QString& outToken,
                  QString& outPin, SlotStatus& outStatus);

    // ── Several devices on one stream (multi_session_enabled, issue #68) ─────
    //
    // A signed-in device that joins someone else's stream holds a seat of its
    // own here. The names say "booth": the stream PIN of 0.5.0 opened them.

    /// The highest player slot with nothing shared on it, -1 when every one is
    /// taken. A join takes the highest free seat, links the lowest; neither
    /// ever replaces the other.
    int freeSlot();

    /// Open @p slot for a signed-in device that just joined the stream: bound to
    /// that device at once, with no PIN of its own, at @p perms, named @p label
    /// (the joining machine's name). Hands back the link token (the guest
    /// page's address) and the mw_player cookie. Never written to share.json:
    /// it lives as long as the stream it joined, and a restart ends that
    /// anyway. False for a slot outside the player range or not free, or an
    /// empty @p hostUuid.
    bool activateBound(int slot, const QString& hostUuid, int appId, const Permissions& perms,
                       const QString& label, const QString& userAgent, QString& outToken,
                       QString& outCookie);

    /// Whether @p slot's live activation is a joined device's seat.
    bool isBooth(int slot);
    /// When the device of @p slot's joined seat last joined it, unix seconds:
    /// its start is under way for a while after (MultiSessionEnd). 0 when the
    /// slot holds no joined seat.
    qint64 joinedAt(int slot);

    /// Who holds a joined seat: an opaque, stable digest of the joining session
    /// (never its token), set once with markHolder(). One session holds at most
    /// one seat per host: boothSeatOf() finds it, so a second join hands the
    /// same seat back instead of filling the room.
    void markHolder(int slot, const QString& holder);
    /// A joined seat that a TV on plain HTTP holds: said on the board and to
    /// the one who started the stream. Runtime only, like the seat.
    void markPlainHttp(int slot);
    bool isPlainHttpSeat(int slot);
    /// The level a joined seat got when it was opened, and the address key it
    /// was opened from: set once, on a new seat only, gone with the seat.
    /// Runtime only, never saved, never logged.
    void markEntry(int slot, const QString& level, const QString& address);
    /// The level @p slot's joined seat was opened at; empty for any other slot.
    QString entryLevel(int slot);
    /// The address key @p slot's joined seat was opened from; empty otherwise.
    QString entryAddress(int slot);
    /// Who holds @p slot's joined seat (markHolder); empty otherwise.
    QString holderOf(int slot);
    int boothSeatOf(const QString& hostUuid, const QString& holder);
    /// Whether @p holder holds a joined seat below the "full" level on
    /// @p hostUuid, or on any host when @p hostUuid is empty. Read from the
    /// live seats on every call, never kept.
    bool holdsSeatBelowFull(const QString& hostUuid, const QString& holder);
    /// Whether @p holder holds a joined seat at any level on @p hostUuid, or on
    /// any host when @p hostUuid is empty. Read like holdsSeatBelowFull().
    bool holdsJoinedSeat(const QString& hostUuid, const QString& holder);
    /// The owner of the stream a live seat is for, for the multi-session gate
    /// (MultiSessionGate::streamOwnerOf): the creator of an invitation, or the
    /// owner of the stream a device joined. Kept in memory with the activation
    /// and gone with it; Unknown when none was kept (a restart).
    void setSeatOwner(int slot, const StreamOwner& owner);
    StreamOwner seatOwner(int slot);
    /// The same seat handed back to its holder: its link token, and a fresh
    /// cookie in place of the one it had (the browser that joined again keeps
    /// one device's seat, never two). False when @p slot holds no joined seat or
    /// the token is no longer known (a restart, which ends joined seats anyway).
    bool reissueBound(int slot, QString& outToken, QString& outCookie);

    /// The raw link token and PIN of a live activation, so the owner reopening
    /// the popin can read what they already sent out. False when the slot is
    /// Off, or when the process restarted since: the clear values live in
    /// memory only, share.json keeps digests.
    bool secrets(int slot, QString& outToken, QString& outPin);

    /// Update the input permissions. Accepted at any time, including while the
    /// player is streaming: permissionsChanged() carries the new policy down to
    /// the live worker, so a guest is promoted or demoted without a reconnect.
    /// On a slot with nothing shared it records the choice the next activation
    /// will be minted with, so the board's poll cannot undo a fresh tick.
    /// Returns false only for a slot outside the player range.
    bool setPermissions(int slot, const Permissions& perms);

    /// Change how long this invitation still has to live, counted from *now*.
    ///
    /// It can only ever shorten: the new deadline is min(now + @p ttlSecs, the
    /// deadline already in force). Picking 8 h on a 24 h invitation with 20 h
    /// left leaves 8 h; picking it with 3 h left leaves 3 h, not 8. Measuring
    /// from the opening instead would make the same gesture mean "expire now"
    /// on an old invitation and "add five hours" on a fresh one. Unlimited is
    /// therefore only reachable at START — nothing here hands a live link more
    /// time than it already had.
    ///
    /// On a slot with nothing shared there is no deadline to cap, so this just
    /// records the lifetime START will use. False for an unlisted lifetime,
    /// and for a joined device's seat, which lives as long as its stream.
    bool setTtl(int slot, qint64 ttlSecs);

    /// Rename a player row. An empty name restores the default "Player N".
    /// False for a slot outside the player range.
    bool setName(int slot, const QString& name);

    /// The guests' picture height: always Auto (kFeedAuto).
    int feedHeight() const { return kFeedAuto; }

    /// The address a guest link of @p hostUuid carries, as the owner picked it
    /// on that host's board: "auto" until they do (LinkAddresses for the forms).
    QString linkAddress(const QString& hostUuid) const;
    /// Remember it for that host. False for an empty host or an id of no known
    /// form; "auto" forgets the host's entry.
    bool setLinkAddress(const QString& hostUuid, const QString& id);
    QString name(int slot);

    /// Revoke the activation: token, PIN and cookies die, and any live stream
    /// is asked to disconnect. Returns false when the slot was already Off.
    bool deactivate(int slot, EndReason reason);

    /// Revoke every slot at once (owner pressed Stop, or the host app is gone).
    /// A device that joined goes with StreamEnded, whatever @p reason says.
    void deactivateAll(EndReason reason);

    /// Revoke the slots whose invitation leads to @p hostUuid, and only those:
    /// a host's app ending says nothing about another host's guests. A device
    /// that joined goes with StreamEnded, whatever @p reason says.
    void deactivateForHost(const QString& hostUuid, EndReason reason);

    /// Revoke the board's invitations that no device has come in by yet:
    /// their link and PIN die at once. A row a device came in by, and a seat a
    /// device joined, stay. Returns how many went.
    int deactivateUnjoined(EndReason reason);
    /// Whether @p slot is a live link no device has come in by yet.
    bool isUnopenedLink(int slot);

    /// The opening a live slot carries right now (SlotStatus::opening), empty
    /// when Off. Handed out with the link and PIN, so the board knows which
    /// opening they belong to.
    QString opening(int slot);

    /// Whether @p slot carries a live link that @p opening does not name: a
    /// link someone else opened, which a new START must never replace. False
    /// on a slot with nothing live.
    bool heldByAnother(int slot, const QString& opening);

    /// Why a START on @p slot, naming @p opening (a JSON string, or anything
    /// else for none), is refused before anything is written: empty when it
    /// may go ahead, "slot_taken" when the row carries a live link the START
    /// does not name and another seat is free, "room_full" when none is.
    QString startRefusal(int slot, const QJsonValue& opening);

    /// Whether a Stop body asks to forget the row too: {"forget": true}, the
    /// boolean only. Anything else, an unreadable body included, is a Stop.
    static bool forgetAsked(const QByteArray& body);

    /// The row forgets what it remembered: its name, the rights and the
    /// lifetime the next START would use go back to the defaults. Only once
    /// the row is Off: false while a link or a joined device is live on it,
    /// and for a slot outside the board. Nothing else is touched.
    bool forget(int slot);

    /// Players currently streaming — the number shown as "Share (n)".
    int streamingCount();

    // ── Player side ─────────────────────────────────────────────────────────

    enum class PinResult
    {
        Ok,
        Invalid,      ///< wrong PIN, unknown token, or expired activation
        RateLimited,  ///< too many attempts from this caller, try later
        AlreadyBound, ///< right PIN, wrong device: this link already has one
    };

    struct PinOutcome
    {
        PinResult result = PinResult::Invalid; // fail closed
        int slot = -1;
        QString cookie; ///< raw mw_player value, only on Ok
        int lockoutSeconds = 0;
        int remainingAttempts = 0;
    };

    /// Trade a (link token, PIN) pair for a player cookie. @p rateKey is the
    /// caller's rate-limit bucket key (an address prefix), never shown to the
    /// user; @p userAgent is recorded so the owner can see which machine took
    /// the invitation. An unknown token and a wrong PIN are answered
    /// identically. A correct PIN on an invitation that is already bound is
    /// answered AlreadyBound and charges nobody's attempt counter.
    PinOutcome redeemPin(const QString& token, const QString& pin, const QString& rateKey,
                         const QString& userAgent = QString());

    /// The slot a raw mw_player cookie unlocks, -1 when it matches no live
    /// activation. This is the only thing that opens /ws2../ws4 and the player
    /// routes — a player is never a MoonlightWeb user.
    int slotForCookie(const QString& cookie);

    /// True when @p token names a live activation. Used only to decide whether
    /// the join page should ask for a PIN; it reveals nothing else.
    bool tokenIsLive(const QString& token);

    /// The slot @p token belongs to, -1 when it names no live activation. The
    /// player routes resolve the slot from the *link* and then require the
    /// cookie to agree: a browser holding player 1's cookie must not be read as
    /// player 1 when it opens player 2's link.
    int slotForToken(const QString& token);

    // ── Stream lifecycle ────────────────────────────────────────────────────

    /// Mark a player's stream as up or down. Dropping to false keeps the
    /// activation alive (an automatic disconnect must never end the share).
    void setStreaming(int slot, bool streaming);

    Permissions permissions(int slot);
    State state(int slot);
    /// Whether a worker is up on this slot. Orthogonal to state(): a Binded row
    /// whose guest closed their tab is bound but idle.
    bool isStreaming(int slot);
    /// Whether this slot's activation has already spent its PIN on a device.
    /// The join page asks so it can stop offering a PIN form nobody can pass:
    /// past this point the only correct answer is AlreadyBound.
    bool isBound(int slot);
    qint64 expiresAt(int slot);
    /// This activation's chosen lifetime, 0 when unlimited or the slot is Off.
    qint64 ttlSecs(int slot);

    /// The host uuid this slot's live activation is bound to, empty when Off.
    /// The player join uses this — and only this — to decide which host to reach,
    /// so a leaked link can never be pointed at a different machine.
    QString hostForSlot(int slot);
    /// The app id captured when the slot was shared, -1 when Off.
    int appForSlot(int slot);
    /// Who a join on @p slot is: this activation, and the device whose raw
    /// mw_player @p cookie it carries. A guest's Sunshine identity is reused by
    /// the same one only (startPlayerStream): the row closed and reopened, or
    /// another device of the invitation, starts a session of its own instead
    /// of picking up the last guest's app. Empty when the slot is Off.
    QString joinIdentity(int slot, const QString& cookie);

    /// A step of the guest's ladder (issue #67, step 2) relaunching the leg of
    /// @p slot, from the device of @p cookie, at @p nowMs: true and noted when
    /// that joiner's last step is kLadderStepGapMs old or more, false
    /// otherwise — and always for a slot that is Off. Each step restarts the
    /// guest's stream; this is what keeps a page from restarting it faster.
    bool takeLadderStep(int slot, const QString& cookie, qint64 nowMs);

    /// The cookie a player's browser keeps once it has entered the PIN.
    static constexpr const char* kPlayerCookie = "mw_player";

signals:
    /// A slot's observable state changed — the owner's board should refresh.
    void slotChanged(int slot);

    /// A live player stream must be torn down. Carries EndReason as an int so
    /// the signal crosses to main.cpp without dragging the enum along.
    void playerMustDisconnect(int slot, int reason);

    /// The input policy of a slot changed. main.cpp forwards it to the slot's
    /// worker, which swaps it under the running stream — no reconnect, and the
    /// keys held under the old policy are released on the way.
    void permissionsChanged(int slot, bool gamepad, bool keyboardMouse, bool hid);

    /// The stream of a joined device went down (issue #68).
    void boothGuestStreamEnded(int slot);

private:
    struct Activation
    {
        QString id;
        QString tokenHash;
        QString pinHash;
        QStringList cookieHashes;
        QList<BoundDevice> devices; ///< parallel to cookieHashes, same order
        Permissions permissions;
        /// The lifetime the owner picked, purely so the board can put the
        /// slider back where they left it. The deadline below is the truth.
        qint64 ttlSecs = kTtlSecs; ///< 0 = unlimited
        /// When this dies, unix seconds; 0 = never. Stored rather than derived
        /// from activatedAt + ttlSecs, because setTtl() moves it to a value
        /// that is not activatedAt plus any offered lifetime (see setTtl).
        qint64 expiresAtSecs = 0;
        qint64 activatedAt = 0;
        int pinFailures = 0;
        bool streaming = false; ///< runtime only, never persisted

        /// A correct PIN from a device this activation had no room for. Kept so
        /// the board can say "someone else opened this link at 21:37" — the
        /// answer to not knowing an invitation had been passed along.
        qint64 lastRefusedAt = 0;
        QString lastRefusedAgent;

        /// The host the owner was streaming when this share was minted. A player
        /// on this activation is only ever routed here — the share is per-host, so
        /// a link leaked from one host can never reach another (see activate()).
        QString hostUuid;
        int appId = -1;

        /// The clear link token and PIN, so the owner can reopen the popin and
        /// read what they already handed out. Runtime only — share.json holds
        /// digests, so the file on disk is never a usable invitation and a
        /// restart simply forgets the pair while the share stays valid.
        QString tokenClear;
        QString pinClear;

        /// Opened by a booth's stream PIN (activateBound): no PIN of its own,
        /// named after the machine that joined, never saved.
        bool booth = false;
        QString label;
        QString holder;         ///< booth only: who joined (markHolder), a digest
        bool plainHttp = false; ///< booth only: a TV on plain HTTP (markPlainHttp)
        QString entryLevel;     ///< booth only: the level it was opened at (markEntry)
        QString entryAddress;   ///< booth only: the address key it was opened from
        /// The owner of the stream this seat is for (setSeatOwner). Runtime
        /// only, never saved.
        StreamOwner seatOwner;
        /// Booth only: when its device last joined (activateBound,
        /// reissueBound), unix seconds. Runtime only, like the seat.
        qint64 joinedAtSecs = 0;

        bool live() const { return !tokenHash.isEmpty(); }
        qint64 expiresAt() const { return expiresAtSecs; }
    };

    struct Slot
    {
        QString name;                ///< owner label, empty means "Player N"
        Permissions lastPermissions; ///< prefills the next opening
        qint64 lastTtlSecs = kTtlSecs;
        Activation activation;
    };

    /// Tiered lockout, mirroring AuthManager's ladder (3 → 30 s, 5 → 2 min,
    /// 10 → 10 min) on buckets of our own.
    struct RateEntry
    {
        int failures = 0;
        qint64 lastFailure = 0;
        qint64 lockoutUntil = 0;
    };

    Slot* slotFor(int slot);
    /// The slot whose live activation matches @p tokenHash, or nullptr.
    Slot* slotForTokenHash(const QString& tokenHash, int* outSlot = nullptr);

    /// Drop activations past their TTL, disconnecting whoever is streaming.
    /// Called at the top of every public accessor and by the sweep timer.
    void pruneExpired();

    /// holdsJoinedSeat(), or holdsSeatBelowFull() with @p belowFullOnly.
    bool holdsSeat(const QString& hostUuid, const QString& holder, bool belowFullOnly);

    /// Wipe an activation and notify. @p notify false during load/shutdown.
    void clearActivation(int slot, EndReason reason, bool notify = true);

    void save();
    void load();

    int rateLockout(const QString& bucket) const;
    /// Record an attempt on @p bucket, returning the seconds of lockout it
    /// earned (0 when none) and updating the remaining-attempts count.
    void rateRecord(const QString& bucket, bool matched, int& outRemaining, int& outLockout);
    void ratePurge();

    static QString hash(const QString& value);
    /// SlotStatus::opening for @p activationId: a short digest under a label
    /// of its own, so it never matches a digest stored anywhere else.
    static QString openingOf(const QString& activationId);
    static bool constantTimeEquals(const QString& a, const QString& b);
    static QString randomToken();
    static QString randomPin();

    /// Trim and clamp a name the owner typed. Plain text; the board escapes it.
    static QString sanitizeName(const QString& name);

    QHash<int, Slot> m_Slots;
    /// joinIdentity → the time of that joiner's last ladder step. Not saved:
    /// a restart ends every stream anyway.
    QHash<QString, qint64> m_LadderSteps;
    QHash<QString, QString> m_LinkAddress; ///< host uuid → LinkAddresses id
    QHash<QString, RateEntry> m_RateLimits;
    QTimer* m_SweepTimer = nullptr;

    static constexpr int RATE_TIER1 = 3;
    static constexpr int RATE_TIER2 = 5;
    static constexpr int RATE_TIER3 = 10;
    static constexpr int LOCKOUT_SHORT_SECS = 30;
    static constexpr int LOCKOUT_MEDIUM_SECS = 120;
    static constexpr int LOCKOUT_LONG_SECS = 600;
};
