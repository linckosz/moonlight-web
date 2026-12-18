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

#include "InputActivity.h"

#include <QDateTime>
#include <QObject>
#include <QProcess>
#include <QJsonObject>
#include <QList>

#include <functional>
#include <vector>

/**
 * Parent-side handle for one `MoonlightWeb --stream-worker` child process.
 *
 * Each worker hosts ONE streaming session (Sunshine launch + relay graph +
 * moonlight-common-c). Running sessions in child processes is what allows two
 * concurrent streams despite moonlight-common-c being a process-global
 * singleton (and gives crash isolation for free).
 *
 * Protocol: see worker/StreamWorkerMain.h (JSON lines over stdin/stdout;
 * worker logging goes to its own log file, stderr is forwarded).
 *
 * Two launchers, one protocol. A GameStream/Wolf/MultiSeat worker is a plain
 * QProcess child of this process. A NATIVE worker started by the Windows
 * service is launched into the console session as the logged-on user instead
 * (ConsoleProcess — session 0 has no desktop to capture), and speaks the same
 * lines over the same three pipes; nothing past start() knows the difference.
 * On Linux a native worker is the one child handed CAP_SYS_NICE (GPU priority);
 * see common/LinuxCapabilities.h.
 */
class ConsoleProcess;

class StreamWorkerHost : public QObject
{
    Q_OBJECT

public:
    explicit StreamWorkerHost(QObject* parent = nullptr);
    ~StreamWorkerHost() override;

    /// How far the native worker is raised. start() tries them top down, each
    /// step reaching less of the desktop than the one above and none of them
    /// changing what the stream itself does.
    enum class Launch
    {
        /// A plain child of this process, as this process.
        Plain,
        /// From a service, into the console session, as the user sitting there.
        ConsoleAsUser,
        /// From the desktop, through the elevated scheduled task: the user's
        /// full token, so administrator windows take input (§30, level 1).
        TaskElevated,
        /// From the desktop, through the LocalSystem launcher service: SYSTEM
        /// on the console desktop, so the secure desktop does too (level 2).
        ServiceAsSystem,
        /// From the desktop Remote Desktop left, through the launcher service:
        /// SYSTEM on the console's sign-in screen, in sign-in screen mode
        /// (WorkerService::requestSignInWorker). Only for a config that asks
        /// for it (signInScreen), and nothing below it is ever tried.
        SignInScreen,
    };

    /// How a worker gets the UDP ports every stream shares (network/IceMux),
    /// if it gets them at all.
    enum class MuxHandover
    {
        /// It gets none, and binds a port of its own.
        None,
        /// This process hands them over, described for that process alone.
        Handed,
        /// The worker copies them out of this process (streaming/IceMuxHandles).
        Taken,
    };

    /// By the way the worker is started, which says whose process it is.
    ///
    /// A plain child is this process's own account, at its own level: handed.
    /// A worker of the launcher service or of the elevated task is SYSTEM or
    /// this account elevated, above this process, which may not open it:
    /// taken. The sign-in screen's worker is the launcher service's too, the
    /// same SYSTEM process in another mode, which narrows what it shows and
    /// types and nothing of how it is reached: taken as well.
    /// A worker put in the console session runs as the user sitting
    /// there, who may be another account than the one this installation was
    /// made by, and a socket in a process of theirs is theirs to read and to
    /// send from, whatever the worker itself does with it. So that worker is
    /// handed the sockets only when `ownerAccount` says the token it was
    /// started with is the owner's (ConsoleProcess::runsAsOwner), and gets
    /// none otherwise. The other launches do not depend on it.
    static constexpr MuxHandover muxHandoverFor(Launch how, bool ownerAccount)
    {
        switch (how) {
        case Launch::Plain: return MuxHandover::Handed;
        case Launch::TaskElevated:
        case Launch::ServiceAsSystem:
        case Launch::SignInScreen: return MuxHandover::Taken;
        case Launch::ConsoleAsUser: return ownerAccount ? MuxHandover::Handed : MuxHandover::None;
        }
        return MuxHandover::None;
    }

