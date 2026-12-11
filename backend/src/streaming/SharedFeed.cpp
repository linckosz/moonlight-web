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

#include "SharedFeed.h"
#include "FeedPublisher.h"

#include "../backend/streambackend/NativeHostBackend.h"
#include "../server/GuestProfile.h"

#include <QDebug>
#include <QJsonObject>

SharedFeed::SharedFeed(QString edition, QObject* parent)
    : QObject(parent)
    , m_Edition(std::move(edition))
{
    m_IdleTimer.setSingleShot(true);
    connect(&m_IdleTimer, &QTimer::timeout, this, [this]() {
        if (watched()) return;
        qInfo() << "[SharedFeed] no guest for" << kIdleStopMs / 1000 << "s — the feed stops";
        stopWorker();
    });
    m_RestartTimer.setSingleShot(true);
    connect(&m_RestartTimer, &QTimer::timeout, this, [this]() {
        if (!watched() || m_Worker) return;
        launch(true);
    });
    m_AutoTimer.setSingleShot(true);
    connect(&m_AutoTimer, &QTimer::timeout, this, [this]() { reconsider(); });
    m_NetTimer.setSingleShot(true);
    connect(&m_NetTimer, &QTimer::timeout, this, [this]() { applyShared(); });
    m_Clock.start();
}

SharedFeed::~SharedFeed()
{
    stopWorker();
}

bool SharedFeed::enabled(bool setting)
{
#ifdef Q_OS_WIN
    return setting && qEnvironmentVariable("MW_SHARED_FEED") != QLatin1String("0");
#else
    // The guest's session without a capture exists on Windows only (S2):
    // elsewhere every guest keeps an encoder of its own.
    Q_UNUSED(setting);
    return false;
#endif
}

bool SharedFeed::acquire(const Spec& asked, int slot, Ticket& out)
{
    if (m_Failed) return false;
    // The shared stream's codec is the server's, fixed for the feed's life: a
    // guest that decodes no HEVC still takes it to H.264 (below).
    Spec spec = asked;
    if (spec.shared)
        spec.h264 = spec.h264 || SharedStream::feedPicture(spec.base, false, spec.aspectRatio).h264;
    // Its wish, not yet weighed: only once its browser has the stream (G1).
    // On the shared stream its network is read once, by the request that
    // opened its stream: a later rung of the same slot does not change it.
    const auto noteWant = [this, &spec, slot]() {
        const bool lan = spec.shared && m_Wants.contains(slot) ? m_Wants.value(slot).lan : spec.lan;
        m_Wants.insert(slot, Want{spec.wantHeight, lan, false});
    };
    // A relaunch is due under the same pipe, and the guests on the feed wait
    // for it there. One arriving meanwhile waits with them when it wants that
    // feed as it will come back; any other encodes on its own rather than
    // start a second feed, or pull the pipe from under the waiting ones.
    if (!m_Worker && relaunchDue()) {
        if (!spec.sameFeed(m_Spec) || (spec.h264 && !m_Spec.h264)) {
            qInfo() << "[SharedFeed] slot" << slot
                    << "arrives while the feed relaunches, wanting another one — this guest "
                       "encodes on its own";
            return false;
        }
        m_Guests.insert(slot);
        noteWant();
        // The relaunch on its way takes the picture as it now stands.
        applyShared();
        out.pipe = m_Pipe;
        out.token = tokenFor(slot);
        out.launch = m_Launch;
        emit guestsChanged();
        return true;
    }
    QSet<int> others = m_Guests;
    others.remove(slot);
    if (m_Worker && !spec.sameFeed(m_Spec)) {
        // The owner moved to another display: a feed with nobody on it is
        // replaced, one with guests is theirs, and this guest encodes on its
        // own.
        if (!others.isEmpty()) {
            qInfo() << "[SharedFeed] slot" << slot << "wants app" << spec.appId << "at"
                    << spec.height << "— the feed shows app" << m_Spec.appId << "at"
                    << m_Spec.height << "to other guests: this guest encodes on its own";
            return false;
        }
        stopWorker();
    } else if (m_Worker && spec.h264 && !m_Spec.h264) {
        // A guest whose browser decodes no HEVC: the whole feed goes H.264,
        // which every browser decodes, and stays there until it stops — never
        // two feeds. The guests already on it are told by the feed itself;
        // their pages come back the way a codec fallback does, into the new
        // one. One keyframe for everyone, once.
        if (!others.isEmpty()) {
            qInfo() << "[SharedFeed] slot" << slot << "decodes no HEVC — the feed goes H.264,"
                    << others.size() << "guest(s) on it rejoin";
            retireForCodec(QStringLiteral("h264"));
        } else {
            stopWorker();
        }
    }
    m_IdleTimer.stop();
    if (!m_Worker) {
        // An H.264 feed serves every browser (a guest that decodes HEVC joins
        // it as it is, above): once switched, it stays so until it stops.
        m_Spec = spec;
        m_Pipe = feedpipe::newName(m_Edition);
        // A new pipe: the tokens of slots no longer on it go with the old one,
        // its riders' included (their streams ended with it).
        m_Riders.clear();
        for (auto it = m_SlotTokens.begin(); it != m_SlotTokens.end();) {
            if (m_Guests.contains(it.key()) || it.key() == slot)
                ++it;
            else
                it = m_SlotTokens.erase(it);
        }
        tokenFor(slot);
        m_Failures = 0;
        // A new feed in Auto starts at its first guest's height, the first
        // rebuild free of the minute's wait.
        m_LastAutoRebuild.invalidate();
        m_AutoTimer.stop();
        if (m_Spec.shared) {
            // A new shared stream starts from its first device's network.
            m_Net = SharedStream::FeedNetwork();
            m_NetTimer.stop();
            m_Guests.insert(slot);
            noteWant();
            applyShared();
        }
        if (!launch(false)) {
            m_SlotTokens.remove(slot);
            return false;
        }
    }
    m_Guests.insert(slot);
    noteWant();
    // A device on the Internet takes the shared stream down at once.
    applyShared();
    out.pipe = m_Pipe;
    out.token = tokenFor(slot);
    out.launch = m_Launch;
    emit guestsChanged();
    return true;
}

