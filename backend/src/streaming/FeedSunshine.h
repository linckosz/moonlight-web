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

#include "../backend/streambackend/IStreamBackend.h"
#include "FeedInputReplay.h"
#include "FeedPublisher.h"
#include "FeedRumble.h"

#include <QDebug>
#include <QJsonObject>
#include <QTimer>

#include <functional>
#include <memory>

/// A shared feed on a GameStream host (Sunshine, Apollo, Wolf): one session on
/// the host, under the feed's own client id, whose pictures and sound go to
/// every subscriber of the feed's pipe.

/// What the feed may ask of the host: which app runs, and to start or join
/// the app the server named. Nothing that ends an app: the app is the owner's,
/// and outlives the feed. The feed's session ends by closing its connection.
class FeedHostLauncher
{
public:
    virtual ~FeedHostLauncher() = default;

    /// Whether the host can say which app runs (runningApp answers).
    virtual bool knowsRunningApp() const = 0;
    /// The app running now: 0 when none. @p ok false when the host did not say.
    virtual void runningApp(std::function<void(bool ok, int appId)> cb) = 0;
    virtual void launch(const LaunchRequest& req, BackendMediaCallback cb) = 0;
    virtual void resume(const LaunchRequest& req, BackendMediaCallback cb) = 0;
};

/// FeedHostLauncher over a stream backend, for one host and the feed's id.
class BackendFeedLauncher : public FeedHostLauncher
{
public:
    BackendFeedLauncher(std::shared_ptr<IStreamBackend> backend, QString hostId, QString deviceId)
        : m_Backend(std::move(backend))
        , m_HostId(std::move(hostId))
        , m_DeviceId(std::move(deviceId))
    {}

    bool knowsRunningApp() const override { return m_Backend->capabilities().resumableApps; }
    void runningApp(std::function<void(bool, int)> cb) override
    {
        m_Backend->runningAppForDevice(
            m_DeviceId, [cb](bool ok, const BackendError&, int running) { cb(ok, running); });
    }
    void launch(const LaunchRequest& req, BackendMediaCallback cb) override
    {
        m_Backend->launch(m_HostId, req, std::move(cb));
    }
    void resume(const LaunchRequest& req, BackendMediaCallback cb) override
    {
        m_Backend->resume(m_HostId, req, std::move(cb));
    }

private:
    std::shared_ptr<IStreamBackend> m_Backend;
    QString m_HostId;
    QString m_DeviceId;
};

namespace feedsun {

enum class Verb
{
    Launch, ///< nothing runs: start the app the server named
    Resume, ///< the app the server named runs (the owner's): join it
    Refuse, ///< another app runs: the feed is for the one it was named
};

/// How the feed starts its session. @p knows: the host can say which app runs;
/// @p answered: it did; @p running: the app it said (0: none); @p appId: the
/// app the server named. A host that cannot say is joined: the feed is started
/// for an owner's stream, whose app runs.
inline Verb choose(bool knows, bool answered, int running, int appId)
{
    if (!knows || !answered) return Verb::Resume;
    if (running == 0) return Verb::Launch;
    return running == appId ? Verb::Resume : Verb::Refuse;
}

/// The other verb, after a refusal of the first: at most once, and never after
/// a Refuse.
inline bool otherVerb(Verb first, Verb& next)
{
    if (first == Verb::Launch) {
        next = Verb::Resume;
        return true;
    }
    if (first == Verb::Resume) {
        next = Verb::Launch;
        return true;
    }
    return false;
}

/// Sessions the feed opens in its life: the first, and one more after it
/// drops; past that the feed ends and the server decides.
constexpr int kMaxSessions = 2;

/// The host's rumble of the pad it numbers @p number: the subscriber it goes
/// to (@p id) and its message, under that subscriber's own number for the pad.
/// False, and nothing to send, for a number no pad has or a value out of
/// range. Never logged: it would say how someone plays.
inline bool rumbleFor(const FeedInputReplay& replay, int number, int low, int high, int* id,
                      QJsonObject* message)
{
    int owner = -1;
    uint8_t index = 0;
    if (!replay.padOwner(number, &owner, &index)) return false;
    if (!feedrumble::message(index, low, high, message)) return false;
    *id = owner;
    return true;
}

/// How the feed's pipe drives @p replay: each input, played in its
/// subscriber's order on the pipe's thread; a subscriber whose rights went
/// down or that has gone lets go of everything it held; `alive` puts off the
/// letting go of a subscriber that froze, which a sweep every 500 ms does
/// (on @p publisher's thread, the replay taking its own lock).
inline void connectReplay(FeedPublisher* publisher, std::shared_ptr<FeedInputReplay> replay)
{
    QObject::connect(
        publisher, &FeedPublisher::inputReceived, publisher,
        [replay](int id, int, mw::native::feed::Rights rights, bool plainHttp,
                 const mw::native::feed::InputRecord& input) {
            replay->input(id, rights, plainHttp, input);
        },
        Qt::DirectConnection);
    QObject::connect(
        publisher, &FeedPublisher::subscriberAlive, publisher,
        [replay](int id) { replay->alive(id); }, Qt::DirectConnection);
    QObject::connect(
        publisher, &FeedPublisher::rightsLowered, publisher,
        [replay](int id, int, mw::native::feed::Rights rights) { replay->lowered(id, rights); },
        Qt::DirectConnection);
    // A TV on plain HTTP from now on: what it held outside the short list goes.
    QObject::connect(
        publisher, &FeedPublisher::plainHttpRaised, publisher,
        [replay](int id, int) { replay->release(id, true); }, Qt::DirectConnection);
    QObject::connect(
        publisher, &FeedPublisher::subscriberLeft, publisher,
        [replay](int id, int) { replay->leave(id); }, Qt::DirectConnection);
    auto* staleTimer = new QTimer(publisher);
    QObject::connect(staleTimer, &QTimer::timeout, staleTimer, [replay]() {
        if (const int n = replay->sweep())
            qInfo() << "[FeedSunshine]" << n << "silent subscriber(s) let go of, in all"
                    << replay->staleReleased();
    });
    staleTimer->start(500);
}

} // namespace feedsun