    /// Whether a worker started for `config` is one that gets the server's
    /// shared ports when the server has some to give: every one but the
    /// guests' shared feed, which no browser reaches, and a native worker of
    /// a server that is a service when whoever sits at the console is not
    /// the account the installation was made by (muxHandoverFor). The
    /// sign-in screen's worker is the launcher service's whoever sits
    /// there, and gets them. What the
    /// server asks itself before it decides whether that stream needs a
    /// router hole of its own; the launch asks again, of its own token.
    static bool getsSharedPorts(const QJsonObject& config);

    /// The rule of getsSharedPorts(), by what it reads: the launch start()
    /// makes for such a config, and what muxHandoverFor() gives that launch.
    /// `consoleAsUser`: a native worker of a server that is a service;
    /// `ownerAtConsole`: whoever sits there is the installation's account.
    static constexpr bool sharesPortsFor(bool feed, bool signInScreen, bool consoleAsUser,
                                         bool ownerAtConsole)
    {
        if (feed) return false;
        const Launch how = signInScreen    ? Launch::SignInScreen
                           : consoleAsUser ? Launch::ConsoleAsUser
                                           : Launch::Plain;
        return muxHandoverFor(how, ownerAtConsole) != MuxHandover::None;
    }

    /// Whether a worker started that way can be handed, while it streams, the
    /// TCP connections the server takes for it on the shared ports
    /// (network/IceMuxTcp): exactly when it has the shared ports themselves.
    /// A worker in the console session on another account than the owner's
    /// has no channel for them, and no connection ever reaches it.
    static constexpr bool tcpHandoverFor(Launch how, bool ownerAccount)
    {
        return muxHandoverFor(how, ownerAccount) != MuxHandover::None;
    }

    /// A TCP connection the server took on a shared port for the agent
    /// `feed`, kept there under `number`: handed to the worker that agent is
    /// of, if it still is some worker's; let go of otherwise. On the main
    /// thread.
    static void handMuxConnection(quint32 feed, quint32 number);
    /// Told when a stream counts as a browser on the router's TCP 443, and
    /// when it no longer does (RouterPortAllocator::peer443()): a stream that
    /// was offered the copy on 443, once a connection by the shared TCP port
    /// that named its agent was handed to it and its browser's end is up
    /// (viewerUp: past the agent's own gate), until its sockets are given back.
    /// Set once by main(), on the main thread.
    static void setOn443(std::function<void(bool arrived)> on443);

    /// Spawn the worker and hand it the session config. Returns false when the
    /// process could not be started (caller falls back to in-process mode).
    bool start(const QJsonObject& config);

    /// Spawn it exactly as @p how, or not at all. The guests' shared feed
    /// lives on a pipe only its own user may open, so a guest's worker has to
    /// run as the feed's does — a guest that could only start some other way
    /// encodes on its own instead.
    bool startAs(const QJsonObject& config, Launch how);

    /// The way the running child was started (Plain until one was).
    Launch launch() const { return m_Launch; }

    /// How long a worker has to exit once told to stop (quit or a notice),
    /// before it is killed. Its own wait for its relay graph is bounded at
    /// 3 s from the start of its teardown (RelayGraphWatch).
    static constexpr int kStopKillMs = 5000;

    /// Graceful local teardown ({"cmd":"quit"}), hard-kill after 5s.
    void requestQuit();
    /// Notify the browser it was taken over, then teardown (worker side).
    void notifyTakenOver();
    /// Notify the browser its device was revoked, then teardown (worker side).
    void notifyRevoked();
    /// Notify an invited player that the owner ended the shared session, or any
    /// viewer that its stream was ended for it, then teardown (worker side).
    /// @p detail: why (TakeoverNotice); only what a notice may carry is sent.
    void notifySessionEnded(const QJsonObject& detail = QJsonObject());

    /// Swap the input policy under a running stream. The owner moved this
    /// player's permissions on the sharing board; the worker applies them to the
    /// live relays and releases whatever the old policy had held down.
    void setInputPolicy(bool gamepad, bool keyboardMouse, bool hid);

