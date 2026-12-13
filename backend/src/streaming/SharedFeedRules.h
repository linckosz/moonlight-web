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

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtGlobal>

/// Which hosts the guests' shared feed opens for, and what a feed on a
/// GameStream host is told: pure, so that every rule is checked on its own.
namespace sharedfeedrules {

/// The bench's switch for GameStream hosts: on for "1" exactly.
inline bool switchOn(const QString& value)
{
    return value == QLatin1String("1");
}

/// The switch as the server's environment holds it (MW_SHARED_FEED_SUNSHINE).
/// No setting, API or page turns it on.
inline bool sunshineSwitch()
{
    return switchOn(qEnvironmentVariable("MW_SHARED_FEED_SUNSHINE"));
}

/// A host's provider as these rules name it: a plain GameStream host (Sunshine,
/// Apollo) has no backend type of its own (NvComputer::backendType is empty)
/// and is "gamestream"; any other type is itself.
inline QString providerOf(const QString& backendType)
{
    return backendType.isEmpty() ? QStringLiteral("gamestream") : backendType;
}

/// Whether the guests of a host of @p backendType (providerOf) share one feed:
/// the native host with @p settingOn (SharedFeed::enabled), a plain GameStream
/// host (Sunshine, Apollo) only with @p switchOn too, any other provider never —
/// Wolf and MultiSeat keep a session per guest.
inline bool opensFor(const QString& backendType, bool settingOn, bool switchOn)
{
    if (backendType == QLatin1String("native")) return settingOn;
    if (backendType == QLatin1String("gamestream")) return settingOn && switchOn;
    return false;
}

/// What a guest with these permissions may send up a GameStream host's feed:
/// "full", "desk" (keyboard and mouse, no pad), "pad" or "watch"
/// (FeedPublisher::rightsOf).
inline QString rightsFor(bool gamepad, bool keyboardMouse)
{
    if (keyboardMouse && gamepad) return QStringLiteral("full");
    if (keyboardMouse) return QStringLiteral("desk");
    if (gamepad) return QStringLiteral("pad");
    return QStringLiteral("watch");
}

/// A slot's entry on the feed's configuration line and in its grant: the bare
/// token on a native feed (its guests press their input themselves),
/// {token, rights, plainHttp} on a GameStream host's, both always said
/// (FeedPublisher::readGrant).
inline QJsonValue grantFor(const QByteArray& token, bool hostFeed, const QString& rights,
                           bool plainHttp)
{
    if (!hostFeed) return QString::fromLatin1(token);
    return QJsonObject{{QStringLiteral("token"), QString::fromLatin1(token)},
                       {QStringLiteral("rights"), rights},
                       {QStringLiteral("plainHttp"), plainHttp}};
}

/// What a slot on a feed may send up a GameStream host's feed, and whether it
/// is a TV on plain HTTP: said with its token (grantFor).
struct Grant
{
    QString rights = QStringLiteral("watch");
    bool plainHttp = false;
};

/// The tokens on a feed's configuration line: exactly the slots that hold one,
/// each with its grant — a guest with its rights, an owner's slot only once it
/// joined the feed, then "full".
inline QJsonObject tokensLine(const QHash<int, QByteArray>& tokens, const QHash<int, Grant>& grants,
                              bool hostFeed)
{
    QJsonObject line;
    for (auto it = tokens.cbegin(); it != tokens.cend(); ++it) {
        const Grant grant = grants.value(it.key());
        line[QString::number(it.key())] =
            grantFor(it.value(), hostFeed, grant.rights, grant.plainHttp);
    }
    return line;
}

/// The token of @p slot: the one it holds, or one drawn now by @p draw
/// (feedpipe::newToken()), @p drawn said so. A slot that gave its place back
/// holds none: its next join comes in with a new token, never the old one.
template <typename Draw>
QByteArray tokenOf(QHash<int, QByteArray>& tokens, int slot, Draw draw, bool* drawn)
{
    QByteArray& token = tokens[slot];
    *drawn = token.isEmpty();
    if (*drawn) token = draw();
    return token;
}

/// What a slot giving its place on the feed back did (releasePlace).
struct Released
{
    /// Its token was withdrawn: a running feed is told (revoke).
    bool revoke = false;
    /// It was on the feed as a guest, or as an owner's slot that joined it.
    bool guest = false;
    bool rider = false;
    /// Someone is still on the feed. Nobody: its idle stop is armed, and a
    /// death is not relaunched.
    bool watchedAfter = false;
};

/// @p slot gives its place on the feed back: its token, and its seat as a
/// guest or a rider. A second time withdraws nothing, whichever door went
/// first: a stream detached, then stopped, or the other way round.
inline Released releasePlace(QHash<int, QByteArray>& tokens, QSet<int>& guests, QSet<int>& riders,
                             int slot)
{
    Released r;
    r.revoke = tokens.remove(slot);
    r.rider = riders.remove(slot);
    r.guest = guests.remove(slot);
    r.watchedAfter = !guests.isEmpty() || !riders.isEmpty();
    return r;
}

/// How an owner's stream joins the feed.
enum class JoinBy
{
    /// The owner's switch (OwnerFeed::mayRide): onto a running feed only.
    Switch,
    /// The owner's start a ticket lets ride after its cut, on a host of one
    /// session (OwnerFeed::Relaunch::takes): onto a GameStream host's feed,
    /// held for that cut or on its way back under the same pipe too.
    Cut,
};

/// The feed as a join weighs it.
struct JoinState
{
    bool running = false;     ///< its worker runs
    bool held = false;        ///< held for the owner's cut: no worker yet
    bool relaunching = false; ///< a death's relaunch or a rebuild on its way
    bool failed = false;      ///< given up on for this share
    bool shared = false;      ///< several devices on one stream
    bool hostFeed = false;    ///< a GameStream host's feed
    bool sameApp = false;     ///< the very host (named) and app asked for
    bool guestSlot = false;   ///< the slot is one of its guests'
};

/// Whether an owner's stream joins the feed: the shared feed of that very app,
/// not given up on, never on a guest's slot. By the switch, a running feed not
/// between two workers; by a cut's ticket, a GameStream host's feed, running,
/// held for that cut, or on its way back. Nothing else joins a held feed.
inline bool joinable(const JoinState& s, JoinBy by)
{
    if (s.failed || !s.shared || !s.sameApp || s.guestSlot) return false;
    if (by == JoinBy::Cut) return s.hostFeed && (s.running || s.held || s.relaunching);
    return s.running && !s.held && !s.relaunching;
}

/// The host's fields of a guest worker's @p config: exactly what that worker
/// is given to reach the same host, for the feed's configuration line.
inline QJsonObject hostFieldsOf(const QJsonObject& config)
{
    static const char* const kKeys[] = {"hostAddress",     "hostPort",
                                        "hostHttpsPort",   "hostName",
                                        "hostUuid",        "appVersion",
                                        "gfeVersion",      "serverCodecModeSupport",
                                        "hostOs",          "backendType",
                                        "backendApiUrl",   "backendApiToken",
                                        "backendPairUser", "backendPairPassword",
                                        "hostPairState",   "hostServerCert"};
    QJsonObject fields;
    for (const char* key : kKeys) {
        const QString k = QLatin1String(key);
        if (config.contains(k)) fields.insert(k, config.value(k));
    }
    return fields;
}

/// Whether a guest leaving asks the host to end its session: not one on a
/// GameStream host's feed (@p onFeed, @p feedBackendType), which has no
/// session there — the feed's is the feed's, and never ends the app.
inline bool guestCancelsHost(bool onFeed, const QString& feedBackendType)
{
    return !onFeed || feedBackendType == QLatin1String("native");
}

/// The arguments a worker starts with: nothing of its @p config, which goes
/// on its stdin alone (the host's certificate, the API token and the pipe's
/// tokens with it); --dev when this process runs with it.
inline QStringList workerArguments(const QJsonObject& config, bool dev)
{
    Q_UNUSED(config);
    QStringList args{QStringLiteral("--stream-worker")};
    if (dev) args << QStringLiteral("--dev");
    return args;
}

} // namespace sharedfeedrules
