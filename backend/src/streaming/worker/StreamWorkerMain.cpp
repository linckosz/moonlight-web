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

#include "StreamWorkerMain.h"

#include "../Session.h"
#include "../../common/LoopbackKey.h"
#include "../IceMuxClient.h"
#include "../MuxRefuse.h"
#include "../InputActivity.h"
#include "../InputMessageCodec.h"
#include "../InputPolicyConfig.h"
#include "../TakeoverNotice.h"
#include "../../server/AppSettings.h"
#include "../../server/OwnerFeed.h"
#include "mw/native/FeedArbiter.h"
#include "mw/native/NativeHost.h"
#include "CoopSessionResolver.h"
#include "RelayGraphWatch.h"
#include "../../backend/streambackend/StreamBackendRegistry.h"
#include "../../backend/streambackend/StreamBackendSetup.h"
#include "../DataChannelRelay.h"
#include "../FeedPublisher.h"
#include "../FeedInfo.h"
#include "../FeedInputReplay.h"
#include "../FeedSubscriberCount.h"
#include "../FeedSunshine.h"
#include "../MoonlightShim.h"
#include "../StreamConfig.h"
#include "Limelight.h"
#include "../FrameSender.h"
#include "../NativeMediaEngine.h"
#include "../../backend/streambackend/NativeHostBackend.h"
#include "../MediaTrackRelay.h"
#include "../MicUplink.h"
#include "../StreamPath.h"
#include "../StreamRelay.h"
#include "../SignalingServer.h"
#include "../IMediaEngine.h"
#include "../ConsoleSession.h"
#include "../HidParkingTransfer.h"
#include "../PacketMarking.h"
#include "../WorkerService.h"
#include "../../backend/NvComputer.h"
#include "../../backend/NvHTTP.h"
#include "../../backend/IdentityManager.h"
#include "../../common/Types.h"
#include "../../common/RunFlags.h"

#include <atomic>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QElapsedTimer>
#include <QPointer>
#include <QRandomGenerator>
#include <QTimer>
#include <QDebug>

#include <rtc/global.hpp>

#include <chrono>
#include <functional>
#include <future>
#include <mutex>
#include <cstdio>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

#if defined(__linux__)
#include <cerrno>
#include <unistd.h>
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h> // SetPriorityClass: a guest's worker yields to the owner
#endif

namespace {

/// A TV on plain HTTP (issue #42): set from the config, read by the stdin
/// pump, which refuses a policy change for such a stream.
std::atomic<bool> g_PlainHttp{false};

/// Who this stream's microphone would come from (MicUplink::senderRefusal):
/// set once from the config, before the stdin pump starts, then only read.
MicSender g_MicSender = MicSender::Owner;

/// A guest's worker on the guests' shared feed: it forwards the feed's frames
/// to one browser, and on a host that cannot carry everything it waits for the
/// owner's stream, as the feed itself does (StreamPriority's Feed role; 25-35 %
/// of an N95's CPU with one guest, 21/11/2026): the BELOW_NORMAL CPU class,
/// and no MMCSS on its senders. MW_FEED_PRIORITY=same keeps the owner's
/// standing, for a bench's before. Only this worker's process: a guest's
/// stream always runs in a worker of its own.
void yieldGuestWorkerToOwner()
{
    if (qEnvironmentVariable("MW_FEED_PRIORITY")
            .compare(QLatin1String("same"), Qt::CaseInsensitive) == 0) {
        qInfo() << "[StreamWorker] MW_FEED_PRIORITY=same — the guest's worker keeps the owner's "
                   "standing";
        return;
    }
    FrameSender::setYieldsToOwner(true);
#ifdef _WIN32
    if (::SetPriorityClass(::GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS))
        qInfo() << "[StreamWorker] guest's worker: CPU priority class BELOW_NORMAL, senders "
                   "without MMCSS (it yields to the owner)";
    else
        qInfo() << "[StreamWorker] guest's worker: CPU priority class BELOW_NORMAL refused (error"
                << ::GetLastError() << ") — senders without MMCSS";
#else
    qInfo() << "[StreamWorker] guest's worker: senders without MMCSS (it yields to the owner)";
#endif
}

/// Write one protocol event line on stdout (the only stdout writer in worker
/// mode — all logging goes to the log file / stderr).
void emitEvent(const QJsonObject& event)
{
    const QByteArray line = QJsonDocument(event).toJson(QJsonDocument::Compact) + "\n";
    std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stdout);
    std::fflush(stdout);
}

/// One line from the server on stdin, without its newline; false at the end.
///
/// Not std::getline on std::cin under Linux: the glibc of Ubuntu 24.04 (2.39)
/// takes every stdio stream's lock in exit() to flush it — 22.04's (2.35) did
/// not — and std::cin reads through stdin's FILE, whose lock it holds for as
/// long as a read blocks, which the command pump's does until the server writes
/// again. Each worker's last return then hung in exit() until the server killed
/// it: exit code 9 at the end of every stream. read(2) on the descriptor holds
/// no lock. Called from one thread at a time: the config line, then the pump.
bool readServerLine(std::string& line)
{
#if defined(__linux__)
    static std::string pending;
    for (;;) {
        const size_t end = pending.find('\n');
        if (end != std::string::npos) {
            line.assign(pending, 0, end);
            pending.erase(0, end + 1);
            return true;
        }
        char buffer[4096];
        const ssize_t got = ::read(STDIN_FILENO, buffer, sizeof buffer);
        if (got > 0) {
            pending.append(buffer, static_cast<size_t>(got));
            continue;
        }
        if (got < 0 && errno == EINTR) continue;
        // The end, or a broken pipe: what came before it is still a line.
        if (pending.empty()) return false;
        line.swap(pending);
        pending.clear();
        return true;
    }
#else
    return static_cast<bool>(std::getline(std::cin, line));
#endif
}

/// Holds the live relay graph pointers so stdin commands and the end-of-session
/// path can tear the graph down the same way main.cpp's /quit route does.
struct WorkerState
{
    QPointer<StreamSession> session;
    QPointer<DataChannelRelay> relay;
    QPointer<MediaTrackRelay> mediaRelay;
    QPointer<StreamRelay> streamRelay;
    bool endedEmitted = false;
    bool exiting = false;
};

WorkerState* g_State = nullptr;

/// Swap the input policy under a running stream.
///
/// It goes to the RELAY, never to the session. StreamSession is ephemeral by
/// design — it hands the graph over and deletes itself the moment the
/// connection is up ("StreamSession is ephemeral — relay lives on") — so the
/// QPointer this file keeps to it is null for the entire life of every stream.
/// Dispatching through it meant the owner's demotion reached nothing at all:
/// a guest moved from full control to gamer kept their keyboard and mouse, and
/// the board said otherwise. The relay is what outlives the launch, what every
/// inbound message is checked against, and what owns the shim.
void applyPolicyToLiveGraph(const InputMsg::Policy& policy)
{
    if (!g_State) return;

    // The policy is read on the relay thread on every inbound message, so it is
    // written there too: a plain setter from the stdin pump would be a data race
    // on the hot path. StreamRelay is not a RelayBase (the legacy WSS path
    // predates it) but carries the same two accessors, so one templated lambda
    // covers all three.
    //
    // A level that no longer lets this viewer send a microphone (a device that
    // joined, moved to watching only) takes this stream's away in the same
    // step: its device closes, what the page sends after is dropped unread,
    // and the page is told. Moving the level back up gives none back to this
    // stream: the next one asks again.
    const std::string micWhy = MicUplink::senderRefusal(g_MicSender, policy.gamepad,
                                                        policy.keyboardMouse, policy.plainHttp);
    auto push = [policy, micWhy](auto* relay) {
        if (!relay) return;
        QMetaObject::invokeMethod(
            relay,
            [relay, policy, micWhy]() {
                relay->setInputPolicy(policy);
                if (!micWhy.empty()) relay->revokeMic(micWhy);
                IMediaEngine* engine = relay->mediaEngine();
                if (!engine) return;
                engine->setWakeNudgeAllowed(policy.keyboardMouse);
                // Release everything, then let the client's next heartbeat put
                // back whatever it still holds *and* is still allowed to hold.
                // Anything else leaves a key down on the host that nobody can
                // lift: the guest can no longer send the key-up, and the owner
                // never pressed it.
                engine->releaseHeldInputs(true);
            },
            Qt::QueuedConnection);
    };
    push(g_State->relay.data());
    push(g_State->mediaRelay.data());
    push(g_State->streamRelay.data());
}

/// The server's order to the owner's page (server/OwnerFeed.h): watch the
/// app's shared feed, or an encoder of its own, and whether this stream ends
/// first (@p cut). Through the relay, which outlives the session (see
/// applyPolicyToLiveGraph), on its own thread.
void orderFeedModeToLiveGraph(bool feed, bool cut)
{
    if (!g_State) return;
    auto push = [feed, cut](auto* relay) {
        if (!relay) return;
        QMetaObject::invokeMethod(
            relay,
            [relay, feed, cut]() {
                if (IMediaEngine* engine = relay->mediaEngine())
                    emit engine->feedModeOrdered(feed, cut);
            },
            Qt::QueuedConnection);
    };
    push(g_State->relay.data());
    push(g_State->mediaRelay.data());
    push(g_State->streamRelay.data());
}

/// Mouse Keys the native engine turned on, and what to put back — or let go —
/// sent to the server as it happens: a worker that is killed holding them
/// cannot put them back, the parent can. Straight from the engine, which lives
/// as long as the stream: the StreamSession goes once the stream is up, and
/// with it anything relayed through it (bench of 16/10: the end of every
/// stream went unsaid). Direct, from the capture thread or whichever stops the
/// engine: one line per write, under the stream's own lock.
void relayMouseKeys(IMediaEngine* engine)
{
    auto* native = qobject_cast<NativeMediaEngine*>(engine);
    if (!native) return;
    QObject::connect(
        native, &NativeMediaEngine::mouseKeysChanged, qApp,
        [](bool on, const QJsonObject& saved) {
            QJsonObject event{{QStringLiteral("event"), QStringLiteral("mouseKeys")},
                              {QStringLiteral("on"), on}};
            if (on) event.insert(QStringLiteral("saved"), saved);
            emitEvent(event);
        },
        Qt::DirectConnection);
}