bool SharedFeed::join(const QString& hostUuid, int appId, int slot, Ticket& out)
{
    // A running shared feed of that very app, not given up on, and not between
    // two workers: anything else, the owner keeps its own encoder.
    if (!m_Worker || m_Failed || relaunchDue() || !m_Spec.shared || hostUuid.isEmpty() ||
        m_Spec.hostUuid != hostUuid || m_Spec.appId != appId || m_Guests.contains(slot))
        return false;
    m_Riders.insert(slot);
    m_IdleTimer.stop();
    out.pipe = m_Pipe;
    out.token = tokenFor(slot);
    out.launch = m_Launch;
    return true;
}

void SharedFeed::release(int slot)
{
    // Its token lets nobody in any more, and closes whoever came in with it.
    if (m_SlotTokens.remove(slot) && m_Worker)
        m_Worker->sendControl(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("revoke")},
                                          {QStringLiteral("slot"), slot}});
    m_Wants.remove(slot);
    const bool rider = m_Riders.remove(slot);
    const bool guest = m_Guests.remove(slot);
    if (!guest && !rider) return;
    // Auto does not go down for a guest leaving (I67-baisse B): the feed keeps
    // its height until the last one goes, and then stops.
    if (m_Guests.isEmpty()) m_AutoTimer.stop();
    if (!watched() && m_Worker) m_IdleTimer.start(kIdleStopMs);
    if (!guest) return;
    // The last device on the Internet gone: back to this network's picture
    // after the delay, if none comes back.
    applyShared();
    emit guestsChanged();
}

void SharedFeed::dropRiders()
{
    for (const int slot : std::as_const(m_Riders))
        if (m_SlotTokens.remove(slot) && m_Worker)
            m_Worker->sendControl(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("revoke")},
                                              {QStringLiteral("slot"), slot}});
    m_Riders.clear();
}

QByteArray SharedFeed::tokenFor(int slot)
{
    QByteArray& token = m_SlotTokens[slot];
    if (!token.isEmpty()) return token;
    token = feedpipe::newToken();
    // A running feed learns it now; a feed (re)launched later has it on its
    // configuration line. Never logged.
    if (m_Worker)
        m_Worker->sendControl(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("grant")},
                                          {QStringLiteral("slot"), slot},
                                          {QStringLiteral("token"), QString::fromLatin1(token)}});
    return token;
}

void SharedFeed::guestConnected(int slot)
{
    auto it = m_Wants.find(slot);
    if (it == m_Wants.end() || !m_Guests.contains(slot) || it->connected) return;
    it->connected = true;
    reconsider();
}