    /// A command for the worker's own loop, as it is (the guests' feed:
    /// {"cmd":"codec","codec":"h264"}). Fire-and-forget, like the policy.
    void sendControl(const QJsonObject& command) { sendJson(command); }
    /// The host's word on viewers' microphones (issue #69), given as the
    /// worker joins the pool and at each change after: refused, it closes the
    /// one it carries (MicUplink::applyHostState). Fire-and-forget.
    void setMicAllowed(bool allowed)
    {
        sendJson(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("micAllowed")},
                             {QStringLiteral("allowed"), allowed}});
    }
    /// The answer for this worker's own router hole, after ownPortNeeded():
    /// what the start config carries for a stream that does not share
    /// (external port 0 and no address: no hole). Fire-and-forget.
    void sendIceMuxHole(const QString& publicIp, quint16 externalPort)
    {
        sendJson(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("iceMuxHole")},
                             {QStringLiteral("upnpPublicIp"), externalPort ? publicIp : QString()},
                             {QStringLiteral("upnpExternalPort"), static_cast<int>(externalPort)}});
    }

    bool isRunning() const;

    /// Whether the child went without saying its session was over and without
    /// having been asked to stop (StreamEnds::stateAfterExit): it crashed, or
    /// something outside killed it. Settled before ended() is emitted.
    bool crashed() const { return m_Crashed; }

    /// The worker said its session ended because its browser's link went
    /// ({"event":"ended","linkLost":true}), and nobody asked it to stop.
    /// Settled before ended() is emitted.
    bool linkLost() const { return m_LinkLost && !m_StopAsked; }

    /// The worker told, on its own output, that its stream's first picture
    /// came in ({"event":"firstFrame"}). Read once by the supervisor when a
    /// standby's wait runs out (server/DualSupport.h).
    bool firstFrameSeen() const { return m_FirstFrameSeen; }
    /// Still carrying its stream: the child runs, has not said its session is
    /// over, and was not asked to stop.
    bool stillStreaming() const { return isRunning() && !m_EndedEmitted && !m_StopAsked; }

    /// The id this stream's page knows it by (StreamEnds), set by the
    /// supervisor that starts it.
    void setStreamId(const QString& id) { m_StreamId = id; }
    const QString& streamId() const { return m_StreamId; }

    /// When somebody last used this stream (a key, the mouse, a finger, a
    /// pad its policy let through), as this process heard it from its worker,
    /// give or take InputActivity::kReportMs; 0 until somebody does. For the
    /// idle timeout (session_idle_timeout_minutes), on
    /// InputActivity::monotonicMs().
    qint64 lastInputMs() const { return m_LastInputMs; }
    /// When this stream's worker was made, on InputActivity::monotonicMs().
    qint64 createdMs() const { return m_CreatedMs; }

    /// The app whose sound a running stream carries under "Stream audio from"
    /// ("huntgame.exe"), as its worker last reported it (an
    /// `audioFocus` event); empty when no worker reports one. For Settings.
    static QString audioFocusApp();