/// Mirror of the /quit teardown in main.cpp: stop the shim FIRST (so moonlight
/// stops calling back into a relay about to be destroyed), then stop + delete
/// the relay. Exits the process once the relay graphs are gone, 3 s after this
/// began at the latest (RelayGraphWatch).
/// @p endDetail: what a session-ended notice says beyond itself (TakeoverNotice).
void teardownAndExit(int notify /*0=none, 1=takenOver, 2=revoked, 3=sessionEnded*/,
                     const QJsonObject& endDetail = QJsonObject())
{
    if (!g_State || g_State->exiting) return;
    g_State->exiting = true;
    QElapsedTimer since;
    since.start();

    QJsonObject hold;
    RelayGraphWatch graph;

    // Ended on its own because the browser's link went: the server keeps the
    // stream for its page a while (StreamEnds::State::Dropped). Never when the
    // server asked for this end.
    const bool linkLost =
        notify == 0 && ((g_State->relay && g_State->relay->linkLost()) ||
                        (g_State->mediaRelay && g_State->mediaRelay->linkLost()) ||
                        (g_State->streamRelay && g_State->streamRelay->linkLost()));

    if (g_State->relay) {
        DataChannelRelay* r = g_State->relay;
        g_State->relay = nullptr;
        if (notify == 1 && r->isConnected()) r->notifyClientTakenOver();
        if (notify == 2) r->notifyClientRevoked();
        if (notify == 3) r->notifyClientSessionEnded(endDetail);
        QObject::disconnect(r, &DataChannelRelay::sessionEnded, nullptr, nullptr);
        graph.watch(r, r->mediaEngine());
        if (r->mediaEngine()) {
            r->mediaEngine()->stopConnection();
            hold = r->mediaEngine()->captureHoldReport();
        }
        r->stop();
        r->deleteLater();
    }
    if (g_State->mediaRelay) {
        MediaTrackRelay* r = g_State->mediaRelay;
        g_State->mediaRelay = nullptr;
        if (notify == 1 && r->isConnected()) r->notifyClientTakenOver();
        if (notify == 2) r->notifyClientRevoked();
        if (notify == 3) r->notifyClientSessionEnded(endDetail);
        QObject::disconnect(r, &MediaTrackRelay::sessionEnded, nullptr, nullptr);
        graph.watch(r, r->mediaEngine());
        if (r->mediaEngine()) {
            r->mediaEngine()->stopConnection();
            hold = r->mediaEngine()->captureHoldReport();
        }
        r->stop();
        r->deleteLater();
    }
    if (g_State->streamRelay) {
        StreamRelay* r = g_State->streamRelay;
        g_State->streamRelay = nullptr;
        if (notify == 1 && r->isClientConnected()) r->notifyClientTakenOver();
        if (notify == 2) r->notifyClientRevoked();
        if (notify == 3) r->notifyClientSessionEnded(endDetail);
        QObject::disconnect(r, &StreamRelay::sessionEnded, nullptr, nullptr);
        graph.watch(r, r->mediaEngine());
        if (r->mediaEngine()) {
            r->mediaEngine()->stopConnection();
            hold = r->mediaEngine()->captureHoldReport();
        }
        r->stop();
        r->deleteLater();
    }

    // The wheels the engine left at rest (stopConnection parks them) go to the
    // server, which keeps them for the next stream: a game left running keeps
    // its wheel and the force feedback it set up (HidParkingTransfer). At once,
    // before "ended": a stream started again within the grace below would
    // otherwise find nothing kept and make a second wheel beside the game's
    // (bench of 11/10: ACC running, the next stream's picture froze). The pid
    // was checked when the pipes were, and is checked again: the server may
    // be gone, and its pid someone else's.
    const auto shipKept = []() {
        const quint32 serverPid = ConsoleSession::workerServerPid();
        if (!serverPid ||
            !ConsoleSession::isThisExecutable(ConsoleSession::processImage(serverPid)))
            return;
        const QJsonObject parked = HidParkingTransfer::shipToServer(serverPid);
        if (!parked.isEmpty()) emitEvent(parked);
    };
    shipKept();

    // The capture's word on the display it held (CaptureHold.h), for the
    // server's `vddmatch`: the parent alone keeps a settings file. Before
    // "ended", which the server tears the slot down on.
    if (!hold.isEmpty()) {
        hold.insert(QStringLiteral("event"), QStringLiteral("captureHold"));
        emitEvent(hold);
    }

    if (!g_State->endedEmitted) {
        g_State->endedEmitted = true;
        QJsonObject endedEvent{{QStringLiteral("event"), QStringLiteral("ended")}};
        if (linkLost) endedEvent.insert(QStringLiteral("linkLost"), true);
        emitEvent(endedEvent);
    }

    // The relay graph tears down asynchronously on its own thread
    // (LiStopConnection can take a while): the process exits once all of it is
    // gone, engines included, and 3 s after this began at the latest, inside
    // the server's 5 s. Whatever an engine parked on its way down meanwhile
    // goes too.
    const bool watched = !graph.empty();
    if (watched) {
        // And libdatachannel's end of it: a PeerConnection the relay let go of
        // finishes closing on libdatachannel's threads (the SCTP shutdown that
        // carries an exit notice's last retransmission, DTLS). Cleanup() drops
        // the library's own hold: its future is ready once the last connection
        // and transport are gone and its threads joined.
        auto rtcDown = std::make_shared<std::shared_future<void>>(rtc::Cleanup());
        graph.until("libdatachannel", [rtcDown]() {
            return rtcDown->wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        });
    }
    graph.whenGone(qApp, since, RelayGraphWatch::kBoundMs,
                   [shipKept, watched](bool inTime, qint64 elapsedMs, const QString& left) {
                       if (!inTime)
                           qWarning().noquote()
                               << "[StreamWorker] Relay graph still not down after" << elapsedMs
                               << "ms (left:" << left << ") — exiting anyway";
                       else if (watched)
                           qInfo() << "[StreamWorker] Relay graph down in" << elapsedMs
                                   << "ms — exiting";
                       shipKept();
                       QCoreApplication::quit();
                   });
}

/// The host a worker streams from, rebuilt from its config line.
struct WorkerHost
{
    NvComputer* host = nullptr;
    NvHTTP* http = nullptr;
    std::shared_ptr<IStreamBackend> backend;
};

WorkerHost buildWorkerHost(const QJsonObject& cfg, QObject* parent)
{
    // ── Reconstruct the minimal host the session needs ───────────────────────
    // Only the fields StreamSession/NvHTTP actually read; the parent snapshots
    // them from its live NvComputer. Pairing certs come from the shared
    // IdentityManager storage (same per-user data dir as the parent).
    auto* host = new NvComputer();
    host->pairState = NvComputer::PS_PAIRED;
    host->activeAddress = NvAddress(cfg["hostAddress"].toString(),
                                    static_cast<quint16>(cfg["hostPort"].toInt(MW_HTTP_PORT)));
    host->activeHttpsPort = static_cast<quint16>(cfg["hostHttpsPort"].toInt());
    host->name = cfg["hostName"].toString();
    host->uuid = cfg["hostUuid"].toString();
    host->appVersion = cfg["appVersion"].toString();
    host->gfeVersion = cfg["gfeVersion"].toString();
    host->serverCodecModeSupport = cfg["serverCodecModeSupport"].toInt();
    // The parent's verdict on the host's OS: it holds the probe results and the
    // address list this is worked out from, and we hold none of them. Absent or
    // "unknown" leaves the scroll path on its safe default (see HostOsProbe.h).
    host->declaredOs = HostOsProbe::fromString(cfg["hostOs"].toString());
    // Without these a backend's readiness check rejects the host as unpaired.
    host->pairState = NvComputer::pairStateFromString(cfg["hostPairState"].toString());
    host->serverCertPem = cfg["hostServerCert"].toString().toUtf8();

    auto* nam = new QNetworkAccessManager(parent);
    auto* http = new NvHTTP(nam, parent);

    // This process has no ComputerManager, so it registers the providers itself
    // with a lookup that only ever knows the one host it was handed, and no
    // pairing commit — a worker has no host list to write back to.
    StreamBackendSetup::registerAll(http, nam, [host](const QString&) { return host; }, {});

    QJsonObject backendConfig;
    backendConfig[QStringLiteral("hostUuid")] = host->uuid;
    backendConfig[QStringLiteral("apiUrl")] = cfg["backendApiUrl"].toString();
    backendConfig[QStringLiteral("apiToken")] = cfg["backendApiToken"].toString();
    // What a MultiSeat seat needs to pair itself: its Apollo web UI is the only
    // way a PIN reaches it, and the control API cannot pair on our behalf.
    backendConfig[QStringLiteral("pairUser")] = cfg["backendPairUser"].toString();
    backendConfig[QStringLiteral("pairPassword")] = cfg["backendPairPassword"].toString();

    QString backendType = cfg["backendType"].toString();
    if (backendType.isEmpty()) backendType = QStringLiteral("gamestream");
    std::shared_ptr<IStreamBackend> backend(
        StreamBackendRegistry::instance().create(backendType, backendConfig).release());
    return {host, http, std::move(backend)};
}