void SharedFeed::reset()
{
    m_SlotTokens.clear();
    m_Guests.clear();
    m_Riders.clear();
    m_Wants.clear();
    m_Resizing = false;
    m_IdleTimer.stop();
    m_RestartTimer.stop();
    m_AutoTimer.stop();
    m_LastAutoRebuild.invalidate();
    m_NetTimer.stop();
    m_Net = SharedStream::FeedNetwork();
    m_Failed = false;
    m_Failures = 0;
    stopWorker();
    emit guestsChanged();
}

bool SharedFeed::launch(bool relaunch)
{
    QJsonObject cfg;
    cfg[QStringLiteral("role")] = QStringLiteral("feed");
    cfg[QStringLiteral("backendType")] = QStringLiteral("native");
    cfg[QStringLiteral("hostUuid")] = m_Spec.hostUuid;
    cfg[QStringLiteral("appId")] = m_Spec.appId;
    // The display by its key, resolved here: the worker does not read the
    // settings file the display cards are numbered in.
    QString why;
    cfg[QStringLiteral("displayKey")] = NativeHostBackend::displayKeyForApp(m_Spec.appId, &why);
    if (!why.isEmpty())
        qWarning() << "[SharedFeed] no display for app" << m_Spec.appId << ":" << why;
    cfg[QStringLiteral("width")] = m_Spec.width;
    cfg[QStringLiteral("height")] = m_Spec.height;
    cfg[QStringLiteral("fps")] = 60;
    cfg[QStringLiteral("bitrateKbps")] = m_Spec.bitrateKbps;
    cfg[QStringLiteral("h264")] = m_Spec.h264;
    cfg[QStringLiteral("feedPipe")] = m_Pipe;
    // Each slot's own token (never logged); later ones go by grant/revoke.
    QJsonObject tokens;
    for (auto it = m_SlotTokens.cbegin(); it != m_SlotTokens.cend(); ++it)
        tokens[QString::number(it.key())] = QString::fromLatin1(it.value());
    cfg[QStringLiteral("feedTokens")] = tokens;
    cfg[QStringLiteral("nativeVideoPipeline")] = m_Spec.videoPipeline;
    cfg[QStringLiteral("nativeTuning")] = m_Spec.tuning;
    cfg[QStringLiteral("portalRestoreToken")] = m_Spec.portalToken;
    cfg[QStringLiteral("audioSource")] = m_Spec.audioSource;

    auto* worker = new StreamWorkerHost(this);
    connect(worker, &StreamWorkerHost::exited, worker, &QObject::deleteLater);
    connect(worker, &StreamWorkerHost::responseReady, this,
            [this, worker](int code, const QJsonObject& body) {
                if (worker != m_Worker) return;
                if (code == 200)
                    qInfo().noquote()
                        << "[SharedFeed] feed up:" << body.value(QStringLiteral("feed")).toString();
                else
                    qWarning() << "[SharedFeed] the feed did not start (" << code
                               << "):" << body.value(QStringLiteral("error")).toString();
            });
    connect(worker, &StreamWorkerHost::ended, this, [this, worker]() { onEnded(worker); });
    // A relaunch runs exactly as the feed its guests are waiting for did: the
    // pipe answers to that user only.
    const bool started = relaunch ? worker->startAs(cfg, m_Launch) : worker->start(cfg);
    if (!started) {
        qWarning() << "[SharedFeed] the feed's worker could not be started";
        worker->deleteLater();
        return false;
    }
    m_Worker = worker;
    m_Launch = worker->launch();
    m_RunningFor.start();
    // The network this feed runs for, which a rebuild is weighed against.
    m_LiveInternet = m_Spec.shared && !m_Spec.lan;
    qInfo() << "[SharedFeed]" << (relaunch ? "relaunched" : "launched") << "the feed of app"
            << m_Spec.appId << "at" << m_Spec.width << "x" << m_Spec.height
            << (m_Spec.h264 ? "H.264" : "HEVC") << m_Spec.bitrateKbps << "kbps on" << m_Pipe;
    return true;
}