signals:
    /// The worker's /start HTTP reply (exactly once — synthesized 502 when the
    /// worker dies without answering).
    void responseReady(int code, QJsonObject body);
    /// The session is over (worker event or process exit) — exactly once.
    void ended();
    /// A co-op backend (Wolf) named the session this worker launched. Recorded
    /// by the supervisor so the session can be closed host-side afterwards: the
    /// worker cannot be trusted to do it, since the case that leaks is exactly
    /// the one where it died without a teardown. At most once, and only on a
    /// backend with native co-op.
    void coopSessionResolved(const QString& sessionId);
    // The IP TTL a host's own packets arrived with — the only thing on the wire
    // that names its OS family. See HostOsProbe.h for what it decides.
    void hostIpTtlObserved(int ttl);
    /// The desktop portal granted this installation a consent to remember, so
    /// the next session opens without a dialog. At most once per worker, and
    /// only on a machine that captures through the portal (Linux, no capability
    /// to read the scanout — an AppImage). Persisted by the supervisor: the
    /// worker has no settings file of its own.
    void portalGrantReceived(const QString& token);
    /// The GPU this worker's stream encodes on, by name (EncodeGpuAsk::reported:
    /// anything else in the event is dropped). For the display card while the
    /// stream lasts; never stored, never logged.
    void encodeGpuReported(const QString& name);
    /// The browser's end of the stream is up: its channels (or its WebSocket,
    /// on wss) are open. At most once. What a guest on the shared feed in Auto
    /// waits for before its screen counts (issue #67, G1).
    void viewerConnected();
    /// The capture's verdict on the display it held over the session (the
    /// native engine's CaptureHold: `held`, `display_mhz`, `gpu`, `why` and the
    /// figures), for `vddmatch`. At most once, just before ended(), and only
    /// when there was enough dense content to judge. Persisted by the
    /// supervisor, like the portal's grant.
    void captureHoldReceived(const QJsonObject& verdict);
    /// The child process fully exited (ports are certainly free) — exactly
    /// once, always after ended(). Serialization barrier for slot reuse.
    void exited();
    /// A shared feed's worker counted @p count devices on its pipe, held to
    /// [0, feedcount::kMaxCount] (FeedSubscriberCount.h). Heard by its
    /// SharedFeed alone, and only from the worker it runs.
    void feedSubscribers(int count);
    /// The pair this worker's stream settled on: "udp" or "tcp", once
    /// (StreamPath.h).
    void pairReported(const QString& via);
    /// A stream the server counted on its shared ports ("iceMuxShared" in its
    /// config) is on a socket of its own after all: the server could not make
    /// the share, or the worker refused it ({"event":"iceMux","op":"refused"}).
    /// It wants the router hole its slot would have had without the mux
    /// (streaming/MuxRefuse.h). At most once per worker process, queued.
    void ownPortNeeded();

