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

#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>
#include <QtGlobal>

#include <algorithm>

/**
 * One video stream per app with several devices on it (multi_session_enabled,
 * issue #68). Pure rules; the caller keeps the state of each app and applies
 * the result.
 *
 * Alone on the app, its owner streams as without the key: the host follows
 * that device. Once another device joins, the app is shared: one stream for
 * everyone, the owner included, that no single device adapts. Its size is
 * held to 1200 lines while every device is on this network, and to 768 lines
 * once one of them streams over the Internet; its frame rate to 60.
 *
 * Both changes go one way at once and the other way after a delay, so that a
 * page that reloads does not take everyone through two changes:
 *   - shared at once when a guest joins, back to the owner alone 30 s after
 *     the last guest left;
 *   - over the Internet at once, back to this network 30 s after the last
 *     device from the Internet left.
 *
 * A change that restarts everyone's stream (the host's session relaunched, or
 * the owner's codec changed) happens at most once per 2 minutes per app, so
 * that a device going in and out restarts no one's picture over and over.
 *
 * Who is on this network is the server's own call (AuthManager::fromThisLan
 * on the authenticated request that opens the stream), never what a browser
 * says. No text, reply or log names which device is on the Internet.
 */
namespace SharedStream {

inline constexpr int kLanMaxHeight = 1200;
inline constexpr int kInternetMaxHeight = 768;
inline constexpr int kMaxFps = 60;
inline constexpr qint64 kBackToSoloMs = 30 * 1000;
inline constexpr qint64 kBackToLanMs = 30 * 1000;
inline constexpr qint64 kRestartWindowMs = 2 * 60 * 1000;

/**
 * A state that turns on at once and off only after @p delayMs with nothing
 * turning it on again: the shared state of an app, and its Internet state.
 */
class DelayedOff
{
public:
    explicit DelayedOff(qint64 delayMs)
        : m_DelayMs(delayMs)
    {}

    /// What turns it on (a guest, a device on the Internet) is there or not,
    /// at @p nowMs.
    void observe(bool present, qint64 nowMs)
    {
        if (present) {
            m_On = true;
            m_OffAt = -1;
        } else if (m_On && m_OffAt < 0) {
            m_OffAt = nowMs + m_DelayMs;
        }
    }

    bool on(qint64 nowMs) const { return m_On && (m_OffAt < 0 || nowMs < m_OffAt); }

    /// When it turns off, if nothing turns it on again; -1 when it does not.
    qint64 offAt() const { return m_On ? m_OffAt : -1; }

    /// Let the state go once its time is past (after on() said false).
    void settle(qint64 nowMs)
    {
        if (m_On && m_OffAt >= 0 && nowMs >= m_OffAt) {
            m_On = false;
            m_OffAt = -1;
        }
    }

private:
    qint64 m_DelayMs;
    bool m_On = false;
    qint64 m_OffAt = -1;
};

/**
 * The restarts of an app's stream: at most one per kRestartWindowMs. A restart
 * asked within the window waits for its end (nextAt); the stream stays as it
 * is until then.
 */
class RestartBudget
{
public:
    /// When a restart asked at @p nowMs may happen: now, or the window's end.
    qint64 nextAt(qint64 nowMs) const
    {
        if (m_LastMs < 0) return nowMs;
        return std::max(nowMs, m_LastMs + kRestartWindowMs);
    }

    bool mayRestart(qint64 nowMs) const { return nextAt(nowMs) == nowMs; }