void SharedFeed::resize(int height)
{
    if (height < 0) return;
    // The shared stream's size is the server's (applyShared), nobody's pick.
    if (m_Spec.shared) return;
    if (height == 0) {
        // Auto: the feed goes where its connected guests' screens want it.
        if (m_Spec.autoHeight) return;
        m_Spec.autoHeight = true;
        reconsider(true);
        return;
    }
    if (height == m_Spec.height && !m_Spec.autoHeight) return;
    // A rung of the owner's beats Auto, whatever the guests' screens (G3).
    m_Spec.autoHeight = false;
    m_AutoTimer.stop();
    // The same shape, and the rate the guest profile gives a rung (main.cpp:
    // the standard estimate for the height, halved).
    const int was = m_Spec.height;
    m_Spec.height = height;
    m_Spec.width = static_cast<int>(height * m_Spec.aspectRatio + 0.5) & ~1;
    m_Spec.bitrateKbps = qMax(
        1000, qRound(20000.0 * (static_cast<double>(height) * height) / (1080.0 * 1080.0)) / 2);
    if (height == was) {
        // Back from Auto at the same height: only the rate changes, and it
        // is not worth a cut for the guests watching; the next launch takes it.
        return;
    }
    qInfo() << "[SharedFeed] the owner picked" << height << "p";
    rebuild("the owner's pick");
}

void SharedFeed::applyShared()
{
    m_NetTimer.stop();
    if (!m_Spec.shared || m_Failed) return;
    // Internet as soon as one device of the feed is there; this network's
    // again kBackToLanMs after the last one left, none back meanwhile.
    bool internetNow = false;
    for (const int slot : m_Guests)
        if (!m_Wants.value(slot).lan) internetNow = true;
    const qint64 now = m_Clock.elapsed();
    const bool internet = m_Net.observe(internetNow, now);

    const SharedStream::FeedPicture p =
        SharedStream::feedPicture(m_Spec.base, internet, m_Spec.aspectRatio);
    const int kbps = SharedStream::bitrateKbps(
        mw::guestprofile::autoBitrateKbps(p.height, m_Spec.aspectRatio, !internet),
        SharedStream::fixedKbps(m_Spec.base));
    if (p.height != m_Spec.height || p.width != m_Spec.width || kbps != m_Spec.bitrateKbps ||
        internet == m_Spec.lan) {
        m_Spec.height = p.height;
        m_Spec.width = p.width;
        m_Spec.bitrateKbps = kbps;
        m_Spec.lan = !internet;
        // The app's state only: never which device, nor where it is.
        qInfo() << "[SharedFeed] shared stream:" << p.width << "x" << p.height << kbps << "kbps,"
                << (internet ? "a device on the Internet" : "every device on this network");
    }

    // A running feed follows, at most once per window: a rebuild cuts every
    // device on it. Not running yet, or a relaunch already due: that one
    // takes m_Spec. With nobody on it, the idle stop comes first.
    qint64 next = m_Net.lanAt();
    if (m_Worker && !relaunchDue() && !m_Guests.isEmpty()) {
        if (m_Net.rebuildNow(internet, m_LiveInternet, now)) {
            rebuild("the shared stream's network");
        } else if (m_Net.retryAt() >= 0) {
            qInfo() << "[SharedFeed] shared stream: rebuilt at most once per"
                    << SharedStream::kRestartWindowMs / 1000 << "s — in"
                    << (m_Net.retryAt() - now) / 1000 << "s";
            next = next < 0 ? m_Net.retryAt() : qMin(next, m_Net.retryAt());
        }
    }
    if (next >= 0) m_NetTimer.start(static_cast<int>(qMax<qint64>(0, next - now)));
}

void SharedFeed::reconsider(bool ownerPick)
{
    m_AutoTimer.stop();
    if (m_Spec.shared) return;
    if (!m_Spec.autoHeight || m_Failed) return;
    QList<mw::guestprofile::FeedGuest> guests;
    for (const int slot : m_Guests) {
        const Want w = m_Wants.value(slot);
        guests.append({w.height, w.lan, w.connected});
    }
    const mw::guestprofile::FeedTarget now{m_Spec.height, m_Spec.lan, 0};
    const mw::guestprofile::FeedTarget target =
        mw::guestprofile::feedAutoTarget(now, guests, m_Spec.hostScreenHeight, ownerPick);
    const int kbps =
        mw::guestprofile::autoBitrateKbps(target.height, m_Spec.aspectRatio, target.lan);
    if (target.height == m_Spec.height && target.lan == m_Spec.lan && kbps == m_Spec.bitrateKbps)
        return;
    // Not running, or a relaunch already due: that one takes the new spec.
    const bool live = m_Worker && !relaunchDue();
    // One rebuild a minute at most for the whole feed (G2); the owner's own
    // pick of Auto does not wait.
    if (live && !ownerPick && m_LastAutoRebuild.isValid() &&
        m_LastAutoRebuild.elapsed() < mw::guestprofile::kFeedAutoRebuildGapMs) {
        m_AutoTimer.start(static_cast<int>(mw::guestprofile::kFeedAutoRebuildGapMs -
                                           m_LastAutoRebuild.elapsed()));
        return;
    }
    m_Spec.height = target.height;
    m_Spec.width = static_cast<int>(target.height * m_Spec.aspectRatio + 0.5) & ~1;
    m_Spec.lan = target.lan;
    m_Spec.bitrateKbps = kbps;
    // The height and how many guests decided it, nothing about them (G3).
    qInfo() << "[SharedFeed] Auto:" << target.height << "lines for" << target.counted << "guest(s)";
    if (!live) return;
    m_LastAutoRebuild.start();
    rebuild("Auto");
}