/// A shared feed's pipe, with the slots on it as it starts, each with its own
/// token; later ones come and go on stdin (readFeedCommands). Null once the
/// server has been told why it could not be opened. The devices on the pipe
/// are counted in @p tally, and the server told of a change at most every
/// feedcount::kReportGapMs: never once the feed is finishing (Tally::stop).
FeedPublisher* openFeedPipe(const QJsonObject& cfg, const std::shared_ptr<feedcount::Tally>& tally)
{
    auto* publisher = new FeedPublisher(cfg["feedPipe"].toString(), qApp);
    auto* report = new QTimer(qApp);
    report->setSingleShot(true);
    QObject::connect(report, &QTimer::timeout, qApp, [tally]() {
        if (const std::optional<int> count = tally->due()) emitEvent(feedcount::reportLine(*count));
    });
    const auto changed = [report]() {
        if (!report->isActive()) report->start(feedcount::kReportGapMs);
    };
    QObject::connect(publisher, &FeedPublisher::subscriberJoined, qApp, [tally, changed](int, int) {
        tally->joined();
        changed();
    });
    QObject::connect(publisher, &FeedPublisher::subscriberLeft, qApp, [tally, changed](int, int) {
        tally->left();
        changed();
    });
    // Never logged.
    // A slot's token is a string (it sends no input up the pipe), or
    // {token, rights, plainHttp} with what it may send (FeedPublisher::
    // readGrant). The rights come from the server alone: never from what a
    // subscriber says.
    const QJsonObject tokens = cfg["feedTokens"].toObject();
    for (auto it = tokens.begin(); it != tokens.end(); ++it) {
        bool ok = false;
        const int slot = it.key().toInt(&ok);
        if (!ok) continue;
        QByteArray token;
        mw::native::feed::Rights rights = mw::native::feed::Rights::Watch;
        bool plainHttp = false;
        bool plainKnown = false;
        if (!FeedPublisher::readGrant(it.value(), &token, &rights, &plainHttp, &plainKnown)) {
            qWarning() << "[StreamWorker] feed: slot" << slot << "refused: incomplete grant";
            continue;
        }
        publisher->grant(slot, token, rights,
                         plainKnown ? std::optional<bool>(plainHttp) : std::nullopt);
    }
    QString why;
    if (!publisher->start(&why)) {
        emitEvent({{QStringLiteral("event"), QStringLiteral("response")},
                   {QStringLiteral("code"), 500},
                   {QStringLiteral("body"),
                    QJsonObject{{QStringLiteral("error"), QStringLiteral("feed pipe: ") + why}}}});
        return nullptr;
    }
    return publisher;
}

/// The server's commands to a shared feed, on stdin, on a thread of its own:
/// quit, the slots' tokens and rights, a codec change. EOF ends the feed:
/// never one without a supervisor.
void readFeedCommands(FeedPublisher* publisher, std::function<void()> finish)
{
    std::thread stdinThread([finish, publisher]() {
        std::string line;
        while (readServerLine(line)) {
            const QJsonObject msg =
                QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
            const QString cmd = msg["cmd"].toString();
            if (cmd == QLatin1String("quit") || cmd == QLatin1String("sessionEnded")) {
                QMetaObject::invokeMethod(qApp, finish, Qt::QueuedConnection);
            } else if (cmd == QLatin1String("grant") || cmd == QLatin1String("revoke")) {
                // A slot joins with its own token, or leaves with it (and its
                // subscriber is closed). The line is never logged: it carries
                // the token.
                const int slot = msg["slot"].toInt(-1);
                const bool grant = cmd == QLatin1String("grant");
                QByteArray token;
                mw::native::feed::Rights rights = mw::native::feed::Rights::Watch;
                bool plainHttp = false;
                bool plainKnown = false;
                if (grant &&
                    !FeedPublisher::readGrant(msg, &token, &rights, &plainHttp, &plainKnown)) {
                    qWarning() << "[StreamWorker] feed: slot" << slot
                               << "refused: incomplete grant";
                    continue;
                }
                const std::optional<bool> plain =
                    plainKnown ? std::optional<bool>(plainHttp) : std::nullopt;
                QMetaObject::invokeMethod(
                    qApp,
                    [publisher, slot, token, grant, rights, plain]() {
                        if (grant)
                            publisher->grant(slot, token, rights, plain);
                        else
                            publisher->revoke(slot);
                    },
                    Qt::QueuedConnection);
            } else if (cmd == QLatin1String("rights")) {
                // What a slot's subscriber may send from now on (its level
                // on the share board changed).
                const int slot = msg["slot"].toInt(-1);
                const mw::native::feed::Rights rights =
                    FeedPublisher::rightsOf(msg["rights"].toString());
                QMetaObject::invokeMethod(
                    qApp, [publisher, slot, rights]() { publisher->setRights(slot, rights); },
                    Qt::QueuedConnection);
            } else if (cmd == QLatin1String("codec")) {
                // A guest arrived whose browser decodes no HEVC: the feed goes
                // H.264 for everyone, from a new worker. This one's guests are
                // told, and their pages come back the way a codec fallback
                // does; the pipe closes a moment after, once they have read it.
                const QString codec = msg["codec"].toString();
                QMetaObject::invokeMethod(
                    qApp,
                    [publisher, codec, finish]() {
                        publisher->publishControl(
                            QJsonObject{{QStringLiteral("type"), QStringLiteral("codec")},
                                        {QStringLiteral("codec"), codec}});
                        QTimer::singleShot(1000, qApp, finish);
                    },
                    Qt::QueuedConnection);
            }
        }
        // EOF: the server is gone — never encode without a supervisor.
        QMetaObject::invokeMethod(qApp, finish, Qt::QueuedConnection);
    });
    stdinThread.detach();
}

/// The feed's inputs as MoonlightShim's calls, on the session that is up:
/// none while there is none (between two sessions, or once the feed ends).
class ShimInputSink : public FeedInputReplay::Sink
{
public:
    void setShim(MoonlightShim* shim)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Shim = shim;
    }

    void key(short keyCode, bool down, char modifiers, char flags, bool hold) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim) m_Shim->sendKeyEvent(keyCode, down, modifiers, flags, hold);
    }
    void mouseMove(short dx, short dy) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim) m_Shim->sendMouseMove(dx, dy);
    }
    void mousePosition(short x, short y, short refW, short refH) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim) m_Shim->sendMousePosition(x, y, refW, refH);
    }
    void mouseButton(bool down, int button, bool hold) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim) m_Shim->sendMouseButton(down, button, hold);
    }
    void scroll(short amount) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim) m_Shim->sendMouseScroll(amount);
    }
    void hscroll(short amount) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim) m_Shim->sendMouseHScroll(amount);
    }
    void text(const QString& text) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim) m_Shim->sendUtf8Text(text);
    }
    void pen(const PenEvent& event) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim && m_Shim->supportsPen()) m_Shim->sendPen(event);
    }
    void lockKeys(bool numLock, bool capsLock, bool scrollLock) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim) m_Shim->syncLockKeys(numLock, capsLock, scrollLock);
    }
    // The feed's session runs at offset 0: the numbers are the feed's own.
    void padArrival(int number, uint16_t mask, uint8_t type, bool rumble) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim) m_Shim->sendControllerArrival(static_cast<uint8_t>(number), mask, type, rumble);
    }
    void padState(int number, uint16_t mask, uint32_t buttons, uint8_t leftTrigger,
                  uint8_t rightTrigger, int16_t leftStickX, int16_t leftStickY, int16_t rightStickX,
                  int16_t rightStickY) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim)
            m_Shim->sendControllerState(static_cast<short>(number), static_cast<short>(mask),
                                        static_cast<int>(buttons), leftTrigger, rightTrigger,
                                        leftStickX, leftStickY, rightStickX, rightStickY);
    }
    void padRemoval(int number, uint16_t mask) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Shim) m_Shim->sendControllerRemoval(static_cast<uint8_t>(number), mask);
    }

private:
    std::mutex m_Mutex;
    MoonlightShim* m_Shim = nullptr;
};