private:
    /// The arguments and the configuration line every way of starting shares.
    void prepare(const QJsonObject& config, QStringList& args, QByteArray& configLine) const;

    bool startInProcess(const QStringList& args, const QByteArray& configLine, bool native);
    /// Through ConsoleProcess, in one of the three ways above.
    bool startInConsoleSession(const QStringList& args, const QByteArray& configLine, Launch how);
    /// The configuration line with the UDP ports every stream shares added
    /// ("iceMux"), for a worker that streams to a browser while the server
    /// shares ports (network/IceMux), the way muxHandoverFor() says for the
    /// worker started as `how`, on the owner's account or not: described for
    /// its process `pid` alone, or named for it to copy out of this process
    /// itself. The line as it was when the worker gets none, or nothing can
    /// be shared: it binds a port of its own.
    ///
    /// Outside Windows a worker is this process's own child, and gets them
    /// by being started with them: this is then called before the start,
    /// `pid` is not looked at, and `acrossStart` receives the descriptors
    /// the line names, for the child to leave open across its exec
    /// (IceMuxHandles::leaveOpenAcrossExec). Without `acrossStart` nothing is
    /// shared there.
    QByteArray withSharedSockets(const QByteArray& configLine, Launch how, bool ownerAccount,
                                 qint64 pid, std::vector<int>* acrossStart = nullptr);
    void onStdoutData(const QByteArray& data);
    void onStderrData(const QByteArray& data);
    void onStdout();
    void onFinished(int exitCode, QProcess::ExitStatus status);
    void onChildFinished(int exitCode, bool crashed);
    void sendCommand(const char* cmd);
    void sendJson(const QJsonObject& msg);
    void writeLine(const QByteArray& line);
    void killChild();
    /// Kills the worker if it still runs @p kStopKillMs after @p what (quit, a
    /// notice) was sent, as killed after a stop rather than crashed.
    void killIfStillRunningAfter(const char* what);
    qint64 childPid() const;
    /// Puts back the Mouse Keys a worker died holding, from this process when
    /// it sits in the console session — see m_MouseKeysHeld.
    void restoreMouseKeysAfterWorker();

    QProcess* m_Proc = nullptr;
    ConsoleProcess* m_Console = nullptr;
    Launch m_Launch = Launch::Plain;
    QByteArray m_Buf;
    bool m_ResponseEmitted = false;
    bool m_EndedEmitted = false;
    bool m_ViewerConnectedEmitted = false;
    bool m_PairEmitted = false;
    bool m_FirstFrameSeen = false;
    /// A quit or one of the notices was sent: whatever follows is no crash.
    bool m_StopAsked = false;
    /// This process killed it, after a stop it did not finish in time.
    bool m_KilledAfterStop = false;
    bool m_Crashed = false;
    bool m_LinkLost = false;
    QString m_StreamId;
    const qint64 m_CreatedMs = InputActivity::monotonicMs();
    qint64 m_LastInputMs = 0;
    /// The kept wheels handed to this worker (HidParkingTransfer), until it
    /// says it took them; 0 when none are out.
    uint64_t m_HidBatch = 0;
    /// The worker's ICE agent on the shared UDP ports (network/IceMux), by its
    /// feed number there; 0 when it has none.
    uint32_t m_MuxFeed = 0;
    /// The mux's sockets this worker was handed, in the order it was given
    /// them: the ones its agents send on. Empty when it was handed none.
    QList<quint8> m_MuxSockets;
    /// The mux's lease on those sockets (IceMux::Share), from the moment the
    /// worker is given them until it is gone: the mux keeps them bound and
    /// read meanwhile, whatever port replaces them. 0 when it was handed none.
    uint32_t m_MuxLease = 0;
    /// This worker, to the mux's TCP side (network/IceMuxTcp): what is kept
    /// for it there is kept under this number, and let go of when it answers
    /// for it or is gone. One for each of these objects, never 0.
    static quint32 nextMuxOwner();
    const quint32 m_MuxOwner = nextMuxOwner();
    /// How this worker was given those sockets; None when it was given none.
    MuxHandover m_MuxHandover = MuxHandover::None;
    /// The server takes its TCP connections on the shared ports, and there is
    /// a way to hand them to it: it was told so with the sockets.
    bool m_MuxTcp = false;
    /// Its config offers the copy on the router's TCP 443 (iceMuxPublic's
    /// tcp443); a connection by the shared TCP port was handed to it; and,
    /// once its browser's end is up, it counts as a browser on 443
    /// (setOn443()).
    bool m_MuxBy443 = false;
    bool m_TookBy443 = false;
    bool m_CountedOn443 = false;
    /// Counted once both are so: handed such a connection, and up.
    void count443IfUp();
    /// The 127.0.0.1 port of its agent's feed, which is what a connection
    /// handed to it names the agent by; 0 without an agent that expects one.
    quint16 m_MuxFeedPort = 0;
    /// Windows, a worker this process hands its sockets to: this process's
    /// own handle on that process (IceMuxTcp::holdProcess), taken while its
    /// launcher still held it. What a connection is described for is the
    /// process this handle names, never a number.
    void* m_MuxChild = nullptr;
    /// Elsewhere: this process's end of the channel its connections cross on
    /// (IceMuxHandles::makeChannel), and the worker's end until the worker
    /// has started with it; -1 without one.
    int m_MuxChannel = -1;
    int m_MuxChannelWorkerEnd = -1;
    void onMuxEvent(const QJsonObject& event);
    void handConnection(quint32 number);
    void closeMuxChannel();
    void dropMuxAgent();
    /// The worker is gone, or is about to be started again: its agent goes,
    /// and what the mux kept for it is given back.
    void releaseMuxSockets();
    /// See ownPortNeeded(). Counted: the server counted this stream on the
    /// shared ports. LateHole: the share could not be made for the worker
    /// being started (its line says "iceMuxLateHole"). Asked: said once.
    bool m_MuxCounted = false;
    bool m_MuxLateHole = false;
    bool m_OwnPortAsked = false;
    void askOwnPort();
    /// Mouse Keys the worker turned on and has not let go of yet, with what to
    /// put back if it dies holding them (a `mouseKeys` event; Windows only).
    bool m_MouseKeysHeld = false;
    QJsonObject m_MouseKeysSaved;
    /// This worker reported the app in front (audioFocusApp): cleared when it
    /// exits, so a finished stream never shows a stale name.
    bool m_ReportedAudioFocus = false;
};