void SharedFeed::rebuild(const char* why)
{
    // Not running, or a death's relaunch already due: that one takes the new
    // spec. A feed nobody watches stops; the next guest starts it anew.
    if (!m_Worker) return;
    if (!watched()) {
        stopWorker();
        return;
    }
    qInfo() << "[SharedFeed]" << why << "— the feed is rebuilt at" << m_Spec.width << "x"
            << m_Spec.height << "under the same pipe, its" << m_Guests.size() << "guest(s) follow";
    StreamWorkerHost* worker = m_Worker.data();
    m_Worker.clear();
    m_IdleTimer.stop();
    // Its end is asked for: not a death to count.
    disconnect(worker, &StreamWorkerHost::ended, this, nullptr);
    m_Resizing = true;
    // The pipe is the old worker's name until it is gone.
    connect(worker, &StreamWorkerHost::exited, this, [this]() {
        m_Resizing = false;
        if (!m_Worker && watched() && !m_Failed) launch(true);
    });
    worker->requestQuit();
}

void SharedFeed::retireForCodec(const QString& codec)
{
    StreamWorkerHost* worker = m_Worker.data();
    m_Worker.clear();
    m_IdleTimer.stop();
    m_RestartTimer.stop();
    // Its guests leave it; they come back to the new feed, one by one. Its
    // riders' streams end with it: those pages come back on encoders of
    // their own, and the owner's switch tries the feed again later.
    m_Guests.clear();
    dropRiders();
    emit guestsChanged();
    if (!worker) return;
    // Its end is asked for: not a death to count.
    disconnect(worker, &StreamWorkerHost::ended, this, nullptr);
    worker->sendControl(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("codec")},
                                    {QStringLiteral("codec"), codec}});
    // It ends itself once its guests have read the news; one that does not
    // is ended.
    QPointer<StreamWorkerHost> guard(worker);
    QTimer::singleShot(3000, this, [guard]() {
        if (guard) guard->requestQuit();
    });
}

void SharedFeed::stopWorker()
{
    m_IdleTimer.stop();
    m_RestartTimer.stop();
    // A rebuild waiting for its minute dies with the feed.
    m_AutoTimer.stop();
    StreamWorkerHost* worker = m_Worker.data();
    m_Worker.clear();
    if (!worker) return;
    // Its end is the one asked for: not a death to count.
    disconnect(worker, &StreamWorkerHost::ended, this, nullptr);
    worker->requestQuit();
}

void SharedFeed::onEnded(StreamWorkerHost* worker)
{
    if (worker != m_Worker) return;
    m_Worker.clear();
    if (!watched()) return;
    // A feed that ran a good while before it died starts the count again: it
    // is a crash, not a feed that cannot run.
    if (m_RunningFor.isValid() && m_RunningFor.elapsed() >= kHealthyMs) m_Failures = 0;
    ++m_Failures;
    if (m_Failures >= kMaxFailures) {
        m_Failed = true;
        qWarning() << "[SharedFeed] the feed died" << m_Failures
                   << "times running — its guests rejoin on encoders of their own";
        const QSet<int> guestSlots = m_Guests;
        m_Guests.clear();
        dropRiders();
        emit failedForGood(guestSlots);
        emit guestsChanged();
        return;
    }
    const int delayMs = 250 << (m_Failures - 1);
    qWarning() << "[SharedFeed] the feed died (" << m_Failures << "of" << kMaxFailures
               << ") — relaunched in" << delayMs << "ms under the same pipe";
    m_RestartTimer.start(delayMs);
}