/// The shared feed on a GameStream host (Sunshine, Apollo, Wolf): one session
/// on the host, under the feed's own client id, whose pictures and sound go
/// to every subscriber of the pipe, as the host sends them (no transcoding).
/// The host is not this machine, so the subscribers' inputs come up the pipe
/// and are played here, in this session, within the rights the server gave
/// each (FeedInputReplay).
///
/// The app, its size and rate, and the feed's client id come from the
/// server's config line alone. The feed starts or joins that app and never
/// ends it: the app is the owner's (FeedHostLauncher has no quit). The pairing
/// identity is read where every worker reads it (buildWorkerHost); nothing of
/// it is on the command line, in the environment, or in the log.
///
/// The feed's session drops: the inputs held in it are forgotten, and one
/// more session is opened under the same pipe; past that the feed ends, and
/// the server decides. The feed ends: what anyone holds is let go of on the
/// host, then the connection closes.
int runSunshineFeed(const QJsonObject& cfg)
{
    const int appId = cfg["appId"].toInt();
    const QString feedId = cfg["feedUniqueId"].toString();
    if (appId <= 0 || feedId.isEmpty()) {
        qWarning() << "[StreamWorker] feed: no app or no client id in the config";
        emitEvent({{QStringLiteral("event"), QStringLiteral("response")},
                   {QStringLiteral("code"), 400},
                   {QStringLiteral("body"),
                    QJsonObject{{QStringLiteral("error"), QStringLiteral("bad feed config")}}}});
        return 1;
    }

    const WorkerHost workerHost = buildWorkerHost(cfg, qApp);
    if (!workerHost.backend) {
        emitEvent({{QStringLiteral("event"), QStringLiteral("response")},
                   {QStringLiteral("code"), 500},
                   {QStringLiteral("body"),
                    QJsonObject{{QStringLiteral("error"), QStringLiteral("no stream backend")}}}});
        return 1;
    }
    auto launcher =
        std::make_shared<BackendFeedLauncher>(workerHost.backend, workerHost.host->uuid, feedId);

    auto tally = std::make_shared<feedcount::Tally>();
    FeedPublisher* publisher = openFeedPipe(cfg, tally);
    if (!publisher) return 1;

    auto sink = std::make_shared<ShimInputSink>();
    auto replay = std::make_shared<FeedInputReplay>(*sink);

    // The subscribers' inputs, on the pipe's thread and in their order; what
    // a subscriber that goes, is lowered, or froze held is let go of.
    feedsun::connectReplay(publisher, replay);

    // The session up, if any; this thread's alone.
    struct State
    {
        MoonlightShim* shim = nullptr;
        int sessions = 0;
        bool answered = false; ///< the server has had its response
        bool ended = false;
    };
    auto state = std::make_shared<State>();

    auto finish = [state, sink, replay, publisher, tally]() {
        if (state->ended) return;
        state->ended = true;
        // The devices it closes are not counted to the server.
        tally->stop();
        // What anyone holds, let go of on the host while the session is up;
        // then the connection closes. Never the app: it is the owner's.
        replay->releaseAll();
        sink->setShim(nullptr);
        MoonlightShim* shim = state->shim;
        QTimer::singleShot(200, qApp, [shim, publisher]() {
            if (shim) shim->stopConnection();
            publisher->stop();
            emitEvent({{QStringLiteral("event"), QStringLiteral("ended")}});
            QTimer::singleShot(500, qApp, &QCoreApplication::quit);
        });
    };

    // Keyframes the subscribers ask for, gathered and rationed, then asked of
    // the host. Their link reports are not used: the feed keeps the rate the
    // server set for everyone.
    auto arbiter = std::make_shared<mw::native::FeedArbiter>();
    auto steadyMs = []() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    };
    QObject::connect(
        publisher, &FeedPublisher::controlReceived, qApp,
        [arbiter, steadyMs](int id, const QJsonObject& msg) {
            if (msg.value(QStringLiteral("type")).toString() == QLatin1String("idr"))
                arbiter->requestKeyframe(id, steadyMs());
        },
        Qt::QueuedConnection);
    QObject::connect(publisher, &FeedPublisher::subscriberLeft, qApp,
                     [arbiter](int id, int) { arbiter->leave(id); });
    auto* arbitrate = new QTimer(qApp);
    arbitrate->setInterval(25);
    QObject::connect(arbitrate, &QTimer::timeout, qApp, [arbiter, state, steadyMs]() {
        if (arbiter->keyframeDue(steadyMs()) && state->shim) state->shim->requestIdrFrame();
    });
    arbitrate->start();

    auto fail = [state, finish](const QString& why) {
        qWarning() << "[StreamWorker] feed: no session on the host:" << why;
        if (!state->answered) {
            state->answered = true;
            emitEvent({{QStringLiteral("event"), QStringLiteral("response")},
                       {QStringLiteral("code"), 502},
                       {QStringLiteral("body"), QJsonObject{{QStringLiteral("error"), why}}}});
        }
        finish();
    };

    // One session: start or join the app, then connect.
    auto startSession = std::make_shared<std::function<void()>>();
    *startSession = [=]() {
        if (state->ended) return;
        if (state->sessions >= feedsun::kMaxSessions) {
            fail(QStringLiteral("the host's session dropped again"));
            return;
        }
        ++state->sessions;

        LaunchRequest req;
        req.appId = appId;
        req.width = cfg["width"].toInt();
        req.height = cfg["height"].toInt();
        req.fps = cfg["fps"].toInt(60);
        req.bitrateKbps = cfg["bitrateKbps"].toInt(10000);
        req.hdrEnabled = false;
        req.muteHostAudio = cfg["muteHostAudio"].toBool(false);
        req.rikey.resize(16);
        QRandomGenerator::system()->fillRange(reinterpret_cast<quint32*>(req.rikey.data()), 4);
        req.rikeyid = static_cast<int>(QRandomGenerator::system()->generate());
        req.clientUniqueId = feedId;
        req.timeoutMs = NvHTTP::LAUNCH_TIMEOUT_MS;

        auto connectShim = [=](const MediaDescriptor& media) {
            if (state->ended) return;
            if (media.type != MediaType::GameStreamRtsp) {
                fail(QStringLiteral("the host answered with no GameStream session"));
                return;
            }
            auto* shim = new MoonlightShim(qApp);
            state->shim = shim;
            MoonlightShim::InitParams p;
            p.hostAddress = media.gameStream.hostAddress;
            p.appVersion = media.gameStream.appVersion;
            p.gfeVersion = media.gameStream.gfeVersion;
            p.rtspSessionUrl = media.gameStream.rtspSessionUrl;
            p.serverCodecModeSupport = media.gameStream.serverCodecModeSupport;
            p.aesKey = media.gameStream.aesKey;
            p.rikeyid = media.gameStream.rikeyid;
            p.width = req.width;
            p.height = req.height;
            p.fps = req.fps;
            p.bitrateKbps = req.bitrateKbps;
            p.supportedVideoFormats = 0x0001; // H.264 High, every browser decodes it
            p.audioConfiguration = MAKE_AUDIO_CONFIGURATION(StreamConfig::kAudioChannels,
                                                            StreamConfig::kAudioChannelMask);
            // The host is not this machine: its locks start at their defaults.
            shim->captureHostLockState(false);

            // Pictures and sound as the host sends them, from its threads.
            QObject::connect(
                shim, &IMediaEngine::videoFrameReady, publisher,
                [shim, publisher](QByteArray data, int frameType, int frameNumber, qint64 ptsUs) {
                    // The shim counts every picture it hands out and drops
                    // deltas once 12 are unclaimed: this is the one consumer
                    // here, and publishFrame() only queues, so the picture is
                    // claimed the moment it arrives.
                    shim->videoFrameDelivered();
                    FeedPublisher::Stamps stamps;
                    stamps.frameNumber = static_cast<uint32_t>(frameNumber);
                    stamps.presentUs = ptsUs;
                    publisher->publishFrame(reinterpret_cast<const uint8_t*>(data.constData()),
                                            static_cast<size_t>(data.size()), frameType == 1,
                                            stamps);
                },
                Qt::DirectConnection);
            QObject::connect(
                shim, &IMediaEngine::audioSampleReady, publisher,
                [publisher, steadyMs](QByteArray data) {
                    // 5 ms Opus packets at 48 kHz: what a stereo session gets.
                    publisher->publishAudio(reinterpret_cast<const uint8_t*>(data.constData()),
                                            static_cast<size_t>(data.size()), 240,
                                            steadyMs() * 1000);
                },
                Qt::DirectConnection);

            // The host's rumble, to the one subscriber whose pad it is. Not
            // logged, not even counted by pad.
            QObject::connect(
                shim, &IMediaEngine::rumble, publisher,
                [replay, publisher](int number, int low, int high) {
                    int id = -1;
                    QJsonObject message;
                    if (feedsun::rumbleFor(*replay, number, low, high, &id, &message))
                        publisher->publishTo(id, message);
                },
                Qt::DirectConnection);

            QObject::connect(shim, &IMediaEngine::connectionStarted, qApp, [=]() {
                if (state->ended || state->shim != shim) return;
                sink->setShim(shim);
                // The pads already in the table, plugged into this session.
                replay->announcePads();
                // What every guest reads with feedinfo::fromJson, and what
                // tells it to send its input up the pipe.
                publisher->setInfo(feedinfo::gameStream(p.width, p.height, p.fps, VIDEO_FORMAT_H264,
                                                        shim->supportsPen()));
                qInfo() << "[StreamWorker] feed: session" << state->sessions << "up at" << p.width
                        << "x" << p.height << "@" << p.fps;
                if (state->answered) return;
                state->answered = true;
                emitEvent({{QStringLiteral("event"), QStringLiteral("response")},
                           {QStringLiteral("code"), 200},
                           {QStringLiteral("body"),
                            QJsonObject{{QStringLiteral("status"), QStringLiteral("streaming")},
                                        {QStringLiteral("feed"), QStringLiteral("gamestream")},
                                        {QStringLiteral("stream_width"), p.width},
                                        {QStringLiteral("stream_height"), p.height}}}});
            });
            // The session gone: nothing held in it is pressed again in the
            // next, and the subscribers start from nothing.
            auto lost = [=](const QString& why) {
                if (state->ended || state->shim != shim) return;
                qWarning() << "[StreamWorker] feed: the host's session ended:" << why;
                sink->setShim(nullptr);
                replay->reset();
                state->shim = nullptr;
                // Its destructor waits for the connection's last thread.
                shim->deleteLater();
                QTimer::singleShot(1000, qApp, [startSession]() { (*startSession)(); });
            };
            QObject::connect(
                shim, &IMediaEngine::connectionFailed, qApp,
                // Its text may name the host: not logged.
                [lost](const QString&) { lost(QStringLiteral("the connection failed")); },
                Qt::QueuedConnection);
            QObject::connect(
                shim, &IMediaEngine::connectionTerminated, qApp,
                [lost](int code) { lost(QStringLiteral("code %1").arg(code)); },
                Qt::QueuedConnection);
            shim->startConnection(p);
        };

        auto go = std::make_shared<std::function<void(feedsun::Verb, bool)>>();
        *go = [=](feedsun::Verb verb, bool retried) {
            BackendMediaCallback done = [=](bool ok, const BackendError& err,
                                            const MediaDescriptor& media) {
                if (ok) {
                    connectShim(media);
                    return;
                }
                feedsun::Verb next = feedsun::Verb::Refuse;
                if (err.kind == BackendError::Protocol && !retried &&
                    feedsun::otherVerb(verb, next)) {
                    (*go)(next, true);
                    return;
                }
                // Its kind only: the host's own words often carry its address.
                fail(QStringLiteral("the host refused the session (kind %1)")
                         .arg(static_cast<int>(err.kind)));
            };
            if (verb == feedsun::Verb::Launch)
                launcher->launch(req, done);
            else
                launcher->resume(req, done);
        };

        if (!launcher->knowsRunningApp()) {
            (*go)(feedsun::choose(false, false, 0, appId), false);
            return;
        }
        launcher->runningApp([=](bool ok, int running) {
            const feedsun::Verb verb = feedsun::choose(true, ok, running, appId);
            if (verb == feedsun::Verb::Refuse) {
                fail(QStringLiteral("another app runs on the host"));
                return;
            }
            (*go)(verb, false);
        });
    };

    readFeedCommands(publisher, finish);
    qInfo() << "[StreamWorker] feed: app" << appId << "— pipe" << publisher->name();
    (*startSession)();
    const int rc = qApp->exec();
    qInfo() << "[StreamWorker] feed exiting rc=" << rc;
    return rc;
}