    void restarted(qint64 nowMs) { m_LastMs = nowMs; }

private:
    qint64 m_LastMs = -1;
};

/** A device on the app's stream, as the server knows it. */
struct Streamer
{
    /// The authenticated identity: the signed-in account's or the paired
    /// device's. Empty for a guest that came by a shared link.
    QString identity;
    /// Came in by a shared link: never the owner.
    bool bySharedLink = false;
    /// The one who shares the app's links.
    bool sharesLinks = false;
    /// When its stream started, for the first one.
    qint64 startedMs = 0;
};

/**
 * The app's owner among @p streamers: the one who shares its links, else the
 * first authenticated device that started. A guest that came by a shared link
 * never is, even when it started first; then the app has no owner (-1), and is
 * shared from the start.
 */
inline int ownerOf(const QList<Streamer>& streamers)
{
    const auto mayOwn = [](const Streamer& s) { return !s.bySharedLink && !s.identity.isEmpty(); };
    int first = -1;
    for (int i = 0; i < streamers.size(); ++i) {
        const Streamer& s = streamers.at(i);
        if (!mayOwn(s)) continue;
        if (s.sharesLinks) return i;
        if (first < 0 || s.startedMs < streamers.at(first).startedMs) first = i;
    }
    return first;
}

/// Some device on the app is not its owner (ownerOf), so it is shared.
inline bool hasGuest(const QList<Streamer>& streamers)
{
    const int owner = ownerOf(streamers);
    return owner < 0 ? !streamers.isEmpty() : streamers.size() > 1;
}

/// An owner's page that decodes no HEVC asks for the shared feed in H.264
/// ("feed_codec": "h264", that exact string): anything else asks nothing.
inline bool asksH264(const QJsonValue& feedCodec)
{
    return feedCodec.isString() && feedCodec.toString() == QLatin1String("h264");
}

/**
 * The feed's codec as a device comes to it. A feed carries HEVC, and H.264
 * once a device on it decodes no HEVC: a running feed in HEVC that such a
 * device comes to switches once for everyone (ToH264: retired, its devices
 * back on the new one), and stays H.264 until it stops. Anything else keeps
 * it as it is.
 */
enum class FeedCodec
{
    Keep,
    ToH264
};

inline FeedCodec feedCodecFor(bool feedRunning, bool feedH264, bool deviceAsksH264)
{
    return feedRunning && !feedH264 && deviceAsksH264 ? FeedCodec::ToH264 : FeedCodec::Keep;
}

/// What the shared stream starts from (ownerBase), and the administrator's
/// ceilings it is held to after its own (withLimits).
struct Base
{
    /// Lines of the picture; 0, the host's own.
    int height = 0;
    /// A width of its own; 0, from the height and the host's shape.
    int width = 0;
    /// Frames a second; 0, the ceiling's.
    int fps = 0;
    /// max_allowed_stream_height and _width, max_allowed_frame_rate and
    /// max_allowed_bitrate (in kbps); 0, none.
    int maxHeight = 0;
    int maxWidth = 0;
    int maxFps = 0;
    int maxKbps = 0;
};

/**
 * Where the shared stream starts: the owner's stream as it runs, its size
 * (SessionPool::Slot, the administrator's ceilings held already); 0 where it
 * has none, the host's own. Nothing else of the owner's: the shared stream's
 * codec, frame rate, bitrate and picture are its own (capped, bitrateKbps,
 * feedVideo).
 */
inline Base ownerBase(int height, int width)
{
    Base b;
    b.height = height;
    b.width = width;
    return b;
}

/// @p base with the administrator's ceilings (AppSettings::StreamLimits: 0,
/// none; a negative one counts as none).
inline Base withLimits(Base base, int maxHeight, int maxWidth, int maxFps, int maxKbps)
{
    base.maxHeight = std::max(maxHeight, 0);
    base.maxWidth = std::max(maxWidth, 0);
    base.maxFps = std::max(maxFps, 0);
    base.maxKbps = std::max(maxKbps, 0);
    return base;
}

/**
 * The bitrate of the shared stream: the automatic one for its size (@p autoKbps,
 * GuestProfile::autoBitrateKbps) taken to two thirds, like the Performance
 * preset; never above the administrator's (@p maxKbps, 0 for none).
 */
inline int bitrateKbps(int autoKbps, int maxKbps = 0)
{
    const int performance = static_cast<int>(static_cast<qint64>(std::max(autoKbps, 0)) * 2 / 3);
    return maxKbps > 0 ? std::min(performance, maxKbps) : performance;
}

/**
 * @p base (the owner's, ownerBase) held to the shared stream's ceilings: 1200
 * lines on this network, 768 with a device on the Internet, at the same shape;
 * 60 frames a second, "Auto" (0) taken as 60; then to the administrator's
 * height and frame rate (withLimits). A custom width follows its height. Any
 * value: one out of reason is the default, never past a ceiling. The width
 * limit and the bitrate are left to the caller (feedPicture, bitrateKbps).
 */
inline Base capped(Base base, bool internet)
{
    int maxHeight = internet ? kInternetMaxHeight : kLanMaxHeight;
    if (base.maxHeight > 0) maxHeight = std::max(std::min(maxHeight, base.maxHeight), 2);
    if (base.width < 0) base.width = 0;
    if (base.height <= 0) {
        // No height: no width either, the host's shape at the ceiling.
        base.width = 0;
        base.height = maxHeight;
    } else if (base.height > maxHeight) {
        if (base.width > 0)
            base.width =
                static_cast<int>(static_cast<qint64>(base.width) * maxHeight / base.height);
        base.height = maxHeight;
    }
    // A width no wider than 4 times the height, and never 0 once given.
    if (base.width > 0) base.width = std::clamp(base.width, 2, base.height * 4);
    // Even sizes only: encoders take nothing else.
    base.width &= ~1;
    base.height = std::max(base.height & ~1, 2);
    base.fps = base.fps <= 0 ? kMaxFps : std::min(base.fps, kMaxFps);
    if (base.maxFps > 0) base.fps = std::min(base.fps, base.maxFps);
    return base;
}

/// The picture of the native host's shared feed (one encode for every device
/// on the app): @p base under the ceilings, its width from the host's shape
/// (@p aspectRatio) when it names none, then held to the administrator's
/// width at the same shape.
struct FeedPicture
{
    int width = 0;
    int height = 0;
    int fps = kMaxFps;
};

inline FeedPicture feedPicture(const Base& base, bool internet, double aspectRatio)
{
    const Base v = capped(base, internet);
    // A shape out of reason is the usual one.
    if (!(aspectRatio >= 0.25 && aspectRatio <= 4.0)) aspectRatio = 16.0 / 9.0;
    FeedPicture p;
    p.height = v.height;
    p.width = v.width > 0 ? v.width : static_cast<int>(v.height * aspectRatio + 0.5) & ~1;
    p.width = std::max(p.width, 2);
    if (base.maxWidth > 0 && p.width > base.maxWidth) {
        const int maxWidth = std::max(base.maxWidth & ~1, 2);
        p.height =
            std::max(static_cast<int>(static_cast<qint64>(p.height) * maxWidth / p.width) & ~1, 2);
        p.width = maxWidth;
    }
    p.fps = v.fps;
    return p;
}

/**
 * The video keys of the feed worker's launch (SharedFeed): its picture and
 * frame rate, its bitrate, and H.264 or HEVC. Nothing more: the feed is 8-bit
 * SDR 4:2:0 whatever the owner streams (the worker's HDR and 4:4:4 stay off),
 * and no device's own choice reaches it.
 */
inline QJsonObject feedVideo(const FeedPicture& picture, int bitrateKbps, bool h264)
{
    return QJsonObject{{QStringLiteral("width"), picture.width},
                       {QStringLiteral("height"), picture.height},
                       {QStringLiteral("fps"), picture.fps},
                       {QStringLiteral("bitrateKbps"), bitrateKbps},
                       {QStringLiteral("h264"), h264}};
}

/**
 * The network of the native host's shared feed, and when it is rebuilt for it.
 * Internet as soon as one of its devices is there, this network's again
 * kBackToLanMs after the last one left with none back. A rebuild cuts every
 * device on the feed: at most one per kRestartWindowMs; one asked within the
 * window waits for its end (retryAt) and then takes the state of the moment,
 * none at all when that is the feed's again.
 */
class FeedNetwork
{
public:
    /// Whether one of the feed's devices is on the Internet at @p nowMs; the
    /// picture's network in return (true: the Internet's).
    bool observe(bool anyInternet, qint64 nowMs)
    {
        m_Internet.observe(anyInternet, nowMs);
        m_Internet.settle(nowMs);
        return m_Internet.on(nowMs);
    }

    /// When the picture goes back to this network's, -1 when it does not.
    qint64 lanAt() const { return m_Internet.offAt(); }

    /// The feed runs at @p live, the picture wants @p wanted: whether to
    /// rebuild it now. When not yet, retryAt() says when to ask again.
    bool rebuildNow(bool wanted, bool live, qint64 nowMs)
    {
        m_RetryAt = -1;
        if (wanted == live) return false;
        if (!m_Rebuilds.mayRestart(nowMs)) {
            m_RetryAt = m_Rebuilds.nextAt(nowMs);
            return false;
        }
        m_Rebuilds.restarted(nowMs);
        return true;
    }

    /// When a rebuild held back by the window may happen, -1 when none is.
    qint64 retryAt() const { return m_RetryAt; }

private:
    DelayedOff m_Internet{kBackToLanMs};
    RestartBudget m_Rebuilds;
    qint64 m_RetryAt = -1;
};

} // namespace SharedStream