/// The guests' shared feed (plan « flux commun des invités »): a worker with no
/// browser of its own. It captures the owner's display once, encodes it once
/// for every guest of this native host, and publishes each frame on a local
/// pipe their workers subscribe to. No session, no relay, no signaling: the
/// engine and the pipe, and the server's commands on stdin.
int runFeedWorker(const QJsonObject& cfg)
{
    // A GameStream host's feed holds a session on that host instead.
    if (cfg["backendType"].toString() != QLatin1String("native")) return runSunshineFeed(cfg);

    const int appId = cfg["appId"].toInt();
    QString why;
    const int displayId = NativeHostBackend::displayForKey(cfg["displayKey"].toString(), &why);
    if (displayId < 0) {
        qWarning() << "[StreamWorker] feed: no display for app" << appId << ":" << why;
        emitEvent({{QStringLiteral("event"), QStringLiteral("response")},
                   {QStringLiteral("code"), 404},
                   {QStringLiteral("body"), QJsonObject{{QStringLiteral("error"), why}}}});
        return 1;
    }

    auto tally = std::make_shared<feedcount::Tally>();
    FeedPublisher* publisher = openFeedPipe(cfg, tally);
    if (!publisher) return 1;

    auto* engine = new NativeMediaEngine(qApp);
    auto ended = std::make_shared<bool>(false);
    auto finish = [engine, publisher, ended, tally]() {
        if (*ended) return;
        *ended = true;
        // The devices it closes are not counted to the server.
        tally->stop();
        engine->stopConnection();
        publisher->stop();
        emitEvent({{QStringLiteral("event"), QStringLiteral("ended")}});
        QTimer::singleShot(500, qApp, &QCoreApplication::quit);
    };

    // What the guests ask of the one encoder they share, arbitrated (S6):
    // their keyframes gathered and rationed, their link reports folded into
    // the slowest one's for the feed's governor, and the host's pointer held
    // on the display only for a guest who sees it nowhere else. See FeedArbiter.
    auto arbiter = std::make_shared<mw::native::FeedArbiter>();
    auto steadyMs = []() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    };
    QObject::connect(
        publisher, &FeedPublisher::controlReceived, qApp,
        [arbiter, steadyMs](int id, const QJsonObject& msg) {
            const QString type = msg.value(QStringLiteral("type")).toString();
            if (type == QLatin1String("idr")) {
                arbiter->requestKeyframe(id, steadyMs());
            } else if (type == QLatin1String("link")) {
                mw::native::LinkFeedback fb;
                fb.owdRiseMs = msg.value(QStringLiteral("owdRiseMs")).toInt();
                fb.gaps = msg.value(QStringLiteral("gaps")).toInt();
                fb.evictions = msg.value(QStringLiteral("evictions")).toInt();
                fb.receivedFps = msg.value(QStringLiteral("fps")).toInt();
                fb.resumed = msg.value(QStringLiteral("resumed")).toBool();
                arbiter->report(id, fb, steadyMs());
            }
        },
        Qt::QueuedConnection);
    auto* arbitrate = new QTimer(qApp);
    arbitrate->setInterval(25);
    QObject::connect(arbitrate, &QTimer::timeout, qApp, [arbiter, engine, steadyMs]() {
        const int64_t now = steadyMs();
        if (arbiter->keyframeDue(now)) engine->requestIdrFrame();
        mw::native::LinkFeedback merged;
        if (arbiter->linkDue(now, merged)) engine->reportLink(merged);
    });
    arbitrate->start();
    QObject::connect(publisher, &FeedPublisher::subscriberJoined, qApp, [](int id, int slot) {
        qInfo() << "[StreamWorker] feed: guest of slot" << slot << "in (" << id << ")";
    });
    QObject::connect(publisher, &FeedPublisher::subscriberLeft, qApp, [arbiter](int id, int slot) {
        arbiter->leave(id);
        qInfo() << "[StreamWorker] feed: guest of slot" << slot << "gone (" << id
                << ") — keyframes asked" << arbiter->asked() << ", served" << arbiter->served();
    });

    QObject::connect(engine, &IMediaEngine::connectionStarted, qApp, [engine]() {
        mw::native::SessionInfo info;
        engine->sessionInfo(info);
        emitEvent({{QStringLiteral("event"), QStringLiteral("response")},
                   {QStringLiteral("code"), 200},
                   {QStringLiteral("body"),
                    QJsonObject{{QStringLiteral("status"), QStringLiteral("streaming")},
                                {QStringLiteral("feed"), engine->describeSession()},
                                {QStringLiteral("stream_width"), info.width},
                                {QStringLiteral("stream_height"), info.height},
                                {QStringLiteral("intra_refresh"), info.intraRefresh}}}});
    });
    QObject::connect(engine, &IMediaEngine::connectionFailed, qApp, [finish](const QString& err) {
        qWarning() << "[StreamWorker] feed: the engine did not start:" << err;
        emitEvent({{QStringLiteral("event"), QStringLiteral("response")},
                   {QStringLiteral("code"), 502},
                   {QStringLiteral("body"), QJsonObject{{QStringLiteral("error"), err}}}});
        finish();
    });
    QObject::connect(engine, &IMediaEngine::connectionTerminated, qApp, [finish](int) {
        qWarning() << "[StreamWorker] feed: the session ended on its own";
        finish();
    });

    // Every guest's session is carried by its own worker; this one only
    // encodes: fixed cadence, no audio, and a rate the slowest guest pulls
    // down to 60 % of the setting at most. Intra-refresh where the route the
    // machine picks for this GPU grants it, as the owner's own stream asks it
    // — never a route of its own for it: on an Arc, the D3D11 oneVPL one beside
    // the owner's D3D12 Video Encode took the owner's p99 from 7.8 to 27 ms
    // with a single guest (S9, 01/10/2026). Where it is not granted, the
    // guests' keyframes are grouped and rationed (FeedArbiter).
    NativeMediaEngine::StartParams p;
    p.displayId = displayId;
    p.width = cfg["width"].toInt();
    p.height = cfg["height"].toInt();
    p.fps = cfg["fps"].toInt(60);
    p.maxFps = p.fps;
    p.bitrateKbps = cfg["bitrateKbps"].toInt(10000);
    // The feed's rate is the server's estimate for its height, never a hand's.
    p.bitrateFollowsFrame = true;
    // A second capture and encode of the owner's display: it waits for the
    // owner's session on a host that cannot carry both (StreamPriority).
    p.yieldsToOwner = true;
    // HEVC with H.264 behind it, or H.264 alone once a guest has said it
    // decodes nothing else (VIDEO_FORMAT_* masks, as the owner's /start).
    p.clientVideoFormats = cfg["h264"].toBool() ? 0x000F : (0x0F00 | 0x000F);
    p.intraRefresh = true;
    p.governorFloorPercent = mw::native::FeedArbiter::kFloorPercent;
    p.followDisplayShape = true;
    p.viewerAdmin = false;
    // The host's sound, once for every guest of the feed (FeedPublisher::
    // publishAudio), from the source the server gives its guests. Never the
    // owner's mute: that is the owner's stream's own.
    p.muteHostAudio = false;
    p.captureAudio = true;
    p.audioSource = cfg["audioSource"].toString().toStdString();
    p.portalRestoreToken = cfg["portalRestoreToken"].toString();
    mw::native::parseVideoPipeline(cfg["nativeVideoPipeline"].toString().toStdString(),
                                   p.videoPipeline);
    p.tuningSpec = cfg["nativeTuning"].toString();
    p.feedPublisher = publisher;
    qInfo() << "[StreamWorker] feed: display" << displayId << "at" << p.width << "x" << p.height
            << "@" << p.fps << "," << p.bitrateKbps << "kbps,"
            << (cfg["h264"].toBool() ? "H.264" : "HEVC") << "— pipe" << publisher->name();

    readFeedCommands(publisher, finish);

    engine->startCapture(p);
    const int rc = qApp->exec();
    qInfo() << "[StreamWorker] feed exiting rc=" << rc;
    return rc;
}

} // namespace

int runStreamWorker(QCoreApplication& app)
{
    Q_UNUSED(app);
    qInfo() << "[StreamWorker] Worker process started, waiting for config on stdin";

    // Nothing that starts a process may run before the iceMux block below.
    // Outside Windows a worker can be started with the server's shared
    // sockets, and it keeps them from its own children only there.

    // Ctrl+Alt+Suppr: Windows takes it from a service in session 0 only, and
    // this worker runs in the console session, SYSTEM as it may be. The
    // launcher service it came from presses it on its behalf (design §31.7).
    mw::native::NativeHost::setSecureAttentionSender([](std::string& error) {
        QString why;
        if (WorkerService::requestSecureAttention(&why)) return true;
        error = "the launcher service did not press it: " + why.toStdString();
        return false;
    });

    // ── First stdin line = session config ────────────────────────────────────
    std::string configLine;
    if (!readServerLine(configLine)) {
        qWarning() << "[StreamWorker] No config on stdin — exiting";
        return 1;
    }
    const QJsonObject cfg = QJsonDocument::fromJson(QByteArray::fromStdString(configLine)).object();
    if (cfg.isEmpty()) {
        qWarning() << "[StreamWorker] Invalid config JSON — exiting";
        emitEvent({{QStringLiteral("event"), QStringLiteral("response")},
                   {QStringLiteral("code"), 500},
                   {QStringLiteral("body"),
                    QJsonObject{{QStringLiteral("error"), QStringLiteral("bad worker config")}}}});
        return 1;
    }

    // The UDP ports the server shares between its streams, when it does, and
    // before anything else of the config. A worker that was started with them
    // (outside Windows) keeps them, here, from whatever it starts: nothing
    // above started a process, and nothing below may before this. A worker
    // the server could not hand them to takes them out of the server its
    // pipes lead to (none for a plain child: it was handed them).
    // A worker that refuses what it was given goes on a socket of its own, and
    // says so once, with nothing else in the word: the server then claims the
    // slot's own router hole and answers with it (streaming/MuxRefuse.h). One
    // the server could not hand anything is told so in its config line.
    bool lateHole = cfg[QStringLiteral("iceMuxLateHole")].toBool(false);
    if (cfg.contains(QStringLiteral("iceMux"))) {
        const bool shared =
            mw::icemuxclient::configure(cfg["iceMux"].toObject(), ConsoleSession::workerServerPid(),
                                        &ConsoleSession::isThisExecutable, emitEvent,
                                        cfg[QStringLiteral("debugIceMuxRefuse")].toBool(false));
        // And which of them the router forwards, for what the stream announces.
        if (shared) {
            mw::icemuxclient::setPublic(cfg["iceMuxPublic"].toObject());
            // Or, the router sitting behind another one, which it forwards at
            // its private outside address (for a browser behind that one only)
            mw::icemuxclient::setOuterLan(cfg["iceMuxOuterLan"].toObject());
        } else {
            emitEvent({{QStringLiteral("event"), QStringLiteral("iceMux")},
                       {QStringLiteral("op"), QStringLiteral("refused")}});
            lateHole = true;
        }
    }

    // The server's --config, before the first AppSettings below: this process
    // reads the same file the server does, whichever way it was started.
    const QString settingsFile = cfg[QStringLiteral("settingsFile")].toString();
    if (!settingsFile.isEmpty()) AppSettings::setFileOverride(settingsFile);
    // The server's verbose mode, before the session builds its first
    // PeerConnection: libdatachannel reads its log level as each one starts.
    if (cfg[QStringLiteral("verbose")].toBool()) {
        mw::run::setVerboseFromCli(true);
        mw::run::applyVerboseLogging();
    }

    // Keyboard diagnostics, armed HERE and not only in main(): a keystroke is
    // handled by the relays this process builds, and main() sets the flag well
    // after `return runStreamWorker(app)` — so in worker mode, which is the
    // default, the switch was on in the one process that never sees a key.
    // Same trap, same shape as the latency flag: anything an input or capture
    // path reads has to be read again on this side of the fork.
    // From the server's config too: a SYSTEM worker's own AppSettings reads
    // SYSTEM's profile, where nobody wrote it.
    if (AppSettings().keyboardDebug() || cfg[QStringLiteral("keyboardDebug")].toBool(false)) {
        InputMsg::setDebug(true);
        InputMsg::setQuietProbe(&mw::native::NativeHost::secureDesktopHasInput);
        mw::native::NativeHost::setKeyboardDiagnostics(true);
        qInfo() << "[KBD] keyboard diagnostics on in the worker (never on the secure desktop)";
    }

    // The packets' DSCP, from the server's config for the same reason, before
    // the first peer connection reads it. Absent (an older parent) → this
    // process reads its own file and environment, as before.
    {
        PacketMarking::Handover marking;
        if (cfg.contains(QStringLiteral("packetMarking")))
            marking.marking = cfg[QStringLiteral("packetMarking")].toBool(true);
        if (cfg.contains(QStringLiteral("dscp")))
            marking.dscp = cfg[QStringLiteral("dscp")].toString().toStdString();
        PacketMarking::setHandover(std::move(marking));
    }

    // Sign-in screen mode (--signin-screen, which only the launcher service
    // writes): one stream of the console's sign-in screen, its pictures and
    // the viewer's keyboard and mouse, nothing else. The engine holds the
    // rest (platform/SignInScreen.h); what the config asks beyond that is
    // refused here or never looked at below.
    const bool signInOnly = mw::native::NativeHost::signInScreenOnly();
    if (signInOnly && (cfg[QStringLiteral("role")].toString() == QLatin1String("feed") ||
                       !cfg[QStringLiteral("feedPipe")].toString().isEmpty() ||
                       cfg[QStringLiteral("backendType")].toString() != QLatin1String("native"))) {
        qWarning() << "[StreamWorker] sign-in screen: refused a config that is not one native "
                      "stream of its own";
        emitEvent({{QStringLiteral("event"), QStringLiteral("response")},
                   {QStringLiteral("code"), 403},
                   {QStringLiteral("body"),
                    QJsonObject{{QStringLiteral("error"),
                                 QStringLiteral("the sign-in screen streams on its own")}}}});
        return 1;
    }

    // A TV on plain HTTP (issue #42): one webrtc-media stream of its own, a
    // <video> picture and its input on that stream's data channel. Anything
    // else in its config is refused here rather than half followed.
    if (cfg[QStringLiteral("plainHttp")].toBool(false)) {
        bool mediaOnly =
            cfg[QStringLiteral("role")].toString() != QLatin1String("feed") &&
            cfg[QStringLiteral("feedPipe")].toString().isEmpty() &&
            cfg[QStringLiteral("internalTransport")].toString() == QLatin1String("webrtc-media") &&
            cfg[QStringLiteral("transportMode")].toString().startsWith(
                QLatin1String("webrtc-media"));
        for (const QJsonValue& v : cfg[QStringLiteral("transportChain")].toArray())
            if (!v.toString().startsWith(QLatin1String("webrtc-media"))) mediaOnly = false;
        if (!mediaOnly) {
            qWarning() << "[StreamWorker] plain HTTP: refused a config that is not one "
                          "webrtc-media stream of its own";
            emitEvent(
                {{QStringLiteral("event"), QStringLiteral("response")},
                 {QStringLiteral("code"), 403},
                 {QStringLiteral("body"),
                  QJsonObject{{QStringLiteral("error"),
                               QStringLiteral("plain HTTP streams over webrtc-media only")}}}});
            return 1;
        }
    }

    // The guests' shared feed: an engine and a pipe, nothing a browser meets.
    if (cfg[QStringLiteral("role")].toString() == QLatin1String("feed")) return runFeedWorker(cfg);

    // The wheels the server kept from the last stream, first of all: until
    // this process answers for them, the game's force feedback requests wait.
    // The server learns at once, and lets go of its copies.
    if (cfg.contains(QStringLiteral("hidParked")) && !signInOnly) {
        const int taken = HidParkingTransfer::adoptFromServer(
            cfg[QStringLiteral("hidParked")].toObject(), ConsoleSession::workerServerPid());
        emitEvent({{QStringLiteral("event"), QStringLiteral("hidAdopted")},
                   {QStringLiteral("count"), taken}});
    }

    // Automatic storage is required: the relay callbacks below capture `state`
    // by reference, and a lambda can only capture a variable with automatic
    // storage duration. It lives on this frame for the whole event loop —
    // g_State is only dereferenced from teardown callbacks that run inside
    // app.exec() below, well before the frame unwinds — so the pointer never
    // actually dangles.
    WorkerState state;
    // cppcheck-suppress danglingLifetime
    g_State = &state;

    const WorkerHost workerHost = buildWorkerHost(cfg, &app);
    NvComputer* host = workerHost.host;
    NvHTTP* http = workerHost.http;
    std::shared_ptr<IStreamBackend> backend = workerHost.backend;

    // ── The /start HTTP reply is marshalled back to the parent ───────────────
    ResponseCallback respond = [](HttpResponse resp) {
        QJsonObject event;
        event["event"] = QStringLiteral("response");
        event["code"] = resp.statusCode;
        const QJsonDocument bodyDoc = QJsonDocument::fromJson(resp.body);
        if (bodyDoc.isObject())
            event["body"] = bodyDoc.object();
        else
            event["body"] = QJsonObject{{QStringLiteral("error"), QString::fromUtf8(resp.body)}};
        emitEvent(event);
    };

    // ── Build the session exactly like main.cpp's createSession ─────────────
    // On stdin with the rest of the configuration, like the MW-BIND material.
    mw::loopback::setKey(cfg["loopbackKey"].toString().toLatin1());

    auto* session = new StreamSession(
        host, cfg["appId"].toInt(), http, std::move(respond),
        static_cast<quint16>(cfg["signalingPort"].toInt(48001)), cfg["serverHost"].toString(),
        static_cast<VideoCodec>(cfg["codec"].toInt()), cfg["gamingMode"].toBool(true),
        cfg["internalTransport"].toString(), cfg["stunServer"].toString(), cfg["height"].toInt(),
        cfg["width"].toInt(), cfg["fps"].toInt(), cfg["bitrateKbps"].toInt(),
        cfg["yuv444"].toBool(), cfg["hdr"].toBool());
    session->setHttpsPort(static_cast<quint16>(cfg["serverHttpsPort"].toInt(443)));
    session->setStreamRelayPort(static_cast<quint16>(cfg["streamRelayPort"].toInt(48002)));
    session->setMediaPort(static_cast<quint16>(cfg["mediaPort"].toInt(48550)));
    // The router hole the parent claimed for this slot, if any. Absent (no
    // gateway, UPnP off, a guest) → STUN only, as before.
    session->setUpnpMapping(cfg["upnpPublicIp"].toString(),
                            static_cast<quint16>(cfg["upnpExternalPort"].toInt(0)));
    // Counted on the shared ports and on a socket of its own after all: the
    // server's answer for that socket's hole is on its way (iceMuxHole).
    session->setLateHoleExpected(lateHole);
    session->setTransportMode(cfg["transportMode"].toString());
    session->setEnableIceTcp(cfg["iceTcp"].toBool());
    session->setIceTcpPassive(cfg["iceTcpPassive"].toBool(true));
    session->setDebugIceDropUdp(cfg["debugIceDropUdp"].toBool(false));
    session->setLowAudio(cfg["lowAudio"].toBool());
    session->setMuteHostAudio(cfg["muteHostAudio"].toBool(true));
    // Absent (an older parent) → the whole mix, as before.
    session->setAudioSource(cfg["audioSource"].toString());
    // The app followed, for Settings ("Automatic — huntgame.exe"): told to the
    // parent, which alone serves the page and may run in another session. Only
    // the owner's worker reports: a guest's would overwrite and clear it.
    if (cfg["audioReportApp"].toBool(false)) {
        session->setAudioAppObserver([&app](const std::string& exe) {
            const QString name = QString::fromStdString(exe);
            QMetaObject::invokeMethod(
                &app,
                [name]() {
                    emitEvent({{QStringLiteral("event"), QStringLiteral("audioFocus")},
                               {QStringLiteral("app"), name}});
                },
                Qt::QueuedConnection);
        });
    }
    // Absent (an older parent, an invited player) → no microphone.
    session->setMicRequested(cfg["mic"].toBool(false));
    // Who would send it, checked here again whatever the server let through
    // (MicUplink::senderRefusal): a guest's config is an invited player's
    // unless it says the seat is a device that joined the owner's stream.
    g_MicSender = !cfg["guest"].toBool(false)       ? MicSender::Owner
                  : cfg["joinedSeat"].toBool(false) ? MicSender::JoinedDevice
                                                    : MicSender::InvitedPlayer;
    session->setMicSender(g_MicSender);
    // Absent from an older host's config: it had no such switch, so allowed.
    // The process state too, before anything can start a microphone; the
    // server's micAllowed command may change it after.
    session->setMicAllowed(cfg["micAllowed"].toBool(true));
    MicUplink::applyHostState(cfg["micAllowed"].toBool(true));
    session->setMicDevice(cfg["micDevice"].toString());
    // Absent (an older parent) → off, which is exactly today's behaviour.
    session->setRideOutLoss(cfg["rideOutLoss"].toBool(false));
    // Absent (an older parent, a guest) → the engine's own repairs.
    session->setRefInvalidation(cfg["refInvalidation"].toBool(true));
    // Absent (an older parent, a guest) → no cropping, the frame on the grid.
    session->setCropsToFrame(cfg["cropsToFrame"].toBool(false));
    // Absent (an older parent) → no grid, today's behaviour.
    session->setMwsrZones(cfg["mwsrZones"].toBool(false));
    // A native display card: its display, as the server resolved it. This
    // process, SYSTEM's maybe, does not read the file the cards are numbered in.
    if (cfg.contains(QStringLiteral("displayKey")))
        session->setDisplayKey(cfg[QStringLiteral("displayKey")].toString());
    // One of the owner's apps: whether it is still there, for the same reason.
    if (cfg.contains(QStringLiteral("hostAppKnown")))
        session->setHostAppKnown(cfg[QStringLiteral("hostAppKnown")].toBool());
    // On our virtual display: the display it took the primary role from.
    if (cfg.contains(QStringLiteral("previousPrimary")))
        session->setPreviousPrimary(cfg[QStringLiteral("previousPrimary")].toString());
    // Absent (an older parent) → not an administrator: the safe reading,
    // since the only thing it grants is the host's administrator windows.
    session->setViewerAdmin(cfg["viewerAdmin"].toBool(false));
    // Absent (an older parent) → this process reads the file, as before.
    session->setKeyboardLayoutFidelity(cfg["keyboardLayoutFidelity"].toString());
    // Absent (an older parent) → this process reads the file, as before.
    if (cfg.contains(QStringLiteral("keyboardHostLayout")))
        session->setKeyboardHostLayout(cfg[QStringLiteral("keyboardHostLayout")].toBool());
    // Absent (an older parent, or a machine that never met a portal) → empty,
    // and the user is asked. Never a failure: a dialog is the fallback.
    session->setPortalRestoreToken(cfg["portalRestoreToken"].toString());
    // Absent (an older parent, or a guest) → the monitor stays where it is.
    session->setVirtualPrimary(cfg["virtualPrimary"].toBool(false));
    session->setGamescopeApp(cfg["gamescopeApp"].toString(), cfg["gamescopeCommand"].toString());
    session->setNativeVideoPipeline(cfg["nativeVideoPipeline"].toString());
    // Absent (an older parent) → false: the stream's usual encoder.
    session->setCpuAfterCrash(cfg["cpuAfterCrash"].toBool(false));
    // Absent (an older parent, or Auto) → empty: the engine's own GPU rule.
    session->setEncodeGpu(cfg["encodeGpuName"].toString(), cfg["encodeGpuNumber"].toInt(1));
    // Absent (an older parent, or no knob) → empty: the engine's own settings.
    session->setNativeTuning(cfg["nativeTuning"].toString());
    session->setRtpVideo(cfg["rtpVideo"].toString());
    // A guest on the guests' shared feed: absent → this session captures.
    session->setSharedFeed(cfg["feedPipe"].toString(), cfg["feedToken"].toString().toLatin1(),
                           cfg["feedSlot"].toInt(-1));
    // The owner on the feed (server/OwnerFeed.h) is the owner: it yields to nobody.
    if (!cfg["feedPipe"].toString().isEmpty() && !cfg["feedOwner"].toBool(false))
        yieldGuestWorkerToOwner();
    session->setClientPresentation(cfg["clientRefreshMilliHz"].toInt(0),
                                   cfg["clientVsync"].toBool(false),
                                   cfg["clientTearingReal"].toBool(false));
    // Absent (an older parent, or a rate the viewer named) → no ceiling, and
    // the cadence keeps every freedom it had.
    session->setMaxFps(cfg["fpsCeiling"].toInt(0));
    // The administrator's ceilings. Absent (an older parent) → none.
    session->setStreamLimits(cfg["fpsLimit"].toInt(0), cfg["bitrateLimitKbps"].toInt(0));
    // Absent (an older parent) → the frame keeps its size, today's behaviour.
    session->setFollowDisplayShape(cfg["followDisplayShape"].toBool(false));
    // Absent (an older parent) → the codec named is the codec kept.
    session->setCodecAuto(cfg["codecAuto"].toBool(false));
    // Absent (an older parent) → the rate set is the rate kept.
    session->setBitrateFollowsFrame(cfg["bitrateFollowsFrame"].toBool(false));
    // Absent (an older parent) → the height is kept, today's behaviour; no
    // floor either.
    session->setFrameFit(cfg["fitRequestedBox"].toBool(false), cfg["allowUpscale"].toBool(false),
                         cfg["matchClientDisplay"].toBool(false), cfg["fallbackWidth"].toInt(0),
                         cfg["fallbackHeight"].toInt(0), cfg["minFrameHeight"].toInt(0));
    session->setBackend(backend);
    session->setClientUniqueId(cfg["clientUniqueId"].toString());
    session->setPreferResume(cfg["preferResume"].toBool(false));
    // Absent (an older parent) → Public: the conservative reading, since every
    // non-Public verdict grants something.
    session->setClientKind(NetClassify::fromString(cfg["clientKind"].toString()));
    // Absent (an older parent) → false: the LAN candidate stays for private peers.
    session->setClientSameNetwork(cfg["clientSameNetwork"].toBool(false));
    // MW-BIND-v1 material, arriving on stdin rather than the command line so the
    // host private key never shows up in the process list.
    session->setPairingIdentity(
        cfg["mwBindHostId"].toString(),
        QByteArray::fromBase64(cfg["mwBindHostKey"].toString().toUtf8()),
        QByteArray::fromBase64(cfg["mwBindBrowserKey"].toString().toUtf8()));
    session->setAutoMode(cfg["autoMode"].toBool(true));
    session->setWsPath(cfg["wsPath"].toString(QStringLiteral("/ws")));
    // What this stream may send to the host, as the server's config grants it
    // field by field (InputMsg::policyFromConfig): the owner's own stream with
    // everything, an invited player with what the owner ticked, and a config
    // that names no policy with nothing. This is only the starting value: the
    // owner can move a guest's from the sharing board at any time, and it
    // arrives here as a "setPolicy" command on stdin.
    {
        const InputMsg::Policy policy = InputMsg::policyFromConfig(cfg);
        session->setInputPolicy(policy);
        if (InputMsg::policyGiven(cfg))
            qInfo() << "[StreamWorker] Input policy: gamepad=" << policy.gamepad
                    << "keyboardMouse=" << policy.keyboardMouse << "hid=" << policy.hid;
        else
            qInfo() << "[StreamWorker] Input policy: none given — view only";
        // A guest let into the host's administrator windows by the owner's
        // settings file, said once: read afterwards, the log shows why this
        // invited player could drive one.
        if (cfg["guest"].toBool(false) && cfg["viewerAdmin"].toBool(false))
            qInfo() << "[StreamWorker] administrator windows open to this invited player"
                       " (share_guests_admin_windows)";
    }
    // The sign-in screen: keyboard and mouse at most, whatever the config
    // says — no pad, no HID device, and with them no clipboard and no
    // microphone (both are an unrestricted session's alone, Session.cpp).
    if (signInOnly) {
        InputMsg::Policy policy;
        policy.gamepad = false;
        policy.hid = false;
        policy.keyboardMouse = InputMsg::policyFromConfig(cfg).keyboardMouse;
        session->setInputPolicy(policy);
        session->setMicRequested(false);
        qInfo() << "[StreamWorker] sign-in screen: keyboardMouse=" << policy.keyboardMouse
                << ", no gamepad, no HID, no clipboard, no microphone, no audio";
    }
    // A TV on plain HTTP (issue #42): what its page could send that acts on this
    // machine is named one by one (InputMsg::allowedPlainHttp), with no HID
    // device and no microphone, and no clipboard either: such a session is
    // never unrestricted. Its input travels on its stream's data channel only
    // and acts on the user's own desktop only (Session::setPlainHttp). Fixed
    // here, at the start: no later setPolicy lifts it.
    if (cfg[QStringLiteral("plainHttp")].toBool(false)) {
        const InputMsg::Policy policy = InputMsg::plainHttpPolicyFromConfig(cfg);
        session->setInputPolicy(policy);
        session->setMicRequested(false);
        session->setPlainHttp(true);
        g_PlainHttp.store(true);
        qInfo() << "[StreamWorker] plain HTTP: gamepad=" << policy.gamepad
                << "keyboardMouse=" << policy.keyboardMouse
                << ", named messages only, its data channel only, the user's desktop only;"
                   " no HID, no clipboard, no microphone";
    }
    // What the media path revealed about the host's OS. Only the parent keeps a
    // host list, so this is the only way the observation outlives the stream —
    // and outliving it is the point: without it every session would spend its
    // first seconds quantizing scroll on a host already known not to need it.
    QObject::connect(session, &StreamSession::hostIpTtlObserved, session, [](int ttl) {
        emitEvent(
            {{QStringLiteral("event"), QStringLiteral("hostIpTtl")}, {QStringLiteral("ttl"), ttl}});
    });
    // The desktop portal's consent, on its way to the settings file — which
    // only the parent has. Sent as it arrives rather than at the end of the
    // session: a worker that is killed still leaves the user's click banked.
    QObject::connect(session, &StreamSession::portalGrantReceived, session,
                     [](const QString& token) {
                         emitEvent({{QStringLiteral("event"), QStringLiteral("portalGrant")},
                                    {QStringLiteral("token"), token}});
                     });
    // The GPU this stream encodes on, for the display card while it lasts:
    // its name alone.
    QObject::connect(session, &StreamSession::encodeGpuKnown, session, [](const QString& name) {
        emitEvent({{QStringLiteral("event"), QStringLiteral("encodeGpu")},
                   {QStringLiteral("name"), name}});
    });

    session->setGamepadOffset(cfg["gamepadOffset"].toInt(0));
    if (!cfg["explicitWsUrl"].toString().isEmpty())
        session->setExplicitWsUrl(cfg["explicitWsUrl"].toString());
    if (cfg["codecOverridden"].toBool())
        session->setCodecOverridden(true, static_cast<VideoCodec>(cfg["originalCodec"].toInt()));
    {
        QStringList chain;
        for (const auto& v : cfg["transportChain"].toArray())
            chain.append(v.toString());
        session->setTransportChain(chain, cfg["transportIndex"].toInt());
    }

    // ── Native co-op: recover the host-side session id, for reaping ──────────
    // Nothing happens here unless the backend has lobbies (Wolf). Resolving the
    // id is what lets the supervisor close the session host-side when the stream
    // ends — the worker cannot be trusted to, since the case that leaks is
    // exactly the one where it died without a teardown. Joining a shared lobby
    // so a guest sees the owner's screen is the host's own streamed UI's job
    // now (Wolf UI), not ours — see docs/integration-multiseat-wolf.md.
    {
        auto* resolver = new CoopSessionResolver(
            backend,
            [](const QString& sessionId) {
                emitEvent({{QStringLiteral("event"), QStringLiteral("coopSession")},
                           {QStringLiteral("sessionId"), sessionId}});
            },
            qApp);
        QObject::connect(session, &StreamSession::sessionStarted, qApp,
                         [resolver, session]() { resolver->begin(session->launchKey()); });
    }

    // Kept so the stdin pump can reach the live graph: a policy change from the
    // owner's board lands on the session, which pushes it to whichever relay
    // exists and releases what the old policy had held down.
    state.session = session;

    // ── Relay tracking: unexpected end → "ended" event + teardown + exit ─────
    // (The parent owns the Sunshine /cancel, keyed by this session's uniqueid.)
    // The browser's end is up: told once, whichever relay carries the stream
    // (StreamWorkerHost::viewerConnected).
    // The stream's first picture, told once and with nothing else in it: what
    // the server waits for after a standby is answered (server/DualSupport.h).
    session->setFirstFrameHook([]() {
        static bool firstFrameSent = false;
        if (firstFrameSent) return;
        firstFrameSent = true;
        emitEvent({{QStringLiteral("event"), QStringLiteral("firstFrame")}});
    });
    static bool viewerUpSent = false;
    const auto viewerUp = []() {
        if (viewerUpSent) return;
        viewerUpSent = true;
        emitEvent({{QStringLiteral("event"), QStringLiteral("viewerUp")}});
    };
    // The pair ICE settled on, told once and with nothing but its transport
    // (streaming/StreamPath.h): the first one is the stream's path.
    static bool pairSent = false;
    const auto pairUp = [](bool tcp) {
        if (pairSent) return;
        pairSent = true;
        emitEvent(streampath::pairLine(tcp));
    };
    QObject::connect(session, &StreamSession::relayCreated, qApp,
                     [&state, viewerUp, pairUp](DataChannelRelay* r) {
                         state.relay = r;
                         QObject::connect(r, &DataChannelRelay::sessionEnded, qApp,
                                          []() { teardownAndExit(0); });
                         QObject::connect(r, &RelayBase::dataChannelsOpen, qApp, viewerUp);
                         QObject::connect(r, &RelayBase::pairSelected, qApp, pairUp,
                                          Qt::QueuedConnection);
                         relayMouseKeys(r->mediaEngine());
                     });
    QObject::connect(
        session, &StreamSession::mediaTrackRelayCreated, qApp,
        [&state, viewerUp, pairUp](MediaTrackRelay* r) {
            state.mediaRelay = r;
            QObject::connect(r, &MediaTrackRelay::sessionEnded, qApp, []() { teardownAndExit(0); });
            QObject::connect(r, &RelayBase::dataChannelsOpen, qApp, viewerUp);
            QObject::connect(r, &RelayBase::pairSelected, qApp, pairUp, Qt::QueuedConnection);
            relayMouseKeys(r->mediaEngine());
        });
    QObject::connect(
        session, &StreamSession::streamRelayCreated, qApp, [&state, viewerUp](StreamRelay* r) {
            state.streamRelay = r;
            QObject::connect(r, &StreamRelay::sessionEnded, qApp, []() { teardownAndExit(0); });
            QObject::connect(r, &StreamRelay::clientConnected, qApp, viewerUp);
            relayMouseKeys(r->mediaEngine());
        });
    // Somebody used the stream since the last beat: the server keeps when, for
    // the idle timeout (session_idle_timeout_minutes). One line per beat at
    // most, and none while nobody touches anything.
    auto* activityBeat = new QTimer(qApp);
    activityBeat->setInterval(InputActivity::kReportMs);
    QObject::connect(activityBeat, &QTimer::timeout, qApp, []() {
        if (InputActivity::take())
            emitEvent({{QStringLiteral("event"), QStringLiteral("inputSeen")}});
    });
    activityBeat->start();
    // Session failed before any relay existed (Sunshine rejection, bind failure):
    // the response event already carried the error — just exit.
    QObject::connect(session, &StreamSession::sessionFailed, qApp, [](const QString& err) {
        qWarning() << "[StreamWorker] Session failed:" << err;
        teardownAndExit(0);
    });

    // ── stdin command pump (blocking reads on a plain thread — portable) ─────
    std::thread stdinThread([session]() {
        std::string line;
        while (readServerLine(line)) {
            const QJsonObject msg =
                QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
            const QString cmd = msg["cmd"].toString();
            if (cmd == QLatin1String("quit")) {
                QMetaObject::invokeMethod(qApp, []() { teardownAndExit(0); }, Qt::QueuedConnection);
            } else if (cmd == QLatin1String("takenOver")) {
                QMetaObject::invokeMethod(qApp, []() { teardownAndExit(1); }, Qt::QueuedConnection);
            } else if (cmd == QLatin1String("revoked")) {
                QMetaObject::invokeMethod(qApp, []() { teardownAndExit(2); }, Qt::QueuedConnection);
            } else if (cmd == QLatin1String("sessionEnded")) {
                // Why, when nobody used the stream: only what a notice may
                // carry reaches the page.
                const QJsonObject detail = TakeoverNotice::clean(msg);
                QMetaObject::invokeMethod(
                    qApp, [detail]() { teardownAndExit(3, detail); }, Qt::QueuedConnection);
            } else if (cmd == QLatin1String("micAllowed")) {
                // The host's word on viewers' microphones (issue #69), given as
                // this worker joined the pool and at each change: refused, the
                // one this stream carries closes now and its relay tells the
                // page. Any thread will do (MicUplink::applyHostState).
                const bool allowed = msg["allowed"].toBool(false);
                qInfo() << "[StreamWorker] viewers' microphones allowed by the host:" << allowed;
                MicUplink::applyHostState(allowed);
            } else if (cmd == QLatin1String("feedMode")) {
                // The owner's stream: which one its page should watch
                // (server/OwnerFeed.h), and whether this stream ends first.
                // Booleans or nothing — any other value is dropped unread.
                if (const std::optional<OwnerFeed::FeedOrder> order = OwnerFeed::orderOf(msg)) {
                    qInfo() << "[StreamWorker] the page is told to watch"
                            << (order->feed ? "the shared feed" : "its own encoder")
                            << (order->cut ? "after a cut" : "");
                    orderFeedModeToLiveGraph(order->feed, order->cut);
                }
            } else if (cmd == QLatin1String("iceMuxTcp")) {
                // A TCP connection the server took for this stream on a
                // shared port: to the agent it is for, here and now
                mw::icemuxclient::takeConnection(msg);
            } else if (cmd == QLatin1String("iceMuxHole")) {
                // The server's answer for this stream's own router hole, when
                // it was counted on the shared ports and is on a socket of its
                // own (streaming/MuxRefuse.h): read strictly, then on the
                // session's thread, where the next connection reads it.
                QString ip;
                quint16 port = 0;
                if (!mw::muxrefuse::parseHoleCommand(msg, &ip, &port)) {
                    qWarning() << "[IceMux] a malformed answer for this stream's own hole: ignored";
                } else {
                    QMetaObject::invokeMethod(
                        session, [session, ip, port]() { session->lateHole(ip, port); },
                        Qt::QueuedConnection);
                }
            } else if (cmd == QLatin1String("setPolicy") && g_PlainHttp.load()) {
                // A TV on plain HTTP: its policy is fixed at the start.
                qWarning() << "[StreamWorker] plain HTTP: a policy change refused";
            } else if (cmd == QLatin1String("setPolicy") &&
                       mw::native::NativeHost::signInScreenOnly()) {
                // The sign-in screen's policy is fixed at the start, and can
                // only be what it is.
                qWarning() << "[StreamWorker] sign-in screen: a policy change refused";
            } else if (cmd == QLatin1String("setPolicy")) {
                // The owner moved this player's inputs while they were playing.
                // Not a teardown: the stream carries on under the new rules.
                InputMsg::Policy policy;
                policy.gamepad = msg["gamepad"].toBool(false);
                policy.keyboardMouse = msg["keyboardMouse"].toBool(false);
                policy.hid = msg["hid"].toBool(false);
                qInfo() << "[StreamWorker] Input policy now: gamepad=" << policy.gamepad
                        << "keyboardMouse=" << policy.keyboardMouse << "hid=" << policy.hid;
                QMetaObject::invokeMethod(
                    qApp,
                    [policy]() {
                        // Both, and in this order. The session only still
                        // exists in the sliver before the connection comes up,
                        // where it is the thing that will build the relay and
                        // has to be told; after that it is gone and the relay
                        // is the only thing left to tell.
                        if (g_State && g_State->session) g_State->session->applyInputPolicy(policy);
                        applyPolicyToLiveGraph(policy);
                    },
                    Qt::QueuedConnection);
            }
        }
        // EOF: the parent is gone — never stream without a supervisor.
        QMetaObject::invokeMethod(qApp, []() { teardownAndExit(0); }, Qt::QueuedConnection);
    });
    stdinThread.detach();

    session->start();

    const int rc = app.exec();
    qInfo() << "[StreamWorker] Worker exiting rc=" << rc;
    return rc;
}
