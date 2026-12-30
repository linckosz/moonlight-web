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

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QEventLoop>
#include <QLibraryInfo>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QOperatingSystemVersion>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <QCryptographicHash>
#include <QDateTime>
#include <QHostInfo>
#include <QSet>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QSysInfo>
#include <QJsonArray>
#include <QRandomGenerator>
#include <QIcon>
#include <QScopeGuard>
#include <QStyle>
#include <QSystemTrayIcon>

#include <chrono>
#include <cstdlib>
#include <thread>

// isatty(): the operator CLI prompts for consent only when a human can answer.
#include <cstdio>
#include <ctime>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#include <termios.h>
#endif
#include <algorithm>
#include <array>
#include <clocale>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include "server/AppSettings.h"
#include "HostTranslator.h"
#include "common/DetachedProcess.h"
#include "common/OpenInBrowser.h"
#include "common/PrivilegedPlace.h"
#include "server/ClientUniqueId.h"
#include "server/ErrorReports.h"
#include "server/Feedback.h"
#include "server/GuestProfile.h"
#include "server/LogArchive.h"
#include "server/routes/ErrorRoutes.h"
#include "server/routes/FeedbackRoutes.h"
#include "server/routes/LogRoutes.h"
#include "common/RunFlags.h"
#include "server/CertManager.h"
#include "server/Provisioning.h"
#include "server/ServerRestart.h"
#include "server/SharedPortsRestart.h"
#include "server/HostKeyVault.h"
#include "server/OwnerHandoff.h"
#include "server/FirstRunLink.h"
#include "server/HttpServer.h"
#include "server/ControlChannel.h"
#include "server/ControlTunnel.h"
#include "server/LocalChannel.h"
#include "server/LocalRequest.h"
#include "server/OwnerLinkOpen.h"
#include "server/OwnerLinkWait.h"
#include "server/QuitServer.h"
#include "common/QuitSignals.h"
#include "common/ServiceEnding.h"
#include "common/SessionEnd.h"
#include "server/QuitRefusal.h"
#include "server/RestRouter.h"
#include "server/AuthManager.h"
#include "server/NetClassify.h"
#include "server/RequestGuard.h"
#include "server/IdleSweep.h"
#include "server/JoinedLevels.h"
#include "server/LanSeats.h"
#include "server/MultiSessionEnd.h"
#include "server/SharedStream.h"
#include "server/MultiSessionGate.h"
#include "server/MultiSessionPin.h"
#include "server/StartPin.h"
#include "server/StreamDesk.h"
#include "server/routes/JoinPinRoutes.h"
#include "server/OwnerFeed.h"
#include "server/OwnerProof.h"
#include "server/ShareManager.h"
#include "server/SeatClaims.h"
#include "server/SessionPool.h"
#include "server/DualSupport.h"
#include "server/SlotPortPlan.h"
#include "server/StreamActivity.h"
#include "server/AppLinks.h"
#include "server/routes/AppLinkRoutes.h"
#include "server/routes/AuthRoutes.h"
#include "server/routes/JoinRoutes.h"
#include "server/routes/HostRoutes.h"
#include "server/routes/HostWrites.h"
#include "server/routes/HostAppRoutes.h"
#include "server/EncodeGpuAsk.h"
#include "server/routes/ShareRoutes.h"
#include "server/routes/LaunchGate.h"
#include "server/routes/SystemRoutes.h"
#include "server/routes/PairRequestRoutes.h"
#include "server/routes/LanHttpRoutes.h"
#include "server/LanHttp.h"
#include "server/LanHttpPairing.h"
#include "common/Logger.h"
#include "common/LinuxCapabilities.h"
#include "common/PairingCrypto.h"
#include "common/CrashHandler.h"
#include "common/DesktopSession.h"
#include "common/Edition.h"
#include "backend/ComputerManager.h"
#include "backend/IdentityManager.h"
#include "backend/SunshineInstaller.h"
#include "Autostart.h"
#include "streaming/Session.h"
#include "streaming/IMediaEngine.h"
#include "streaming/NativeBench.h"
#include "backend/streambackend/NativeProbeService.h"
#include "backend/VirtualDisplay.h"
#include "backend/VirtualDisplayApply.h"
#include "backend/VirtualHidApply.h"
#include "common/InheritedEnvironment.h"
#include "common/OpensslNoConfig.h"
#include "common/LoopbackKey.h"
#include "network/UpdateApply.h"
#include "backend/VirtualDisplayJob.h"
#include "backend/streambackend/NativeHostBackend.h"
#include "Limelight.h" // SCM_* codec-support masks
#include "streaming/DataChannelRelay.h"
#include "streaming/DisplayAwayAnswer.h"
#include "streaming/MediaTrackRelay.h"
#include "streaming/StreamPath.h"
#include "streaming/StreamRelay.h"
#include "streaming/TransportPriorities.h"
#include "streaming/ConsoleSession.h"
#include "streaming/RemoteDesktopReturn.h"
#include "streaming/FeedSubscriberCount.h"
#include "streaming/SharedFeed.h"
#include "streaming/StreamEnds.h"
#include "streaming/StreamWorkerHost.h"
#include "streaming/InputActivity.h"
#include "streaming/TakeoverNotice.h"
#include "streaming/MuxRefuse.h"
#include "streaming/MicUplink.h"
#include "streaming/WorkerService.h"
#include "streaming/worker/StreamWorkerMain.h"
#include "server/ConnectionHistory.h"
#include "server/HomeScreenShell.h"
#include "server/HostAppImage.h"
#include "server/HostAppLauncher.h"
#include "server/LauncherDetect.h"
#include "common/OwnerAccount.h"
#include "network/AddressRace.h"
#include "network/IceMux.h"
#include "network/IceMuxPorts.h"
#include "network/IceMuxRouter.h"
#include "network/SharedPortsCheck.h"
#include "network/InternetAccessManager.h"
#include "network/MdnsAdvertiser.h"
#include "network/PortIdentity.h"
#include "network/RendezvousClient.h"
#include "network/AllowedPorts.h"
#include "network/RouterPortAllocator.h"
#include "network/RouterPortPools.h"
#include "network/Tcp443Probe.h"
#include "network/GeoIpService.h"
#include "network/SelfUpdater.h"
#include "network/SessionMetrics.h"
#include "network/UpdateChecker.h"
#include "TrayManager.h"
#include "LatencyFlag.h"
#include "streaming/InputMessageCodec.h"

#include "mw/native/NativeHost.h"

#include <openssl/ssl.h>
#include <openssl/err.h>

// Host + app of the last stream the OWNER started, remembered after their
// worker is gone. Leave (keep_host_session) ends the owner's leg without
// cancelling the Sunshine app, precisely so invited players carry on — but a
// player joining afterwards needs to know which app that is, and by then no
// owner slot says. File scope rather than a local in main(): the /start
// handler that sets it is a deeply nested lambda, and threading two more
// captures through would re-wrap a 600-line capture list for nothing.
static QString g_LastOwnerHostUuid;
static int g_LastOwnerAppId = 0;
// The sign-in screen stream let through and not in its slot yet
// (RemoteDesktopReturnPolicy::SignInReservation). File scope for the same
// reason as above: the /start handler sets it, its startWorker clears it.
static RemoteDesktopReturnPolicy::SignInReservation g_SignInReservation;
static quint64 g_SignInReservationSeq = 0;

// The latest launch asked of each stream slot. A launch now waits for the
// router to hand its slot a hole before the worker is spawned, and a second
// /start for the same slot can land in that window; without this, both would
// spawn and fight over the slot's ports. The older one sees a newer number
// when its turn comes and stands down. File scope for the same reason as the
// two above.
static QHash<int, quint64> g_SlotLaunchGeneration;
// Since when each slot's launch has been on its way, until its worker is in
// the slot (VDEXCLALL): a stream still launching counts as one running when a
// real display's stream asks for the other displays off. A launch that ends
// without a worker leaves its entry, which stops counting after
// kLaunchingCountsMs.
static QHash<int, qint64> g_SlotLaunchingSinceMs;
static constexpr qint64 kLaunchingCountsMs = 60 * 1000;
// Set in main once the pool exists (VDEXCLALL): see there.
static std::function<bool(int)> g_OtherStreamOn;
static std::function<void(int)> g_RestoreKeptSoon;
static std::function<bool(const QString&, bool*)> g_KeptStreamed;
static std::function<void(const HttpRequest&, ResponseCallback)> g_StartHostAgain;
// The grace before the displays a real display's stream turned off come
// back, as the virtual display's (VirtualDisplayJob::kReleaseGraceMs).
static constexpr int kKeptReleaseGraceMs = 4000;

// The real display a native host stream of @p appId shows, by its display
// key (DisplayInfo::key, the monitor device path on Windows), or empty: a
// display's card, or an owner's app that opens on the primary display. Our
// virtual display and a gamescope are not "real displays" here (VDEXCLALL).
static QString screenKeyForApp(int appId)
{
    QString why;
    if (NativeHostBackend::isDisplayCard(appId))
        return NativeHostBackend::displayKeyForApp(appId, &why);
    if (NativeHostBackend::isHostAppCard(appId) &&
        NativeHostBackend::hostAppScreen() == NativeHostBackend::HostAppScreen::Primary) {
        const int primary = NativeHostBackend::primaryDisplayAppId(&why);
        if (primary > 0) return NativeHostBackend::displayKeyForApp(primary, &why);
    }
    return QString();
}
// The screen a stream of @p appId captures on a host whose apps run side by
// side (the native host), for the multi-session gate: two streams with one key
// show the same picture. "virtual" for our virtual display, by whichever card
// or app it is reached; "sign-in" for the console's sign-in screen; a display's
// key otherwise; MultiSessionGate::kAnyScreen when it cannot be worked out,
// which stands for every screen. Empty on any other host. Read as the stream
// starts: the primary display moves when the virtual display comes on.
static QString captureKeyFor(const QString& backendType, int appId)
{
    if (backendType != NativeHostBackend::typeName()) return QString();
    const QString virtualScreen = QStringLiteral("virtual");
    if (NativeHostBackend::usesVirtualDisplay(appId)) return virtualScreen;
    if (appId == NativeHostBackend::signInScreenAppId()) return QStringLiteral("sign-in");
    QString why;
    const int shown = appId == NativeHostBackend::remoteDesktopReturnAppId()
                          ? NativeHostBackend::primaryDisplayAppId(&why)
                          : appId;
    const QString key = shown > 0 ? NativeHostBackend::displayKeyForApp(shown, &why) : QString();
    if (key.isEmpty()) return QString::fromLatin1(MultiSessionGate::kAnyScreen);
    const QString virtualKey =
        NativeHostBackend::displayKeyForApp(NativeHostBackend::virtualDisplayAppId(), &why);
    if (!virtualKey.isEmpty() && key.compare(virtualKey, Qt::CaseInsensitive) == 0)
        return virtualScreen;
    return key;
}
// The quit commands of the native host's apps opened on "MoonlightWeb Virtual
// Display" since it came on: run when it goes off (setBeforeRelease), or the
// program would land on a physical screen — Big Picture full screen on the
// owner's monitor. Sunshine closes Big Picture at the stream's end too.
static QStringList g_HostAppCloseOnRelease;

// Load KEY=VALUE pairs from a .env file into the process environment.
// Supports PEM blocks: if a value starts with "-----BEGIN", lines are
// accumulated until "-----END" is found (multi-line key support).
// Called early in main() so that env vars (e.g. MW_CERT_KEY) are available
// before any certificate loading happens.
static void loadEnvFile()
{
    // Look for .env next to the executable first (production / installed build),
    // then at the project root — but only for a binary still inside that tree
    // (build/, build-dev/). PROJECT_ROOT is where the binary was COMPILED: an
    // installed package built on a machine that keeps its sources read that
    // tree's .env and took its MW_DOMAIN, so a DEV edition held its line on
    // production instead of staging (UM790Pro, 29/09/2026).
    const QString appDir = QCoreApplication::applicationDirPath();
    QString path = appDir + "/.env";
    if (!QFile::exists(path)) {
        const QString root = QDir::cleanPath(QStringLiteral(PROJECT_ROOT));
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
        const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
        const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
        const QString dir = QDir::cleanPath(appDir);
        if (dir.compare(root, cs) != 0 && !dir.startsWith(root + QLatin1Char('/'), cs)) return;
        path = root + QStringLiteral("/.env");
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return;

    int count = 0;
    while (!f.atEnd()) {
        QByteArray line = f.readLine().trimmed();
        if (line.isEmpty() || line.startsWith('#')) continue;

        int eq = line.indexOf('=');
        if (eq <= 0) continue;

        QByteArray key = line.left(eq).trimmed();
        QByteArray value = line.mid(eq + 1).trimmed();

        // Strip surrounding quotes
        if (value.size() >= 2 && value.startsWith('"') && value.endsWith('"'))
            value = value.mid(1, value.size() - 2);

        // PEM block: accumulate BEGIN..END lines.
        // After each END, check if another PEM block (e.g. intermediate
        // certificate) follows on the next non-blank line.  Keep consuming
        // until we hit a different variable or EOF.
        if (value.startsWith("-----BEGIN")) {
            QByteArray pem = value + '\n';
            bool more = true;
            while (more && !f.atEnd()) {
                QByteArray next = f.readLine().trimmed();
                pem += next + '\n';
                if (next.startsWith("-----END")) {
                    qint64 saved = f.pos();
                    QByteArray peek;
                    while (!f.atEnd()) {
                        peek = f.readLine().trimmed();
                        if (!peek.isEmpty() && !peek.startsWith('#')) break;
                    }
                    if (peek.startsWith("-----BEGIN")) {
                        pem += peek + '\n';
                    } else {
                        f.seek(saved);
                        more = false;
                    }
                }
            }
            qputenv(key, pem);
        } else {
            qputenv(key, value);
        }
        count++;
    }

    Logger::info(QString("[.env] Loaded %1 variables from %2").arg(count).arg(path));
}

// Apply compile-time embedded defaults (baked in by CI via CMake from repo
// secrets) for any of the project's own service settings the runtime
// environment / .env did not already provide. Lets the distributed build carry
// them without shipping a .env next to the executable. Runtime env and .env
// win; embedded values are only a fallback.
static void applyEmbeddedEnvDefaults()
{
    auto setIfEmpty = [](const char* key, const char* value) {
        if (qEnvironmentVariableIsEmpty(key)) qputenv(key, value);
    };
    (void)setIfEmpty; // may be unused when nothing was embedded at build time
#ifdef MW_DOMAIN
    setIfEmpty("MW_DOMAIN", MW_DOMAIN);
#endif
#ifdef MW_PDNS_TOKEN
    setIfEmpty("MW_PDNS_TOKEN", MW_PDNS_TOKEN);
#endif
}

// Version string baked in by CMake (MW_VERSION cache var, overridden by the
// release tag in CI); fallback for builds that bypass CMake. Never a release
// number: a build that does not know its version must not claim to be one —
// see the priority list in backend/CMakeLists.txt.
#ifndef MW_VERSION
#define MW_VERSION "0.0.0-dev"
#endif

// Forward Qt's qDebug/qInfo/qWarning/qCritical (emitted across modules) into the
// Logger so the windowless release build still records them in the log file —
// there is no console to print to.
static void mwMessageHandler(QtMsgType type, const QMessageLogContext&, const QString& msg)
{
    switch (type) {
    case QtDebugMsg: Logger::debug(msg); break;
    case QtInfoMsg: Logger::info(msg); break;
    case QtWarningMsg: Logger::warning(msg); break;
    default: Logger::error(msg); break; // Critical / Fatal
    }
}

// Write/refresh the Desktop shortcut that opens the admin page. The installer
// cannot know the runtime HTTPS port or the assigned domain, so the server owns
// the shortcut: it self-heals on every startup (and when Internet Access becomes
// ready). Skipped under a service supervisor (session 0 has the wrong desktop).
static void writeAdminShortcut(const QString& url)
{
    // Expose the resolved URL to the installer (post-install "open admin page"
    // action) regardless of the shortcut below.
    Provisioning::setInfo(QStringLiteral("admin_url"), url);
    if (!qEnvironmentVariableIsEmpty("MW_SERVICE")) return;
    const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (desktop.isEmpty()) return;
#if defined(Q_OS_LINUX)
    // No .url handler on Linux (it opens in a text editor). A Type=Link entry
    // renders a generic icon and, on GNOME, silently refuses to launch; a
    // Type=Application entry both shows the app icon (Icon=moonlightweb,
    // installed in the hicolor theme by the package) and launches reliably.
    // GNOME's desktop icons require the entry to be executable AND carry the gio
    // "trusted" metadata to launch without an "untrusted" prompt.
    //
    // Exec launches the binary itself, NOT the URL: the windowless app then
    // starts (when not running) or, when already running, its single-instance
    // logic surfaces the admin page — either way the user lands on Admin. This
    // is why the URL argument is unused here (it is still published for the
    // installer via Provisioning::setInfo above).
    Q_UNUSED(url);
    const QString exe = QCoreApplication::applicationFilePath();
    // Legacy name used before 2026-07 — remove it so only the "MoonlightWeb"
    // entry below remains on the desktop. A DEV identity writes its own
    // "MoonlightWebDev" entry beside it, never over it.
    QFile::remove(desktop + "/MoonlightWeb Admin.desktop");
    const QString name = mw::edition::displayName();
    const QString icon = mw::edition::isDevBuild() ? QStringLiteral("moonlightweb-dev")
                                                   : QStringLiteral("moonlightweb");
    const QString path = desktop + "/" + name + ".desktop";
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    f.write(("[Desktop Entry]\nVersion=1.0\nType=Application\nName=" + name + "\nExec=\"" + exe +
             "\"\nIcon=" + icon + "\nTerminal=false\n")
                .toUtf8());
    f.close();
    // Owner rwx + group/other r-x: launchable and (re)writable on the next port
    // change, but not world-writable.
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                    QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                                    QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                    QFileDevice::ExeOther);
    mw::startDetached(
        QStringLiteral("gio"),
        {QStringLiteral("set"), path, QStringLiteral("metadata::trusted"), QStringLiteral("true")});
#elif defined(Q_OS_WIN)
    // The Windows Desktop/Start-Menu shortcuts are .lnk files pointing at the
    // exe, created by the Inno Setup installer ([Icons]). Launching the exe both
    // starts the app (when down) and surfaces the admin page (when up), so there
    // is no runtime-port URL to self-heal here — only the published admin_url
    // above (used by the installer's post-install "open admin page" action).
    Q_UNUSED(url);
#else
    // macOS: the app is opened from its menu bar icon, the Dock or Applications,
    // and that is what opens the admin page signed in. Earlier versions also
    // kept a plain .url pointer on the Desktop: a file can carry no key, so it
    // is no longer written, and both names it has had are removed.
    Q_UNUSED(url);
    QFile::remove(desktop + "/MoonlightWeb Admin.url");
    QFile::remove(desktop + "/" + mw::edition::displayName() + ".url");
#endif
}

// True when a desktop session can show a browser/tray. Shared with the Sunshine
// installer (a headless box has no polkit agent to answer pkexec) and with the
// setup routes — see common/DesktopSession.h for the full rationale.
static bool hasGuiSession()
{
    return mw::hasDesktopSession();
}

// Pick the QPA platform plugin before QApplication exists. The server is
// windowless, but it is a QApplication (the tray needs QtWidgets), and Qt
// aborts at construction when the default xcb plugin finds no display:
//   "qt.qpa.plugin: Could not load the Qt platform plugin xcb"
// On a headless Linux box (server, container, systemd unit before login) the
// offscreen plugin runs the whole HTTP/streaming stack with no X11 or Wayland
// at all. An explicit QT_QPA_PLATFORM always wins — this only fills in a
// default.
//
// What is written is a fallback *list* ("xcb;offscreen"), not a single plugin:
// Qt walks it and keeps the first that initializes. Detecting the display
// ourselves cannot be made airtight — an X server that accepts the connection
// and then refuses the handshake (a gamescope session whose xauth cookie the
// autostart process never got) looks alive to any probe short of speaking X11 —
// and being wrong must not be fatal. With offscreen last, it never is: the
// plugin that cannot reach its display returns nullptr and Qt moves down the
// list instead of aborting. The order mirrors Qt's own preference, so a desktop
// still gets the platform it would have picked anyway.
//
// The packages ship libqoffscreen.so alongside libqxcb.so (EXTRA_PLATFORM_PLUGINS
// in .github/workflows/release.yml); if a hand-built Qt lacks it, Qt still emits
// its own diagnostic naming the plugins it did find.
#if defined(Q_OS_LINUX)
// Is a QPA platform plugin actually installed? Qt looks in
// QT_QPA_PLATFORM_PLUGIN_PATH (which points straight at a platforms directory),
// then QT_PLUGIN_PATH, then the plugins directory qt.conf names — inside an
// AppImage that is the AppDir's, not the build machine's.
static bool hasPlatformPlugin(const QString& name)
{
    const QString file = QStringLiteral("libq%1.so").arg(name);
    QStringList dirs;
    for (const char* var : {"QT_QPA_PLATFORM_PLUGIN_PATH", "QT_PLUGIN_PATH"}) {
        const QString value = qEnvironmentVariable(var);
        if (!value.isEmpty()) dirs += value.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    }
    dirs += QLibraryInfo::path(QLibraryInfo::PluginsPath);

    for (const QString& dir : std::as_const(dirs)) {
        if (QFile::exists(dir + QLatin1Char('/') + file)) return true;
        if (QFile::exists(dir + QStringLiteral("/platforms/") + file)) return true;
    }
    return false;
}
#endif

static void selectHeadlessPlatform()
{
#if defined(Q_OS_LINUX)
    if (!qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) return;

    QByteArray platforms;
    if (mw::hasDisplayServer()) {
        // Naming a plugin Qt cannot find costs a warning line on every launch,
        // and the Linux packages do not currently ship the Wayland client
        // plugins — so ask for wayland only when it is really there. That keeps
        // this function from having to agree with the packaging: whatever the
        // .deb, the .rpm, the AppImage or a distro's system Qt happens to
        // provide, the list adapts to it.
        //
        // Only wayland is gated this way, deliberately. A false negative here is
        // free (xcb serves the same session through XWayland), while the same
        // check on xcb would cost the tray on any Qt whose plugins sit somewhere
        // this lookup does not know about — so xcb stays unconditional and Qt's
        // own diagnostic remains the safety net for it.
        //
        // Two file names, one plugin: Qt 6.11 renamed libqwayland-generic.so to
        // libqwayland.so. Both register the platform name "wayland", and both
        // are in the wild — 6.11 is what CI builds against, while a distro
        // package still links whatever system Qt the distro ships.
        if (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") &&
            (hasPlatformPlugin(QStringLiteral("wayland")) ||
             hasPlatformPlugin(QStringLiteral("wayland-generic"))))
            platforms += "wayland;";
        if (!qEnvironmentVariableIsEmpty("DISPLAY")) platforms += "xcb;";
    }
    platforms += "offscreen";
    qputenv("QT_QPA_PLATFORM", platforms);
#endif
}

// True while the A-record checklist step is still open, i.e. some provisioning
// flow is waiting on it: the Windows installer's provisioning.json or the in-app
// setup wizard's /api/setup/apply. Both write the same status file, so the
// asynchronous completion handlers below don't need to know which one ran.
static bool arecordRunning()
{
    return Provisioning::stepStatus(QStringLiteral("arecord")) == QLatin1String("running");
}

// ── The running server, asked from another process ─────────────────────────
// A headless install has no admin page within reach: the operator is on SSH,
// and the browser that will use the server lives on another machine. `--status`
// and `--enable-internet` drive the *running* instance through the very routes
// the admin page calls, and print the result as plain text. The tray icon of a
// server that runs as a service, and a second launch, ask it the same way.
//
// They are queries against another process, so they run before the
// single-instance lock is taken and never start a server of their own. They
// go over the local channel (server/LocalChannel.h): a door of this machine,
// for this install's own programs, which is what says who is asking. No
// address does, so none of them goes through a network socket.

struct LocalReply
{
    bool ok = false;    // answered, AND with a 2xx
    int httpStatus = 0; // 0 when the request never got an answer
    QJsonObject json;   // parsed body (empty when not JSON)
    QString error;      // why it never got an answer, for a person to read
};

static QString localChannelEndpoint()
{
    return mw::localchannel::endpointFor(
        mw::localchannel::channelName(mw::edition::productName(), mw::edition::devFlag()),
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
}

// Where a caller looks for the running server, in order: this account's
// channel, then the machine's one of a service (Linux, macOS).
static QStringList localChannelEndpoints()
{
    return mw::localchannel::callerEndpoints(localChannelEndpoint(), mw::edition::isDevBuild(),
                                             mw::edition::devFlag());
}

// One request to the running server: a GET, or a POST when @p postBody is
// given. @p target is a route, with its query if it has one.
static LocalReply localRequest(const QString& target, const QByteArray& postBody = QByteArray(),
                               int timeoutMs = 15000)
{
    mw::localchannel::Request request;
    request.method = postBody.isNull() ? QStringLiteral("GET") : QStringLiteral("POST");
    const qsizetype mark = target.indexOf(QLatin1Char('?'));
    request.path = mark < 0 ? target : target.left(mark);
    if (mark >= 0) request.query = target.mid(mark + 1);
    request.body = postBody;

    LocalReply out;
    const mw::localchannel::Reply reply =
        mw::localchannel::requestFirst(localChannelEndpoints(), request, timeoutMs, &out.error);
    out.httpStatus = reply.status;
    out.json = QJsonDocument::fromJson(reply.body).object();
    out.ok = reply.status >= 200 && reply.status < 300;
    return out;
}

// Whether a server of this install answers on the channel.
static bool serverRunning()
{
    return localRequest(QStringLiteral("/api/health"), QByteArray(), 3000).ok;
}

// HTTPS port the running server answers on, or 0 when none does. Asked of the
// server itself: the port in this account's server.json is the one it last
// wrote, not always the one it holds now.
static quint16 findRunningHttpsPort()
{
    // A route that answers under --noadmin too: a booth's tray needs the port.
    const LocalReply status =
        localRequest(QStringLiteral("/api/server/status"), QByteArray(), 3000);
    if (!status.ok) return 0;
    const int port = status.json.value(QStringLiteral("https_port")).toInt(0);
    return port > 0 && port < 65536 ? static_cast<quint16>(port) : 0;
}

// Ask the running instance to surface the admin page: it redirects an existing
// browser tab to /admin via the control channel, or opens a fresh tab when no
// tab is connected. Unreachable when it could not be asked, so the caller can
// fall back to opening the browser itself; OpenHere when the instance has no
// desktop to start a browser on (a service), so the caller opens the page
// itself, as the account it runs as.
enum class FocusAnswer
{
    Unreachable,
    Done,
    OpenHere,
};

static FocusAnswer requestFocusAdmin()
{
    const LocalReply reply =
        localRequest(QStringLiteral("/api/local/focus"), QByteArrayLiteral("{}"), 3000);
    if (!reply.ok) return FocusAnswer::Unreachable;
    return reply.json.value(QStringLiteral("open_here")).toBool(false) ? FocusAnswer::OpenHere
                                                                       : FocusAnswer::Done;
}

// Whether something answers this install's port on this machine, asked the way
// any browser may ask (GET /api/health, which says nothing private). It grants
// nothing and is used for one thing: telling a server that is not running from
// one that runs under another account, whose channel this account cannot open.
// The certificate there is the self-signed local one, so it is not verified.
static bool answersOnThisMachine(quint16 persistedPort)
{
    QList<quint16> candidates{persistedPort};
    if (!candidates.contains(443)) candidates.append(443);
    for (quint16 p : candidates) {
        QNetworkAccessManager nam;
        QNetworkRequest req{QUrl(p == 443
                                     ? QStringLiteral("https://127.0.0.1/api/health")
                                     : QStringLiteral("https://127.0.0.1:%1/api/health").arg(p))};
        QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
        ssl.setPeerVerifyMode(QSslSocket::VerifyNone);
        req.setSslConfiguration(ssl);
        QNetworkReply* reply = nam.get(req);
        QObject::connect(reply, &QNetworkReply::sslErrors, reply,
                         [reply](const QList<QSslError>&) { reply->ignoreSslErrors(); });
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        timer.start(3000);
        loop.exec();
        const bool ok = timer.isActive() && reply->error() == QNetworkReply::NoError &&
                        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
        reply->deleteLater();
        if (ok) return true;
    }
    return false;
}

// What a command says when the running server could not be asked.
static QString notRunningText(quint16 persistedPort)
{
    if (answersOnThisMachine(persistedPort))
        return QStringLiteral(
            "MoonlightWeb is running under another account: run this command as that account\n"
            "(for the system service: with sudo).\n");
    return QStringLiteral("MoonlightWeb is not running — start it first "
                          "(sudo systemctl start moonlightweb).\n");
}

// The agreement the operator must accept before the machine is opened to the
// internet. Printed verbatim and sent verbatim as `consent_message`, so the
// audit log records the exact words that were shown — same contract as the
// wizard's checkbox text (frontend/js/ui/SetupView.js).
static const char* kCliInternetConsent =
    "By enabling Internet Access, you allow MoonlightWeb to stream from outside "
    "your local network, in a highly secure way. Streaming is direct, from this "
    "PC to the browser you invited. Your router is asked (UPnP) to open the "
    "streaming ports: one or two that every stream shares, and TCP 443 only "
    "while a browser on a network that lets nothing else out needs it. They "
    "carry nothing but the encrypted stream, and every connection on them has "
    "to authenticate first. A rendezvous server introduces the two sides, so "
    "nothing about this PC is published. No public DNS record, no certificate "
    "for this machine, and port 80 stays closed. Your public IP address is "
    "listed nowhere: only that server and whoever holds the link you sent ever "
    "see it. To learn its own public address, this PC asks a MoonlightWeb STUN "
    "server, or a public one (Google, Cloudflare) as a fallback. You can turn "
    "this off at any time from the Admin page. Sub-domains registered by "
    "v0.2.x are not cut off before January 2027. After that, each one keeps "
    "working until its current certificate expires.";

// stdin is a terminal — i.e. there is a human who can answer a prompt.
static bool stdinIsInteractive()
{
#if defined(Q_OS_WIN)
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(fileno(stdin)) != 0;
#endif
}

// `moonlightweb --status`: everything an operator needs to reach the server and
// to know what is still missing. Returns the process exit code.
static int runStatusCommand(quint16 persistedHttpsPort)
{
    QTextStream out(stdout);
    if (!serverRunning()) {
        if (answersOnThisMachine(persistedHttpsPort))
            out << notRunningText(persistedHttpsPort);
        else
            out << "MoonlightWeb is not running (nothing answers on this machine).\n"
                << "\n"
                << "  systemd:  sudo systemctl status moonlightweb\n"
                << "  logs:     ~/.local/share/MoonlightWeb/MoonlightWeb/logs/moonlightweb.log\n";
        out.flush();
        return 1;
    }

    const QJsonObject server = localRequest("/api/server/status").json;
    const QJsonObject setup = localRequest("/api/setup/status").json;
    const QJsonObject auth = localRequest("/api/auth/status").json;
    const QJsonObject inet = localRequest("/api/internet/status").json;

    const int httpsPort = setup.value("https_port").toInt(443);
    const QString portSuffix = httpsPort == 443 ? QString() : QStringLiteral(":%1").arg(httpsPort);
    const bool headless = setup.value("headless").toBool(false);

    out << "MoonlightWeb " << server.value("version").toString() << " — running";
    if (headless) out << " (headless)";
    out << "\n\n";

    out << "  This machine   https://localhost" << portSuffix << "\n";
    const QJsonArray localIps = inet.value("local_ips").toArray();
    bool firstIp = true;
    for (const QJsonValue& v : localIps) {
        out << (firstIp ? "  On your LAN    " : "                 ") << "https://" << v.toString()
            << portSuffix << "\n";
        firstIp = false;
    }

    const bool internetOn =
        inet.value("active").toBool(false) && !inet.value("domain").toString().isEmpty();
    // An install has no domain unless its owner configured one of their own: it
    // is reached through the rendezvous server instead. That address exists
    // nowhere else — nothing is published in DNS — so if this command does not
    // print it, its owner has no way to learn it.
    const QJsonObject rdv = inet.value("rendezvous").toObject();
    const QString rdvUrl = rdv.value("url").toString();
    const bool internetWanted = inet.value("internet_access_enabled").toBool(false);
    if (internetOn) {
        const int extPort = inet.value("external_https_port").toInt(443);
        out << "  From internet  https://" << inet.value("domain").toString()
            << (extPort == 443 ? QString() : QStringLiteral(":%1").arg(extPort)) << "\n";
        // Both are printed: the user's own domain needs a port forward to
        // answer, the rendezvous address answers without one.
        if (!rdvUrl.isEmpty()) out << "                 " << rdvUrl << "\n";
    } else if (!rdvUrl.isEmpty()) {
        out << "  From internet  " << rdvUrl << "\n";
        // Held connection, not a published record: while it is down the address
        // is correct and answers to nobody. Saying so beats printing a link that
        // silently fails.
        if (!rdv.value("online").toBool(false))
            out << "                 (the line to the rendezvous server is down — this address\n"
                << "                 will not answer until it comes back)\n";
    } else if (internetWanted) {
        out << "  From internet  starting up — no address claimed yet, retry in a moment\n";
    } else {
        out << "  From internet  off — enable it with:  moonlightweb --enable-internet\n";
        // Only worth probing (and only actionable) while the link is off: it
        // tells the operator up front whether enabling it will configure the
        // router by itself or need a port forward typed in by hand. Nothing on
        // the LAN depends on any of this.
        const QJsonObject upnp = localRequest("/api/internet/upnp-probe", QByteArray(), 10000).json;
        if (upnp.value("available").toBool(false))
            out << "                 a UPnP router answered — the port will be mapped for you\n";
        else
            out << "                 no UPnP router — you would have to forward TCP " << httpsPort
                << " to this\n"
                << "                 machine yourself (nothing to do for LAN use)\n";
    }

    out << "\n";
    // The PIN is what a browser on another device is asked for, once. Localhost
    // never needs it — which is exactly why a headless operator, who only ever
    // reaches the server from another device, has to be told about it here.
    // "------" is the sentinel for "no PIN set" (AuthManager::clearPin).
    const QString pin = auth.value("pin").toString();
    if (auth.value("admin_locked").toBool(false))
        out << "  Booth mode     on (--noadmin) — no admin page, no new device; restart\n"
            << "                 without the flag to change anything\n";
    else if (pin.isEmpty() || pin == QLatin1String("------"))
        out << "  Access PIN     none set — create one with:  moonlightweb --new-pin\n";
    else if (auth.value("pin_consumed").toBool(false))
        out << "  Access PIN     already used — issue a new one with:  moonlightweb --new-pin\n";
    else
        out << "  Access PIN     " << pin << "   (asked once per browser)\n";

    // The stream join PIN, when it exists (a 404 when it does not: no line).
    const LocalReply joinPin = localRequest(QStringLiteral("/api/admin/join-pin"));
    if (joinPin.ok) {
        if (joinPin.json.value("per_stream").toBool(false))
            out << (joinPin.json.value("enabled").toBool(false)
                        ? "  Join PIN       one for each stream, shown to whoever runs it\n"
                        : "  Join PIN       off: turn it on with:  moonlightweb --join-pin-on\n");
        else if (joinPin.json.value("enabled").toBool(false))
            out << "  Join PIN       " << joinPin.json.value("pin").toString()
                << "   (asked to start or join a stream)\n";
        else
            out << "  Join PIN       off — turn it on with:  moonlightweb --join-pin-on\n";
    }

    // The admin page is localhost-only, so on a headless host the LAN password is
    // the only way anyone reaches it. There is no built-in default: until one is
    // set the door is shut, and the operator has no other way to find that out.
    if (auth.value("remote_admin_enabled").toBool(false)) {
        if (auth.value("admin_password_set").toBool(false)) {
            out << "  Admin password set   (change it with:  moonlightweb "
                   "--set-admin-password,\n"
                << "                 remove it with:  moonlightweb --clear-admin-password)\n";
            if (auth.value("remote_admin_internet").toBool(false))
                out << "                 also accepted from the internet, through the link\n";
        } else
            out << "  Admin password none set — no computer on your network can open the admin\n"
                << "                 page. Set one with:  moonlightweb --set-admin-password\n";
    }

    const QJsonObject sun = setup.value("sunshine").toObject();
    if (headless)
        out << "  Sunshine       not applicable on a headless host — add your hosts by IP\n";
    else if (sun.value("installed").toBool(false))
        out << "  Sunshine       installed"
            << (sun.value("paired").toBool(false) ? ", paired\n" : ", not paired\n");

    out << "\n";
    out.flush();
    return 0;
}

// `moonlightweb --new-pin`: issue the PIN a browser on another device is asked
// for. On a headless host the admin page's "generate" button is out of reach
// (it is localhost-only, and localhost has no browser), so this is the only way
// to hand out access. Uses the non-revoking endpoint: existing devices keep
// their sessions.
static int runNewPinCommand(quint16 persistedHttpsPort)
{
    QTextStream out(stdout);
    if (!serverRunning()) {
        out << notRunningText(persistedHttpsPort);
        out.flush();
        return 1;
    }

    const LocalReply reply = localRequest("/api/admin/pin/generate", QByteArrayLiteral("{}"));
    if (!reply.ok) {
        out << "Failed: "
            << (reply.error.isEmpty() ? QStringLiteral("HTTP %1").arg(reply.httpStatus)
                                      : reply.error)
            << "\n";
        out.flush();
        return 1;
    }

    out << "\n  Access PIN     " << reply.json.value("pin").toString() << "\n"
        << "\n"
        << "  Enter it once in the browser of each device you want to allow.\n"
        << "  It is single-use: run this again for the next device.\n\n";
    out.flush();
    return 0;
}

// `moonlightweb --join-pin`, `--new-join-pin`, `--join-pin-on`, `--join-pin-off`:
// the PIN asked to start or join a stream (multi_session_pin), as its block on
// the admin page shows it. Written to standard output only. Under --noadmin it
// can be read, not changed.
enum class JoinPinVerb
{
    Show,
    New,
    On,
    Off,
};

static int runJoinPinCommand(quint16 persistedHttpsPort, JoinPinVerb verb)
{
    QTextStream out(stdout);
    if (!serverRunning()) {
        out << notRunningText(persistedHttpsPort);
        out.flush();
        return 1;
    }

    LocalReply reply;
    switch (verb) {
    case JoinPinVerb::Show: reply = localRequest(QStringLiteral("/api/admin/join-pin")); break;
    case JoinPinVerb::New:
        reply =
            localRequest(QStringLiteral("/api/admin/join-pin/regenerate"), QByteArrayLiteral("{}"));
        break;
    case JoinPinVerb::On:
        reply = localRequest(QStringLiteral("/api/admin/join-pin"),
                             QByteArrayLiteral("{\"enabled\":true}"));
        break;
    case JoinPinVerb::Off:
        reply = localRequest(QStringLiteral("/api/admin/join-pin"),
                             QByteArrayLiteral("{\"enabled\":false}"));
        break;
    }
    if (!reply.ok) {
        const QString error = reply.json.value("error").toString();
        if (reply.httpStatus == 404 && error == QLatin1String("not_found"))
            out << "The stream join PIN is not available: set multi_session_enabled and\n"
                << "multi_session_pin to true in server.json, then restart.\n";
        else if (error == QLatin1String("per_stream"))
            out << "Each stream has a PIN of its own (multi_session_pin_mode): whoever runs\n"
                << "a stream reads and renews its PIN on the stream's page.\n";
        else if (error == QLatin1String("admin_locked"))
            out << "Booth mode is on (--noadmin): the stream join PIN can be read, not\n"
                << "changed. Restart without the flag to change it.\n";
        else
            out << "Failed: "
                << (reply.error.isEmpty() ? QStringLiteral("HTTP %1").arg(reply.httpStatus)
                                          : reply.error)
                << "\n";
        out.flush();
        return 1;
    }

    if (reply.json.value("per_stream").toBool(false) && reply.json.value("enabled").toBool(false))
        out << "\n  Stream join PIN   on: each stream has a PIN of its own.\n"
            << "  Whoever runs a stream reads it on the stream's page and gives it to\n"
            << "  those who join. Starting a stream asks for none.\n\n";
    else if (reply.json.value("enabled").toBool(false))
        out << "\n  Stream join PIN   " << reply.json.value("pin").toString() << "\n\n"
            << "  Asked to start or join a stream, on every device.\n\n";
    else
        out << "\n  Stream join PIN   off — no PIN is asked to start or join a stream.\n"
            << "  Turn it on with:  moonlightweb --join-pin-on\n\n";
    out.flush();
    return 0;
}

// Read a secret from the terminal without echoing it. When stdin is a pipe
// (the installer feeding a password it already collected) the line is simply
// read: there is no terminal to turn echo off on.
static QString readSecretFromStdin(const QString& prompt)
{
    QTextStream out(stdout);
    QTextStream in(stdin);

    if (!stdinIsInteractive()) return in.readLine();

    out << prompt;
    out.flush();

#if defined(Q_OS_WIN)
    HANDLE handle = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    const bool saved = GetConsoleMode(handle, &mode) != 0;
    if (saved) SetConsoleMode(handle, mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
    const QString line = in.readLine();
    if (saved) SetConsoleMode(handle, mode);
#else
    termios saved{};
    const bool haveTermios = tcgetattr(fileno(stdin), &saved) == 0;
    if (haveTermios) {
        termios quiet = saved;
        quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(fileno(stdin), TCSAFLUSH, &quiet);
    }
    const QString line = in.readLine();
    if (haveTermios) tcsetattr(fileno(stdin), TCSAFLUSH, &saved);
#endif

    // The user's Enter never reached the screen, so end the line ourselves.
    out << "\n";
    out.flush();
    return line;
}

// `moonlightweb --set-admin-password`: set (or replace) the password a computer
// on the LAN spends to open the admin page.
//
// There is no built-in default password, so on a headless host this is the only
// way to open that door at all: the admin page it guards is localhost-only, and
// a headless box has no browser to open it with. Replacing the password signs
// out every machine that unlocked with the old one.
static int runSetAdminPasswordCommand(quint16 persistedHttpsPort)
{
    QTextStream out(stdout);
    if (!serverRunning()) {
        out << notRunningText(persistedHttpsPort);
        out.flush();
        return 1;
    }

    const QString password = readSecretFromStdin(QStringLiteral("New admin password: "));
    if (password.size() < AuthManager::MIN_ADMIN_PASSWORD_LEN) {
        out << "Too short — the password must be at least " << AuthManager::MIN_ADMIN_PASSWORD_LEN
            << " characters. Nothing was changed.\n";
        out.flush();
        return 1;
    }
    // Only worth confirming when a human typed it blind; a piped password was
    // already confirmed by whatever collected it.
    if (stdinIsInteractive() && readSecretFromStdin(QStringLiteral("Repeat it: ")) != password) {
        out << "The two entries differ — nothing was changed.\n";
        out.flush();
        return 1;
    }

    QJsonObject body;
    body["password"] = password;
    // Setting a password is what the door is for: an operator running this means
    // to allow the unlock, so make sure the toggle is not left off.
    body["enabled"] = true;

    const LocalReply reply =
        localRequest("/api/admin/password", QJsonDocument(body).toJson(QJsonDocument::Compact));
    if (!reply.ok) {
        const QString apiError = reply.json.value("error").toString();
        out << "Failed: "
            << (!apiError.isEmpty()
                    ? apiError
                    : (reply.error.isEmpty() ? QStringLiteral("HTTP %1").arg(reply.httpStatus)
                                             : reply.error))
            << "\n";
        out.flush();
        return 1;
    }

    out << "\n  Admin password set.\n"
        << "\n"
        << "  A computer on this network can now open the admin page at the server's\n"
        << "  URL and unlock it with this password. Machines that used a previous\n"
        << "  password have been signed out.\n\n";
    out.flush();
    return 0;
}

// `moonlightweb --clear-admin-password`: forget the password, so no other
// computer can open the admin page until a new one is set. Asks first unless
// --yes is given.
static int runClearAdminPasswordCommand(quint16 persistedHttpsPort, bool assumeYes)
{
    QTextStream out(stdout);
    if (!serverRunning()) {
        out << notRunningText(persistedHttpsPort);
        out.flush();
        return 1;
    }

    if (!assumeYes) {
        out << "Remove the admin password? No other computer will be able to open the\n"
               "admin page until a new one is set. Type yes to confirm: ";
        out.flush();
        QTextStream in(stdin);
        if (in.readLine().trimmed().compare(QStringLiteral("yes"), Qt::CaseInsensitive) != 0) {
            out << "Nothing was changed.\n";
            out.flush();
            return 1;
        }
    }

    QJsonObject body;
    body["clear"] = true;
    const LocalReply reply =
        localRequest("/api/admin/password", QJsonDocument(body).toJson(QJsonDocument::Compact));
    if (!reply.ok) {
        const QString apiError = reply.json.value("error").toString();
        out << "Failed: "
            << (!apiError.isEmpty()
                    ? apiError
                    : (reply.error.isEmpty() ? QStringLiteral("HTTP %1").arg(reply.httpStatus)
                                             : reply.error))
            << "\n";
        out.flush();
        return 1;
    }

    out << "\n  Admin password removed.\n"
        << "\n"
        << "  Only this machine can open the admin page now. Machines that unlocked it\n"
        << "  with the password have been signed out of it.\n\n";
    out.flush();
    return 0;
}

// `moonlightweb --max-allowed-frame-rate 60 --max-allowed-bitrate 40
//  --max-allowed-stream-resolution 1920x1080`: the administrator's ceilings
// (AppSettings::streamLimits), written by the running instance into its own
// server.json — a service runs as another user, with a file of its own.
// Each is optional; 0 lifts it. Every stream started afterwards holds to them.
static int runStreamLimitsCommand(quint16 persistedHttpsPort, const std::optional<QString>& fps,
                                  const std::optional<QString>& mbps,
                                  const std::optional<QString>& resolution)
{
    QTextStream out(stdout);
    QJsonObject body;
    const auto number = [](const QString& text) {
        bool ok = false;
        const int n = text.trimmed().toInt(&ok);
        return ok && n >= 0 && n <= AppSettings::kLimitMax ? n : -1;
    };
    if (fps) {
        const int n = number(*fps);
        if (n < 0) {
            out << "--max-allowed-frame-rate takes a whole number of frames per second "
                   "(0 for no limit). Nothing was changed.\n";
            out.flush();
            return 1;
        }
        body["max_allowed_frame_rate"] = n;
    }
    if (mbps) {
        const int n = number(*mbps);
        if (n < 0) {
            out << "--max-allowed-bitrate takes a whole number of Mbps (0 for no limit). "
                   "Nothing was changed.\n";
            out.flush();
            return 1;
        }
        body["max_allowed_bitrate"] = n;
    }
    if (resolution) {
        int w = 0, h = 0;
        if (!AppSettings::parseStreamResolution(*resolution, &w, &h)) {
            out << "--max-allowed-stream-resolution takes WIDTHxHEIGHT: 1920x1080, 1920 (a\n"
                   "1920x1920 box), 0x1440 (the height only), 0 for no limit. Nothing was "
                   "changed.\n";
            out.flush();
            return 1;
        }
        body["max_allowed_stream_resolution"] = AppSettings::streamResolutionText(w, h);
    }

    if (!serverRunning()) {
        out << notRunningText(persistedHttpsPort);
        out.flush();
        return 1;
    }
    const LocalReply reply =
        localRequest("/api/settings/streaming", QJsonDocument(body).toJson(QJsonDocument::Compact));
    if (!reply.ok) {
        const QString apiError = reply.json.value("error").toString();
        out << "Failed: "
            << (!apiError.isEmpty()
                    ? apiError
                    : (reply.error.isEmpty() ? QStringLiteral("HTTP %1").arg(reply.httpStatus)
                                             : reply.error))
            << "\n";
        out.flush();
        return 1;
    }

    // What the instance holds now, all three, read back.
    const QJsonObject now = localRequest("/api/settings/streaming", QByteArray(), 10000).json;
    const auto shown = [](int v, const char* unit) {
        return v > 0 ? QStringLiteral("%1 %2").arg(v).arg(QLatin1String(unit))
                     : QStringLiteral("no limit");
    };
    const int w = now.value("max_allowed_stream_width").toInt(0);
    const int h = now.value("max_allowed_stream_height").toInt(0);
    out << "\n  Frame rate     " << shown(now.value("max_allowed_frame_rate").toInt(0), "FPS")
        << "\n  Bitrate        " << shown(now.value("max_allowed_bitrate").toInt(0), "Mbps")
        << "\n  Resolution     "
        << (w > 0 || h > 0 ? AppSettings::streamResolutionText(w, h) +
                                 (w > 0 && h > 0 ? QString()
                                  : w > 0        ? QStringLiteral(" (the width only)")
                                                 : QStringLiteral(" (the height only)"))
                           : QStringLiteral("no limit"))
        << "\n\n  Every stream started from now on is held to these, whatever the\n"
        << "  viewer's Settings say. A stream already running keeps its own.\n\n";
    out.flush();
    return 0;
}

// `moonlightweb --allow-viewer-microphone on|off`: whether this host takes a
// viewer's microphone at all (issue #69, AppSettings::viewerMicAllowed),
// written by the running instance into its own server.json, like the
// ceilings above. Off also closes the microphones of the streams running.
static int runViewerMicCommand(quint16 persistedHttpsPort, const QString& value)
{
    QTextStream out(stdout);
    const QString v = value.trimmed().toLower();
    bool allowed = false;
    if (v == QLatin1String("on"))
        allowed = true;
    else if (v != QLatin1String("off")) {
        out << "--allow-viewer-microphone takes on or off. Nothing was changed.\n";
        out.flush();
        return 1;
    }
    if (!serverRunning()) {
        out << notRunningText(persistedHttpsPort);
        out.flush();
        return 1;
    }
    QJsonObject body;
    body["viewer_mic_allowed"] = allowed;
    const LocalReply reply =
        localRequest("/api/settings/streaming", QJsonDocument(body).toJson(QJsonDocument::Compact));
    if (!reply.ok) {
        const QString apiError = reply.json.value("error").toString();
        out << "Failed: "
            << (!apiError.isEmpty()
                    ? apiError
                    : (reply.error.isEmpty() ? QStringLiteral("HTTP %1").arg(reply.httpStatus)
                                             : reply.error))
            << "\n";
        out.flush();
        return 1;
    }
    // Read back: what the instance holds now.
    const QJsonObject now = localRequest("/api/settings/streaming", QByteArray(), 10000).json;
    out << (now.value("viewer_mic_allowed").toBool(true)
                ? "\n  Viewers' microphones are accepted: a viewer who turns theirs on is heard\n"
                  "  by this PC's apps, when the stream is of this PC.\n\n"
                : "\n  Viewers' microphones are refused: no stream takes one, whatever the\n"
                  "  viewer's Settings say, and the streams already running lost theirs.\n\n");
    out.flush();
    return 0;
}

// `moonlightweb --enable-internet`: record the operator's consent and enable
// the Internet link. A legacy instance re-publishes its sub-domain and renews
// its certificate; a fresh one authorizes the per-session router mapping and
// nothing more. Says plainly what to forward by hand when no UPnP-IGD answers.
// Returns the process exit code.
static int runEnableInternetCommand(quint16 persistedHttpsPort, bool assumeYes)
{
    QTextStream out(stdout);
    // Before the agreement is shown: there is nothing here to agree to.
    if (mw::edition::lanOnly()) {
        out << mw::edition::lanOnlyRefusal() << "\n";
        out.flush();
        return 1;
    }
    if (!serverRunning()) {
        out << notRunningText(persistedHttpsPort);
        out.flush();
        return 1;
    }

    out << "\n" << kCliInternetConsent << "\n\n";
    if (!assumeYes) {
        if (!stdinIsInteractive()) {
            out << "Re-run with --yes to accept this and continue.\n";
            out.flush();
            return 1;
        }
        out << "Type 'yes' to continue: ";
        out.flush();
        QTextStream in(stdin);
        if (in.readLine().trimmed().compare(QStringLiteral("yes"), Qt::CaseInsensitive) != 0) {
            out << "Cancelled — nothing was registered.\n";
            out.flush();
            return 1;
        }
    }

    // Probe the router before enabling, so the closing advice is accurate even
    // if the enable itself half-fails.
    const bool upnp = localRequest("/api/internet/upnp-probe", QByteArray(), 10000)
                          .json.value("available")
                          .toBool(false);

    QJsonObject body;
    body["internet_access_enabled"] = true;
    body["consent_message"] = QString::fromUtf8(kCliInternetConsent);
    out << "\nEnabling the Internet link…\n";
    out.flush();

    // Generous: the handler runs STUN detection and asks the router, both
    // network round-trips with their own timeouts.
    const LocalReply reply = localRequest(
        "/api/internet/enable", QJsonDocument(body).toJson(QJsonDocument::Compact), 180000);
    if (!reply.ok) {
        out << "Failed: "
            << (reply.error.isEmpty() ? QStringLiteral("HTTP %1").arg(reply.httpStatus)
                                      : reply.error)
            << "\n";
        out.flush();
        return 1;
    }

    const QJsonObject st = reply.json;
    const QString domain = st.value("domain").toString();
    const int extPort = st.value("external_https_port").toInt(443);
    const QString extSuffix = extPort == 443 ? QString() : QStringLiteral(":%1").arg(extPort);

    if (!st.value("active").toBool(false)) {
        out << "Failed: " << st.value("last_error").toString(QStringLiteral("unknown error"))
            << "\n";
        out.flush();
        return 1;
    }

    if (domain.isEmpty()) {
        // Nothing is published — the link only authorizes the per-session
        // router mapping. The remote entry point arrives with the introduction
        // server.
        out << "\n  Internet link  enabled — streaming sessions may open a router port"
            << (upnp ? " (UPnP gateway found).\n"
                     : ".\n                 No UPnP gateway answered: remote streams will need a "
                       "manual port forward.\n");
        out << "  Web interface  stays on the LAN address (no sub-domain is registered,\n"
            << "                 no certificate is issued, port 80 stays closed).\n";
    } else {
        out << "\n  Public URL     https://" << domain << extSuffix << "\n";

        out << "\n";
        if (upnp) {
            out << "  Router         UPnP gateway found — port " << extPort
                << "/tcp mapped automatically.\n";
        } else {
            // The only manual step on a headless internet install, and the one
            // that silently breaks everything when skipped. Spell it out.
            out << "  Router         no UPnP gateway answered. Forward this port by hand in your\n"
                << "                 router's admin page, or the public URL will not resolve to\n"
                << "                 this machine:\n"
                << "\n"
                << "                     TCP " << extPort << "  ->  "
                << st.value("local_ip").toString() << ":" << st.value("https_port").toInt(443)
                << "\n";
        }
    }
    out << "\n";
    out.flush();
    return 0;
}

// ── Tray-only client ────────────────────────────────────────────────────────
//
// A MoonlightWeb that already runs where nobody can see it still deserves a
// tray icon on the desktop: the Windows NSSM service lives in session 0, whose
// desktop no user is ever logged into, and a systemd unit has no session at
// all. Both draw their tray into the void — which is why a machine running the
// service showed no icon after a reboot even though the logon task fired.
//
// So a launch that loses the single-instance lock does not always exit. When
// the instance that owns the lock is headless and *this* one has a desktop, it
// stays alive with nothing but the tray, pointed at the loopback URL of the
// server it decorates.
//
// Guards, in order: only in a desktop session (a second service launch must
// still exit), only one client at a time (its own lock file — otherwise every
// desktop launch would stack another icon), and only when the running instance
// draws no tray of its own (else a plain desktop install would show two).

#ifdef Q_OS_WIN
// True when the process holding the single-instance lock cannot possibly have
// drawn a tray icon on THIS desktop: it lives in another Windows session (a
// service in session 0, whose desktop nobody is ever logged into), or it runs
// under an account this process may not even query — which amounts to the same
// thing.
//
// Asking Windows beats asking the server: it also works against an instance too
// old to report `headless` in /api/setup/status (≤ 0.2.3).
//
// One deliberate false positive: an elevated instance in our own session is
// unqueryable too, so a copy started with "Run as administrator" would get a
// second icon from us. Degenerate and purely cosmetic — not worth enumerating
// the SCM to rule out.
static bool lockOwnerHasNoDesktopHere(const QLockFile& lock)
{
    qint64 pid = 0;
    QString host, appName;
    if (!lock.getLockInfo(&pid, &host, &appName) || pid <= 0) return false;

    DWORD ourSession = 0;
    DWORD theirSession = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &ourSession)) return false;
    if (!ProcessIdToSessionId(static_cast<DWORD>(pid), &theirSession))
        return true; // ERROR_ACCESS_DENIED: a service, or another user's process
    return theirSession != ourSession;
}
#endif

// Wait without a running event loop of our own.
static void waitMs(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// `moonlightweb --open-link` / `--print-link`: the link this machine's owner
// opens its pages with, asked of the running instance — the admin page, or the
// front door of a booth. It carries a key made for it at that moment, good once
// and for ten minutes. Printed, it goes to the terminal that asked. Opened, the
// browser is given this machine's handoff page instead (open=1), with a nonce
// made for the account this command runs as, which that page trades for the
// link (server/OwnerHandoff.h). Neither is ever written to a log.
//
// @p fallback: when the owner's link could not be opened, open this machine's
// admin page without a key instead, once (server/OwnerLinkOpen.h). The
// installer's last page has nobody to read why nothing opened.
static int runOwnerLinkCommand(quint16 persistedHttpsPort, bool print, bool fallback)
{
    QTextStream out(stdout);
    OwnerLinkOpen::Deps deps;
    deps.running = [] { return serverRunning(); };
    deps.booth = [] {
        return localRequest(QStringLiteral("/api/auth/status"), QByteArray(), 5000)
            .json.value("admin_locked")
            .toBool(false);
    };
    deps.ask = [](const QString& target) {
        const LocalReply reply = localRequest(target, QByteArray(), 5000);
        OwnerLinkOpen::Reply r;
        r.ok = reply.ok;
        r.httpStatus = reply.httpStatus;
        r.error = reply.error;
        r.url = reply.json.value("url").toString();
        r.pending = reply.json.value("pending").toBool(false);
        return r;
    };
    deps.pause = [](int ms) { waitMs(ms); };
    deps.open = [](const QString& url) { mw::openInBrowser(url); };
    deps.say = [&out](const QString& text) {
        out << text;
        out.flush();
    };
    deps.log = [](bool warning, const QString& line) {
        if (warning)
            Logger::warning(line);
        else
            Logger::info(line);
    };
    OwnerLinkOpen::Options options;
    options.print = print;
    options.fallback = fallback;
    options.fallbackUrl = OwnerLinkOpen::keylessAdminUrl(persistedHttpsPort);
    options.notRunningText = notRunningText(persistedHttpsPort);
    return OwnerLinkOpen::run(deps, options);
}

// `moonlightweb --wait-link`: returns once the running server knows which link
// --open-link would open, or once waiting longer would not help
// (server/OwnerLinkWait.h). For the installer's last page, which restarts the
// server seconds before it offers that link. It asks for no link and prints
// none: 0 when the link is settled, 1 when the wait ended without that.
static int runWaitLinkCommand()
{
    using namespace OwnerLinkWait;
    QElapsedTimer clock;
    clock.start();
    bool everAnswered = false;
    for (;;) {
        const LocalReply reply =
            localRequest(QStringLiteral("/api/server/remote-link?probe=1"), QByteArray(), 5000);
        Answer answer = Answer::Silent;
        if (reply.ok)
            answer = reply.json.value("pending").toBool(false) ? Answer::Pending : Answer::Settled;
        // Answered with something else, or a server of another account, which
        // this one cannot ask: neither changes by asking again.
        else if (reply.httpStatus != 0 ||
                 reply.error == QLatin1String(mw::localchannel::kOtherAccount))
            answer = Answer::Refused;
        everAnswered = everAnswered || answer != Answer::Silent;
        switch (OwnerLinkWait::next(answer, everAnswered, clock.elapsed())) {
        case Next::Done: return 0;
        case Next::GiveUp: return 1;
        case Next::AskAgain: break;
        }
        waitMs(kPauseMs);
    }
}

// `moonlightweb --local-request "<METHOD> <path>"`: one request to the running
// server over its local channel, for a script of this machine: a bench, a
// health check (server/LocalRequest.h). The answer's body goes to standard
// output, alone, and only for a yes; its status to standard error. A body to
// send is read from standard input, never from the command line.
static int runLocalRequestCommand(const QString& value)
{
    QTextStream err(stderr);
    const std::optional<LocalRequest::Asked> asked = LocalRequest::parse(value);
    // Decided here, before the channel is opened.
    if (!asked || !LocalRequest::allowed(*asked)) {
        err << "Not a request this command asks: one method and one exact path, of the few "
               "it knows.\n";
        return 1;
    }

    // A null body asks with GET (localRequest): a POST always has one, empty
    // when nothing is piped in.
    QByteArray body;
    if (asked->method == QLatin1String("POST")) {
        QFile in;
        if (in.open(stdin, QIODevice::ReadOnly)) body = in.read(LocalRequest::maxBodyBytes() + 1);
        if (body.size() > LocalRequest::maxBodyBytes()) {
            err << "The body is larger than one request carries.\n";
            return 1;
        }
        if (body.trimmed().isEmpty()) body = QByteArrayLiteral("{}");
    }

    mw::localchannel::Request request;
    request.method = asked->method;
    request.path = asked->path;
    request.body = body;
    QString why;
    const mw::localchannel::Reply reply =
        mw::localchannel::requestFirst(localChannelEndpoints(), request, 30000, &why);
    if (reply.status == 0) {
        err << "No answer: " << why << "\n";
        return 1;
    }
    err << "HTTP " << reply.status << "\n";
    err.flush();
    const int code = LocalRequest::exitCodeFor(reply.status);
    // A refusal's body is not shown: the status says it.
    if (code == 0) {
        QFile out;
        if (out.open(stdout, QIODevice::WriteOnly)) {
            out.write(LocalRequest::printable(*asked, reply.body));
            out.write("\n");
        }
    }
    return code;
}

// Loopback URL for the tray entries. "localhost", not 127.0.0.1: the loopback
// certificate carries localhost as a SAN, so the browser only has to accept a
// self-signed certificate, not a name mismatch on top of it. It carries no key:
// it is what is left when the server could not be asked for a link.
static QUrl trayClientUrl(quint16 httpsPort, const QString& path)
{
    return QUrl(httpsPort == 443
                    ? QStringLiteral("https://localhost") + path
                    : QStringLiteral("https://localhost:%1%2").arg(httpsPort).arg(path));
}

static int runTrayClient(QApplication& app, bool ownerHasNoDesktopHere)
{
    QLockFile trayLock(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                       "/moonlightweb-tray.lock");
    trayLock.setStaleLockTime(0); // stale detection by PID liveness only
    if (!trayLock.tryLock(100)) {
        Logger::info("A tray client is already running — nothing to do");
        return 0;
    }

    // At logon the service and this process start within the same second, and
    // the service's channel opens a few seconds later, once its routes are all
    // in place. Give it time before concluding that nothing is there. A channel
    // that is not there yet answers at once, so this costs nothing in the
    // common case.
    quint16 port = 0;
    for (int attempt = 0; attempt < 10 && port == 0; ++attempt) {
        if (attempt > 0) waitMs(2000);
        port = findRunningHttpsPort();
    }
    if (port == 0) {
        Logger::info("No tray client: the instance holding the lock never answered on its "
                     "local channel");
        return 0;
    }

    // Second opinion for the platforms with no session check of their own (a
    // systemd --user unit started outside a graphical session): the running
    // instance says itself whether it has a desktop to draw on.
    if (!ownerHasNoDesktopHere) {
        const LocalReply setup =
            localRequest(QStringLiteral("/api/setup/status"), QByteArray(), 5000);
        if (!setup.ok || !setup.json.value("headless").toBool(false)) {
            Logger::info("No tray client: the running instance has a desktop and its own tray");
            return 0;
        }
    }

    Logger::info(QStringLiteral("Tray-only client for the headless instance on port %1").arg(port));

    TrayManager tray(nullptr);
    tray.setClientMode(true);
    // A service started with --noadmin: its tray offers nothing that changes it.
    {
        const LocalReply status =
            localRequest(QStringLiteral("/api/auth/status"), QByteArray(), 5000);
        tray.setAdminLocked(status.ok && status.json.value("admin_locked").toBool(false));
    }
    tray.setUrlProvider([&port](const QString& path) { return trayClientUrl(port, path); });

    // The internet link has to be asked for rather than computed: this process
    // has no rendezvous line and no settings of its own, it only decorates a
    // server it cannot see. Asked at the moment the entry is clicked, so a
    // blocking call is acceptable — and given a short budget so a wedged server
    // cannot freeze the menu. Empty on any failure, which is the same answer as
    // "no internet way in": the entry falls back to this machine's own address.
    // What it opens is the handoff page (open=1), with a nonce made for the
    // account this tray runs as (server/OwnerHandoff.h).
    tray.setRemoteLinkProvider([](const QString& path) -> QString {
        // Sent raw: the server accepts one plain path segment and nothing else,
        // so there is never anything here that needs escaping.
        const QString query =
            QStringLiteral("?open=1") + (path.isEmpty() ? QString() : QStringLiteral("&p=") + path);
        const LocalReply reply =
            localRequest(QStringLiteral("/api/server/remote-link") + query, QByteArray(), 2000);
        return reply.ok ? reply.json.value(QStringLiteral("url")).toString() : QString();
    });

    // Restart / Quit act on the server we decorate, not on this tray. We reach it
    // the same way the command line reaches an admin route: over the local
    // channel. The server then exits on its own — its supervisor respawns it for
    // a restart, or lets it stay down for a quit — so no elevation and no SCM
    // rights are needed here.
    tray.setRestartHandler(
        []() { localRequest(QStringLiteral("/api/system/restart"), QByteArrayLiteral("{}")); });
    tray.setQuitHandler(
        []() { localRequest(QStringLiteral("/api/system/quit"), QByteArrayLiteral("{}")); });
    // Disconnect: the stream a menu line stands for, by its id (issue #42).
    tray.setDisconnectHandler([](const QString& id) {
        return localRequest(QStringLiteral("/api/server/stream-disconnect"),
                            QJsonDocument(QJsonObject{{QStringLiteral("id"), id}})
                                .toJson(QJsonDocument::Compact))
            .ok;
    });

    // Who is watching the screen this tray sits on. The server keeps that
    // answer — this process has no slot table, no sessions and no settings —
    // so it is asked for over the same channel as everything else, on a short
    // budget: a wedged server must cost the icon nothing but a stale count, and
    // an unanswered poll simply reports nobody rather than inventing viewers.
    tray.setActivityProvider(
        []() -> StreamActivity {
            const LocalReply reply =
                localRequest(QStringLiteral("/api/server/stream-activity"), QByteArray(), 2000);
            if (!reply.ok) {
                StreamActivity unknown;
                unknown.valid = false;
                return unknown;
            }
            return StreamActivity::fromJson(reply.json);
        },
        2000);

    if (!tray.init()) {
        Logger::warning("Tray client: no system tray available — exiting");
        return 0;
    }

    // Follow the server if it moves: a port-parity rebind or a service restart
    // on a fallback port would otherwise leave the tray pointing at nothing.
    // And do not outlive it: an icon for a server that is gone (service stopped
    // or uninstalled) is worse than no icon — it would also sit next to the
    // tray of whatever instance takes the lock next. A service restart is a
    // matter of seconds, so only a sustained silence counts.
    int silentPolls = 0;
    QTimer portPoll;
    portPoll.setInterval(60000);
    QObject::connect(&portPoll, &QTimer::timeout, &app, [&port, &silentPolls]() {
        const quint16 p = findRunningHttpsPort();
        if (p == 0) {
            if (++silentPolls < 5) return;
            Logger::info("Tray client: the server has been gone for 5 minutes — quitting");
            QApplication::quit();
            return;
        }
        silentPolls = 0;
        if (p == port) return;
        Logger::info(QStringLiteral("Tray client: server moved to port %1").arg(p));
        port = p;
    });
    portPoll.start();

    return app.exec();
}

// Does @p h advertise support for codec @p c?
//
// Uses the canonical SCM_MASK_* values (Limelight.h). The old GFE-era literals
// (HEVC 0x02, AV1 0x20) are wrong for Sunshine, which reports HEVC at 0x100 and
// AV1 at 0x10000 → HEVC/AV1 were seen as unsupported.
static bool hostSupportsCodec(NvComputer* h, VideoCodec c)
{
    const int support = h->serverCodecModeSupport;
    switch (c) {
    case VideoCodec::H264: return (support & SCM_MASK_H264) != 0;
    case VideoCodec::HEVC: return (support & SCM_MASK_HEVC) != 0;
    case VideoCodec::AV1: return (support & SCM_MASK_AV1) != 0;
    default: return true;
    }
}

// Filter a transport list by codec compatibility.
//
// Rules:
//   - H.264 works on all transports.
//   - HEVC and AV1 are skipped for MediaTrack modes (<video> element codec
//     support varies across browsers; DataChannel WebCodecs is more reliable).
//   - If the host doesn't support the selected codec, try H.264 instead (if the
//     host supports it).
//
// Shared by the owner's /start and a player's join so both walk the same chain.
static QStringList filterTransportsByCodec(const QStringList& transports, VideoCodec codec,
                                           NvComputer* h)
{
    // Determine effective codec (resolve Auto → HEVC if host supports)
    VideoCodec effective = codec;
    if (effective == VideoCodec::Auto)
        effective = hostSupportsCodec(h, VideoCodec::HEVC) ? VideoCodec::HEVC : VideoCodec::H264;

    // If host doesn't support the effective codec, fall back to H.264
    if (!hostSupportsCodec(h, effective)) {
        if (hostSupportsCodec(h, VideoCodec::H264)) {
            qInfo() << "[Auto] Codec" << static_cast<int>(effective)
                    << "not supported by host, falling back to H.264";
            effective = VideoCodec::H264;
        } else {
            qWarning() << "[Auto] Host supports NO video codec!";
            return transports; // Return all, let it fail naturally
        }
    }

    qInfo() << "[Auto] Effective codec:" << static_cast<int>(effective);

    QStringList result;
    for (const auto& t : transports) {
        if ((effective == VideoCodec::AV1 || effective == VideoCodec::HEVC) &&
            t.startsWith("webrtc-media")) {
            qInfo() << "[Auto] Skipping" << t << "(MediaTrack only supports H.264, codec is"
                    << static_cast<int>(effective) << ")";
            continue; // Skip non-H.264 codecs on MediaTrack
        }
        // Note: with video enhancement ON, MediaTrack is NOT skipped — it is
        // kept as a last resort (ordered last by TransportPriorities) and
        // streams WITHOUT enhancement (<video> cannot be processed by WebGPU).
        // The ordering is handled in orderedTransports().
        result.append(t);
    }
    return result;
}

// Where a stream's browser is, for the ICE plan. The socket peer answers it for
// a browser that reaches us itself. Behind a reverse proxy — Tailscale Funnel,
// cloudflared, nginx, on this machine or elsewhere on the LAN — the peer is the
// proxy, and a phone on 4G would read as loopback or LAN: no STUN, no ICE-TCP,
// and a UDP rung that can only reach it by luck. Two signs of a proxy: a
// loopback peer under a name that is not ours (a local proxy passes the
// visitor's Host along), and the forwarding headers proxies add. Either one
// can only move a browser to "public", never grant anything, so a forged
// header costs its sender nothing but the LAN shortcut. A bare-hostname LAN
// browser sends neither and keeps its LAN plan.
// A TV on plain HTTP whose stream ends (issue #42): one line, with its address
// and how long it streamed, never its name. Asked before the stream's end is
// recorded, while its entry still says when it began; said once.
static void noteLanHttpStreamEnd(const AuthManager& auth, const StreamEnds& ends,
                                 const QString& streamId, const QString& token, qint64 nowMs)
{
    if (token.isEmpty()) return;
    const SessionInfo tv = auth.sessionForToken(token);
    if (!tv.lanHttp) return;
    const StreamEnds::Entry e = ends.find(streamId, nowMs);
    if (e.state != StreamEnds::State::Live) return;
    const qint64 secs = qMax<qint64>(0, (nowMs - e.atMs) / 1000);
    QString lasted;
    if (secs >= 3600)
        lasted = QString("%1 h %2 min").arg(secs / 3600).arg((secs % 3600) / 60);
    else if (secs >= 60)
        lasted = QString("%1 min").arg(secs / 60);
    else
        lasted = QString("%1 s").arg(secs);
    Logger::info(QString("[LanHttp] Stream ended for %1 after %2").arg(tv.boundIp, lasted));
}

// Whether a stream's line in the connection history says "Internet": a peer
// that is neither this machine nor this LAN, or anyone through the tunnel. A
// mesh VPN's address (Tunnel) can be anywhere, so it counts as the Internet.
static bool streamFromInternet(const HttpRequest& req, NetClassify::Kind kind)
{
    return req.viaTunnel ||
           (kind != NetClassify::Kind::Loopback && kind != NetClassify::Kind::Private);
}

static NetClassify::Kind streamClientKind(const HttpRequest& req)
{
    const NetClassify::Kind kind = NetClassify::classify(req.clientAddress);
    if (kind != NetClassify::Kind::Loopback && kind != NetClassify::Kind::Private) return kind;
    const bool localProxy = kind == NetClassify::Kind::Loopback && !req.hostTrusted;
    const bool forwarded = RequestGuard::forwardedByProxy(req.headers);
    if (!localProxy && !forwarded) return kind;
    qInfo() << "[Session] Browser behind a reverse proxy (peer" << req.clientAddress << ", Host"
            << req.headers.value(QStringLiteral("host")) << ") — planning ICE for the internet";
    return NetClassify::Kind::Public;
}

// A Public browser that is in fact on the host's own network: one on the LAN
// that came in through a public link, whose address is then the one the
// rendezvous tunnel settled on (NetClassify::sharesHostNetwork). It is shown
// the LAN host candidate beside the public ones, and nothing else changes.
static bool streamClientSameNetwork(const HttpRequest& req, NetClassify::Kind kind,
                                    const QStringList& hostPublicIpv4)
{
    if (kind != NetClassify::Kind::Public) return false;
    if (!NetClassify::sharesHostNetwork(req.clientAddress, hostPublicIpv4,
                                        QNetworkInterface::allAddresses()))
        return false;
    qInfo() << "[Session] Browser on the host's own network (" << req.clientAddress
            << ") — the LAN candidate is offered beside the public ones";
    return true;
}

// A browser whose STUN probe got no answer (frontend/js/api/UdpProbe.js) sits
// on a network that lets no UDP out: each UDP rung would run to its ICE
// deadline, ten seconds apiece, before the chain reached one that can connect.
// Dropped — but only for a browser planned for the internet. On a LAN, STUN can
// fail for want of an internet while the host is one UDP hop away, and the
// verdict is the browser's word, so it is only ever allowed to shorten a chain
// that already had to go the long way. Never down to nothing. The bench switch
// debug_ice_drop_udp drops them too, for every browser: with no UDP candidate
// crossing, a UDP rung could only run to its deadline.
static void dropUdpRungsWhenBlocked(QStringList& chain, const QJsonObject& body,
                                    NetClassify::Kind clientKind, bool viaTunnel)
{
    const bool debugDrop = AppSettings().debugIceDropUdp();
    if (!debugDrop) {
        if (!body.value(QStringLiteral("udp_blocked")).toBool(false)) return;
        if (!viaTunnel && clientKind != NetClassify::Kind::Public) return;
    }
    QStringList kept;
    for (const QString& m : chain)
        if (!m.endsWith(QStringLiteral("-udp"))) kept.append(m);
    if (kept.isEmpty() || kept.size() == chain.size()) return;
    if (debugDrop)
        qWarning() << "[Session] DEBUG debug_ice_drop_udp is ON — UDP rungs skipped:" << kept;
    else
        qInfo() << "[Session] The browser's STUN probe got no answer — UDP rungs skipped:" << kept;
    chain = kept;
}

// The router's allocator, for what asks for TCP 443 outside main()'s scope.
// Cleared with it (QPointer).
static QPointer<RouterPortAllocator> g_RouterPorts443;

// Such a browser (its STUN probe got no answer, and it is planned for the
// internet, as above) may sit on a network that lets out nothing but TCP 443:
// its stream is marked (cfg "wants443"), and once it really starts, past every
// refusal of its launch, the router's 443 is asked for
// (RouterPortAllocator::need443(), in withSharedPortsAnnounced) and the stream
// is offered the copy on 443. Both launches that get here come from a
// signed-in session or an invited player's: POST /api/hosts/:id/start behind
// the API's session check (HttpServer), the player's join behind its
// mw_player cookie (ShareRoutes). A yes, never a port. Asks nothing itself.
static bool streamWants443(const QJsonObject& body, NetClassify::Kind clientKind, bool viaTunnel)
{
    if (!body.value(QStringLiteral("udp_blocked")).toBool(false)) return false;
    return viaTunnel || clientKind == NetClassify::Kind::Public;
}

// Default ports of a DEV identity (the DEV build, or --dev): see Edition.h.
using mw::edition::kDevHttpPort;
using mw::edition::kDevHttpsPort;
using mw::edition::kDevSignalingPort;
// WebRTC media: each concurrent slot binds a distinct port (its identity's
// block base + slot, RouterPortPools.h) so simultaneous streams never collide
// on it; the router forwards an external port to it, claimed per slot by
// RouterPortAllocator. The packages and the dev firewall rule open the block.
// Whether the streams share ports in this run (server.json ice_udp_mux, and
// the ports could be bound). Set once, as the server starts.
static bool g_StreamMuxInUse = false;
// The port a stream slot binds when it has a socket of its own: base + slot,
// moved off the mux's stretch of the block when there is a mux
// (RouterPortPools.h).
static quint16 slotMediaPort(int slot)
{
    return mw::routerports::slotMediaPort(slot, g_StreamMuxInUse, mw::portidentity::devPorts());
}
// The shared ports and their holes in the router (IceMuxPorts), once started.
// Set as the server starts, cleared before it goes.
static IceMuxPorts* g_StreamMuxPorts = nullptr;
// The shared port the router's TCP 443 leads to as well (server.json
// ice_tcp_443, RouterPortAllocator::tcp443LeadsTo()); 0 when it leads to none
// of this host's. On the main thread.
static quint16 g_Tcp443LeadsTo = 0;
// The entry link's tunnel, for a connection that came in on a shared port and
// names one of its agents. Set once it exists, cleared before it goes.
static ControlTunnel* g_ControlTunnel = nullptr;
// This house's public IPv4, from this host's own STUN query
// (InternetAccessManager::publicIp): the address a browser behind the same
// outer router shows (streaming/OuterLanCopy.h). Set and cleared with
// g_ControlTunnel, on the main thread.
static std::function<QString()> g_HousePublicIpv4;

// Whether the stream this config starts goes on the server's shared ports
// rather than on a socket of its own: the mux is in use and reads well, and
// the worker is one that gets the shared sockets. A connection that also
// listens in TCP goes there when the server may listen for it
// (ice_tcp_passive) and one of the shared ports can be listened on
// (IceMuxTcp); otherwise that one keeps a socket of its own, which is what
// its listener sits on. A stream on the shared ports asks the router for no
// hole of its own: the shared ports have theirs, and a hole to a port nothing
// binds would lead nowhere.
static bool streamSharesPorts(const QJsonObject& cfg)
{
    IceMux* mux = IceMux::shared();
    if (!g_StreamMuxInUse || !mux || !mux->running() || !mux->healthy() ||
        !StreamWorkerHost::getsSharedPorts(cfg))
        return false;
    return !cfg["iceTcp"].toBool() || (AppSettings().iceTcpPassive() && mux->tcpReady());
}

// That stream's config, with what it may announce at the public address: the
// shared ports the router forwards here, as of now.
static QJsonObject withSharedPortsAnnounced(QJsonObject cfg)
{
    // Counted on the shared ports: if its worker ends up on a socket of its
    // own all the same, it asks for its slot's hole (claimOwnHoleWhenAsked)
    cfg["iceMuxShared"] = true;
    // A connection that listens in TCP: the server does so for it, and its
    // worker is told (StreamWorkerHost::withSharedSockets)
    if (cfg["iceTcp"].toBool()) cfg["iceMuxTcp"] = true;
    if (!g_StreamMuxPorts) return cfg;
    const IceMuxPorts::Announced announced = g_StreamMuxPorts->announced();
    // The router sits behind another one: its outside address and the ports
    // it forwards, with this house's public IPv4, for the copies a browser
    // behind the same outer router gets (RelayBase::setOuterLanCopies). Only
    // while this host knows that address.
    if (!announced.outerLanIp.isEmpty() && g_HousePublicIpv4) {
        const QString house = g_HousePublicIpv4();
        if (mw::tcp443::publicIpv4(house)) {
            QJsonArray lanPorts, lanTcpPorts;
            for (const uint16_t port : announced.outerLanPorts)
                lanPorts.append(static_cast<int>(port));
            for (const uint16_t port : announced.outerLanTcpPorts)
                lanTcpPorts.append(static_cast<int>(port));
            cfg["iceMuxOuterLan"] = QJsonObject{{"ip", announced.outerLanIp},
                                                {"house", house},
                                                {"ports", lanPorts},
                                                {"tcpPorts", lanTcpPorts}};
        }
    }
    if (announced.ports.isEmpty()) return cfg;
    QJsonArray ports, tcpPorts;
    for (const uint16_t port : announced.ports)
        ports.append(static_cast<int>(port));
    for (const uint16_t port : announced.tcpPorts)
        tcpPorts.append(static_cast<int>(port));
    QJsonObject told{{"ip", announced.publicIp}, {"ports", ports}, {"tcpPorts", tcpPorts}};
    // The router's TCP 443 leads to one of them as well: that one's listener
    // is reached by the one port some networks let out. Offered to a stream
    // whose browser said it may need it (streamWants443), and to no other;
    // for such a stream, which starts now, 443 is asked for (one that is not
    // held yet serves the stream's next try)
    if (cfg["wants443"].toBool() && g_RouterPorts443)
        g_RouterPorts443->need443(mw::tcp443::Asker::Session);
    if (cfg["wants443"].toBool() && g_Tcp443LeadsTo != 0 &&
        announced.tcpPorts.contains(g_Tcp443LeadsTo))
        told["tcp443"] = static_cast<int>(g_Tcp443LeadsTo);
    cfg["iceMuxPublic"] = told;
    return cfg;
}

// A stream counted on the shared ports whose worker is on a socket of its own
// after all — the share could not be made, or the worker refused it
// (streaming/MuxRefuse.h): the hole its slot would have had without the mux,
// claimed once that worker says so, and given to it. Only that slot's, only
// slotMediaPort(slot), never while the server quits, never for a launch that
// was superseded. An answer that comes back once the server quits is taken off
// at once. One that comes back for a launch that is over stays what a hole
// claimed before the launch would be: an owner's slot keeps it as its held hole
// (renewed, taken off at exit), a guest's goes the way a guest's does
// (`guestOver`: its grace, then off unless the slot has a worker again; empty
// for an owner's slot). The switches (UPnP, Internet Access) are
// claimMediaPort's own: with one off it asks nothing and says why.
static void claimOwnHoleWhenAsked(RouterPortAllocator& routerPorts, StreamWorkerHost* worker,
                                  int slot, quint64 generation, std::function<void()> guestOver)
{
    const QPointer<StreamWorkerHost> live(worker);
    QObject::connect(
        worker, &StreamWorkerHost::ownPortNeeded, qApp,
        [&routerPorts, live, slot, generation, guestOver]() {
            const bool current = g_SlotLaunchGeneration.value(slot) == generation;
            if (!mw::muxrefuse::claimWhenAsked(mw::quitting(), current) || !live) {
                qInfo() << "[Session] No router hole for this stream's own socket —"
                        << (mw::quitting() ? "the server quits" : "a newer launch on the slot");
                return;
            }
            if (mw::edition::lanOnly()) {
                qInfo() << "[Session] No router hole for this stream — LAN only";
                live->sendIceMuxHole(QString(), 0);
                return;
            }
            routerPorts.claimMediaPort(
                slot, slotMediaPort(slot), qApp,
                [&routerPorts, live, slot, generation,
                 guestOver](const RouterPortAllocator::Claim& claim, const QString& why) {
                    const bool current = g_SlotLaunchGeneration.value(slot) == generation;
                    const bool workerLive = live && live->isRunning();
                    switch (mw::muxrefuse::onAnswer(mw::quitting(), current, workerLive,
                                                    claim.external != 0, bool(guestOver))) {
                    case mw::muxrefuse::Answer::Use: {
                        // Behind a second NAT the router's outside address
                        // leads nowhere: the hole is kept, nothing is
                        // announced at it, and the stream uses what STUN sees
                        const QString publicIp = routerPorts.announcedPublicIp();
                        live->sendIceMuxHole(publicIp, publicIp.isEmpty()
                                                           ? quint16(0)
                                                           : static_cast<quint16>(claim.external));
                        return;
                    }
                    case mw::muxrefuse::Answer::Release:
                        qInfo() << "[Session] Slot" << slot
                                << "router hole came back while the server quits — taken off";
                        routerPorts.releaseMediaPort(slot);
                        return;
                    case mw::muxrefuse::Answer::Guest: guestOver(); return;
                    case mw::muxrefuse::Answer::Nothing:
                        if (claim.external == 0) {
                            qInfo() << "[Session] No router hole for this stream —" << why;
                            if (workerLive) live->sendIceMuxHole(QString(), 0);
                        }
                        return;
                    }
                });
        });
}

// Ceiling independent of the port plan: enough for the largest per-backend cap
// on two hosts at once (see concurrentSessionCap) plus the reserved block. It
// is a ceiling, not an allocation — the pool creates slots on demand. One media
// port per slot, so it is the size of the media block.
static constexpr int kSlotHardCeiling = mw::routerports::kMediaPortCount;
// How long the Sunshine /cancel of a worker that ended on its own is held back,
// waiting for the same browser to relaunch (see the worker's ended handler).
// The transport chain relaunches within a second; a closed tab waits this out.
static constexpr int kHostCancelGraceMs = 10000;
// The same grace, and the virtual display's, when the worker crashed under a
// healthy stream: the page learns it only when its link times out, a few
// seconds later, then asks why and starts the stream again (StreamEnds).
static constexpr int kCrashGraceMs = 20000;
// The same, and the virtual display's, when the link to a flowing stream went
// (a network cut): its page takes it back once it is online again (rejoin_of).
static constexpr int kDropGraceMs = static_cast<int>(StreamEnds::kDropGraceMs);
// How a worker's stream ended, as StreamEnds keeps it: crashed, dropped (its
// link went under a flowing stream) or ended.
static StreamEnds::State endStateOf(bool crashed, bool dropped)
{
    if (crashed) return StreamEnds::State::Crashed;
    return dropped ? StreamEnds::State::Dropped : StreamEnds::State::Ended;
}
// How long what a stream held waits for its page: longer after a crash
// (@p comesBack) or a cut (@p dropped), @p otherwiseMs for any other end.
static int holdMsOf(bool comesBack, bool dropped, int otherwiseMs)
{
    if (comesBack) return kCrashGraceMs;
    return dropped ? kDropGraceMs : otherwiseMs;
}
// How long a start the multi-session gate let through stays in reach of the
// next one before its worker is in its slot (GatePendingStart): a launch that
// never answers in that time is not held against anyone.
static constexpr qint64 kGatePendingMs = 2 * 60 * 1000;

// Where a slot's two signaling ports live, and how many slots fit:
// planSlotPorts() in server/SlotPortPlan.h.

// How many sessions one host may serve at once, by the software it runs.
//
// Wolf and MultiSeat hand every device its own session upstream — its own
// certificate, its own container or seat — so the wall is the machine, not the
// protocol. Sunshine serves a single session, which MoonlightWeb fans out to
// the owner plus every guest seat — invited players and devices that joined
// the stream (issue #68) — and that is what the reserved slot block is sized
// for: 8 in all, about what one GeForce encodes at once.
static int concurrentSessionCap(const QString& backendType)
{
    if (backendType == QLatin1String("wolf")) return 10;
    if (backendType == QLatin1String("multiseat")) return 10;
    // gamestream (Sunshine / Apollo), the native host, and anything not yet known
    return 1 + ShareManager::kSlotCount;
}

// Past this many guests encoding each their own stream on one host, the log
// says so (issue #68): a GPU encoder may refuse sessions there, and nothing
// measured yet says where. Never a refusal.
static constexpr int kGuestEncodesWarn = 4;

/// Which sound a stream carries (Settings → Stream audio from), in its one form.
/// A host that cannot capture one app (below Windows 11) streams the whole mix
/// rather than silence: the browser's stored choice may predate the host it now
/// reaches.
static QString streamableAudioSource(const QString& requested)
{
    const QString source = AppSettings::canonicalAudioSource(requested);
#if defined(Q_OS_WIN)
    if (source != QLatin1String("all") &&
        QOperatingSystemVersion::current() <
            QOperatingSystemVersion(QOperatingSystemVersion::Windows, 10, 0, 20348)) {
        Logger::info("[audio] Stream audio from: one app needs Windows 11 — streaming all apps");
        return QStringLiteral("all");
    }
#endif
    return source;
}

// The exit code of a launch that started nothing because the channel said no
// (SVCFIND): another program holds it, or this install's server runs and this
// account may not ask it.
static constexpr int kLaunchRefusedExitCode = 3;

// A launch that found this install's server running: surface its admin page
// (unless an automatic launch asked for none), then stay as its tray when it
// has no icon on this desktop. @p persistedHttpsPort is what this account's
// settings remember, the page's address when the server cannot be asked.
static int surfaceRunningServer(QApplication& app, bool autostart, quint16 persistedHttpsPort,
                                bool ownerHidden)
{
    if (!hasGuiSession()) return 0;
    if (!autostart) {
        const QString adminUrl = OwnerLinkOpen::keylessAdminUrl(persistedHttpsPort);
        // Prefer redirecting an already-open tab (no duplicate). Only when the
        // running instance can't be reached do we open the admin page here.
        Logger::info("Asking the running instance to surface the admin page: " + adminUrl);
        const FocusAnswer focus = requestFocusAdmin();
        if (focus == FocusAnswer::Unreachable) {
            Logger::info("Running instance unreachable — opening the admin page directly");
            mw::openInBrowser(adminUrl);
        } else if (focus == FocusAnswer::OpenHere) {
            // The handoff page, for this process's account, as --open-link
            // opens it; what it opens when no link can be made: the address
            // without a key.
            Logger::info("The running instance has no desktop here — opening the page from "
                         "this session");
            runOwnerLinkCommand(persistedHttpsPort, false, /*fallback=*/true);
        }
    }
    return runTrayClient(app, ownerHidden);
}

// A launch that starts nothing, and tells its person why (SVCFIND, F3 and F4):
// one of two fixed texts, nothing read from the channel in it. On the server's
// own launch path (@p serverLaunch), with a desktop whose tray takes messages,
// a notification from an icon that shows nothing else and goes with it; else
// a line on standard error. Never a box: there is nothing to close. The wait
// is bounded twice: the notification's time, and a watchdog that ends the
// process even if the event loop never runs. No lock and no listener are
// held meanwhile: this runs before either is taken.
static int refuseLaunch(QApplication& app, mw::localchannel::Refusal refusal, bool serverLaunch)
{
    using namespace mw::localchannel;
    const QString text = refusalText(refusal);
    const NoticeWay way =
        refusalNotice(serverLaunch, hasGuiSession(), QSystemTrayIcon::isSystemTrayAvailable(),
                      QSystemTrayIcon::supportsMessages());
    Logger::info(
        QStringLiteral("[LocalChannel] refusal notice: %1")
            .arg(way == NoticeWay::Tray ? QStringLiteral("tray") : QStringLiteral("stderr")));
    if (way == NoticeWay::Stderr) {
        QTextStream(stderr) << text << "\n";
        return kLaunchRefusedExitCode;
    }
    std::thread([]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(kNoticeCapMs));
        std::_Exit(kLaunchRefusedExitCode);
    }).detach();
    QIcon icon = TrayManager::loadAppIcon();
    if (icon.isNull()) icon = QApplication::style()->standardIcon(QStyle::SP_MessageBoxWarning);
    QSystemTrayIcon tray(icon);
    tray.setToolTip(mw::edition::displayName());
    tray.show();
    QEventLoop loop;
    QObject::connect(&tray, &QSystemTrayIcon::messageClicked, &loop, &QEventLoop::quit);
    QTimer::singleShot(kNoticeShowMs, &loop, &QEventLoop::quit);
    tray.showMessage(mw::edition::displayName(), text, QSystemTrayIcon::Warning, kNoticeShowMs);
    loop.exec();
    tray.hide();
    Q_UNUSED(app);
    return kLaunchRefusedExitCode;
}

int main(int argc, char* argv[])
{
    // Before anything reads the environment: a mode an installer task runs
    // elevated carries the user's own HKCU\Environment, and Qt and OpenSSL
    // would load code from where it points (InheritedEnvironment.h). An
    // elevated start gets the same, whatever it was asked to do.
    if (mw::inheritedenv::mustScrub(mw::inheritedenv::isElevatedHelper(argc, argv),
                                    mw::inheritedenv::startedElevated()))
        mw::inheritedenv::scrub();

    // OpenSSL starts here, before anything else uses it, and never reads a
    // configuration file (OpensslNoConfig.h): every later start keeps that.
    if (!mw::opensslcfg::refuseConfigFile()) {
        std::fputs("OpenSSL could not start.\n", stderr);
        return 1;
    }

#ifdef Q_OS_WIN
    // The installer asks the running server to quit, before an uninstall or
    // an update kills it (server/QuitServer.h). Before everything else this
    // process does on start: no application object, no log file, no crash
    // folder, no settings, no instance lock. Only as the one argument.
    if (mw::quitserver::isTheVerb(argc, argv)) return mw::quitserver::runVerb();
    // The installer asks, as the person who started it, whether the server
    // may be started as that account (common/OwnerAccount.h, StartAs). Like
    // the verb above: only as the one argument, and before anything is made
    // or written. The answer is the exit code.
    if (argc == 2 && argv[1] && qstrcmp(argv[1], "--has-user-rights") == 0)
        return static_cast<int>(mw::owneraccount::startAs(
            mw::place::isPrivileged(), mw::owneraccount::recorded(mw::owneraccount::machineStore()),
            mw::place::currentUserSid()));
    // The installer asks, as itself, which account it runs as: the system's
    // own or a person's (common/OwnerAccount.h, SetupAccount). Read from this
    // process's token, the same way and as early as the verb above.
    if (argc == 2 && argv[1] && qstrcmp(argv[1], "--setup-account") == 0)
        return static_cast<int>(mw::owneraccount::setupAccount(mw::place::currentUserSid()));
    // The installer asks for the SID of the account its logon task runs as,
    // to give that account its rights on the task (common/OwnerAccount.h,
    // AccountSid). Like the verbs above: before anything is made or written,
    // apart from the one file it is asked for.
    if (mw::owneraccount::isAccountSidVerb(argc, argv))
        return static_cast<int>(mw::owneraccount::runAccountSidVerb());
#endif

    // First, while this is still the only thread: if the Linux launcher handed
    // us CAP_SYS_NICE (GPU priority) — it does for the native stream worker
    // only — or this process holds CAP_SYS_ADMIN (KMS capture) anyway, keep them
    // permitted, run without them effective, and hand them to nothing we spawn.
    // See common/LinuxCapabilities.h. Logged below, once the log exists.
    const QString capabilityNote = mw::confineCapabilities();

    // Before QApplication: on a headless Linux host this swaps the xcb platform
    // plugin (which would abort for want of a display) for offscreen.
    selectHeadlessPlatform();

#ifdef Q_OS_WIN
    // Qt's Windows platform plugin caches WinRT activation factories
    // (Windows.UI, for the theme colours) and releases them when QApplication
    // is destroyed. The audio and capture threads each CoInitialize and
    // CoUninitialize the MTA; the last one out tears the apartment down and
    // combase unloads Windows.UI.dll, so that release read unmapped code and
    // every stream worker ended in an access violation. Pinning the MTA to the
    // process lifetime keeps the DLL where Qt expects it; the cookie is never
    // decremented on purpose.
    {
        CO_MTA_USAGE_COOKIE mtaCookie = nullptr;
        CoIncrementMTAUsage(&mtaCookie);
    }
#endif

    QApplication app(argc, argv);
    // Qt calls setlocale(LC_ALL, "") on Unix, so from here on the C library
    // formats and parses numbers the way the user's region does. A host in
    // fr_FR then writes "1,166667" where every machine-readable consumer —
    // shader #defines above all, and every printf that ends up in a protocol —
    // expects a dot, and the reader sees two values separated by a comma. Qt's
    // own QLocale is unaffected and still speaks to the user in their language.
    std::setlocale(LC_NUMERIC, "C");
    // The plugin that actually loaded is the last word on whether Qt can draw:
    // it overrides the environment probe for the tray, the browser auto-open,
    // the Sunshine installer and the `headless` flag the API reports.
    mw::confirmDisplayServer(app.platformName() != QLatin1String("offscreen"));
    // --dev has to be read straight from argv: the application name decides where
    // every piece of state lives (server.json, the single-instance lock, logs,
    // the QSettings host list and client identity), and it must be set before any
    // of them is touched — long before QCommandLineParser runs.
    mw::edition::init(argc, argv);
    // A DEV identity (the DEV build, or --dev) — ports, staging server, icons.
    const bool devMode = mw::edition::isDev();

    // Each identity gets its own name, so AppDataLocation and QSettings both move
    // as one: a DEV build or a --dev instance can never read or corrupt the
    // installed production state. The version wears "-dev" in DEV, and every
    // place that reports it reads it from here.
    QCoreApplication::setApplicationName(mw::edition::dataName());
    QCoreApplication::setApplicationVersion(mw::edition::version());
    QCoreApplication::setOrganizationName("MoonlightWeb");

    // Dock (macOS) / taskbar icon fallback: without this the Dock shows an
    // empty icon when the bundle .icns is missing or unreadable.
    {
        QIcon appIcon = TrayManager::loadAppIcon();
        if (!appIcon.isNull()) app.setWindowIcon(appIcon);
    }

    // The Windows release build is windowless (no console): capture Qt messages
    // and default to a log file. --log overrides the path. The file lives in the
    // per-user data dir (next to server.json/cert), NOT next to the exe: an
    // admin install under Program Files is not writable by the user session, so
    // a log there would silently fail to open. Platform paths:
    //   Windows: %AppData%\MoonlightWeb\MoonlightWeb\logs
    //   macOS:   ~/Library/Application Support/MoonlightWeb/MoonlightWeb/logs
    //   Linux:   ~/.local/share/MoonlightWeb/MoonlightWeb/logs
    qInstallMessageHandler(mwMessageHandler);
    // Route the console echo to stderr BEFORE anything logs (CrashHandler::install
    // below logs an INFO line), for every mode whose stdout is a payload rather
    // than a log: --stream-worker carries the JSON event protocol, and the
    // operator commands print what a human (or a script) reads — a report, a
    // PIN, a link — which must come out alone. The real branches for all of
    // them run after CLI parsing; the list is mw::edition::stdoutIsPayload.
    if (mw::edition::stdoutIsPayload(argc, argv)) Logger::instance()->setConsoleToStderr(true);
    // Where this process logs is decided HERE, from raw argv, and not after
    // parser.process() — CrashHandler::install() just below writes its first
    // line, so anything decided later would have leaked that line into the
    // server's log first. It did, until 16/09/2026: every `--native-bench`,
    // `--status` or worker run left a lone "Minidump handler installed" in the
    // installed host's log, with no server running and nothing following it. A
    // bench matrix is 30-odd of those, 17 s apart, which reads exactly like a
    // host crash-looping — a full morning was spent chasing that ghost.
    //
    // The rule: only the long-lived server writes the shared log. A worker gets
    // its own file (two processes appending to one file interleave), an
    // operator command that prints and exits gets none, and an explicit --log
    // wins over all of it.
    //
    // Where: a process with its user's own rights writes in its AppData, as it
    // always has. One that runs with more (the SYSTEM stream worker, the
    // elevated helpers) writes under the install directory's host-data and
    // takes no directory from its command line (common/PrivilegedPlace.h).
    QString workerCrashDir;
    // --remove-host-data deletes the crash directory: it does not make one.
    bool removesHostData = false;
    {
        QString explicitLog;
        // A worker that runs with its user's rights (the Linux launcher's) is
        // told where that user keeps its logs; the SYSTEM worker is told whose
        // logs it writes, so that account can read them.
        QString workerDataDir;
        QString workerLogReader;
        bool probe = false, worker = false, transient = false, vdisplay = false, vhid = false;
        bool service = false, openLink = false;
        for (int i = 1; i < argc; ++i) {
            if (qstrcmp(argv[i], "--open-link") == 0) openLink = true;
            // --log <path> and --log=<path>, the two spellings QCommandLineParser
            // accepts; read here so the very first line lands in the right file.
            if (qstrcmp(argv[i], "--log") == 0 && i + 1 < argc)
                explicitLog = QString::fromLocal8Bit(argv[++i]);
            else if (qstrncmp(argv[i], "--log=", 6) == 0)
                explicitLog = QString::fromLocal8Bit(argv[i] + 6);
            else if (qstrcmp(argv[i], "--native-probe") == 0)
                probe = true;
            else if (qstrcmp(argv[i], "--stream-worker") == 0)
                worker = true;
            else if (qstrcmp(argv[i], "--vdisplay-apply") == 0 ||
                     qstrcmp(argv[i], "--vdisplay-guard") == 0)
                vdisplay = true;
            else if (qstrcmp(argv[i], "--vhid-apply") == 0 ||
                     qstrncmp(argv[i], "--vhid-apply=", 13) == 0)
                vhid = true;
            else if (qstrcmp(argv[i], "--worker-service") == 0)
                service = true;
            else if (qstrcmp(argv[i], "--worker-data-dir") == 0 && i + 1 < argc)
                workerDataDir = QString::fromLocal8Bit(argv[++i]);
            else if (qstrncmp(argv[i], "--worker-data-dir=", 18) == 0)
                workerDataDir = QString::fromLocal8Bit(argv[i] + 18);
            else if (qstrcmp(argv[i], "--worker-log-reader") == 0 && i + 1 < argc)
                workerLogReader = QString::fromLocal8Bit(argv[++i]);
            else if (qstrncmp(argv[i], "--worker-log-reader=", 20) == 0)
                workerLogReader = QString::fromLocal8Bit(argv[i] + 20);
            else {
                // Commands that print and exit (mw::edition::isTransientCommand).
                // --update-apply too: it opens its own log once the directory
                // only administrators can write exists (UpdateApply.h).
                if (mw::edition::isTransientCommand(argv[i])) transient = true;
                if (qstrcmp(argv[i], "--remove-host-data") == 0) removesHostData = true;
            }
        }

        const bool privileged = mw::place::isPrivileged();
        QString logDir;
        QString workerLogDir;
        if (privileged) {
            // Made only when a file goes in it. Empty when no place could be
            // had: the process then writes no file, said once on stderr.
            if (explicitLog.isEmpty() && !transient)
                logDir = mw::place::logDir(worker ? workerLogReader : QString());
            workerLogDir = logDir;
        } else {
            logDir = mw::place::logDir();
            // Where the worker writes, when it was told: the same per-PID file
            // as below, under the directory the launcher chose for it.
            workerLogDir =
                workerDataDir.isEmpty() ? logDir : workerDataDir + QStringLiteral("/logs");
            if (worker && !workerDataDir.isEmpty()) {
                QDir().mkpath(workerLogDir);
                workerCrashDir = workerDataDir + QStringLiteral("/crashes");
            }
        }

        if (!explicitLog.isEmpty()) {
            // An operator chose this path for one run: never roll it, or a
            // capture they asked for could lose its own beginning.
            Logger::instance()->setLogFile(explicitLog, /*rotating=*/false);
        } else if (worker) {
            if (!workerLogDir.isEmpty()) {
                Logger::instance()->setLogFile(workerLogDir +
                                                   QStringLiteral("/moonlightweb-worker-%1.log")
                                                       .arg(QCoreApplication::applicationPid()),
                                               /*rotating=*/false); // dies with the session
                // Each run names its files after itself and nothing rolls them:
                // the privileged worker drops its own older than a week.
                if (privileged) mw::place::pruneWorkerFiles(workerLogDir);
            }
        } else if (logDir.isEmpty()) {
            // No place for a file (said on stderr): the console only.
        } else if (service) {
            // The launcher service outlives every server run and says one line
            // per worker: its own file, rolled.
            Logger::instance()->setLogFile(logDir +
                                           QStringLiteral("/moonlightweb-worker-service.log"));
        } else if (probe) {
            // The console probe runs in the user's session, where the tray
            // client already owns moonlightweb.log.
            Logger::instance()->setLogFile(logDir + QStringLiteral("/moonlightweb-probe.log"));
        } else if (vdisplay) {
            // The elevated helper: its own file, so a driver install that went
            // wrong can be read without the server's log interleaved.
            Logger::instance()->setLogFile(logDir + QStringLiteral("/moonlightweb-vdisplay.log"));
        } else if (vhid) {
            // The HID driver's install, the same way.
            Logger::instance()->setLogFile(logDir + QStringLiteral("/moonlightweb-vhid.log"));
        } else if (openLink) {
            // Run by the installer's last page, with nobody to read what it
            // prints: why it opened what it opened goes here (OwnerLinkOpen.h),
            // the cause alone, never a link. Its own file, as moonlightweb.log
            // is the server's, where a run of its own read as a start. Qt's own
            // lines can carry the page it failed to hand over, nonce included:
            // they go through OwnerLinkOpen::qtLineForLog before this file.
            qInstallMessageHandler(OwnerLinkOpen::qtMessageHandler);
            Logger::instance()->setLogFile(logDir + QStringLiteral("/moonlightweb-openlink.log"));
        } else if (!transient) {
            Logger::instance()->setLogFile(logDir + QStringLiteral("/moonlightweb.log"));
        }
    }
    if (!capabilityNote.isEmpty()) qInfo().noquote() << "[caps]" << capabilityNote;

    // Install the crash handler before anything can crash: on Windows it writes a
    // minidump (call stacks + modules) so a hard C++ crash leaves a post-mortem
    // the .pdb can symbolize. Free until an actual crash → safe in production.
    // Dumps land where the log rule above puts this process's files: the
    // per-user data dir, or host-data for a process with more rights than its
    // user (empty when no place could be had: no handler then).
    if (!removesHostData)
        CrashHandler::install(workerCrashDir.isEmpty() ? mw::place::crashDir() : workerCrashDir);

    // The tray's words and notices in this desktop's language, before any is
    // made; the line says which catalog, never a text.
    qInfo().noquote() << HostTranslator::install(mw::edition::devFlag());

    // Load .env file before anything reads environment variables, then fall back
    // to any values baked in at build time (CI secrets) for vars still unset.
    loadEnvFile();
    // A dev instance talks to the STAGING introduction server. Everything the
    // project reaches derives from MW_DOMAIN (RendezvousClient::baseUrl, both
    // STUN lookups, the update relay), so one variable moves it all: the line
    // is held on stream.dev.{domain}, the address handed out is under it, and
    // the browser's STUN follows its own hostname. Production keeps serving
    // only tagged code that way, and a `--dev` build never claims its
    // identifier on the box every installed 0.3.x is on.
    //
    // Between the .env and the embedded defaults on purpose: an explicit
    // MW_DOMAIN or MW_RENDEZVOUS_URL in the environment wins — that is how a
    // dev build is pointed at production to check compatibility — while the
    // domain CI bakes into a release binary must not.
    // A LAN-only instance talks to no introduction server, staging included.
    if (devMode && !mw::edition::lanOnly() && qEnvironmentVariableIsEmpty("MW_DOMAIN") &&
        qEnvironmentVariableIsEmpty("MW_RENDEZVOUS_URL")) {
        qputenv("MW_DOMAIN", "dev.moonlightweb.top");
        Logger::info("[--dev] MW_DOMAIN defaulted to dev.moonlightweb.top (staging); set "
                     "MW_DOMAIN=moonlightweb.top to target production");
    }
    applyEmbeddedEnvDefaults();
    if (mw::edition::lanOnly())
        Logger::info("[LAN-only] MW_LAN_ONLY is set: no rendezvous line, no STUN, no UPnP, no "
                     "update check — Internet Access requests are refused");

    // Parse command line
    QCommandLineParser parser;
    parser.setApplicationDescription("MoonlightWeb streaming server");
    parser.addHelpOption();
    parser.addVersionOption();

    // --port is the older name of --http-port, kept for existing scripts and units.
    QCommandLineOption httpPortOption(QStringList{"http-port", "port"},
                                      "HTTP server port (also --port)", "port");
    parser.addOption(httpPortOption);
    QCommandLineOption httpsPortOption("https-port", "HTTPS server port", "port");
    parser.addOption(httpsPortOption);

    QCommandLineOption logOption("log", "Log file path", "path");
    parser.addOption(logOption);

    QCommandLineOption wsPortOption("ws-port", "WebRTC signaling WebSocket port", "port", "48001");
    parser.addOption(wsPortOption);

    // Set by every automatic launcher (XDG autostart, LaunchAgent, Windows logon
    // task, installer post-install start): suppresses the browser auto-open a
    // manual launch performs.
    QCommandLineOption autostartOption("autostart",
                                       "Started automatically at login (don't open the browser)");
    parser.addOption(autostartOption);

    QCommandLineOption noAdminOption(
        "noadmin", "Booth mode: stream the hosts already set up, with no admin page, no host "
                   "changes and no new device, even from this machine");
    parser.addOption(noAdminOption);

    // Internal: run as a per-session stream worker child process (spawned by the
    // parent server; hosts one relay graph + moonlight-common-c instance).
    QCommandLineOption streamWorkerOption("stream-worker",
                                          "Internal: host one streaming session as a child "
                                          "process of the main server");
    parser.addOption(streamWorkerOption);
    // Internal: the worker's stdin/stdout/stderr are the named pipes of that
    // base name, not inherited handles — how the elevated worker task hands a
    // worker back to the server that asked for it (ConsoleSession.h).
    QCommandLineOption workerPipeOption(
        "worker-pipe", "Internal: attach the stream worker to these named pipes", "name");
    workerPipeOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(workerPipeOption);
    // Internal: where a worker run with its user's rights writes its log and
    // its minidumps (the Linux launcher's). Read from raw argv above; a process
    // with more rights than its user does not take it.
    QCommandLineOption workerDataDirOption(
        "worker-data-dir", "Internal: the stream worker's log and crash directory", "dir");
    workerDataDirOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(workerDataDirOption);
    // Internal: the account whose host-data logs directory a SYSTEM worker
    // writes to, as a SID, given read access to it. Written by the launcher
    // service; read from raw argv above.
    QCommandLineOption workerLogReaderOption(
        "worker-log-reader", "Internal: the account that reads the stream worker's log", "sid");
    workerLogReaderOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(workerLogReaderOption);
    // Internal: the worker streams the console's sign-in screen and nothing
    // else (mw::native::NativeHost::enterSignInScreenOnly). Written by the
    // launcher service alone, on the command line of the worker it starts on
    // a console nobody is signed in on (WorkerService::requestSignInWorker).
    QCommandLineOption signInScreenOption(
        "signin-screen", "Internal: the stream worker streams the sign-in screen only");
    signInScreenOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(signInScreenOption);

    // Internal: the LocalSystem launcher service — the process Windows starts,
    // and the two verbs the installer runs elevated to register and remove it
    // (WorkerService.h).
    QCommandLineOption workerServiceOption(
        "worker-service", "Internal: run as the LocalSystem stream-worker launcher service");
    workerServiceOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(workerServiceOption);
    QCommandLineOption workerServiceInstallOption(
        "worker-service-install", "Internal: register the stream-worker launcher service");
    workerServiceInstallOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(workerServiceInstallOption);
    QCommandLineOption workerServiceRemoveOption(
        "worker-service-remove", "Internal: remove the stream-worker launcher service");
    workerServiceRemoveOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(workerServiceRemoveOption);
    QCommandLineOption ownerRecordOption(
        "owner-record", "Internal: record the account this installation is made by");
    ownerRecordOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(ownerRecordOption);
    // The uninstaller's, elevated: the crash dumps under host-data, and its
    // logs as well with --with-logs (when the configuration goes too).
    // The installer's question, answered before this point when it is the one
    // argument (see the top of main); declared so that the parser knows it.
    QCommandLineOption hasUserRightsOption(
        "has-user-rights", "Internal: tell the installer whether to start the server as this "
                           "account");
    hasUserRightsOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(hasUserRightsOption);
    QCommandLineOption removeHostDataOption("remove-host-data",
                                            "Internal: delete the install directory's crash dumps");
    removeHostDataOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(removeHostDataOption);
    QCommandLineOption withLogsOption("with-logs",
                                      "Internal: with --remove-host-data, delete its logs as well");
    withLogsOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(withLogsOption);

    // Headless operator commands: query / configure the RUNNING instance from a
    // terminal, then exit. No server is started and no lock is taken.
    QCommandLineOption statusOption(
        "status", "Print the running server's URLs, access PIN and internet status, then exit");
    parser.addOption(statusOption);

    QCommandLineOption newPinOption(
        "new-pin", "Issue a new access PIN for a remote browser, print it, then exit");
    parser.addOption(newPinOption);

    // The stream join PIN (multi_session_pin): asked to start or join a stream.
    QCommandLineOption joinPinOption(
        "join-pin",
        "Print the PIN asked to start or join a stream, and whether it is on, then exit");
    parser.addOption(joinPinOption);
    QCommandLineOption newJoinPinOption(
        "new-join-pin", "Draw a new PIN to start or join a stream, print it, then exit");
    parser.addOption(newJoinPinOption);
    QCommandLineOption joinPinOnOption(
        "join-pin-on", "Ask the PIN to start or join a stream, print it, then exit");
    parser.addOption(joinPinOnOption);
    QCommandLineOption joinPinOffOption("join-pin-off",
                                        "Stop asking a PIN to start or join a stream, then exit");
    parser.addOption(joinPinOffOption);

    QCommandLineOption setAdminPasswordOption(
        "set-admin-password",
        "Set the password another computer on this network uses to open the admin page, then exit");
    parser.addOption(setAdminPasswordOption);

    QCommandLineOption clearAdminPasswordOption(
        "clear-admin-password",
        "Remove the admin password, so only this machine opens the admin page, then exit");
    parser.addOption(clearAdminPasswordOption);

    QCommandLineOption enableInternetOption(
        "enable-internet", "Enable the Internet link (asks for consent), then exit");
    parser.addOption(enableInternetOption);

    // The way into this machine's own pages for a terminal, and for whatever
    // opens them for its owner (the installer's last page): the same link the
    // tray icon opens, asked of the running instance at that moment.
    QCommandLineOption openLinkOption(
        "open-link", "Open the running server's page in the browser, signed in as this "
                     "machine's owner, then exit");
    parser.addOption(openLinkOption);
    QCommandLineOption printLinkOption(
        "print-link", "Print the link --open-link would open (it works once, for ten "
                      "minutes), then exit");
    parser.addOption(printLinkOption);
    // The installer's own: it waits here, on its last page, for the link above
    // to be settled before it offers to open it.
    QCommandLineOption waitLinkOption(
        "wait-link", "Wait until the running server knows which link --open-link would open, "
                     "then exit");
    waitLinkOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(waitLinkOption);
    // A script's own: one request to the running server through the channel
    // the commands above use (server/LocalRequest.h).
    QCommandLineOption localRequestOption(
        "local-request", "Ask the running server one request of its local channel, then exit",
        "method path");
    localRequestOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(localRequestOption);

    // The administrator's ceilings, written into the running instance's
    // server.json (AppSettings::streamLimits). Any of the three, together.
    QCommandLineOption maxFrameRateOption(
        "max-allowed-frame-rate",
        "Hold every stream to this frame rate (0 for no limit), then exit", "fps");
    parser.addOption(maxFrameRateOption);
    QCommandLineOption maxBitrateOption("max-allowed-bitrate",
                                        "Hold every stream to this bitrate in Mbps (0 for no "
                                        "limit), then exit",
                                        "mbps");
    parser.addOption(maxBitrateOption);
    QCommandLineOption maxResolutionOption(
        "max-allowed-stream-resolution",
        "Hold every stream inside this size: 1920x1080, 1920 (a square box), 0x1440 (the "
        "height only), 0 for no limit; then exit",
        "WxH");
    parser.addOption(maxResolutionOption);
    // The administrator's word on viewers' microphones (issue #69).
    QCommandLineOption viewerMicOption(
        "allow-viewer-microphone",
        "Accept (on, the default) or refuse (off) the microphone a viewer sends, then exit",
        "on|off");
    parser.addOption(viewerMicOption);

    QCommandLineOption yesOption("yes", "Accept the --enable-internet agreement, or confirm "
                                        "--clear-admin-password, non-interactively");
    parser.addOption(yesOption);

    // The native engine's measuring instrument: capture + encode one display
    // for a while into a sink, no network, one CSV row per frame. What the
    // encoder benchmarks are judged on. See NativeBench.h for the keys.
    QCommandLineOption nativeBenchOption(
        "native-bench",
        "Benchmark the native capture & encode engine on this machine, without a browser: "
        "key=value list (display=<id>,seconds=10,codec=hevc|h264|av1,fps=0,bitrate=20000,"
        "width=0,height=0,yuv444=0,intra=0,gpu=<id>,preset=1..7,tuning=ull|ll,"
        "multipass=off|quarter|full,aq=0|1,taq=0|1,preanalysis=0|1,"
        "quality=speed|balanced|quality,tu=1..7,vbv=<frames>,out=<csv>). Without display= "
        "the displays and GPUs are listed. Writes one CSV row per frame, prints a summary, "
        "then exits",
        "spec");
    parser.addOption(nativeBenchOption);

    // The service's eyes on the desktop: session 0 cannot probe displays or
    // encoders, so it launches this in the console session and reads the JSON.
    QCommandLineOption nativeProbeOption(
        "native-probe", "Print what the native engine can do on this desktop, as one JSON "
                        "object on stdout (used by the service to ask the console session).");
    parser.addOption(nativeProbeOption);

    // The virtual display helper: the elevated half of "Add Virtual Display"
    // (driver install through SetupAPI) and the desktop half (mode + HDR), run
    // by the installer's elevated task or by the server as a child. Reads a
    // request file, answers with a result file and one JSON line on stdout.
    QCommandLineOption vdisplayApplyOption(
        "vdisplay-apply", "Apply a pending virtual display request (internal: started by the "
                          "elevated scheduled task or by the server itself).");
    parser.addOption(vdisplayApplyOption);
    QCommandLineOption vdisplayStageOption(
        "stage", "With --vdisplay-apply: all|snapshot|driver|mode", "stage", "all");
    parser.addOption(vdisplayStageOption);
    QCommandLineOption vdisplayDirOption("vdisplay-dir",
                                         "With --vdisplay-apply: the staging directory", "dir");
    parser.addOption(vdisplayDirOption);
    QCommandLineOption vdisplayVerbOption(
        "vdisplay-verb", "With --vdisplay-apply: the installer's verb, in place of a request file.",
        "install|uninstall");
    parser.addOption(vdisplayVerbOption);
    // Left behind by a server whose stream turned the other displays off:
    // brings them back if that server dies (VirtualDisplayApply::guard).
    QCommandLineOption vdisplayGuardOption(
        "vdisplay-guard", "Watch a server whose stream turned the other displays off (internal).",
        "server");
    parser.addOption(vdisplayGuardOption);

    // "MoonlightWeb Virtual HID", the HID passthrough's Windows driver: the
    // installer's elevated half (VirtualHidApply.h).
    QCommandLineOption vhidApplyOption(
        "vhid-apply",
        "Install or remove the HID passthrough's driver (internal: run by the installer).",
        "install|uninstall");
    parser.addOption(vhidApplyOption);
    QCommandLineOption vhidDirOption("vhid-dir",
                                     "With --vhid-apply: the driver package's directory", "dir");
    parser.addOption(vhidDirOption);

    // The elevated half of the Update button on Windows: the action of the
    // installer's "MoonlightWeb Update" task (UpdateApply.h).
    QCommandLineOption updateApplyOption(
        "update-apply", "Verify and run the staged update installer (internal: started by the "
                        "elevated scheduled task).");
    parser.addOption(updateApplyOption);

    // The console-session half of opening one of the native host's apps from
    // the session-0 service of older installs (HostAppLauncher).
    QCommandLineOption openOnDesktopOption(
        "open-on-desktop",
        "Open a native host app's command on this desktop (internal: started "
        "by the service as the console user).",
        "command");
    openOnDesktopOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(openOnDesktopOption);

    // Development instance: isolated state (see the applicationName switch at
    // startup), no single-instance lock, and alternate default ports — so it can
    // run alongside an installed service without touching it. Never for production.
    QCommandLineOption devOption("dev", "Run an isolated development instance (separate state, "
                                        "alternate ports, no single-instance lock)");
    parser.addOption(devOption);

    // Settings kept where configuration management wants them. Only the one
    // file moves: sessions, certificates, logs and the lock stay in the data
    // directory. The operator commands above need it too (--status reads the
    // port from it).
    QCommandLineOption configOption(
        "config",
        "Read and write the settings from this file instead of server.json in the "
        "data directory. The file must exist: an empty one starts from the defaults",
        "path");
    parser.addOption(configOption);

    // Diagnostic modes for this run (common/RunFlags.h). The admin page's
    // boxes turn the same ones on for good; these leave server.json alone.
    QCommandLineOption debugOption(
        "debug", "Debug mode for this run: the options of a debug build, the browsers' "
                 "console sent to the client log");
    parser.addOption(debugOption);
    QCommandLineOption verboseOption(
        "verbose", "Verbose logs for this run: DEBUG lines, libdatachannel and Qt network "
                   "diagnostics, and the browsers' pipeline diagnostics");
    parser.addOption(verboseOption);

    // Internal: given by a server that restarts itself to the copy it starts
    // (server/ServerRestart.h): wait for that process to be gone before the
    // single-instance lock and the ports. Never passed further.
    QCommandLineOption afterPidOption("after-pid", "Internal: wait for this server process to end",
                                      "pid");
    afterPidOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(afterPidOption);

    parser.process(app);
    mw::run::setDebugFromCli(parser.isSet(debugOption));
    mw::run::setVerboseFromCli(parser.isSet(verboseOption));
    // What a restart of this server starts again: the allowlist of
    // mw::restart::relaunchArguments, its paths made absolute (a relaunched
    // copy may not start where this one did).
    mw::restart::setRelaunchArguments(mw::restart::relaunchArguments(
        [&parser](const QString& name) { return parser.isSet(name); },
        [&parser](const QString& name) {
            const QString value = parser.value(name);
            if (name == QLatin1String("config") || name == QLatin1String("log"))
                return QFileInfo(value).absoluteFilePath();
            return value;
        }));

    // Before anything builds an AppSettings — every branch below reads it.
    if (parser.isSet(configOption)) {
        const QString path = parser.value(configOption);
        // A file that is missing, unreadable or broken stops the start: running
        // on the defaults instead would write them over the place someone meant
        // to manage (AppSettings::fileOverrideProblem).
        const QString problem = AppSettings::fileOverrideProblem(path);
        if (!problem.isEmpty()) {
            Logger::error(problem);
            return 1;
        }
        AppSettings::setFileOverride(path);
        Logger::info("Settings file: " + QDir::toNativeSeparators(AppSettings::fileOverride()) +
                     " (--config)");
    }

    // Logging was configured from raw argv before the crash handler was
    // installed — see the block above main's parser. Nothing to do here.

    // Bench: no server, no lock, no browser. It needs the interactive desktop
    // (Desktop Duplication), so it is a terminal command, never a service one.
    if (parser.isSet(nativeBenchOption))
        return runNativeBenchCommand(parser.value(nativeBenchOption));
    if (parser.isSet(nativeProbeOption)) return NativeProbeService::runProbeCommand();
    // Before the single-instance lock: the helper is a deliberate second
    // process of the same binary, started while the server holds the lock.
    if (parser.isSet(vdisplayApplyOption))
        return VirtualDisplayApply::run(
            parser.value(vdisplayStageOption), parser.value(vdisplayDirOption),
            parser.isSet(vdisplayVerbOption)
                ? std::optional<QString>(parser.value(vdisplayVerbOption))
                : std::nullopt);
    if (parser.isSet(vdisplayGuardOption))
        return VirtualDisplayApply::guard(parser.value(vdisplayGuardOption));
    if (parser.isSet(vhidApplyOption))
        return VirtualHidApply::run(parser.value(vhidApplyOption), parser.value(vhidDirOption));
    if (parser.isSet(updateApplyOption)) return UpdateApply::run();
#ifdef Q_OS_WIN
    if (parser.isSet(openOnDesktopOption))
        return HostAppLauncher::runOpenOnDesktop(parser.value(openOnDesktopOption));
#endif

    // ── The stream-worker launcher service ──────────────────────────────────
    // Before the lock too: the service is a second process of this binary, and
    // it outlives every server run. Its two verbs are the installer's, elevated.
    if (parser.isSet(workerServiceOption)) return WorkerService::runService();
    if (parser.isSet(workerServiceInstallOption)) return WorkerService::installService();
    if (parser.isSet(workerServiceRemoveOption)) return WorkerService::removeService();
    if (parser.isSet(removeHostDataOption))
        return mw::place::removeHostData(parser.isSet(withLogsOption));
    // The installer's as well, elevated, as the account that installs: the one
    // a server run as a service treats as its own (common/OwnerAccount.h).
    if (parser.isSet(ownerRecordOption)) {
        QString why;
        if (mw::owneraccount::record(mw::owneraccount::machineStore(), &why)) return 0;
        std::fprintf(stderr, "The owner's account is not recorded: %s\n", qPrintable(why));
        return 1;
    }

    // ── Stream-worker child process ─────────────────────────────────────────
    // Branch BEFORE the single-instance lock (the worker is a deliberate second
    // process of the same binary). Its log file was already chosen from argv
    // above — a per-PID file, because two processes on one log file would
    // interleave. stdout carries the worker's JSON event protocol — Logger
    // writes to file/stderr only.
    if (parser.isSet(streamWorkerOption)) {
        // Nothing between the first line of main() and runStreamWorker starts
        // a process, the crash handler included: a worker may have been
        // started with sockets it keeps from its own children only once it
        // has read its config (runStreamWorker).
        // Before anything else runs, and for good: nothing later leaves it.
        if (parser.isSet(signInScreenOption) && !mw::native::NativeHost::enterSignInScreenOnly()) {
            Logger::error("[StreamWorker] the sign-in screen mode does not exist on this platform");
            return 1;
        }
        if (parser.isSet(workerPipeOption)) {
            QString pipeError;
            if (!ConsoleSession::attachWorkerPipes(parser.value(workerPipeOption), &pipeError)) {
                Logger::error("[StreamWorker] " + pipeError);
                return 1;
            }
        }
        Logger::instance()->setConsoleToStderr(true);
        return runStreamWorker(app);
    }

    Logger::info("MoonlightWeb server starting...");
    Logger::info("Version: " + QCoreApplication::applicationVersion());
    // Which QPA plugin won the fallback list — "offscreen" is the whole story
    // behind a missing tray icon or an admin page that never opened by itself,
    // and the first thing to ask for when a headless install misbehaves.
    Logger::info("Qt platform: " + app.platformName() +
                 (mw::hasDisplayServer() ? QString() : QStringLiteral(" (no display — headless)")));

    // Force Qt's TLS backend to OpenSSL. On Windows Qt defaults to Schannel,
    // which cannot import a public cert's PEM private key — handshakes on
    // the public domain fail with SEC_E_CERT_UNKNOWN (0x80090327) and the browser
    // ends up served the LAN self-signed cert (no public-domain SAN), yielding
    // ERR_CERT_COMMON_NAME_INVALID. The OpenSSL plugin + libssl/libcrypto DLLs are
    // shipped next to the exe (CMakeLists), so the PEM cert/key load reliably.
    // Must run before any QSslSocket use locks the active backend.
    if (QSslSocket::activeBackend() != QStringLiteral("openssl")) {
        if (QSslSocket::availableBackends().contains(QStringLiteral("openssl"))) {
            if (QSslSocket::setActiveBackend(QStringLiteral("openssl")))
                Logger::info("Qt TLS backend set to OpenSSL");
            else
                Logger::warning("Failed to set Qt TLS backend to OpenSSL — using " +
                                QSslSocket::activeBackend());
        } else {
            Logger::warning("OpenSSL TLS backend unavailable (plugin/DLLs missing) — "
                            "using " +
                            QSslSocket::activeBackend());
        }
    }

    // Read HTTP/HTTPS port preferences from persisted settings.
    // --http-port (or --port) and --https-port override them when given.
    // A value that is not a port from 1 to 65535 stops here, before anything runs.
    const auto cliPort = [&parser](const QCommandLineOption& o, const char* name,
                                   quint16& out) -> bool {
        if (!parser.isSet(o)) return true;
        bool ok = false;
        const uint v = parser.value(o).toUInt(&ok);
        if (!ok || v == 0 || v > 65535) {
            std::fprintf(stderr, "--%s: not a port (1-65535): %s\n", name,
                         qPrintable(parser.value(o)));
            return false;
        }
        out = static_cast<quint16>(v);
        return true;
    };
    quint16 cliHttpPort = 0, cliHttpsPort = 0;
    if (!cliPort(httpPortOption, "http-port", cliHttpPort)) return 2;
    if (!cliPort(httpsPortOption, "https-port", cliHttpsPort)) return 2;
    AppSettings appSettings;
    // The operator commands below talk to the running instance on this port.
    const auto targetHttpsPort = [&]() -> quint16 {
        return cliHttpsPort ? cliHttpsPort : appSettings.httpsPort(mw::edition::defaultHttpsPort());
    };

    // ── Headless operator commands ───────────────────────────────────────────
    // Talk to the instance that is already running and exit. Two orderings
    // matter here: before the single-instance lock, so these are never mistaken
    // for a second server launch (which would try to surface an admin page
    // nobody can see); and before seedDocumentedDefaults(), so querying the
    // service as a different user than it runs as does not leave a stray
    // server.json behind in that user's home.
    if (parser.isSet(statusOption)) return runStatusCommand(targetHttpsPort());
    if (parser.isSet(newPinOption)) return runNewPinCommand(targetHttpsPort());
    if (parser.isSet(joinPinOption)) return runJoinPinCommand(targetHttpsPort(), JoinPinVerb::Show);
    if (parser.isSet(newJoinPinOption))
        return runJoinPinCommand(targetHttpsPort(), JoinPinVerb::New);
    if (parser.isSet(joinPinOnOption)) return runJoinPinCommand(targetHttpsPort(), JoinPinVerb::On);
    if (parser.isSet(joinPinOffOption))
        return runJoinPinCommand(targetHttpsPort(), JoinPinVerb::Off);
    if (parser.isSet(setAdminPasswordOption)) return runSetAdminPasswordCommand(targetHttpsPort());
    if (parser.isSet(clearAdminPasswordOption))
        return runClearAdminPasswordCommand(targetHttpsPort(), parser.isSet(yesOption));
    if (parser.isSet(enableInternetOption))
        return runEnableInternetCommand(targetHttpsPort(), parser.isSet(yesOption));
    if (parser.isSet(openLinkOption) || parser.isSet(printLinkOption))
        // The keyless page instead of nothing, for a person who clicked to
        // open the admin page: never for a printed link, an isolated --dev
        // instance or an automatic launch, where nobody asked for a page.
        return runOwnerLinkCommand(targetHttpsPort(), parser.isSet(printLinkOption),
                                   !parser.isSet(printLinkOption) && !parser.isSet(devOption) &&
                                       !parser.isSet(autostartOption));
    if (parser.isSet(waitLinkOption)) return runWaitLinkCommand();
    if (parser.isSet(localRequestOption))
        return runLocalRequestCommand(parser.value(localRequestOption));
    if (parser.isSet(viewerMicOption))
        return runViewerMicCommand(targetHttpsPort(), parser.value(viewerMicOption));
    if (parser.isSet(maxFrameRateOption) || parser.isSet(maxBitrateOption) ||
        parser.isSet(maxResolutionOption)) {
        // Not given: nothing to change; given empty: a bad value.
        const auto given = [&parser](const QCommandLineOption& o) -> std::optional<QString> {
            if (!parser.isSet(o)) return std::nullopt;
            return parser.value(o);
        };
        return runStreamLimitsCommand(targetHttpsPort(), given(maxFrameRateOption),
                                      given(maxBitrateOption), given(maxResolutionOption));
    }

    appSettings.seedDocumentedDefaults(); // write documented file-only keys if absent
    appSettings.migrateHostApps();        // the betas' gamescope_apps → host_apps

    // The admin page's diagnostic box, on top of this run's flags.
    mw::run::setDebugSetting(appSettings.debugMode());
    mw::run::applyVerboseLogging();
    if (mw::run::debug())
        Logger::info(mw::run::debugFromCli() ? "Debug mode on (--debug)"
                                             : "Debug mode on (admin page)");

    quint16 httpPort = appSettings.httpPort(devMode ? kDevHttpPort : 80);
    if (cliHttpPort) httpPort = cliHttpPort;

    // ── The server this one replaces (a restart) ─────────────────────────────
    // Before the lock and the ports, which it still holds while it exits.
    if (parser.isSet(afterPidOption)) {
        qint64 pid = 0;
        if (!mw::restart::parsePid(parser.value(afterPidOption), &pid))
            Logger::warning(QStringLiteral("--after-pid: not a process number, ignored"));
        else if (mw::restart::waitForPredecessor(pid, 20000))
            Logger::info(QStringLiteral("[System] The server this one replaces has exited"));
        else
            Logger::info(QStringLiteral("[System] No earlier server to wait for, or it did not "
                                        "exit in 20 s: asking the channel"));
    }

    // ── This install's server, asked before any lock (SVCFIND) ──────────────
    // A service keeps its lock in its own profile, out of this account's
    // sight; its channel is the machine's. So the channel is asked first, and
    // only "nothing listens" lets this launch go on to start a server. A
    // server proved to be this install's is never doubled, whatever comes
    // after; anything else holding the name starts nothing either. A restart
    // (--after-pid) asks too, once the server it replaces is gone: anybody
    // may pass that flag. A service that finds the name held goes on, and
    // tries for its channel again later (Server::listenKeepTrying).
    {
        using namespace mw::localchannel;
        const bool serviceLaunch = !qEnvironmentVariableIsEmpty("MW_SERVICE");
        const bool restart = parser.isSet(afterPidOption);
        const Probe found = probe(localChannelEndpoints());
        if (found.outcome == ProbeOutcome::Found)
            Logger::info(QStringLiteral("[LocalChannel] this install's server already runs%1")
                             .arg(found.service ? QStringLiteral(", as a service") : QString()));
        const LaunchDecision decision = launchDecision(found, serviceLaunch, restart);
        switch (decision.step) {
        case LaunchStep::Start: break;
        case LaunchStep::Stop:
            Logger::warning(
                QStringLiteral("[LocalChannel] this install's server already runs: not started"));
            return kLaunchRefusedExitCode;
        case LaunchStep::Surface:
            return surfaceRunningServer(app, parser.isSet(autostartOption),
                                        appSettings.httpsPort(mw::edition::defaultHttpsPort()),
                                        found.service);
        case LaunchStep::Refuse:
            if (decision.refusal == Refusal::Refused)
                Logger::warning(QStringLiteral("[LocalChannel] a program that is not this "
                                               "install's server holds its channel: not started "
                                               "(%1)")
                                    .arg(refusedProbeReason(found)));
            return refuseLaunch(app, decision.refusal, !restart);
        }
    }

    // ── Single instance ──────────────────────────────────────────────────────
    // The app has no window: launching it again (Desktop shortcut / Apps /
    // Start-menu click) must not spawn a duplicate server on fallback ports.
    // Surface the running instance's admin page instead, then exit cleanly
    // (exit 0 = no supervisor relaunch).
    QLockFile instanceLock(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                           "/moonlightweb.lock");
    instanceLock.setStaleLockTime(0); // stale detection by PID liveness only
    // A --dev instance deliberately runs beside the installed one; it holds its
    // own lock file anyway (isolated state), so this only skips the "surface the
    // running admin page and exit" path. The DEV build keeps the lock: it is an
    // installed application, and a second launch has to surface the first.
    if (!mw::edition::devFlag() && !instanceLock.tryLock(100)) {
        Logger::info("Another instance is already running");
        // The server we just found may be a service with no desktop to draw on
        // (Windows session 0, systemd). Then this process stays as its tray.
#ifdef Q_OS_WIN
        const bool ownerHidden = lockOwnerHasNoDesktopHere(instanceLock);
#else
        const bool ownerHidden = false;
#endif
        return surfaceRunningServer(app, parser.isSet(autostartOption),
                                    appSettings.httpsPort(mw::edition::defaultHttpsPort()),
                                    ownerHidden);
    }

    // ── The local channel, opened now (SVCFIND) ──────────────────────────────
    // Before anything else of the server, so that a launch at the same moment
    // (the login item beside a service at logon) finds this server rather than
    // nothing. Until every route it may ask for exists, it answers through the
    // same gate, 503 "starting" to whoever is let in (earlyReply), on its own
    // thread: this one turns no event loop until the server runs. It is
    // closed on every way out of here, a start that fails included: its
    // owners go out of scope.
    auto localChannelRoute = std::make_shared<mw::localchannel::Server::Handler>();
    mw::localchannel::Server localChannel;
    mw::localchannel::Server machineChannel;
    localChannel.holdUntilRouted();
    machineChannel.holdUntilRouted();
    {
        const mw::localchannel::Server::Handler handler =
            [localChannelRoute](const mw::localchannel::Request& request,
                                mw::localchannel::Server::Respond respond) {
                if (*localChannelRoute) {
                    (*localChannelRoute)(request, std::move(respond));
                    return;
                }
                respond(mw::localchannel::earlyReply(request));
            };
        // Its own account alone, unless it runs as a service: nobody signs in
        // with a service's account, and the tray icon that stands for it runs
        // in the session of whoever is at the PC.
        const bool serviceVar = !qEnvironmentVariableIsEmpty("MW_SERVICE");
        const mw::localchannel::Audience audience =
            mw::localchannel::audienceFor(serviceVar, mw::localchannel::runsInSessionZero());
        QString why;
        if (localChannel.listenKeepTrying(localChannelEndpoint(), handler, &why, audience))
            Logger::info(QStringLiteral("[LocalChannel] open"));
        else if (!localChannel.isRetrying())
            Logger::error(QStringLiteral("[LocalChannel] not open: %1").arg(why));
        // Linux, macOS: a service's account is not the desktop's, and its own
        // socket is out of their reach; the machine's one is where they ask.
        const QString machine =
            mw::localchannel::machineEndpoint(mw::edition::isDevBuild(), mw::edition::devFlag());
        if (serviceVar && !machine.isEmpty()) {
            if (machineChannel.listenKeepTrying(machine, handler, &why,
                                                mw::localchannel::Audience::SignedIn))
                Logger::info(QStringLiteral("[LocalChannel] the machine's channel open"));
            else if (!machineChannel.isRetrying())
                Logger::error(
                    QStringLiteral("[LocalChannel] the machine's channel not open: %1").arg(why));
        }
    }

    HttpServer server(httpPort);
    // The channel's route to this server goes before the server does: from
    // then on, until the channel closes, it answers as it did while starting.
    const auto localChannelUnroute =
        qScopeGuard([localChannelRoute, &localChannel, &machineChannel]() {
            localChannel.holdUntilRouted();
            machineChannel.holdUntilRouted();
            *localChannelRoute = {};
        });

    // Pass domain and cert settings to HttpServer so loadCert() can find
    // the correct certificate by CN matching (or load from env var / file).
    server.setDomain(appSettings.domain());
    server.setCertPem(appSettings.certPem());
    server.setCertKey(appSettings.certKey());

    // A virtual display the admin added lives only as long as the process
    // that holds it (macOS): bring it back before the first probe looks.
    VirtualDisplay::resetAtStartup();

    // Initialize ComputerManager (Phase 2: host discovery)
    ComputerManager computerManager(&app);
    computerManager.init();

    // Phase 3: Initialize pairing identity (generates RSA keypair if needed)
    IdentityManager::get();
    Logger::info("Pairing identity initialized");

    // Force OpenSSL init before any PeerConnection is created.
    // libdatachannel inits OpenSSL lazily; if the first DTLS handshake
    // triggers a race on the static init mutex, SSL_ERROR_SYSCALL can occur.
    // Doing a synchronous init here avoids the race entirely.
    {
        OPENSSL_init_ssl(OPENSSL_INIT_LOAD_SSL_STRINGS | OPENSSL_INIT_LOAD_CRYPTO_STRINGS |
                             OPENSSL_INIT_NO_ATEXIT,
                         nullptr);
        OPENSSL_init_crypto(OPENSSL_INIT_LOAD_CRYPTO_STRINGS, nullptr);
        Logger::info("OpenSSL initialized");
    }

    // Read remaining persistent settings
    quint16 httpsPort = appSettings.httpsPort(devMode ? kDevHttpsPort : 443);
    if (cliHttpsPort) httpsPort = cliHttpsPort;
    VideoCodec preferredCodec = appSettings.videoCodec();
    bool upnpEnabled = appSettings.upnpEnabled();
    QString stunServer =
        mw::edition::lanOnly() ? QStringLiteral("(none, LAN-only)") : appSettings.stunServer();
    Logger::info("[main] Settings: http_port=" + QString::number(httpPort) +
                 ", https_port=" + QString::number(httpsPort) +
                 ", video_codec=" + AppSettings::videoCodecToString(preferredCodec) +
                 ", upnp_enabled=" + (upnpEnabled ? "true" : "false") +
                 ", stun_server=" + stunServer);

    // ── AuthManager (PIN-based + certificate authentication) ────────────────
    AuthManager authManager(&appSettings);
    authManager.setHostSessionRepairBefore(appSettings.hostSessionRepairBefore());

    // Generate certificate token on first startup (persisted forever)
    if (authManager.certificateToken().isEmpty()) {
        QString token = authManager.generateCertificateToken();
        Logger::info(
            QString("[Auth] Initial certificate token generated (%1 chars)").arg(token.size()));
    } else {
        Logger::info("[Auth] Certificate token already exists");
    }

    Logger::info("[Auth] No PIN set by default — admin must generate one");
    Logger::info("[Auth] Access the admin page at https://localhost/");
    Logger::info("[Auth] Remote access requires a generated PIN");
    server.setAuthManager(&authManager);
    // A host's pairing is its session's; a session gone leaves it to others.
    computerManager.setSessionAlivePredicate(
        [&authManager](const QString& id) { return authManager.hasLiveSession(id); });
    const bool adminLocked = parser.isSet(noAdminOption);
    server.setAdminLocked(adminLocked);
    if (adminLocked)
        Logger::info("[Auth] Booth mode (--noadmin): administration is off until a restart "
                     "without the flag");
    const bool boothShare = adminLocked && appSettings.shareInBoothMode();
    server.setBoothShare(boothShare);
    if (boothShare)
        Logger::info("[Auth] Booth mode: sharing during a stream stays on (share_in_booth_mode)");
    // Several devices on one stream (issue #68): in admin mode and under
    // --noadmin alike. Never the PIN in the log, only whether one is set.
    const bool multiSession = appSettings.multiSessionEnabled();
    server.setMultiSession(multiSession);
    if (multiSession)
        Logger::info(QStringLiteral("[Auth] Several devices on one stream: a device signed in "
                                    "joins the stream it opens (multi_session_enabled; level %1, "
                                    "%2)")
                         .arg(appSettings.multiSessionLevel(),
                              appSettings.multiSessionPin().isEmpty() ? QStringLiteral("no PIN")
                                                                      : QStringLiteral("PIN set")));
    // The machine's name for a signed-in session only: the entry link alone
    // does not say whose machine is behind it (HomeScreenShell.h).
    server.setHomeScreenIdentity([&appSettings, &authManager, &server](const HttpRequest& req) {
        return HttpServer::HomeScreenIdentity{
            appSettings.rendezvousId(),
            mw::homescreen::shownMachineName(appSettings.displayName(),
                                             server.isAuthenticated(req)),
            req.viaTunnel ? authManager.homeScreenKey(HttpServer::sessionTokenFromRequest(req))
                          : QString()};
    });

    QObject::connect(&authManager, &AuthManager::pinChanged, [](const QString& pin) {
        // Never the PIN itself: it opens the instance, and logs get shared.
        Logger::info(pin.isEmpty() ? QStringLiteral("[Auth] PIN cleared")
                                   : QStringLiteral("[Auth] PIN changed"));
    });

    // Phase 5b: WebRTC DataChannel relay + signaling tracking
    // In --dev the whole block moves: the signaling base also seeds the control
    // channel (base + 2) and the per-slot worker ports (base + 10 * slot), so
    // leaving it at the default would collide with an installed instance.
    quint16 signalingPort = parser.value("ws-port").toUShort();
    if (devMode && !parser.isSet(wsPortOption)) signalingPort = kDevSignalingPort;
    QPointer<DataChannelRelay> g_ActiveRelay;
    QPointer<MediaTrackRelay> g_ActiveMediaTrackRelay;
    QPointer<StreamRelay> g_ActiveStreamRelay;
    // The StreamSession that owns the single active relay+signaling graph. Needed
    // so a take-over can call its quit() (stops the SignalingServer FIRST, freeing
    // the fixed signaling port before the slow relay/moonlight teardown).
    QPointer<StreamSession> g_ActiveSession;
    // The active relay QObject. A QPointer auto-nulls only when the relay is fully
    // DESTROYED — i.e. after the slow moonlight LiStopConnection and after the
    // child SignalingServer released the fixed port. A new session must wait for
    // this to be null before starting (one signaling port + one moonlight singleton
    // process-wide). Covers both take-over and self-disconnect-then-relaunch.
    QPointer<QObject> g_ActiveRelayRoot;
    // Per-browser uniqueid of the relay that currently owns the single active
    // session. Used to reject a stale /quit from a client that was taken over
    // (its quit would otherwise tear down the NEW owner via the global pointer).
    QString g_ActiveClientUniqueId;
    // The authenticated device behind that relay (its AuthManager session
    // token), empty for localhost: a revoked session ends this relay only when
    // the relay is that session's.
    QString g_ActiveSessionToken;
    // UUID of the host the active relay streams from. Needed by teardown paths
    // that have no HTTP request to read the host from (revoked-device kill).
    QString g_ActiveHostUuid;
    // Aspect ratio the owner's last launch settled on, per host. A guest cannot
    // know the host's screen format — its own monitor says nothing about it —
    // so its stream inherits what the owner's browser measured for that host
    // (frontend/js/stream/AspectProbe.js). Keyed by host so two owners on two
    // different hosts never hand each other's ratio to a player.
    QHash<QString, QString> g_HostAspect;

    // ── Concurrent stream worker slots ─────────────────────────────────────
    // With stream_worker_enabled (default), every session runs in its own
    // `--stream-worker` child process, which is what allows concurrent
    // sessions (moonlight-common-c is process-global). Slot 0 is the owner's
    // primary stream (/ws, 48001/48002); slot 1 the standby used by the
    // frontend's seamless quality switching (/ws1, 48011/48012); slots 2..5
    // belong to invited players (/ws2../ws5, from the second base onwards), one each.
    //
    // Slot 0 keeps the historical pair; every other slot takes two consecutive
    // ports from a second base, signaling then relay (see planSlotPorts).
    static constexpr int kOwnerSlots = 2; // 0 = primary, 1 = standby
    static constexpr int kTotalSlots = kOwnerSlots + ShareManager::kSlotCount;
    // A feed's worker counts the devices on its pipe up to one per slot.
    static_assert(feedcount::kMaxCount == kTotalSlots, "FeedSubscriberCount.h: one per slot");
    // Slots up to kTotalSlots are addressed directly by index: 0/1 by the owner
    // paths, 2..5 by ShareManager when a player joins. Above that, acquire()
    // hands out slots to devices streaming a DIFFERENT host, which is what lets
    // independent sessions coexist instead of evicting each other.
    //
    // The ceiling is not a round number picked by hand: it is however many the
    // port plan can carry (see planSlotPorts), never fewer than the reserved
    // slots. The pool then creates them one at a time, as launches ask for
    // them — so a household that streams twice reserves two routes, not the
    // whole plan. What a single host may actually use is a separate, smaller
    // question, answered per backend by concurrentSessionCap().
    const SlotPortPlan kSlotPlan = planSlotPorts(signalingPort, kSlotHardCeiling);
    const int kMaxSlots = qMax(kTotalSlots, kSlotPlan.maxSlots);
    SessionPool g_Pool(signalingPort, kSlotPlan.extraBase, kTotalSlots, kMaxSlots);

    // The UDP ports every stream shares (server.json ice_udp_mux; a
    // prototype, off unless asked for, or unless the build is the DEV
    // edition and the file says nothing). Made here, ahead of the router's
    // allocator, which reaches it from a thread of its own and must go first;
    // started further down, with the allocator (IceMuxPorts).
    IceMux g_IceMux;
    qInfo() << "[Session] Stream slots: reserved" << kTotalSlots << "max" << kMaxSlots
            << "— slot 0 signaling" << signalingPort << ", slots 1.. from" << kSlotPlan.extraBase;

    // ── Several devices on one stream (multi_session_enabled, issue #68) ─────
    // The tries at the stream join PIN, whoever makes them (MultiSessionPin):
    // the PIN itself is the settings file's.
    MultiSessionPin joinPins;
    // Whether each stream has a PIN of its own (multi_session_pin_mode
    // "stream"), read as multi_session_enabled is: once, here. streamDesk is
    // made for it further down, with the seats, and stays null otherwise.
    const bool perStreamPin = multiSession && appSettings.multiSessionPinShown() &&
                              appSettings.multiSessionPinPerStream();
    std::unique_ptr<StreamDesk> streamDesk;
    // The one PIN of the server, that a start, a join and the sharing board
    // ask: none where each stream has its own.
    const auto serverPin = [&appSettings, perStreamPin]() {
        return perStreamPin ? QString() : appSettings.multiSessionPin();
    };
    const auto isOwnerSlot = [](int i) { return i < kOwnerSlots || i >= kTotalSlots; };
    // The same PIN when a stream starts, on the same tries (StartPin): a new
    // stream asks for it, the same stream again shortly after goes on a pass.
    StartPin startPins(joinPins);
    // A token that is no live session is taken as an ephemeral one: no waiver.
    startPins.setEphemeralTest(
        [&authManager](const QString& token) { return !authManager.isLastingSession(token); });
    // What runs now, for those passes: each owner's stream, by host and app.
    const auto liveStartKeys = [&g_Pool, isOwnerSlot]() {
        QList<StartPin::Key> keys;
        for (int i = 0; i < g_Pool.size(); ++i) {
            if (!g_Pool.live(i) || !isOwnerSlot(i)) continue;
            const SessionPool::Slot& sl = g_Pool.at(i);
            if (!sl.hostUuid.isEmpty()) keys.append(StartPin::Key{sl.owner, sl.hostUuid, sl.appId});
        }
        return keys;
    };
    // Starts the gate let through whose worker is not in its slot yet (a launch
    // takes seconds): the next start finds them in reach as if they were up,
    // until they answer, or for kGatePendingMs at most.
    struct GatePendingStart
    {
        QString hostUuid;
        int appId = 0;
        QString clientUniqueId;
        StreamOwner owner;
        qint64 sinceMs = 0;
        QString screenKey; // captureKeyFor
    };
    QHash<quint64, GatePendingStart> gatePendingStarts;
    quint64 gatePendingSeq = 0;
    // The streams an owner left to their guests, by host and screen, for a
    // guest whose seat starts after the owner left (MultiSessionGate). Noted
    // as a guest's stream starts, gone with the screen's last guest, and with
    // an owner's stream starting there again.
    MultiSessionGate::HeldStreams heldStreams;
    // The gate's lines: one per decision, at most one a second for the same.
    MultiSessionGate::GateLogThrottle gateLog;
    // Every start under way, an owner's or a guest's, whatever the key: the
    // idle sweep ends nothing a start is on its way to, and frees no seat a
    // start is on its way to fill. Until the start answers, or for
    // kGatePendingMs at most. Times on InputActivity::monotonicMs().
    struct StartInFlight
    {
        QString hostUuid;
        int slot = -1; // a guest's seat; -1 for an owner's start
        QString clientUniqueId;
        qint64 sinceMs = 0;
    };
    QHash<quint64, StartInFlight> startsInFlight;
    quint64 startsInFlightSeq = 0;

    // Thin names kept over the pool: they read better at the call sites and
    // leave the slot arithmetic in one place.
    auto slotSignalingPort = [&g_Pool](int slot) -> quint16 { return g_Pool.signalingPort(slot); };
    auto slotWsPath = [](int slot) -> QString { return SessionPool::wsPath(slot); };
    // True when ANY slot other than @p slot still has a live worker. Sunshine
    // sessions share one running app, so a /cancel while this is true would
    // terminate the game for whoever is left.
    // Takes the host explicitly: the answer only means anything within one
    // host, and every caller uses it to decide whether a Sunshine /cancel is
    // safe. Passing the host at the call site keeps that choice visible.
    auto anyOtherSlotLive = [&g_Pool](int slot, const QString& hostUuid) {
        return g_Pool.anyOtherLiveOnHost(slot, hostUuid);
    };
    // Moonlight's model (issue #24): on a host whose app outlives the stream,
    // a stream ending — Stop, a closed tab, a lost link — leaves the app
    // running for the viewer to resume, and only an explicit "Quit app" sends
    // the /cancel. Sunshine's /cancel is not scoped to anyone anyway: it ends
    // every session and terminates the app for all.
    auto appOutlivesStream = [&computerManager](const QString& hostUuid) {
        std::unique_ptr<IStreamBackend> backend = computerManager.backendForHost(hostUuid);
        return backend && backend->capabilities().resumableApps;
    };
    // Where each device runs its own app (MultiSeat: a seat, an Apollo, per
    // device), quitting is the device's business, done through the backend
    // under the seat's own certificate. Never the machine's GameStream server:
    // a /cancel sent there reached no seat — the seat's app kept running — and
    // would have ended whatever the machine itself was streaming (MultiSeat
    // bench, 05/10/2026).
    auto quitsPerDevice = [&computerManager](const QString& hostUuid) {
        std::unique_ptr<IStreamBackend> backend = computerManager.backendForHost(hostUuid);
        return backend && backend->capabilities().runningAppPerDevice;
    };
    // And which device each of those seats is, as this server saw it start
    // there (SeatClaims): a seat is listed, started on, read and quit by that
    // device only. A session that expired leaves its seats to be claimed again
    // by the same device; a revoked or signed-out one's match nobody.
    SeatClaims seatClaims;
    QObject::connect(&authManager, &AuthManager::sessionEnded, qApp,
                     [&seatClaims](const QString& id, AuthManager::SessionEnd how) {
                         seatClaims.forget(
                             [&id](const StreamOwner& o) {
                                 return o.kind == StreamOwner::Kind::Session &&
                                        AuthManager::isTokenOf(o.token, id);
                             },
                             how == AuthManager::SessionEnd::Expired ? SeatClaims::Gone::Expired
                                                                     : SeatClaims::Gone::Ended);
                     });
    QObject::connect(
        &authManager, &AuthManager::streamingSessionRevoked, qApp,
        [&seatClaims](const QString& id) {
            // Empty: every session went at once (one session is
            // sessionDestroyed's).
            if (!id.isEmpty()) return;
            seatClaims.forget(
                [](const StreamOwner& o) { return o.kind == StreamOwner::Kind::Session; },
                SeatClaims::Gone::Ended);
        });
    // A session that ends, however it ends, takes its start passes with it;
    // every session at once takes them all.
    QObject::connect(&authManager, &AuthManager::sessionEnded, qApp,
                     [&startPins](const QString& id, AuthManager::SessionEnd) {
                         startPins.forget([&id](const StreamOwner& o) {
                             return o.kind == StreamOwner::Kind::Session &&
                                    AuthManager::isTokenOf(o.token, id);
                         });
                     });
    QObject::connect(&authManager, &AuthManager::streamingSessionRevoked, qApp,
                     [&startPins](const QString& id) {
                         if (id.isEmpty()) startPins.forgetAll();
                     });
    // Asked by every route that names a seat, before it touches anything. Hosts
    // without seats of their own are not concerned.
    auto seatRefusal = [&seatClaims, &quitsPerDevice](
                           const HttpRequest& req, const QString& hostUuid, const QString& raw,
                           SeatClaims::Use use) -> std::optional<HttpResponse> {
        if (!quitsPerDevice(hostUuid)) return std::nullopt;
        const QString uid = sanitizeClientUniqueId(raw);
        const StreamOwner who =
            StreamOwner::of(req.isThisMachine, HttpServer::streamTokenFromRequest(req));
        const bool known = seatClaims.recorded(hostUuid, uid);
        const SeatClaims::Outcome outcome =
            seatClaims.admit(hostUuid, uid, raw, who, use, SeatClaims::adminEscape(req));
        if (outcome != SeatClaims::Outcome::Allow)
            qInfo() << "[seat] Refused:" << SeatClaims::outcomeName(outcome) << "("
                    << StreamOwner::kindName(who.kind) << ")";
        else if (!known && seatClaims.recorded(hostUuid, uid))
            qInfo() << "[seat] A device holds its seat now (" << StreamOwner::kindName(who.kind)
                    << ")";
        return SeatClaims::refusal(outcome);
    };
    auto quitDeviceApp = [&computerManager](const QString& hostUuid, const QString& uid,
                                            std::function<void(bool ok, QString why)> done) {
        std::shared_ptr<IStreamBackend> backend(computerManager.backendForHost(hostUuid).release());
        if (!backend || uid.isEmpty()) {
            if (done) done(false, QStringLiteral("No device to quit the app of"));
            return;
        }
        // The callback keeps the backend alive: its replies are parented to it.
        backend->quit(QString(), uid, [backend, done](bool ok, const BackendError& err) {
            if (done) done(ok, err.message);
        });
    };
    // The seat policy (Bruno, 05/10/2026): a device's seat is free again once
    // it has neither a stream nor a running app. A game left running is never
    // cut, and there is no idle timer. Asked after every stream end and quit.
    auto releaseSeatIfIdle = [&computerManager, &g_Pool, &seatClaims](const QString& hostUuid,
                                                                      const QString& uid) {
        if (uid.isEmpty()) return;
        std::shared_ptr<IStreamBackend> backend(computerManager.backendForHost(hostUuid).release());
        if (!backend || !backend->capabilities().runningAppPerDevice) return;
        auto streaming = [&g_Pool, hostUuid, uid]() {
            for (int i = 0; i < g_Pool.size(); ++i) {
                const SessionPool::Slot& sl = g_Pool.at(i);
                if (sl.worker && sl.hostUuid == hostUuid && sl.clientUniqueId == uid) return true;
            }
            return false;
        };
        if (streaming()) return;
        backend->runningAppForDevice(uid, [backend, streaming, uid, hostUuid,
                                           &seatClaims](bool ok, const BackendError&, int appId) {
            // Unknown is not idle: keep the seat rather than hand a running
            // game's account to someone else.
            if (!ok || appId != 0 || streaming()) return;
            backend->releaseDevice(uid);
            seatClaims.release(hostUuid, uid);
        });
    };
    // "MoonlightWeb Virtual Display" goes off only once nothing streams it,
    // judged when its grace runs out rather than when a stream ends: a
    // take-over's /start asks for it before the stream it replaces is torn
    // down, and that teardown starts the grace again under the new stream.
    VirtualDisplayJob::instance().setInUse([&g_Pool]() {
        for (const SessionPool::Slot& sl : g_Pool) {
            if (!sl.worker.isNull() && sl.hostUuid == NativeHostBackend::hostUuid() &&
                NativeHostBackend::usesVirtualDisplay(sl.appId))
                return true;
        }
        return false;
    });
    // What a display card says of the stream on its screen now: the GPU its
    // worker reported encoding on (SessionPool::Slot::encodeGpu), by the
    // screen's key as the start found it. Never which client or slot.
    NativeHostBackend::setEncodeGpuNow([&g_Pool](const QString& screenKey) {
        for (const SessionPool::Slot& sl : g_Pool) {
            if (!sl.worker.isNull() && sl.hostUuid == NativeHostBackend::hostUuid() &&
                !sl.encodeGpu.isEmpty() &&
                sl.screenKey.compare(screenKey, Qt::CaseInsensitive) == 0)
                return sl.encodeGpu;
        }
        return QString();
    });
    // Slots 2..5 are the invited players'; every other one is a signed-in device.
    const auto streamsVirtualDisplay = [&g_Pool](bool guests) {
        for (int i = 0; i < g_Pool.size(); ++i) {
            const SessionPool::Slot& sl = g_Pool.at(i);
            if ((i >= kOwnerSlots && i < kTotalSlots) == guests && !sl.worker.isNull() &&
                sl.hostUuid == NativeHostBackend::hostUuid() &&
                NativeHostBackend::usesVirtualDisplay(sl.appId))
                return true;
        }
        return false;
    };
    VirtualDisplayJob::instance().setOwnerOn(
        [streamsVirtualDisplay]() { return streamsVirtualDisplay(false); });
    VirtualDisplayJob::instance().setGuestOn(
        [streamsVirtualDisplay]() { return streamsVirtualDisplay(true); });
    VirtualDisplayJob::instance().setBeforeRelease([]() {
        if (g_HostAppCloseOnRelease.isEmpty()) return false;
        for (const QString& command : std::as_const(g_HostAppCloseOnRelease)) {
            qInfo().noquote() << "[Session] closing what the virtual display showed:" << command;
            QString why;
            if (!HostAppLauncher::open(command, &why))
                qWarning().noquote() << "[Session] the app's quit command failed:" << why;
        }
        g_HostAppCloseOnRelease.clear();
        return true;
    });
    // A real display's stream with the others off (VDEXCLALL): whether any
    // other stream runs or is launching on this PC — any slot but
    // @p exceptSlot, guests and our virtual display included.
    g_OtherStreamOn = [&g_Pool](int exceptSlot) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        for (int i = 0; i < g_Pool.size(); ++i) {
            if (i == exceptSlot) continue;
            if (!g_Pool.at(i).worker.isNull()) return true;
            const qint64 since = g_SlotLaunchingSinceMs.value(i, 0);
            if (since > 0 && now - since < kLaunchingCountsMs) return true;
        }
        return VirtualDisplayJob::instance().running() ||
               AppSettings().virtualDisplay().value(QLatin1String("active")).toBool(false);
    };
    // The others back once no stream is left on the display kept, after a
    // grace (@p graceMs): a reload or a take-over of the same display comes
    // back to the screens as they were, a crash's page in kCrashGraceMs.
    // Whether a stream shows the display kept (@p kept); @p launching, whether
    // any stream is still on its way, on whichever display (VDGRACE).
    g_KeptStreamed = [&g_Pool](const QString& kept, bool* launching) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        bool streamed = false;
        bool onItsWay = false;
        for (int i = 0; i < g_Pool.size(); ++i) {
            const SessionPool::Slot& sl = g_Pool.at(i);
            if (!sl.worker.isNull() && sl.hostUuid == NativeHostBackend::hostUuid() &&
                screenKeyForApp(sl.appId) == kept)
                streamed = true;
            const qint64 since = g_SlotLaunchingSinceMs.value(i, 0);
            if (since > 0 && now - since < kLaunchingCountsMs) onItsWay = true;
        }
        if (launching) *launching = onItsWay;
        return streamed;
    };
    // The others back once no stream is left on the display kept, after a
    // grace (@p graceMs): a reload or a take-over of the same display comes
    // back to the screens as they were, a crash's page in kCrashGraceMs. A
    // stream still launching waits one more grace; a grace armed before a
    // later KeepOnly or RestoreLayout does nothing (VDGRACE).
    g_RestoreKeptSoon = [](int graceMs) {
        const quint64 armedAt = VirtualDisplayJob::instance().layoutGeneration();
        QTimer::singleShot(graceMs, qApp, [armedAt, graceMs]() {
            const QString kept = VirtualDisplayJob::keptDisplay();
            bool launching = false;
            const bool streamed = !kept.isEmpty() && g_KeptStreamed(kept, &launching);
            switch (VirtualDisplay::keptGraceEnd(armedAt,
                                                 VirtualDisplayJob::instance().layoutGeneration(),
                                                 !kept.isEmpty(), streamed, launching)) {
            case VirtualDisplay::KeptGraceEnd::Nothing: return;
            case VirtualDisplay::KeptGraceEnd::Again: g_RestoreKeptSoon(graceMs); return;
            case VirtualDisplay::KeptGraceEnd::Restore: break;
            }
            qInfo() << "[Session] no stream left on the display kept — the other displays "
                       "back on";
            VirtualDisplayJob::instance().restoreLayout(nullptr);
        });
    };
#ifdef Q_OS_WIN
    // A server that died with the other displays off for a real display's
    // stream: its guard has brought them back, or this does.
    VirtualDisplayJob::instance().restoreLeftLayout();
#endif
    // Whether a host is offered a second session of its app (the standby of
    // the seamless quality switch, issue #36): decided from what this server
    // sees of each standby (server/DualSupport.h). A host kept to one session,
    // or one that refused a standby lately, gets dual_supported false and the
    // page takes the classic relaunch.
    DualSupport g_DualSupport(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                              QStringLiteral("/dual-support.json"));
    if (g_DualSupport.loaded() == DualSupport::Loaded::Replaced)
        qInfo() << "[dual] dual-support.json was not in the current format: started empty";
    else if (g_DualSupport.size() > 0)
        qInfo() << "[dual]" << g_DualSupport.size() << "host(s) kept to one session";
    // When a standby (slot 1) launch starts: if slot 0 dies within ~3s of it,
    // the host "took over" instead of adding a session → mark no-dual.
    qint64 g_LastStandbyStartMs = 0;
    // Uniqueids whose Sunshine app session is (likely) still alive: set when a
    // worker reports streaming, cleared when a /cancel is actually sent.
    // Workers are fresh processes (their in-process resume hint is empty), so
    // the parent carries the hint: a launch for a live uid goes straight to
    // /resume — Sunshine rejects /launch while an app is running.
    QSet<QString> g_LiveSunshineUids;
    // Sunshine /cancels held back after a stream worker ended on its own (see
    // its ended handler), keyed by uniqueid. A /start from the same browser to
    // the same host within the grace window drops it: that browser is walking
    // its transport chain, and needs the app session it is about to /resume.
    struct PendingHostCancel
    {
        QPointer<QTimer> timer;
        QString hostUuid;
    };
    QHash<QString, PendingHostCancel> g_PendingHostCancels;
    auto dropPendingHostCancel = [&g_PendingHostCancels](const QString& uid,
                                                         const QString& hostUuid) {
        auto it = g_PendingHostCancels.find(uid);
        if (it == g_PendingHostCancels.end() || it->hostUuid != hostUuid) return false;
        if (it->timer) it->timer->deleteLater();
        g_PendingHostCancels.erase(it);
        return true;
    };
    // A stream is started or ended only by the browser its session was paired
    // with (LaunchGate): off the tunnel and off a TV's plain HTTP, a session
    // with a key signs its launches and Stops. Its routes are registered with
    // /start's, its guard wraps /start, /quit and stop-session whole. Made
    // before g_StreamEnds, which tells it of every end: it outlives the calls.
    LaunchGate launchGate({
        [](const HttpRequest& req) { return HttpServer::sessionTokenFromRequest(req); },
        [&authManager](const HttpRequest& req) {
            if (req.viaTunnel || req.lanHttp) return QByteArray();
            return authManager.sessionPairingKey(HttpServer::sessionTokenFromRequest(req));
        },
        [&appSettings]() { return PairingCrypto::keyId(appSettings.hostSigningPublicKey()); },
        [&server](const QString& address) { server.reportAuthFailure(address); },
        // Only a worker's stream has an id to tie a quit ticket to: with
        // stream_worker_enabled=false none is issued, and a closing page's bare
        // Stop is refused — the app runs on, the Stop button still ends it.
        [&g_Pool](const QString& hostUuid, int slot, const QString& session) {
            if (session.isEmpty() || slot < 0 || slot >= g_Pool.size()) return QString();
            const SessionPool::Slot& sl = g_Pool.at(slot);
            const StreamWorkerHost* worker = g_Pool.workerAs<StreamWorkerHost>(slot);
            if (!worker || sl.hostUuid != hostUuid || sl.sessionToken != session) return QString();
            return worker->streamId();
        },
        []() { return QDateTime::currentMSecsSinceEpoch(); },
    });
    // How each recent stream ended, for the page that lost its link: a worker
    // that crashed under it is started again, anything else ends as before.
    StreamEnds g_StreamEnds;
    // How often each device takes its stream back after a cut (rejoin_of).
    RejoinLimit g_RejoinLimit;
    g_StreamEnds.onEnd = [&launchGate](const QString& id) { launchGate.streamEnded(id); };

    // ── The connection history (issue #42) ─────────────────────────────────
    //
    // A line per stream of this machine's screen, written when it ends and
    // downloaded from the admin page (ConnectionHistory.h). What it says of
    // the viewer is taken when the picture starts, from the request that
    // started it: a guest has no session to ask later. How the stream ended
    // is noted by whoever ends it, just before (noteEndedBy); one nobody noted
    // ended by its client, or by the server when its worker crashed. Worker
    // streams of this machine only, as the tray's (streamActivity below).
    ConnectionHistory connectionHistory(ConnectionHistory::pathIn(
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)));
    connectionHistory.purge(QDateTime::currentDateTime());
    QTimer connectionHistoryPurge;
    connectionHistoryPurge.setInterval(24 * 60 * 60 * 1000);
    QObject::connect(&connectionHistoryPurge, &QTimer::timeout, qApp, [&connectionHistory]() {
        connectionHistory.purge(QDateTime::currentDateTime());
    });
    connectionHistoryPurge.start();
    QHash<QString, ConnectionHistory::Entry> g_HistoryOpen;      // by stream id
    QHash<QString, ConnectionHistory::EndedBy> g_HistoryEndedBy; // by stream id
    // @p line holds the address and the kind of link. The device's name and
    // whether it is a TV on plain HTTP are its session's, or a guest's row's.
    auto historyBegin = [&g_HistoryOpen,
                         &authManager](const QString& streamId, ConnectionHistory::Entry line,
                                       const QString& token, const QString& guestName) {
        if (streamId.isEmpty()) return;
        const SessionInfo session = authManager.sessionForToken(token);
        line.device = token.isEmpty() ? guestName : session.machineName;
        line.plainHttp = session.lanHttp;
        line.start = QDateTime::currentDateTime();
        g_HistoryOpen.insert(streamId, line);
    };
    // How the stream of @p slot is about to end. The first word said stays.
    auto noteEndedBy = [&g_Pool, &g_HistoryOpen,
                        &g_HistoryEndedBy](int slot, ConnectionHistory::EndedBy why) {
        const auto* worker = g_Pool.workerAs<StreamWorkerHost>(slot);
        if (!worker || !g_HistoryOpen.contains(worker->streamId())) return;
        if (!g_HistoryEndedBy.contains(worker->streamId()))
            g_HistoryEndedBy.insert(worker->streamId(), why);
    };
    // The stream's line, written once: @p otherwise unless its end was noted.
    auto historyEnd = [&connectionHistory, &g_HistoryOpen, &g_HistoryEndedBy](
                          const QString& streamId, ConnectionHistory::EndedBy otherwise) {
        const bool noted = g_HistoryEndedBy.contains(streamId);
        const ConnectionHistory::EndedBy why = noted ? g_HistoryEndedBy.take(streamId) : otherwise;
        if (!g_HistoryOpen.contains(streamId)) return;
        ConnectionHistory::Entry line = g_HistoryOpen.take(streamId);
        line.end = QDateTime::currentDateTime();
        line.endedBy = why;
        if (!connectionHistory.append(line))
            Logger::warning(
                QStringLiteral("[ConnectionHistory] A stream's line could not be written"));
    };

    // Close a co-op backend's session host-side once its stream is over.
    //
    // This exists because the obvious mechanism does not work on such a
    // backend: the GameStream /cancel we send everywhere else resolves the
    // session from the client certificate presented with it, and a co-op
    // backend launches each seat under its OWN certificate. A /cancel sent
    // under our default identity therefore matches nothing, the session and the
    // container behind it survive, and they accumulate until the host is
    // restarted. Asking the backend to end the session by name is the only
    // reliable route — and it is the supervisor's job rather than the worker's,
    // because the worker dying without a teardown is exactly the case that leaks.
    //
    // `ownerStop`: the owner pressed Stop, so what the session leaves running
    // for nobody goes too (on Wolf, its lobby). A stream that ended any other
    // way keeps it for the next launch.
    auto reapCoopSession = [&computerManager](const QString& hostUuid, const QString& sessionId,
                                              bool ownerStop = false) {
        if (hostUuid.isEmpty() || sessionId.isEmpty()) return;
        std::shared_ptr<IStreamBackend> backend(computerManager.backendForHost(hostUuid).release());
        if (!backend || !backend->capabilities().lobbies) return;
        // The lambda keeps `backend` alive until the answer comes back.
        auto done = [backend, sessionId](bool ok, const BackendError& err) {
            if (ok)
                qInfo() << "[main] Co-op session" << sessionId << "closed on the host";
            else
                qWarning() << "[main] Could not close co-op session" << sessionId << ":"
                           << err.message;
        };
        if (ownerStop)
            backend->stopCoopSession(sessionId, done);
        else
            backend->endCoopSession(sessionId, done);
    };

    // A stream leaving by detachWorkerSlot, its slot as it held it and the
    // stream's id: set below, where its place on the shared feed goes back
    // and an owner's place on a GameStream host's feed is kept
    // (OwnerFeed::Relaunch). This door skips the worker's ended handler.
    std::function<void(int slot, const SessionPool::Slot& sl, const QString& streamId)>
        onSlotDetached;
    // A stream took a slot or left one (StreamDesk::refresh), once the slot
    // says so.
    const auto slotsChanged = [&streamDesk]() {
        if (streamDesk) streamDesk->refresh();
    };

    // Detach a worker slot from session-level bookkeeping and tear the child
    // down. Suppresses the slot's normal ended-cleanup (no Sunshine /cancel:
    // take-over and standby-restart both want the Sunshine session kept alive
    // for the /resume that follows). The host object self-deletes on exit.
    // @p endDetail: what a session-ended notice says beyond itself
    // (TakeoverNotice: a stream nobody used); empty everywhere else.
    auto detachWorkerSlot = [&g_Pool, &authManager, &g_StreamEnds, &historyEnd, &onSlotDetached,
                             slotsChanged](int i, bool takenOver, bool sessionEnded = false,
                                           const QJsonObject& endDetail = QJsonObject()) {
        SessionPool::Slot& sl = g_Pool.at(i);
        StreamWorkerHost* old = g_Pool.workerAs<StreamWorkerHost>(i);
        // Before the slot is cleared just below.
        if (old && onSlotDetached) onSlotDetached(i, sl, old->streamId());
        const QString token = sl.sessionToken;
        const QString hostUuid = sl.hostUuid;
        // A stream on "MoonlightWeb Virtual Display" leaving by this door
        // (quit, take-over, standby restart, a guest's Leave) bypasses the
        // slot's ended handler, so the display's release is decided here:
        // off, after the grace, unless a slot still streams it by then — and
        // a take-over's own /start cancels the grace on its way in. A stream
        // on another app of this host does not keep it: nothing would turn
        // it off once that one ends.
        const bool onVirtualDisplay = hostUuid == NativeHostBackend::hostUuid() &&
                                      NativeHostBackend::usesVirtualDisplay(sl.appId);
        sl.worker = nullptr;
        sl.clientUniqueId.clear();
        sl.hostUuid.clear();
        sl.sessionToken.clear();
        sl.owner = StreamOwner{};
        sl.streamOwner = StreamOwner{};
        sl.screenKey.clear();
        sl.streamNumber = 0;
        sl.encodeGpu.clear();
        sl.fromThisLan = sl.onHostNetwork = sl.lanHttp = false;
        sl.appId = 0;
        sl.videoHeight = sl.videoWidth = 0;
        if (onVirtualDisplay) VirtualDisplayJob::instance().releaseSoon();
        if (g_RestoreKeptSoon && !VirtualDisplayJob::keptDisplay().isEmpty())
            g_RestoreKeptSoon(kKeptReleaseGraceMs);
        if (!old) return static_cast<StreamWorkerHost*>(nullptr);
        // Whatever its worker does next, this stream was stopped here.
        const qint64 stoppedAt = QDateTime::currentMSecsSinceEpoch();
        noteLanHttpStreamEnd(authManager, g_StreamEnds, old->streamId(), token, stoppedAt);
        // A guest whose share the owner ended went by the owner's doing. Any
        // other stop by this door is the viewer's own (quit, take-over, Leave),
        // unless its caller said otherwise (noteEndedBy).
        historyEnd(old->streamId(), sessionEnded ? ConnectionHistory::EndedBy::Admin
                                                 : ConnectionHistory::EndedBy::Client);
        g_StreamEnds.end(old->streamId(), StreamEnds::State::Stopped, stoppedAt);
        QObject::disconnect(old, &StreamWorkerHost::ended, nullptr, nullptr);
        QObject::connect(old, &StreamWorkerHost::ended, qApp, [token, &authManager]() {
            authManager.setSessionStreaming(token, false);
        });
        // An invited player whose session the owner ended, or any viewer the
        // tray disconnected, gets its own notice, so their page can explain
        // what happened instead of showing a connection error.
        if (sessionEnded)
            old->notifySessionEnded(endDetail);
        else if (takenOver)
            old->notifyTakenOver();
        else
            old->requestQuit();
        slotsChanged();
        return old;
    };

    // ── Session sharing ────────────────────────────────────────────────────
    // Owns the share state machine (link + PIN + permissions per player slot);
    // the stream side of it lives here because only main.cpp drives workers.
    ShareManager shareManager;
    // The seats TVs on plain HTTP hold on somebody else's stream, each with
    // its player cookie, kept here for them (server/LanSeats.h).
    LanSeats lanSeats;
    // The stream PIN as the board's invitations last saw it in force. A PIN
    // that comes into force, or changes, by any way (the admin page, the
    // command line, the settings file) takes with it the invitations no device
    // has come in by yet: an invitation lives under the PIN it was opened
    // under. Empty at start, so a PIN in force when this run starts does so.
    auto sharePinSeen = std::make_shared<QString>();
    const auto revokeUnjoinedOnNewPin = [&appSettings, &shareManager, &startPins, sharePinSeen,
                                         perStreamPin]() {
        // An invitation goes with its stream there (StreamDesk).
        if (perStreamPin) return;
        // A read that failed says nothing about the PIN: no change seen.
        const std::optional<QString> read = appSettings.multiSessionPinIfRead();
        if (!read) return;
        const QString pin = *read;
        if (pin == *sharePinSeen) return;
        if (!pin.isEmpty()) shareManager.deactivateUnjoined(ShareManager::EndReason::OwnerToggle);
        // Any change, off or on: whoever shares next types the PIN in force.
        startPins.newEpoch();
        *sharePinSeen = pin;
    };
    revokeUnjoinedOnNewPin();
    // The guests' shared feed of the native host (plan « flux commun des
    // invités »): one worker encodes the owner's display once for every guest.
    // Named per instance, so a --dev instance and the installed one never
    // meet on a pipe.
    SharedFeed sharedFeed(mw::edition::productName() +
                          (mw::edition::devFlag() ? QStringLiteral("-dev") : QString()));

    // ── The owner on the shared stream (server/OwnerFeed.h, issue #68) ─────
    //
    // While the app of the shared feed has guests, its owner watches that feed
    // too instead of an encoder of its own; 30 s after the last guest, it is
    // back on its own. The switch decides, the owner's live worker tells its
    // page (a boolean), and the page switches the way it switches quality: a
    // standby beside the live stream, taking over on its first picture.
    OwnerFeed::Switch ownerSwitch;
    QString ownerSwitchHost;
    int ownerSwitchApp = 0;
    // Owner slot → the stream started on the feed there: the one whose end
    // gives the slot's place on the feed back.
    OwnerFeed::Riders ownerRiders;
    QTimer ownerSwitchTimer;
    ownerSwitchTimer.setSingleShot(true);
    const auto ownerSlotsNow = [&g_Pool, &sharedFeed]() {
        QList<OwnerFeed::OwnerSlot> held;
        for (int i = 0; i < kOwnerSlots; ++i)
            held.append({i, g_Pool.live(i), g_Pool.at(i).hostUuid, g_Pool.at(i).appId,
                         sharedFeed.isRider(i)});
        return held;
    };
    // How the owner of the feed's app gets onto it, as its host stands now
    // (OwnerFeed::wayFor).
    const auto feedWay = [&sharedFeed, &computerManager, &g_DualSupport]() {
        bool dualOffered = false;
        if (sharedFeed.hostFeed()) {
            const NvComputer* feedHost = computerManager.getHost(sharedFeed.hostUuid());
            dualOffered =
                feedHost && g_DualSupport.offered(sharedFeed.hostUuid(), feedHost->appVersion);
        }
        return OwnerFeed::wayFor(sharedFeed.backendType(), dualOffered);
    };

    // ── The owner's cut, on a GameStream host of one session (OwnerFeed) ───
    //
    // The host takes one session: the guests' feed waits (SharedFeed, held)
    // while the owner's direct stream is told to end, opens its session once
    // that stream's worker is gone, and the owner's next start rides the feed
    // on the ticket its stream's end left. The owner then stays on the feed
    // until it stops.
    OwnerFeed::Relaunch ownerTickets;
    // host/app → the owner's direct streams on a GameStream host whose worker
    // still runs: their session there is only gone with them.
    QHash<QString, int> ownerDirectRunning;
    const auto directKey = [](const QString& hostUuid, int appId) {
        return hostUuid + QLatin1Char('/') + QString::number(appId);
    };
    // Whether a new GameStream feed of @p hostUuid / @p appId waits for the
    // owner's cut (@p holdForCut), or opens beside the owner's stream, ready
    // to wait for it should the host refuse a second session (@p beside):
    // from the owner slots as the server holds them and the host's
    // DualSupport, at the join that opens the feed.
    const auto ownerBeside = [&g_Pool, &sharedFeed, &g_DualSupport, &ownerDirectRunning, directKey](
                                 const QString& hostUuid, int appId, const QString& appVersion,
                                 bool* holdForCut, bool* beside) {
        QList<OwnerFeed::DirectLeg> legs;
        for (int i = 0; i < kOwnerSlots; ++i) {
            const SessionPool::Slot& sl = g_Pool.at(i);
            if (!g_Pool.live(i) || hostUuid.isEmpty() || sl.hostUuid != hostUuid ||
                sl.appId != appId || sharedFeed.isRider(i))
                continue;
            legs.append({true, sl.fromThisLan, sl.lanHttp});
        }
        // Freed slots whose worker is still on its way out hold the host's
        // session too.
        const int ending = std::max(0, ownerDirectRunning.value(directKey(hostUuid, appId)) -
                                           static_cast<int>(legs.size()));
        const OwnerFeed::Way way = OwnerFeed::wayFor(QStringLiteral("gamestream"),
                                                     g_DualSupport.offered(hostUuid, appVersion));
        *holdForCut = OwnerFeed::holdsForCut(way, legs, ending);
        *beside =
            way == OwnerFeed::Way::Seamless && OwnerFeed::holdsForCut(OwnerFeed::Way::Cut, legs, 0);
    };
    // An owner's direct stream ended, by any door: beside the GameStream feed
    // of its app on a host of one session, held or watched, it leaves the
    // owner a ticket onto that feed (OwnerFeed::Relaunch).
    const auto ownerLegLeft = [&sharedFeed, &ownerTickets,
                               feedWay](int slot, bool rode, const StreamOwner& owner,
                                        const QString& sessionToken, const QString& device,
                                        const QString& hostUuid, int appId) {
        if (rode || slot < 0 || slot >= kOwnerSlots || !sharedFeed.hostFeed() ||
            sharedFeed.hostUuid() != hostUuid || sharedFeed.appId() != appId)
            return;
        if (feedWay() != OwnerFeed::Way::Cut ||
            (!sharedFeed.held() && sharedFeed.guestCount() == 0))
            return;
        ownerTickets.left(slot, owner, sessionToken, device, hostUuid, appId,
                          InputActivity::monotonicMs());
        qInfo() << "[OwnerFeed] slot" << slot
                << "— its stream ended beside the shared feed, which its next start rides";
    };
    onSlotDetached = [ownerLegLeft, &sharedFeed, &ownerRiders](
                         int slot, const SessionPool::Slot& sl, const QString& streamId) {
        const bool guestSlot = slot >= kOwnerSlots && slot < kTotalSlots;
        // Read while the slot still rides: a rider's leg leaves no ticket.
        if (!guestSlot)
            ownerLegLeft(slot, sharedFeed.isRider(slot), sl.owner, sl.sessionToken,
                         sl.clientUniqueId, sl.hostUuid, sl.appId);
        // Its place on the feed goes back at once, its token withdrawn: a
        // guest's, or the stream that rode there — never a newer one's.
        if (OwnerFeed::placeBackOnDetach(guestSlot, ownerRiders, slot, streamId))
            sharedFeed.release(slot);
    };
    // The worker of an owner's direct stream on a GameStream host is gone:
    // with none left there, a feed held for the owner's cut opens its session.
    const auto ownerDirectGone = [&sharedFeed, &ownerDirectRunning,
                                  directKey](const QString& hostUuid, int appId) {
        const QString key = directKey(hostUuid, appId);
        if (--ownerDirectRunning[key] > 0) return;
        ownerDirectRunning.remove(key);
        if (sharedFeed.hostUuid() == hostUuid && sharedFeed.appId() == appId) sharedFeed.ownerCut();
    };
    // The host refused the feed's session beside the owner's own: it takes
    // one session (server/DualSupport.h), and the owner's stream is cut
    // instead. Only the feed's own session says so, never a guest.
    QObject::connect(&sharedFeed, &SharedFeed::refusedBeside, qApp,
                     [&sharedFeed, &g_DualSupport]() {
                         g_DualSupport.refused(sharedFeed.hostUuid());
                         qWarning() << "[dual] a host refused the shared feed beside the owner's "
                                       "session: one session for now";
                     });

    const auto syncOwnerSwitch = [&g_Pool, &sharedFeed, &ownerSwitch, &ownerSwitchHost,
                                  &ownerSwitchApp, &ownerSwitchTimer, ownerSlotsNow, feedWay]() {
        if (!sharedFeed.shared() || sharedFeed.hostUuid().isEmpty()) {
            ownerSwitchTimer.stop();
            return;
        }
        // Seamless where the host takes a second session (OwnerFeed::wayFor).
        // Where it takes one, the owner's stream is cut, only for a feed that
        // waits for that cut (SharedFeed::held), and only toward the feed: the
        // owner stays on it until it stops. Its page is told nothing else.
        const OwnerFeed::Way way = feedWay();
        if (way == OwnerFeed::Way::None || (way == OwnerFeed::Way::Cut && !sharedFeed.held())) {
            ownerSwitchTimer.stop();
            return;
        }
        const bool cut = way == OwnerFeed::Way::Cut;
        const QString host = sharedFeed.hostUuid();
        const int app = sharedFeed.appId();
        if (host != ownerSwitchHost || app != ownerSwitchApp) {
            ownerSwitch = OwnerFeed::Switch();
            ownerSwitchHost = host;
            ownerSwitchApp = app;
        }
        const qint64 now = InputActivity::monotonicMs();
        ownerSwitch.guests(sharedFeed.guestCount(), now);
        const QList<OwnerFeed::OwnerSlot> held = ownerSlotsNow();
        const std::optional<OwnerFeed::Leg> live = OwnerFeed::liveLeg(held, host, app);
        const int target = OwnerFeed::orderTarget(held, host, app);
        // On a GameStream host, the seamless switch waits for the feed's own
        // session there: until the host took it, it may yet refuse it beside
        // the owner's (SharedFeed::refusedBeside), and the owner's stream is
        // then cut instead, which an order spent here would hold back.
        const bool feedUp = !sharedFeed.hostFeed() || sharedFeed.sessionUpForMs() >= 0;
        // Never a cut to a stream that could not ride the feed after it, and
        // never a seamless order toward a feed its standby could not ride
        // (OwnerFeed::mayOrderSeamless).
        const bool mayOrder =
            cut ? target >= 0 && OwnerFeed::ridesAfterCut({true, g_Pool.at(target).fromThisLan,
                                                           g_Pool.at(target).lanHttp})
                : feedUp && target >= 0 &&
                      OwnerFeed::mayOrderSeamless(live == OwnerFeed::Leg::Feed,
                                                  !g_Pool.at(target).sessionToken.isEmpty(),
                                                  g_Pool.at(target).onHostNetwork);
        std::optional<OwnerFeed::Leg> order;
        if (mayOrder) order = cut ? ownerSwitch.dueToFeed(now, live) : ownerSwitch.due(now, live);
        if (order) {
            if (auto* worker = g_Pool.workerAs<StreamWorkerHost>(target)) {
                const bool feed = *order == OwnerFeed::Leg::Feed;
                qInfo() << "[OwnerFeed] slot" << target << "— its page is told to watch"
                        << (feed ? "the shared feed" : "its own encoder")
                        << (cut ? "after a cut" : "");
                worker->sendControl(OwnerFeed::order(feed, cut));
            }
        }
        // Asked again when the switch is due, and every few seconds while the
        // feed runs: an owner stream starting, or a switch done or failed. A
        // feed's session coming up asks again too (sessionUp).
        qint64 next = mayOrder ? ownerSwitch.nextCheck(now, live) : -1;
        if (sharedFeed.running() && (next < 0 || next > now + 5000)) next = now + 5000;
        if (next < 0)
            ownerSwitchTimer.stop();
        else
            ownerSwitchTimer.start(static_cast<int>(std::clamp<qint64>(next - now, 0, 5000)));
    };
    QObject::connect(&ownerSwitchTimer, &QTimer::timeout, qApp, syncOwnerSwitch);
    QObject::connect(&sharedFeed, &SharedFeed::guestsChanged, qApp, syncOwnerSwitch);
    QObject::connect(&sharedFeed, &SharedFeed::sessionUp, qApp, syncOwnerSwitch);

    // ── Who is watching this screen ────────────────────────────────────────
    //
    // The tray's answer to "is anyone streaming me, and who?". Read from the
    // slot table, which is the only place that knows, and narrowed twice:
    //
    //  - to the native host. Every other backend means this machine is the
    //    CLIENT of a screen somewhere else, and telling its owner that someone
    //    is watching them would be false.
    //  - to people, not sessions. The owner's standby leg (slot 1) is the same
    //    viewer continuing their own stream through a quality change, so it
    //    shares their session and collapses into one row here — otherwise a
    //    single person switching quality would read as two, and would announce
    //    themselves twice. Who is who is the server's to say
    //    (StreamActivity::viewerId), never the browser's uniqueid: a second
    //    viewer reusing one already watching would never have been listed.
    //
    // The legacy in-process path (stream_worker_enabled off) is deliberately
    // not consulted: its globals are not cleared on every exit, and a stuck
    // "Streaming (1)" that no longer matches anything is worse than silence.
    // The salt of the tray's stream ids (StreamActivity::instanceId): drawn once
    // per run, so that an id of one run never names a stream of the next.
    const QByteArray streamInstanceSalt = []() {
        QByteArray salt(32, '\0');
        for (char& c : salt)
            c = static_cast<char>(QRandomGenerator::system()->bounded(256));
        return salt;
    }();
    auto streamActivity = [&g_Pool, &authManager, &shareManager, &appSettings,
                           &streamInstanceSalt]() {
        StreamActivity activity;
        activity.notify = appSettings.streamNotifications();
        QList<StreamSlotFacts> live;
        for (int i = 0; i < g_Pool.size(); ++i) {
            const SessionPool::Slot& sl = g_Pool.at(i);
            if (sl.worker.isNull()) continue;
            if (sl.hostUuid != NativeHostBackend::hostUuid()) continue;
            // An authenticated device is named by whatever the admin sessions
            // list calls it; an invited guest by the row they were let in on.
            const SessionInfo session = authManager.sessionForToken(sl.sessionToken);
            QString name = session.machineName;
            if (name.isEmpty() && ShareManager::isPlayerSlot(i)) name = shareManager.name(i);
            // Where it stands, for the tray: a TV by the address it is bound to.
            const auto* worker = g_Pool.workerAs<StreamWorkerHost>(i);
            live.append({i, sl.sessionToken, name, session.isHost,
                         worker ? worker->streamId() : QString(),
                         session.lanHttp ? session.boundIp : session.ip, session.lanHttp});
        }
        activity.viewers = StreamActivity::viewersOf(live, kOwnerSlots, streamInstanceSalt);
        // The TVs let in for a short while by a paired device, for the tray to
        // tell once each (issue #42).
        for (const AuthManager::ShortNotice& n : authManager.shortNotices())
            activity.letIn.append({n.at, n.seq, n.tvAddress, n.approverName, n.endsAt});
        return activity;
    };

    // The tray's Disconnect (issue #42): the stream a line of its menu stands
    // for, named by the id it was given for that one stream. A stale id (that
    // stream ended, another took its slot) ends nothing. Both legs of an
    // owner's stream go together, being one viewer; the session is not
    // revoked, and the device may come back. Returns the slots stopped.
    auto disconnectStream = [&g_Pool, &authManager, &detachWorkerSlot, &noteEndedBy,
                             &streamInstanceSalt](const QString& instance) -> int {
        if (instance.isEmpty()) return 0;
        int target = -1;
        for (int i = 0; i < g_Pool.size() && target < 0; ++i) {
            const SessionPool::Slot& sl = g_Pool.at(i);
            if (sl.worker.isNull() || sl.hostUuid != NativeHostBackend::hostUuid()) continue;
            const auto* worker = g_Pool.workerAs<StreamWorkerHost>(i);
            if (worker &&
                StreamActivity::instanceId(streamInstanceSalt, i, worker->streamId()) == instance)
                target = i;
        }
        if (target < 0) return 0;
        const QString token = g_Pool.at(target).sessionToken;
        const QString host = g_Pool.at(target).hostUuid;
        const SessionInfo session = authManager.sessionForToken(token);
        const QString kind = session.lanHttp ? QStringLiteral("LAN HTTP")
                             : !session.isHost && StreamActivity::shownAddress(session.ip) ==
                                                      QLatin1String("Internet")
                                 ? QStringLiteral("Internet")
                                 : QStringLiteral("HTTPS");
        QVector<int> stopped{target};
        if (!token.isEmpty())
            for (int i = 0; i < g_Pool.size(); ++i)
                if (i != target && !g_Pool.at(i).worker.isNull() && g_Pool.at(i).hostUuid == host &&
                    g_Pool.at(i).sessionToken == token)
                    stopped.append(i);
        for (int i : std::as_const(stopped)) {
            // The slot and the kind of link, never a name: who it was is the
            // tray's to say.
            Logger::info(QString("[TrayManager] Stream of slot %1 (%2) stopped from the tray")
                             .arg(i)
                             .arg(kind));
            noteEndedBy(i, ConnectionHistory::EndedBy::Tray);
            // An owner's viewer (a TV, a browser) is told before its channels
            // close: its page says the stream was stopped on the host, not that
            // the connection failed. A guest leaves as before, its join page
            // the way back. The history keeps "tray", noted above.
            detachWorkerSlot(i, false, i < kOwnerSlots);
        }
        return static_cast<int>(stopped.size());
    };

    // In booth mode, the level the owner of each host's stream chose for the
    // devices that join it (JoinRoutes). Gone with that stream: here when its
    // app ends, by the idle sweep when its owner's stream is no longer up.
    JoinedLevels joinedLevels;

    // Tear the player workers of @p hostUuid down and revoke their shares.
    // Called when the app the players resumed into ends on that host. Guests
    // invited to another host are not on that app, and stay.
    auto endPlayerSessions = [&g_Pool, &detachWorkerSlot, &shareManager, &sharedFeed, &joinedLevels,
                              &ownerTickets,
                              &streamDesk](const QString& hostUuid, ShareManager::EndReason reason,
                                           const QJsonObject& endDetail = QJsonObject()) {
        if (hostUuid.isEmpty()) return;
        // First: its streams are over, and none of their roles moves on.
        if (streamDesk) streamDesk->hostEnded(hostUuid);
        for (int i = kOwnerSlots; i < kTotalSlots; ++i)
            if (g_Pool.at(i).worker &&
                (g_Pool.at(i).hostUuid == hostUuid || shareManager.hostForSlot(i) == hostUuid))
                detachWorkerSlot(i, false, true, endDetail);
        shareManager.deactivateForHost(hostUuid, reason);
        joinedLevels.forget(hostUuid);
        if (sharedFeed.hostUuid() == hostUuid) {
            sharedFeed.reset();
            // The owner's tickets onto it go with the share.
            ownerTickets.clear();
        }
    };

    // The feed died three times running, or was given up on: its guests leave,
    // and rejoin on encoders of their own (their page's Join). The owner who
    // watched it is told to come back on its own encoder, the way a cut
    // brings it onto the feed: its page relaunches the stream behind its last
    // picture, and the launch finds the feed given up on.
    QObject::connect(
        &sharedFeed, &SharedFeed::failedForGood, qApp,
        [&g_Pool, &detachWorkerSlot, &noteEndedBy](const QSet<int>& guestSlots,
                                                   const QSet<int>& riderSlots) {
            for (int slot : guestSlots)
                if (slot >= kOwnerSlots && slot < kTotalSlots && g_Pool.at(slot).worker) {
                    noteEndedBy(slot, ConnectionHistory::EndedBy::Server);
                    detachWorkerSlot(slot, false, false);
                }
            for (int slot : riderSlots)
                if (slot >= 0 && slot < kOwnerSlots)
                    if (auto* worker = g_Pool.workerAs<StreamWorkerHost>(slot)) {
                        qInfo() << "[OwnerFeed] slot" << slot
                                << ": the shared feed is gone, its page is told to come back"
                                   " on its own encoder";
                        worker->sendControl(OwnerFeed::order(false, true));
                    }
        });

    // The share manager decided a player's stream must end (the eight hours ran
    // out, or too many wrong PINs). It knows nothing about workers — this does.
    QObject::connect(&shareManager, &ShareManager::playerMustDisconnect, qApp,
                     [&g_Pool, &detachWorkerSlot, &sharedFeed, &g_StreamEnds](int slot, int) {
                         if (slot < kOwnerSlots || slot >= kTotalSlots) return;
                         // Nothing is held for it after a cut either.
                         g_StreamEnds.stopDroppedOn(slot, QDateTime::currentMSecsSinceEpoch());
                         // Its token on the feed goes at once: its subscriber
                         // is closed there, whatever its worker does next.
                         sharedFeed.release(slot);
                         if (g_Pool.at(slot).worker) detachWorkerSlot(slot, false, true);
                     });

    // The owner moved a player's inputs on the board. The worker swaps the
    // policy under the running stream — a demotion must not cost the guest their
    // picture, and a promotion must not cost them a reconnect. A slot with no
    // worker needs nothing: the policy travels in its config when it starts.
    QObject::connect(&shareManager, &ShareManager::permissionsChanged, qApp,
                     [&g_Pool, &sharedFeed, &shareManager](int slot, bool gamepad,
                                                           bool keyboardMouse, bool hid) {
                         if (slot < kOwnerSlots || slot >= kTotalSlots) return;
                         // A TV on plain HTTP has no HID device, at any level.
                         if (shareManager.isPlainHttpSeat(slot)) hid = false;
                         if (auto* worker = g_Pool.workerAs<StreamWorkerHost>(slot))
                             worker->setInputPolicy(gamepad, keyboardMouse, hid);
                         // A GameStream host's feed plays this guest's input:
                         // it is told too, and lets go of what a lower level
                         // no longer allows.
                         sharedFeed.setRights(slot, gamepad, keyboardMouse);
                     });

    // The host's word on viewers' microphones (issue #69): this process's
    // from the file, and each change given to every stream worker, which
    // closes its own when refused. A worker joining the pool is given the
    // state as it joins (below). Cleared before the pool goes away.
    MicUplink::applyHostState(appSettings.viewerMicAllowed());
    MicUplink::setHostStateElsewhere([&g_Pool](bool allowed) {
        for (int slot = 0; slot < kTotalSlots; ++slot)
            if (auto* worker = g_Pool.workerAs<StreamWorkerHost>(slot))
                worker->setMicAllowed(allowed);
    });

    // Suspend host polling whenever a relay is active, so we stop hammering
    // Sunshine's HTTP server while a stream is running (avoids wedging it and
    // making the host appear offline to native clients).
    // g_ActiveRelayRoot stays valid through a take-over teardown (until the old
    // relay is fully destroyed), and g_ActiveSession covers the gap between a
    // /start request and the new relay being created (deferred start). Both keep
    // polling suspended across the whole transition, so a poll never opens an
    // HTTPS 47984 socket that would linger ~120s and hide the host from native
    // clients.
    computerManager.setStreamActivePredicate([&g_ActiveRelay, &g_ActiveMediaTrackRelay,
                                              &g_ActiveStreamRelay, &g_ActiveRelayRoot,
                                              &g_ActiveSession, &g_Pool]() {
        if (!g_ActiveRelay.isNull() || !g_ActiveMediaTrackRelay.isNull() ||
            !g_ActiveStreamRelay.isNull() || !g_ActiveRelayRoot.isNull() ||
            !g_ActiveSession.isNull())
            return true;
        for (const auto& sl : g_Pool)
            if (!sl.worker.isNull()) return true;
        return false;
    });

    // ── Revoked-device kill-switch ─────────────────────────────────────────────
    // A session that goes (revoked, logged out, replaced) takes its streams
    // with it at once — the revoked browser must not keep receiving video just
    // because its relay was established before the revocation — and nobody
    // else's: another device's stream, and the players invited to the host,
    // carry on as after a Leave. Revoking every session at once ends every
    // stream. Teardown mirrors the proven /quit route (notify client, stop shim
    // + relay, deleteLater), then cancels the Sunshine session keyed by the
    // revoked browser's uniqueid. sessionEnded stays connected: its auto-quit
    // lambda is re-entrant safe (stop() guards, deleteLater is idempotent) and
    // a double Sunshine /cancel is harmless.
    const auto endStreamsOf = [&computerManager, &g_ActiveRelay, &g_ActiveMediaTrackRelay,
                               &g_ActiveStreamRelay, &g_ActiveSession, &g_ActiveClientUniqueId,
                               &g_ActiveSessionToken, &g_ActiveHostUuid, &g_Pool,
                               &noteEndedBy](const QString& id) {
        const bool everyone = id.isEmpty();
        const auto ofThatSession = [&id](const QString& token) {
            return AuthManager::isTokenOf(token, id);
        };

        // Worker-mode sessions: notify + teardown the child of each slot
        // that session streams in. The slot's normal ended handler sends
        // the Sunshine /cancel — held back while a sibling, a player
        // included, still streams the app — and clears the streaming flag.
        QVector<int> theirs;
        if (everyone) {
            for (int i = 0; i < g_Pool.size(); ++i)
                if (g_Pool.live(i)) theirs.append(i);
        } else {
            theirs = g_Pool.slotsOfSession(ofThatSession);
        }
        for (int i : std::as_const(theirs)) {
            auto* w = g_Pool.workerAs<StreamWorkerHost>(i);
            if (!w) continue;
            qInfo() << "[main] Revoke teardown: stopping stream worker (slot" << i
                    << ", uid=" << g_Pool.at(i).clientUniqueId.left(4) << ")";
            // The history says "Admin" for every stream ended this way: a
            // revocation, and also a session that reached a fixed bound in the
            // hourly purge. The log line of that purge says which it was.
            noteEndedBy(i, ConnectionHistory::EndedBy::Admin);
            w->notifyRevoked();
        }

        // The in-process relay: only when it is that session's.
        if (!everyone && !ofThatSession(g_ActiveSessionToken)) return;
        qInfo() << "[main] Streaming session revoked — tearing down its relay";
        bool relayStopped = false;

        if (g_ActiveRelay) {
            DataChannelRelay* relay = g_ActiveRelay;
            g_ActiveRelay = nullptr;
            relay->notifyClientRevoked();
            if (relay->mediaEngine()) relay->mediaEngine()->stopConnection();
            relay->stop();
            relay->deleteLater();
            relayStopped = true;
        }

        if (g_ActiveMediaTrackRelay) {
            MediaTrackRelay* relay = g_ActiveMediaTrackRelay;
            g_ActiveMediaTrackRelay = nullptr;
            relay->notifyClientRevoked();
            if (relay->mediaEngine()) relay->mediaEngine()->stopConnection();
            relay->stop();
            relay->deleteLater();
            relayStopped = true;
        }

        if (g_ActiveStreamRelay) {
            StreamRelay* relay = g_ActiveStreamRelay;
            g_ActiveStreamRelay = nullptr;
            relay->notifyClientRevoked();
            relay->stop();
            relay->deleteLater();
            relayStopped = true;
        }

        if (g_ActiveSession) {
            g_ActiveSession->deleteLater();
            g_ActiveSession = nullptr;
        }

        if (!relayStopped) {
            qInfo() << "[main] Revoke teardown: no live relay (already stopped)";
            return;
        }

        // Cancel the revoked browser's Sunshine session (keyed like /launch).
        // Nobody legitimately resumes it, so leaving it alive is pointless.
        NvComputer* host = computerManager.getHost(g_ActiveHostUuid);
        if (host && host->takesHostCancel()) {
            auto* identity = IdentityManager::get();
            auto* quitReply = computerManager.http()->quitAppAsync(
                host->activeAddress, host->activeHttpsPort, identity->getCertificate(),
                identity->getPrivateKey(), host->serverCertPem, g_ActiveClientUniqueId);
            QObject::connect(quitReply, &QNetworkReply::finished, quitReply,
                             &QNetworkReply::deleteLater);
        }
        g_ActiveClientUniqueId.clear();
        g_ActiveSessionToken.clear();
        g_ActiveHostUuid.clear();
    };
    QObject::connect(&authManager, &AuthManager::streamingSessionRevoked, qApp, endStreamsOf);

    // Whose ports this run walks (network/PortIdentity.h): settled here, before
    // anything asks for one, and never again.
    if (const QString said =
            mw::portidentity::said(mw::portidentity::settle(appSettings.debugDevStandardPorts()));
        !said.isEmpty())
        qWarning().noquote() << "[Ports]" << said;
    {
        const quint16 base = mw::routerports::mediaBasePort(mw::portidentity::devPorts());
        qInfo().noquote() << QStringLiteral("[Ports] Stream block: %1-%2")
                                 .arg(base)
                                 .arg(base + mw::routerports::kMediaPortCount - 1);
    }
    // The ports the router may forward, when the owner lists them
    // (server.json router_ports_allowed, network/AllowedPorts.h): read once,
    // here, before anything asks a router or binds a shared port, against the
    // ports this server really listens on. Refused whole on any doubt, said
    // once with the rule it breaks; never mended.
    {
        using mw::routerports::Forbidden;
        const QList<Forbidden> local = {
            {httpPort, httpPort, QStringLiteral("this server's HTTP port")},
            {httpsPort, httpsPort, QStringLiteral("this server's HTTPS port")},
            {signalingPort, static_cast<quint16>(qMin(65535, signalingPort + 2)),
             QStringLiteral("this server's signaling ports")},
            {kSlotPlan.extraBase,
             static_cast<quint16>(qMin(65535, kSlotPlan.extraBase + 2 * kSlotPlan.maxSlots - 1)),
             QStringLiteral("this server's signaling ports")},
        };
        const mw::routerports::AllowedPorts allowed = mw::routerports::parseAllowedPorts(
            appSettings.readAll().value(QLatin1String(mw::routerports::kAllowedKey)), local);
        mw::routerports::setAllowedPorts(allowed);
        if (allowed.state == mw::routerports::AllowedPorts::State::Invalid)
            qWarning().noquote() << "[Ports]" << allowed.why
                                 << "— the whole list is refused: nothing is asked of the router "
                                    "until it is mended";
        else if (allowed.valid())
            qInfo().noquote() << "[Ports] The router may forward only the ports of"
                              << mw::routerports::kAllowedKey << "(" << allowed.ports().size()
                              << "ports); TCP 443 is never asked for";
        // What an earlier list gave, which the settings still remember: this
        // host's to take back from the router (RouterHoles' allowed())
        QSet<uint16_t> remembered;
        for (const quint16 p : appSettings.rememberedTunnelPorts())
            remembered.insert(p);
        for (const auto& slotPort : appSettings.rememberedMediaPorts())
            remembered.insert(slotPort.second);
        for (const int which : {RouterPortCore::kMuxStandard, RouterPortCore::kMuxBlock})
            if (const quint16 p = appSettings.rememberedMuxPort(which)) remembered.insert(p);
        mw::routerports::setRememberedForRemoval(remembered);
    }

    InternetAccessManager internetAccess(&appSettings);
    // What dials for the guard of TCP 443 (network/Tcp443Guard): it knows a
    // connection of its own by asking the listener of the shared ports.
    // Declared before the allocator, whose thread uses it until it stops.
    mw::tcp443::Probe tcp443Probe(g_IceMux.tcp());
    // Every hole in the router, from one place: the tunnel's and each stream
    // slot's. Inert until a rendezvous line-up or a stream start asks for one,
    // and then only with UPnP on and Internet Access consented.
    RouterPortAllocator routerPorts(&appSettings);
    // TCP 443 on the router, for a browser on a network that lets out nothing
    // else (server.json ice_tcp_443): asked for by the allocator once the
    // streams' shared port has its TCP hole, at the address browsers reach
    // this host at. What it leads to is told to the streams that start after.
    routerPorts.setTcp443(&tcp443Probe, [&internetAccess]() { return internetAccess.publicIp(); });
    QObject::connect(&routerPorts, &RouterPortAllocator::tcp443Changed, &app,
                     [](quint16 leadsTo) { g_Tcp443LeadsTo = leadsTo; });
    // Asked for only when a browser needs it: a stream whose browser's STUN
    // probe got no answer (dropUdpRungsWhenBlocked), the tunnel's browser
    // (ControlTunnel); kept while one is on it, a stream included.
    g_RouterPorts443 = &routerPorts;
    StreamWorkerHost::setOn443([](bool arrived) {
        if (g_RouterPorts443) g_RouterPorts443->peer443(arrived);
    });
    // The one UPnP discovery of the process: Internet Access reads the
    // gateway from the allocator rather than looking for it a second time.
    internetAccess.setRouterPorts(&routerPorts);

    // The ports the streams share and their holes in the router
    // (IceMuxPorts.h): the stream block's port is bound now, the conferencing
    // port and the holes as the router answers. Not started: every stream
    // binds a port of its own, as without the mux. Declared after the
    // allocator, so that both are gone before it stops.
    IceMuxRouter muxRouter(&routerPorts);
    IceMuxPorts muxPorts(
        g_IceMux, muxRouter,
        IceMuxPorts::Policy{[&appSettings](int which) {
                                QList<uint16_t> remembered;
                                if (const quint16 port = appSettings.rememberedMuxPort(which))
                                    remembered.append(port);
                                const RouterPortCore::Request request = RouterPortCore::muxRequest(
                                    mw::portidentity::devPorts(), which, remembered);
                                return request.remembered + request.preferred;
                            },
                            // A conferencing port is for browsers on the Internet, and never a
                            // DEV identity's (RouterPortPools.h).
                            [&appSettings]() {
                                return !mw::portidentity::devPorts() && !mw::edition::lanOnly() &&
                                       appSettings.internetAccessEnabled();
                            }});
    // Declared after it, gone before it: nothing asks an object that is no more.
    struct MuxPortsForgotten
    {
        ~MuxPortsForgotten() { g_StreamMuxPorts = nullptr; }
    } muxPortsForgotten;
    if (appSettings.iceUdpMux()) {
        g_IceMux.setReporter([](const std::string& what) {
            qWarning().noquote() << "[IceMux]" << QString::fromStdString(what);
        });
        g_IceMux.tcp().setReporter(
            [](const std::string& what) {
                qWarning().noquote() << "[IceMux]" << QString::fromStdString(what);
            },
            [](const std::string& what) {
                qInfo().noquote() << "[IceMux]" << QString::fromStdString(what);
            });
        // A TCP connection for a stream's agent, from the thread that listens:
        // handed to that stream's worker on this one. The mux and its threads
        // are gone before the application is.
        g_IceMux.tcp().setDeliver([](uint32_t feed, uint32_t number) {
            QCoreApplication* here = QCoreApplication::instance();
            if (!here) return;
            QMetaObject::invokeMethod(
                here, [feed, number]() { StreamWorkerHost::handMuxConnection(feed, number); },
                Qt::QueuedConnection);
        });
        // The same, for one that names an agent of the entry link's tunnel,
        // which lives in this process and takes it itself. No tunnel to take
        // it: closed.
        g_IceMux.tcp().setDeliverHere([](uint32_t feed, uint32_t number) {
            QCoreApplication* here = QCoreApplication::instance();
            if (!here) return;
            QMetaObject::invokeMethod(
                here,
                [feed, number]() {
                    if (g_ControlTunnel)
                        g_ControlTunnel->takeSharedConnection(feed, number);
                    else if (IceMux* mux = IceMux::shared())
                        mux->tcp().letGo(number);
                },
                Qt::QueuedConnection);
        });
        QString why;
        if (muxPorts.start(&why)) {
            g_StreamMuxInUse = true;
            g_StreamMuxPorts = &muxPorts;
            IceMux::setShared(&g_IceMux);
            routerPorts.setStreamMux([&g_IceMux](uint16_t port) { return g_IceMux.holds(port); });
            muxRouter.attach(&muxPorts);
            // On by default since 0.5.0: said once, with the port and the way
            // to turn it off.
            qInfo().noquote() << QStringLiteral(
                                     "[IceMux] on: streams share UDP port %1; \"ice_udp_mux\": "
                                     "false in server.json turns it off")
                                     .arg(g_IceMux.port(IceMux::kBlock));
            // The bench key of a stream that refuses its shared ports
            // (streaming/MuxRefuse.h): never on unnoticed.
            if (appSettings.debugIceMuxRefuse())
                qWarning().noquote()
                    << "debug_ice_mux_refuse is on: every stream refuses the shared ports";
            // A switch of the latency bench, in the environment, never for a
            // user: MW_ICEMUX_STATS=1 logs what the mux did and what the
            // process cost, every ten seconds (the workers, which inherit it,
            // log the hop's delay).
            if (qEnvironmentVariableIntValue("MW_ICEMUX_STATS") > 0) {
                auto* every = new QTimer(&app);
                QObject::connect(every, &QTimer::timeout, &app, [&g_IceMux] {
                    const IceMux::Counters c = g_IceMux.counters();
                    qint64 cpuMs = -1;
#ifdef Q_OS_WIN
                    FILETIME made, ended, kernel, user;
                    if (GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user)) {
                        const auto ticks = [](const FILETIME& t) {
                            return (static_cast<quint64>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
                        };
                        cpuMs = static_cast<qint64>((ticks(kernel) + ticks(user)) / 10000);
                    }
#else
                    // The processor time of this process, as POSIX counts it
                    if (const std::clock_t used = std::clock(); used != std::clock_t(-1))
                        cpuMs = static_cast<qint64>(used / (CLOCKS_PER_SEC / 1000));
#endif
                    qInfo().noquote()
                        << QStringLiteral("[IceMux] stats read=%1 passed=%2 dropped=%3 lost=%4 "
                                          "faults=%5 cpu=%6ms")
                               .arg(c.read)
                               .arg(c.passed)
                               .arg(c.dropped)
                               .arg(c.lost)
                               .arg(c.faults)
                               .arg(cpuMs);
                });
                every->start(10'000);
            }
        } else {
            qWarning().noquote() << "[IceMux] the streams share no port:" << why
                                 << "— each stream binds its own";
        }
    }
    // How far the shared ports reach, for the admin page (SharedPortsCheck.h):
    // asked ten seconds after they start, once the router has had time to
    // answer, and again when the page asks. Declared after the mux's ports,
    // gone before them.
    std::unique_ptr<SharedPortsCheck> sharedPortsCheck;
    struct SharedPortsCheckForgotten
    {
        ~SharedPortsCheckForgotten() { SharedPortsCheck::setShared(nullptr); }
    } sharedPortsCheckForgotten;
    if (g_StreamMuxInUse) {
        sharedPortsCheck = std::make_unique<SharedPortsCheck>(
            g_IceMux,
            SharedPortsCheck::Inputs{[]() { return mw::edition::lanOnly(); },
                                     [&appSettings]() { return appSettings.stunServer(); },
                                     [&muxPorts]() { return muxPorts.announced(); }});
        SharedPortsCheck::setShared(sharedPortsCheck.get());
        QTimer::singleShot(10'000, &app, []() {
            if (SharedPortsCheck* check = SharedPortsCheck::shared())
                check->ask(SharedPortsCheck::Why::Start);
        });
    }
    GeoIpService geoIpService(&appSettings);
    UpdateChecker updateChecker(QCoreApplication::applicationVersion(),
                                appSettings.updateRelayAllowed());
    SelfUpdater selfUpdater(&updateChecker);
    // Aggregate session counts (resolution/fps/codec/transport/duration) for
    // planning. Silent unless the instance allows it AND the build carries the
    // credentials — see SessionMetrics.h for exactly what does and does not
    // leave this machine.
    SessionMetrics sessionMetrics(QCoreApplication::applicationVersion(),
                                  appSettings.sessionMetricsAllowed());

    // The names every scrubbed log replaces (LogScrubber): the hosts, this PC,
    // the instance and the account the server runs as. Shared by the "Download
    // logs" archive and the error reports, which add the hosts' app titles.
    auto scrubNames = [&computerManager, &appSettings]() {
        LogScrubber::Names names;
        // This PC: its names, and every interface's address, so its own LAN,
        // Tailscale and virtual adapters read as {A}.
        names.thisMachine.names << AppSettings::machineName() << QSysInfo::machineHostName();
        for (const QHostAddress& a : QNetworkInterface::allAddresses())
            names.thisMachine.addresses << a.toString();
        for (const QJsonValue& h : computerManager.getHostsJson()) {
            const NvComputer* c =
                computerManager.getHost(h.toObject().value(QStringLiteral("uuid")).toString());
            if (!c) continue;
            LogScrubber::Machine m;
            m.names << c->name << c->customName;
            for (const NvAddress* a :
                 {&c->activeAddress, &c->localAddress, &c->remoteAddress, &c->manualAddress})
                if (!a->isNull()) m.addresses << a->address();
            // The host that is this PC is {A} too.
            if (c->isLocalMachine()) {
                names.thisMachine.names << m.names;
                names.thisMachine.addresses << m.addresses;
            } else {
                names.hosts << m;
            }
        }
        names.instance = appSettings.instanceName();
        names.user = qEnvironmentVariable("USERNAME", qEnvironmentVariable("USER"));
        return names;
    };
    // Error reports (0.5.0): the error lines of a stream that went wrong, sent
    // once it has ended, scrubbed as the archive is. Same switch and same rule
    // as the census above — see ErrorReports.h for what leaves and when.
    // The archive's names, plus what leaves without anyone reading it first:
    // the hosts' app titles, the paired devices' names and the guests' names.
    auto reportNames = [scrubNames, &computerManager, &authManager, &shareManager]() {
        LogScrubber::Names names = scrubNames();
        for (const QJsonValue& h : computerManager.getHostsJson()) {
            const NvComputer* c =
                computerManager.getHost(h.toObject().value(QStringLiteral("uuid")).toString());
            if (!c) continue;
            for (const NvApp& app : c->appList)
                names.apps << app.name();
        }
        for (const SessionInfo& s : authManager.sessions()) {
            names.devices << s.machineName;
            names.cities << s.city;
        }
        for (const ShareManager::SlotStatus& st : shareManager.status())
            names.guests << st.name;
        return names;
    };
    ErrorReports errorReports(QCoreApplication::applicationVersion(),
                              appSettings.errorReportsAllowed(), reportNames);
    errorReports.attach(Logger::instance());

    // "Send feedback" (server settings): the owner's message to the moderators,
    // through our relay on the rendezvous' host. Nothing leaves until the owner
    // presses Send; see Feedback.h for what leaves then.
    Feedback feedback(QCoreApplication::applicationVersion(), mw::edition::isDev());

    QObject::connect(&sessionMetrics, &SessionMetrics::sessionEnded, &errorReports,
                     &ErrorReports::streamEnded);
    QObject::connect(&sessionMetrics, &SessionMetrics::sessionFailed, &errorReports,
                     &ErrorReports::streamFailed);

    // Keep the release cache warm on our own clock instead of on client traffic.
    // statusJson() is stale-while-revalidate: the caller that finds the cache
    // stale gets update_available=false and only *then* kicks the fetch. A host
    // that is polled rarely — or a page that asks once, right after boot — would
    // therefore keep seeing "no update" long after a release landed.
    QTimer updatePollTimer;
    updatePollTimer.setInterval(UpdateChecker::kCacheHours * 3600 * 1000);
    QObject::connect(&updatePollTimer, &QTimer::timeout, &updateChecker, &UpdateChecker::refresh);
    updatePollTimer.start();
    // First fetch shortly after boot: late enough for the network stack to be
    // up, early enough to precede the first client.
    QTimer::singleShot(5000, &updateChecker, &UpdateChecker::refresh);

    // Re-sync domain on HttpServer — ensureIdentifiers() (called in the
    // InternetAccessManager constructor) settles whether a user-owned domain is
    // configured. Empty on an install that has none, which is the normal case.
    server.setDomain(appSettings.domain());

    // ── Startup cert domain sync ──────────────────────────────────────────────
    // Only runs for a host that serves a domain of its own. Check whether the
    // embedded cert (MW_CERT_PEM/MW_CERT_KEY) has a CN matching it.
    //
    // If the CN matches, restore the env-var references in server.json,
    // overriding any file paths left over from an earlier configuration.
    //
    // If the CN does NOT match, leave settings as-is; loadCert() falls through
    // to the file scan, and to the self-signed certificate if that finds none.
    {
        QString domain = server.domain();
        if (!domain.isEmpty()) {
            // Resolve MW_CERT_PEM from process env (loadEnvFile already ran)
            QByteArray certData = qgetenv("MW_CERT_PEM");
#ifdef MW_CERT_PEM
            if (certData.isEmpty()) certData = QByteArray(MW_CERT_PEM);
#endif
            QByteArray keyData = qgetenv("MW_CERT_KEY");
#ifdef MW_CERT_KEY
            if (keyData.isEmpty()) keyData = QByteArray(MW_CERT_KEY);
#endif

            if (!certData.isEmpty() && !keyData.isEmpty()) {
                QList<QSslCertificate> certs = QSslCertificate::fromData(certData, QSsl::Pem);
                if (!certs.isEmpty()) {
                    QString cn = certs.first().subjectInfo(QSslCertificate::CommonName).value(0);
                    if (CertManager::certMatchesDomain(certs.first(), domain)) {
                        // Embedded cert matches the computed domain — restore env var
                        // references, overwriting any stale LE file paths from settings.
                        Logger::info(QString("[main] Embedded cert CN=%1 matches domain=%2 "
                                             "-- restoring cert_pem/cert_key to env var refs")
                                         .arg(cn, domain));
                        appSettings.setCertPem(QStringLiteral("MW_CERT_PEM"));
                        appSettings.setCertKey(QStringLiteral("MW_CERT_KEY"));
                        server.setCertPem(QStringLiteral("MW_CERT_PEM"));
                        server.setCertKey(QStringLiteral("MW_CERT_KEY"));
                    } else {
                        Logger::info(QString("[main] Embedded cert CN=%1 does not match "
                                             "domain=%2 -- leaving settings as-is")
                                         .arg(cn, domain));
                    }
                }
            }
        }
    }

    // Register API routes
    server.router()->get("/api/health", [&appSettings, &server](const HttpRequest& req) {
        QJsonObject obj;
        obj["status"] = "ok";
        obj["version"] = QCoreApplication::applicationVersion();
        // What this install calls itself, for the header and for the switcher
        // that lists the other machines a browser has paired with: to a caller
        // on this LAN, the host machine, or a session, like
        // /api/server/hostname next door (AuthManager::mayKnowMachineName). A
        // page from elsewhere reads it again once signed in (app.js).
        if (AuthManager::mayKnowMachineName(req, server.isAuthenticated(req)))
            obj["name"] = appSettings.displayName();
        // The diagnostic modes, for every page including a guest's, which can
        // reach nothing else before it joins: a page in debug mode sends its
        // console to the client log, one in verbose mode prints its pipeline
        // diagnostics.
        obj["debug"] = mw::run::debug();
        obj["verbose"] = mw::run::verbose();
        return HttpResponse::json(obj);
    });

    // GET /api/update/check — is a newer MoonlightWeb release available? Returns
    // the cached GitHub Releases result (current/latest/update_available plus the
    // exact installer download URL for this OS/arch); a stale cache refreshes in
    // the background without blocking this handler. `self_update` describes what
    // this host can do about it, so the web app can offer a one-click update (or
    // explain that the host must be updated by hand) without a second round-trip.
    //
    // `?fresh=1` asks for a look at the releases now, at the moments a user reads
    // the answer (opening Settings, the app or Admin, a stream closing), so a
    // release shows up then rather than up to kCacheHours later. Bounded three
    // ways: at most one look per UpdateChecker::kFreshFloorSeconds for every
    // client together, none while a stream runs here (the cache answers), and
    // the answer waits for the look at most kFreshWaitMs, then goes out with
    // whatever the cache holds.
    server.router()->getAsync(
        "/api/update/check", [&updateChecker, &selfUpdater, &g_Pool, &g_ActiveSession](
                                 const HttpRequest& req, const ResponseCallback& respond) {
            auto answer = [&updateChecker, &selfUpdater, respond]() {
                QJsonObject obj = updateChecker.statusJson();
                obj["self_update"] = selfUpdater.capabilityJson();
                respond(HttpResponse::json(obj));
            };
            const bool fresh = req.queryParams.value(QStringLiteral("fresh")) == QLatin1String("1");
            const bool streaming = !g_ActiveSession.isNull() || g_Pool.liveCount() > 0;
            if (!fresh || streaming || !updateChecker.requestFresh()) {
                answer();
                return;
            }
            constexpr int kFreshWaitMs = 5000;
            // Answer once: on the check's end or on the wait running out,
            // whichever comes first. The context object carries both
            // connections and goes with the first.
            auto* ctx = new QObject(&updateChecker);
            auto answered = std::make_shared<bool>(false);
            auto finish = [ctx, answered, answer]() {
                if (*answered) return;
                *answered = true;
                answer();
                ctx->deleteLater();
            };
            QObject::connect(&updateChecker, &UpdateChecker::checkFinished, ctx, finish);
            QTimer::singleShot(kFreshWaitMs, ctx, finish);
        });

    // POST /api/update/start — download and apply the update on the host, then
    // relaunch. The administrator's, from wherever they happen to be: this
    // machine, or a session the admin PIN unlocked.
    server.router()->post("/api/update/start", [&selfUpdater](const HttpRequest& req) {
        if (!req.isLocal) return HostWriteAnswers::adminOnly();
        const QString err = selfUpdater.start();
        if (!err.isEmpty()) return HttpResponse::error(409, err);
        return HttpResponse::json(selfUpdater.statusJson(), 202);
    });

    // GET /api/update/status — progress of the update started above. Polling
    // stops answering once the installer takes this process down; the client
    // then waits for the new build on /api/health (see HostListView).
    server.router()->get("/api/update/status", [&selfUpdater](const HttpRequest&) {
        return HttpResponse::json(selfUpdater.statusJson());
    });

    // ── Statistics reporting ───────────────────────────────────────────────
    // What this machine reports, and the switch that stops it. Not a consent:
    // neither census carries a field that identifies anyone, so what is owed is
    // the disclosure and a way to say no. See AppSettings.h.
    //
    // Readable by anyone signed in — what this machine reports about their own
    // streams is their business too, and the Settings page states it to every
    // user. Writable host-local only: it speaks for the MACHINE, and a guest on
    // the LAN does not get to answer for its owner. A browser that may not
    // write is shown a sentence rather than a switch (SettingsView.js).
    server.router()->get("/api/metrics/reporting", [&appSettings](const HttpRequest& req) {
        QJsonObject obj;
        obj["enabled"] = appSettings.sessionMetricsAllowed() || appSettings.updateRelayAllowed();
        obj["writable"] = req.isLocal;
        // Whether the switch would change anything at all. A build with no
        // relay credentials — anything self-compiled — reports nothing whatever
        // it is set to, and gets the statement instead of a control that lies.
        obj["available"] = UpdateChecker::relayAvailable();
        return HttpResponse::json(obj);
    });

    server.router()->post("/api/metrics/reporting", [&appSettings, &updateChecker, &sessionMetrics,
                                                     &errorReports](const HttpRequest& req) {
        if (!req.isLocal) return HttpResponse::error(403, "Host-local decision");

        const QJsonObject body = QJsonDocument::fromJson(req.body).object();
        if (!body.contains("enabled")) return HttpResponse::error(400, "Missing \"enabled\"");
        const bool enabled = body["enabled"].toBool();

        appSettings.setMetricsReporting(enabled);
        // Apply now: someone who just said no must not have their next stream
        // counted, and must not have to restart to be sure of it.
        updateChecker.setRelayEnabled(appSettings.updateRelayAllowed());
        sessionMetrics.setEnabled(appSettings.sessionMetricsAllowed());
        errorReports.setEnabled(appSettings.errorReportsAllowed());
        qInfo() << "[metrics] statistics reporting" << (enabled ? "on" : "off");

        QJsonObject obj;
        obj["enabled"] = appSettings.sessionMetricsAllowed() || appSettings.updateRelayAllowed();
        return HttpResponse::json(obj);
    });

    // ── Statistics consent (GDPR) — dormant ────────────────────────────────
    // No census gates on this and no page asks it; it is kept working end to
    // end for the day a field needs a real answer before it may travel. Should
    // that day come, the question goes back on screen, the wording version is
    // bumped, and the new field — not these — checks the decision.
    //
    // Host-local only, both ways: it would be a decision about what this
    // MACHINE sends, which a remote viewer does not get to make for its owner.
    server.router()->get("/api/metrics/consent", [&appSettings,
                                                  &updateChecker](const HttpRequest& req) {
        QJsonObject obj;
        obj["decision"] = appSettings.metricsConsentDecision();
        obj["version"] = AppSettings::kMetricsConsentVersion;
        obj["writable"] = req.isLocal;
        // What the answer would actually change. A build with no relay
        // credentials reports nothing whatever the user says, and there is no
        // point putting a question to someone whose answer cannot matter.
        obj["reporting"] = appSettings.sessionMetricsAllowed() || appSettings.updateRelayAllowed();
        obj["available"] = UpdateChecker::relayAvailable();
        return HttpResponse::json(obj);
    });

    server.router()->post("/api/metrics/consent", [&appSettings, &updateChecker, &sessionMetrics,
                                                   &errorReports](const HttpRequest& req) {
        if (!req.isLocal) return HttpResponse::error(403, "Host-local decision");

        const QJsonObject body = QJsonDocument::fromJson(req.body).object();
        if (!body.contains("granted")) return HttpResponse::error(400, "Missing \"granted\"");
        const bool granted = body["granted"].toBool();

        // The wording that was on screen, stored verbatim. A consent record
        // that does not say what was agreed to is not worth keeping — and the
        // text is translated, so only the browser knows which one the user
        // actually read. Capped: this is a record, not a channel.
        const QString message = body["message"].toString().left(2000);
        QString source = body["source"].toString();
        // "admin" stays accepted: records written before the switch moved to
        // the Settings page still say that, and rewriting history is not the
        // job of a consent log.
        if (source != QLatin1String("banner") && source != QLatin1String("settings") &&
            source != QLatin1String("admin"))
            source = QStringLiteral("banner");

        appSettings.setMetricsConsent(granted, message, source);
        // Apply now: someone who just said no must not have their next stream
        // counted, and someone who said yes should not have to restart to be.
        updateChecker.setRelayEnabled(appSettings.updateRelayAllowed());
        sessionMetrics.setEnabled(appSettings.sessionMetricsAllowed());
        errorReports.setEnabled(appSettings.errorReportsAllowed());
        qInfo() << "[metrics] statistics consent" << (granted ? "granted" : "denied") << "via"
                << source;

        QJsonObject obj;
        obj["decision"] = appSettings.metricsConsentDecision();
        obj["reporting"] = appSettings.sessionMetricsAllowed() || appSettings.updateRelayAllowed();
        return HttpResponse::json(obj);
    });

    // GET /api/server/hostname — returns the server's hostname and OS info, to
    // whoever may know what this machine is called: HttpServer lets a caller on
    // this LAN or the host machine in without a session, anyone else with one.
    server.router()->get("/api/server/hostname", [](const HttpRequest&) {
        QJsonObject obj;
        obj["hostname"] = AppSettings::machineName();
#ifdef Q_OS_WIN
        obj["os"] = "Windows";
#elif defined(Q_OS_MACOS)
        obj["os"] = "macOS";
#elif defined(Q_OS_LINUX)
        obj["os"] = "Linux";
#else
        obj["os"] = "Unknown";
#endif
        return HttpResponse::json(obj);
    });

    // Where each stream has a PIN of its own, the page is told whether its
    // browser types one to join; a settings file that cannot be read asks it.
    std::function<bool(const HttpRequest&)> streamPinAskedOf;
    if (perStreamPin)
        streamPinAskedOf = [&appSettings](const HttpRequest& req) {
            return !req.lanHttp && !askedOnThisPc(req) &&
                   !appSettings.multiSessionPinIfRead().value_or(QStringLiteral("-")).isEmpty();
        };
    registerAuthRoutes(server, authManager, geoIpService, appSettings, streamPinAskedOf);

    server.router()->get("/api/server/status", [&server](const HttpRequest&) {
        QJsonObject obj;
        obj["status"] = "running";
        obj["version"] = QCoreApplication::applicationVersion();
        obj["http_port"] = static_cast<int>(server.httpPort());
        obj["https_port"] = static_cast<int>(server.activeHttpsPort());
        // Session sharing is a build-time switch; the frontend hides every
        // entry point when it is off.
        obj["sharing"] = ShareManager::kSessionSharingEnabled;
        return HttpResponse::json(obj);
    });

    // Set below, once the gate it reads is (stopSessionCheck).
    HostStreamsSeen hostStreamsSeen;
    registerHostRoutes(
        server, computerManager,
        [&seatRefusal](const HttpRequest& req, const QString& hostUuid, const QString& rawUid) {
            return seatRefusal(req, hostUuid, rawUid, SeatClaims::Use::Apps);
        },
        [&hostStreamsSeen](const HttpRequest& req, const QString& hostUuid) {
            return hostStreamsSeen ? hostStreamsSeen(req, hostUuid) : QJsonObject();
        });
    registerHostAppRoutes(server, appSettings);

    // Links straight to one app of one host (issue #63): kept beside
    // server.json, so a --dev instance keeps its own.
    AppLinkStore appLinks(QFileInfo(appSettings.filePath()).absolutePath() + QLatin1Char('/') +
                          AppLinkStore::fileName());
    appLinks.load();
    registerAppLinkRoutes(*server.router(), appLinks,
                          {[&computerManager](const QString& uuid) {
                               std::optional<QVector<NvApp>> apps;
                               if (NvComputer* host = computerManager.getHost(uuid))
                                   apps = host->appList;
                               return apps;
                           },
                           [&computerManager](const QString& uuid) {
                               const std::unique_ptr<IStreamBackend> backend =
                                   computerManager.backendForHost(uuid);
                               return !backend || backend->capabilities().multiUser;
                           }});
    QObject::connect(&computerManager, &ComputerManager::appListRefreshed, &app,
                     [&appLinks](const QString& uuid, const QVector<NvApp>& previous,
                                 const QVector<NvApp>& current) {
                         appLinks.reconcile(uuid, previous, current);
                     });
    QObject::connect(&computerManager, &ComputerManager::hostForgotten, &app,
                     [&appLinks](const QString& uuid) { appLinks.purgeHost(uuid); });
    // The game launchers installed on this PC get a card each, the first start
    // after an install or an update (as Sunshine's installer gives Steam one).
    seedDetectedLaunchers(appSettings);

    // How the stream this page knows as ?stream= ended (StreamEnds), asked by a
    // page whose link went before it starts the stream again or ends it. Only
    // the page that started it gets an answer, on the same host and session:
    // anything else reads as unknown, which ends the stream as it always has.
    server.router()->get("/api/hosts/:id/stream-state", [&g_StreamEnds](const HttpRequest& req) {
        const StreamEnds::Entry e =
            g_StreamEnds.find(req.queryParams.value("stream"), QDateTime::currentMSecsSinceEpoch());
        // A TV on plain HTTP is told apart by its own key, and an empty one is
        // nobody's there: never the stream of a page on this machine.
        const bool asker = StreamEnds::askedByItsPage(
            e, req.pathParams.value("id"), ShareManager::isPlayerSlot(e.slot),
            HttpServer::streamTokenFromRequest(req), req.lanHttp);
        // The sign-in screen's: whether its user signed in through it is read
        // now (StreamEnds::nameFor).
        return HttpResponse::json(QJsonObject{
            {"state", asker ? StreamEnds::nameFor(e, e.signInScreen &&
                                                         RemoteDesktopReturn::backOnScreenNow())
                            : StreamEnds::name(StreamEnds::State::Unknown)}});
    });

    // ── The multi-session gate (multi_session_enabled, issue #68) ────────────
    // The machine a stream's owner streams from, as the page's offer to join
    // names it. Never the session's token.
    const auto streamOwnerName = [&authManager](const StreamOwner& owner) -> QString {
        switch (owner.kind) {
        case StreamOwner::Kind::Session: return authManager.sessionMachineName(owner.token);
        case StreamOwner::Kind::ThisMachine: return QSysInfo::machineHostName();
        case StreamOwner::Kind::Unknown: break;
        }
        return QString();
    };
    // What the gate says of a request on a host, and the machine of the
    // first stream of someone else's in reach.
    struct GateCall
    {
        MultiSessionGate::Decision decision;
        StreamOwner requester;
        QString ownerName;
        /// The streams the decision weighed (MultiSessionGate::collectInReach).
        QList<MultiSessionGate::Stream> inReach;
        /// Whether the caller could join the stream in its way: it has a
        /// session for the join route to hold a seat by.
        bool joinOffered = false;
        /// Where each stream has a PIN of its own, whether the caller types it
        /// to join: not on this PC, nor to come back to the place it has.
        std::optional<bool> pinRequired;
    };
    // The backend a host runs, for captureKeyFor: empty for a host not listed.
    const auto backendTypeOf = [&computerManager](const QString& hostUuid) -> QString {
        const NvComputer* host = computerManager.getHost(hostUuid);
        return host ? host->backendType : QString();
    };
    // The owner's slot streaming the screen @p screen that @p appId captures
    // on @p hostUuid now, -1 when none: never another host's, nor another
    // screen's.
    const auto streamingOwnerSlot = [&g_Pool, isOwnerSlot](const QString& hostUuid,
                                                           const QString& screen, int appId) {
        for (int i = 0; i < g_Pool.size(); ++i) {
            const SessionPool::Slot& sl = g_Pool.at(i);
            if (!isOwnerSlot(i) || !g_Pool.live(i) || sl.hostUuid != hostUuid) continue;
            // A host that runs one app at a time (no screen key): the owner's
            // stream is the host's.
            if (!screen.isEmpty() &&
                !MultiSessionGate::sameScreen(sl.appId, sl.screenKey, appId, screen))
                continue;
            return i;
        }
        return -1;
    };
    // The owner of the stream a guest's seat on @p hostUuid shows, on the
    // screen @p screen that @p appId captures (MultiSessionGate::streamOwnerOf):
    // the owner streaming that screen now, else the owner who left it to its
    // guests, else the seat's own.
    const auto guestStreamOwner = [&g_Pool, &heldStreams, &shareManager,
                                   streamingOwnerSlot](const QString& hostUuid,
                                                       const QString& screen, int appId, int seat) {
        const int owner = streamingOwnerSlot(hostUuid, screen, appId);
        const StreamOwner streaming = owner >= 0 ? g_Pool.at(owner).owner : StreamOwner{};
        return MultiSessionGate::streamOwnerOf(streaming, heldStreams.ownerOf(hostUuid, screen),
                                               shareManager.seatOwner(seat));
    };
    // The notes of streams left to guests that no guest is on any more, nor on
    // its way to.
    const auto pruneHeldStreams = [&g_Pool, &heldStreams, &startsInFlight, &shareManager,
                                   backendTypeOf, isOwnerSlot]() {
        QSet<QString> watched;
        for (int i = 0; i < g_Pool.size(); ++i) {
            const SessionPool::Slot& sl = g_Pool.at(i);
            if (isOwnerSlot(i) || !g_Pool.live(i) || sl.hostUuid.isEmpty()) continue;
            watched.insert(MultiSessionGate::HeldStreams::keyOf(sl.hostUuid, sl.screenKey));
        }
        for (const StartInFlight& s : startsInFlight) {
            if (s.slot < 0) continue;
            watched.insert(MultiSessionGate::HeldStreams::keyOf(
                s.hostUuid,
                captureKeyFor(backendTypeOf(s.hostUuid), shareManager.appForSlot(s.slot))));
        }
        heldStreams.keepOnly(watched);
    };
    // Whether each device has its own session on a host: no stream there is
    // shared, so none has a PIN of its own, nor a number.
    const auto eachItsOwnSession = [&computerManager](const QString& hostUuid) {
        const std::unique_ptr<IStreamBackend> backend = computerManager.backendForHost(hostUuid);
        return backend && backend->capabilities().multiUser;
    };
    // A PIN for each stream (multi_session_pin_mode "stream", issue #68).
    // Ends a joined device's seat at once: set below, with the seats' routes.
    std::function<void(int slot)> endJoinedSeat;
    // The same for a device that is sent away, whose page is told so.
    std::function<void(int slot)> endSentAwaySeat;
    if (perStreamPin) {
        StreamDesk::Deps deskDeps;
        deskDeps.live = [&g_Pool, isOwnerSlot]() {
            QList<StreamDesk::Live> live;
            for (int i = 0; i < g_Pool.size(); ++i) {
                if (!g_Pool.live(i)) continue;
                const SessionPool::Slot& sl = g_Pool.at(i);
                live.append({i, !isOwnerSlot(i), sl.streamNumber, sl.owner});
            }
            return live;
        };
        deskDeps.screenOf = [backendTypeOf](const QString& hostUuid, int appId) {
            return captureKeyFor(backendTypeOf(hostUuid), appId);
        };
        deskDeps.endSeat = [&endJoinedSeat](int slot) {
            if (endJoinedSeat) endJoinedSeat(slot);
        };
        deskDeps.endSentAway = [&endSentAwaySeat](int slot) {
            if (endSentAwaySeat) endSentAwaySeat(slot);
        };
        // Every stream its starter has on it, its two legs and its app slots:
        // ended as a guest's is that its owner ends, with no word to the host.
        // No start of its goes on, on a ticket a leg leaves neither.
        deskDeps.endStarter = [&g_Pool, &detachWorkerSlot, &ownerTickets,
                               isOwnerSlot](StreamDesk::Number stream) {
            for (int i = 0; i < g_Pool.size(); ++i)
                if (isOwnerSlot(i) && g_Pool.at(i).worker && g_Pool.at(i).streamNumber == stream)
                    detachWorkerSlot(i, false, true, TakeoverNotice::sentAway());
            ownerTickets.clear();
        };
        // What the one who started a stream may send, on each of its streams
        // there, as a seat's level does for its device (permissionsChanged): no
        // HID device under a level given. With none, what its start grants
        // (cfg["inputPolicy"] of /start).
        deskDeps.levelStarter = [&g_Pool, &sharedFeed, isOwnerSlot](StreamDesk::Number stream,
                                                                    const QString& level) {
            ShareManager::Permissions may =
                multiSessionPermissionsFor(level.isEmpty() ? QStringLiteral("full") : level);
            may.hid = level.isEmpty();
            for (int i = 0; i < g_Pool.size(); ++i) {
                if (!isOwnerSlot(i) || g_Pool.at(i).streamNumber != stream) continue;
                if (auto* worker = g_Pool.workerAs<StreamWorkerHost>(i))
                    worker->setInputPolicy(may.gamepad, may.keyboardMouse, may.hid);
                sharedFeed.setRights(i, may.gamepad, may.keyboardMouse);
            }
        };
        // Its owner in the three places the gate reads one from: the note of a
        // stream left to its guests, their slots, and (StreamDesk) their seats.
        deskDeps.disowned = [&g_Pool, &heldStreams, isOwnerSlot](StreamDesk::Number stream,
                                                                 const StreamDesk::Place& place) {
            heldStreams.forget(place.hostUuid, place.screen);
            for (int i = 0; i < g_Pool.size(); ++i) {
                SessionPool::Slot& sl = g_Pool.at(i);
                if (isOwnerSlot(i) || sl.streamNumber != stream) continue;
                sl.streamOwner = StreamOwner{};
                heldStreams.forget(sl.hostUuid, sl.screenKey);
            }
        };
        streamDesk = std::make_unique<StreamDesk>(joinPins, shareManager, deskDeps);
        Logger::info(QStringLiteral("[Auth] Each stream has a PIN of its own "
                                    "(multi_session_pin_mode)"));
        StreamDesk* desk = streamDesk.get();
        // The links of an earlier run lead to no stream of this one.
        desk->dropStrayLinks(
            [eachItsOwnSession](const QString& hostUuid) { return !eachItsOwnSession(hostUuid); });
        QObject::connect(&shareManager, &ShareManager::slotChanged, qApp,
                         [desk](int slot) { desk->seatChanged(slot); });
        // A session that ends, however it ends, leaves its streams.
        QObject::connect(&authManager, &AuthManager::sessionEnded, qApp,
                         [desk](const QString& id, AuthManager::SessionEnd) {
                             desk->sessionsEnded([&id](const StreamOwner& o) {
                                 return o.kind == StreamOwner::Kind::Session &&
                                        AuthManager::isTokenOf(o.token, id);
                             });
                         });
        QObject::connect(&authManager, &AuthManager::streamingSessionRevoked, qApp,
                         [desk](const QString& id) {
                             if (!id.isEmpty()) return;
                             desk->sessionsEnded([](const StreamOwner& o) {
                                 return o.kind == StreamOwner::Kind::Session;
                             });
                         });
        // A holder whose link dropped hands its role on by the clock, whether
        // or not anything else happens.
        auto* deskTimer = new QTimer(&app);
        deskTimer->setInterval(5000);
        QObject::connect(deskTimer, &QTimer::timeout, &app, [desk]() { desk->refresh(); });
        deskTimer->start();
    }
    // Whether a device types the PIN to join, told to the streams: asked again
    // after it was not, each one's is drawn again. A settings file that cannot
    // be read asks it.
    const auto streamPinAsked = [&appSettings, &streamDesk]() {
        const bool asked =
            !appSettings.multiSessionPinIfRead().value_or(QStringLiteral("-")).isEmpty();
        if (streamDesk) streamDesk->setPinAsked(asked);
        return asked;
    };
    // This PC ends every stream of a host where everyone on it shares its app,
    // in a booth too: with stop-session, and with nothing else that
    // SeatClaims::adminEscape opens.
    const auto thisPcStops = [perStreamPin, &quitsPerDevice](const HttpRequest& req,
                                                             const QString& hostUuid) {
        return perStreamPin && askedOnThisPc(req) && !quitsPerDevice(hostUuid);
    };
    // The one a start with @p req comes from, for the stream it is on.
    const auto starterOf = [](const HttpRequest& req, const StreamOwner& who) {
        return StreamDesk::starterOf(
            req, who,
            AuthManager::rateLimitKey(AuthManager::attemptAddress(req.clientAddress, req.headers)));
    };

    // The streams of @p hostUuid a request reaches: every owner stream up
    // there; every guest's seat there, whose stream stays its owner's once the
    // owner has left it to the guests, for every request but a Quit
    // (MultiSessionGate::guestsCount); a start under way, an owner's the gate
    // let through or a guest's, its worker not in its slot yet; and the stream
    // this process runs itself when streams do not run in workers. @p reaches
    // leaves out one the request cannot touch. @p log: the decision's line
    // (GateLogThrottle), but for a reading that decides nothing, as the host
    // list's (hostStreamsSeen), which would write one on every poll.
    const auto streamGate =
        [&g_Pool, &gatePendingStarts, &startsInFlight, &shareManager, &gateLog, &g_ActiveRelay,
         &g_ActiveMediaTrackRelay, &g_ActiveStreamRelay, &g_ActiveHostUuid, &g_ActiveSessionToken,
         &g_ActiveClientUniqueId, isOwnerSlot, streamOwnerName, backendTypeOf, guestStreamOwner,
         pruneHeldStreams, slotsChanged, thisPcStops, perStreamPin, streamPinAsked, &streamDesk](
            const HttpRequest& req, const QString& hostUuid, MultiSessionGate::Action action,
            const std::function<bool(const MultiSessionGate::Candidate&)>& reaches,
            bool log = true) {
            using MultiSessionGate::Reach;
            GateCall call;
            call.requester =
                StreamOwner::of(req.isThisMachine, HttpServer::streamTokenFromRequest(req));
            MultiSessionGate::Input in;
            in.keyOn = req.multiSession;
            in.requester = call.requester;
            in.action = action;
            // The administrator's way out ends a stream, never starts one
            // (MultiSessionGate): the same rule as a device's own seat.
            in.administrator =
                SeatClaims::adminEscape(req) ||
                (action == MultiSessionGate::Action::StopSession && thisPcStops(req, hostUuid));
            QList<MultiSessionGate::Candidate> candidates;
            if (in.keyOn) {
                // Whose streams these are at this moment: a role whose holder
                // has been gone too long moves first.
                slotsChanged();
                pruneHeldStreams();
                for (int i = 0; i < g_Pool.size(); ++i) {
                    const SessionPool::Slot& sl = g_Pool.at(i);
                    if (!g_Pool.live(i) || sl.hostUuid != hostUuid) continue;
                    if (isOwnerSlot(i))
                        candidates.append(
                            MultiSessionGate::Candidate{{sl.owner, sl.appId, i, Reach::OwnerSlot},
                                                        sl.clientUniqueId,
                                                        sl.screenKey});
                    else
                        candidates.append(MultiSessionGate::Candidate{
                            {sl.streamOwner, sl.appId, i, Reach::GuestSlot},
                            sl.clientUniqueId,
                            sl.screenKey});
                }
                const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
                for (const GatePendingStart& p : gatePendingStarts) {
                    if (p.hostUuid != hostUuid || nowMs - p.sinceMs > kGatePendingMs) continue;
                    candidates.append(MultiSessionGate::Candidate{
                        {p.owner, p.appId, -1, Reach::Pending}, p.clientUniqueId, p.screenKey});
                }
                const qint64 nowMonoMs = InputActivity::monotonicMs();
                for (const StartInFlight& s : startsInFlight) {
                    if (s.slot < 0 || s.hostUuid != hostUuid || g_Pool.live(s.slot) ||
                        nowMonoMs - s.sinceMs > kGatePendingMs)
                        continue;
                    const int appId = shareManager.appForSlot(s.slot);
                    const QString screen = captureKeyFor(backendTypeOf(hostUuid), appId);
                    candidates.append(MultiSessionGate::Candidate{
                        {guestStreamOwner(hostUuid, screen, appId, s.slot), appId, s.slot,
                         Reach::Pending},
                        QString(),
                        screen});
                }
                if (g_ActiveHostUuid == hostUuid &&
                    (g_ActiveRelay || g_ActiveMediaTrackRelay || g_ActiveStreamRelay)) {
                    // Who started it was never kept: its session, or nobody known.
                    candidates.append(MultiSessionGate::Candidate{
                        {StreamOwner::of(false, g_ActiveSessionToken), 0, -1, Reach::InProcess},
                        g_ActiveClientUniqueId,
                        QString()});
                }
            }
            in.inReach = MultiSessionGate::collectInReach(in.keyOn, action, candidates, reaches);

            call.decision = MultiSessionGate::decide(in);
            call.inReach = in.inReach;
            // Its session holds the seat: a TV's on plain HTTP, too.
            call.joinOffered =
                MultiSessionGate::joinOffered(HttpServer::streamTokenFromRequest(req)) ||
                (perStreamPin && askedOnThisPc(req));
            if (call.decision.firstOther >= 0)
                call.ownerName = streamOwnerName(in.inReach.at(call.decision.firstOther).owner);
            if (streamDesk && call.decision.verdict == MultiSessionGate::Verdict::Join) {
                const int at = call.decision.firstOther >= 0
                                   ? in.inReach.at(call.decision.firstOther).slot
                                   : -1;
                const StreamDesk::Number stream = at >= 0 ? g_Pool.at(at).streamNumber : 0;
                call.pinRequired = !req.lanHttp && !askedOnThisPc(req) && streamPinAsked() &&
                                   !(stream != 0 && streamDesk->hasPlace(stream, call.requester));
            }
            int unwritten = 0;
            if (log && gateLog.admit(hostUuid, action, call.decision.verdict, call.decision.why,
                                     InputActivity::monotonicMs(), &unwritten))
                qInfo().noquote() << MultiSessionGate::logLine(hostUuid, action, call.decision,
                                                               in.inReach, unwritten);
            return call;
        };
    // The answer to give when the gate does not let a request through: a
    // start is told whose stream is there and what it streams, so the page
    // offers to join it. nullopt when it goes on.
    const auto gateRefusal = [](const GateCall& call) -> std::optional<HttpResponse> {
        if (call.decision.allowed()) return std::nullopt;
        QJsonObject obj{{QStringLiteral("error"), call.decision.code()}};
        if (call.decision.verdict == MultiSessionGate::Verdict::Join) {
            obj[QStringLiteral("owner")] = call.ownerName;
            obj[QStringLiteral("app_id")] = call.decision.appId;
            // false: the page offers no Join the join route would turn down.
            obj[QStringLiteral("join_offered")] = call.joinOffered;
            if (call.pinRequired) obj[QStringLiteral("pin_required")] = *call.pinRequired;
        }
        return HttpResponse::json(obj, call.decision.status());
    };

    // Phase 5: Start streaming — launch app + RTSP handshake
    const auto startHost = [&computerManager, signalingPort, &g_ActiveRelay, &g_ActiveStreamRelay,
                            &g_ActiveMediaTrackRelay, &g_ActiveSession, &g_ActiveRelayRoot,
                            &g_ActiveClientUniqueId, &g_ActiveSessionToken, &g_ActiveHostUuid,
                            &g_HostAspect, &g_Pool, &g_DualSupport, &g_LastStandbyStartMs,
                            &g_LiveSunshineUids, &g_PendingHostCancels, &g_StreamEnds,
                            &g_RejoinLimit, &dropPendingHostCancel, &detachWorkerSlot,
                            &quitsPerDevice, &quitDeviceApp, &releaseSeatIfIdle, &slotSignalingPort,
                            &slotWsPath, &anyOtherSlotLive, &reapCoopSession, &server, &appSettings,
                            &authManager, &sessionMetrics, &routerPorts, stunServer, &historyBegin,
                            &historyEnd, &streamGate, &gateRefusal, &gatePendingStarts,
                            &gatePendingSeq, &startsInFlight, &startsInFlightSeq, &heldStreams,
                            &seatRefusal, &sharedFeed, &ownerSwitch, &ownerSwitchHost,
                            &ownerSwitchApp, &ownerRiders, &ownerTickets, &ownerDirectRunning,
                            directKey, ownerLegLeft, ownerDirectGone, &startPins, liveStartKeys,
                            &streamDesk, serverPin, slotsChanged,
                            starterOf](const HttpRequest& req, ResponseCallback respond,
                                       StartPin::Checked pinChecked = StartPin::Checked::No) {
        QString uuid = req.pathParams.value("id");
        if (uuid.isEmpty()) {
            respond(HttpResponse::error(400, "Missing host ID"));
            return;
        }

        NvComputer* host = computerManager.getHost(uuid);
        if (!host) {
            respond(HttpResponse::error(404, "Host not found"));
            return;
        }

        QJsonDocument doc = QJsonDocument::fromJson(req.body);
        // Read, never changed: a non-const operator[] would add a key that is
        // absent, and the next contains() would see a choice nobody made.
        const QJsonObject body = doc.object();

        // Where each device has a seat of its own, a start streams on the seat
        // it names: that device's, or a new one's. Asked before anything else.
        if (auto refused = seatRefusal(req, uuid, body["client_uniqueid"].toString(),
                                       SeatClaims::Use::Start)) {
            respond(*refused);
            return;
        }

        // A TV on plain HTTP (issue #42, server/LanHttp.h). Its token is its
        // slot's session from here on: what a revocation cuts and what its
        // stream socket is opened with. It streams this machine's own host
        // only, on Windows; once, never the sign-in screen, never as a second
        // leg, and never in place of another device: a key that travels in
        // clear must not end someone else's stream (Q1). The owner's own
        // devices still take over a TV's.
        const QString lanHttpToken =
            req.lanHttp ? HttpServer::streamTokenFromRequest(req) : QString();
        if (req.lanHttp) {
            QString refusal;
            int status = 403;
            if (lanHttpToken.isEmpty()) {
                refusal = QStringLiteral("authentication_required");
                status = 401;
            } else if (!LanHttp::hostAllowed(
                           host->uuid, host->backendType, NativeHostBackend::hostUuid(),
                           NativeHostBackend::typeName(), LanHttp::kStreamsThisPc)) {
                // This machine's own host, and no other: the gate
                // already said so (HttpServer::serveLanHttp), and it is said
                // again where the stream starts.
                refusal = QStringLiteral("plain_http_this_pc_only");
            } else if (host->backendType == NativeHostBackend::typeName() &&
                       body["appId"].toInt(0) == NativeHostBackend::signInScreenAppId()) {
                refusal = QStringLiteral("sign_in_screen_not_over_plain_http");
            } else if (body["standby"].toBool(false)) {
                refusal = QStringLiteral("standby_not_over_plain_http");
            } else if (!appSettings.streamWorkerEnabled()) {
                // Its limits are the worker's to keep (plainHttp): no stream
                // of it runs in this process.
                refusal = QStringLiteral("needs_stream_worker");
            } else {
                for (int i = 0; i < g_Pool.size() && refusal.isEmpty(); ++i) {
                    if (!g_Pool.live(i)) continue;
                    const SessionPool::Slot& sl = g_Pool.at(i);
                    // Its own stream of another host, or another device's
                    // here (an invited player's slot is never taken over by
                    // a launch). With several devices on one stream, the
                    // multi-session gate answers that one instead, below: it
                    // offers the Join and never lets the TV take a stream
                    // over (LanHttp::startConflict).
                    const bool ownerSlot = i < kOwnerSlots || i >= kTotalSlots;
                    refusal =
                        LanHttp::startConflict(req.multiSession, sl.sessionToken == lanHttpToken,
                                               ownerSlot, sl.hostUuid == host->uuid);
                    if (!refusal.isEmpty()) status = 409;
                }
            }
            if (!refusal.isEmpty()) {
                Logger::info(QString("[LanHttp] Stream refused for %1: %2")
                                 .arg(LanHttp::normalizePeer(req.clientAddress), refusal));
                respond(HttpResponse::json(QJsonObject{{"error", refusal}}, status));
                return;
            }
        }

        // The console's sign-in screen (RemoteDesktopReturnPolicy), asked here
        // again since this is where its stream starts: offered by this
        // version, never from a kiosk, and only while Remote Desktop has left
        // this session. One stream of it: never a standby leg beside it (the
        // launcher runs one sign-in screen worker at a time).
        const bool signInStream = host->backendType == NativeHostBackend::typeName() &&
                                  body["appId"].toInt(0) == NativeHostBackend::signInScreenAppId();
        quint64 signInReservationId = 0; // set once the gate below lets it through
        if (signInStream) {
            // Only a worker the launcher starts in sign-in screen mode streams
            // it: never a session in this process.
            QString refusal = RemoteDesktopReturn::instance().signInRefusal(req.adminLocked);
            if (refusal.isEmpty() && !appSettings.streamWorkerEnabled())
                refusal = QStringLiteral("streams run in this process (stream_worker_enabled)");
            // One stream of it at a time, and only its own device takes it
            // over (a reload, a second tab): asked here, before anything of
            // the live one is touched. The device is the authenticated
            // session the server holds, never the page's word.
            bool signInTakeOver = false;
            const QString requester = HttpServer::streamTokenFromRequest(req);
            if (refusal.isEmpty()) {
                for (int i = 0; i < g_Pool.size() && refusal.isEmpty(); ++i) {
                    const SessionPool::Slot& sl = g_Pool.at(i);
                    if (!g_Pool.live(i) || sl.hostUuid != host->uuid ||
                        sl.appId != NativeHostBackend::signInScreenAppId())
                        continue;
                    refusal = RemoteDesktopReturnPolicy::signInTakeOverRefusal(
                        true, sl.sessionToken, requester);
                    signInTakeOver = refusal.isEmpty();
                }
            }
            // One let through a moment ago whose worker is not in its slot
            // yet holds it the same way: the live check above cannot see it.
            if (refusal.isEmpty())
                refusal = RemoteDesktopReturnPolicy::signInReservedRefusal(
                    g_SignInReservation, host->uuid, QDateTime::currentMSecsSinceEpoch(),
                    requester);
            if (!refusal.isEmpty()) {
                qInfo().noquote() << "[signin] a stream of this PC's sign-in screen refused:"
                                  << refusal;
                // Somebody signed in on the PC: the page says it in its own
                // words, and nothing more (who, or which session, stays here).
                if (refusal == QLatin1String(RemoteDesktopReturnPolicy::kSomebodySignedIn) &&
                    !req.adminLocked) {
                    respond(HttpResponse::error(
                        409,
                        QString::fromLatin1(RemoteDesktopReturnPolicy::kSomebodySignedInCode)));
                    return;
                }
                respond(HttpResponse::error(
                    req.adminLocked ? 403 : 409,
                    QStringLiteral("This PC's sign-in screen cannot be streamed: ") + refusal));
                return;
            }
            if (signInTakeOver) {
                // The id is the short one the audit lines already carry.
                qInfo().noquote()
                    << "[signin] taken over by the same device (device"
                    << sanitizeClientUniqueId(body["client_uniqueid"].toString()).left(4) + ")";
            }
            if (body["standby"].toBool(false)) {
                respond(HttpResponse::json(
                    QJsonObject{{"status", QStringLiteral("dual_unavailable")},
                                {"reason", QStringLiteral("the sign-in screen streams once")}},
                    200));
                return;
            }
            // Held for this device from here until its worker is in its slot
            // or failed to start (startWorker below), or it lapses.
            g_SignInReservation = {host->uuid, requester, QDateTime::currentMSecsSinceEpoch(),
                                   ++g_SignInReservationSeq};
            signInReservationId = g_SignInReservation.id;
        }

        // ── Worker mode + slot selection ───────────────────────────────────────
        // stream_worker_enabled (default): sessions run in --stream-worker child
        // processes, allowing TWO concurrent sessions. A standby launch
        // (standby:true + session_slot) is the second leg of the frontend's
        // seamless quality switching: it must NOT take over the live stream.
        const bool workerMode = appSettings.streamWorkerEnabled();
        const bool standby = workerMode && body["standby"].toBool(false);

        // Slot selection.
        //
        // The owner pair (0 = primary, 1 = standby) is what the frontend's
        // seamless quality switching drives, so a standby launch still names
        // its own slot and a fresh launch still lands on 0 — that is the whole
        // single-owner flow, unchanged.
        //
        // What changes: slot 0 is only claimed when it is free or already on
        // THIS host. A device asking for a different host while someone streams
        // another one gets a slot of its own instead of evicting them. Both
        // sessions then run side by side, each with its own ports and /wsN.
        int reqSlot = standby ? qBound(0, body["session_slot"].toInt(1), 1) : 0;

        // A host kept to one session is not asked for a standby: the page
        // keeps the live stream and takes the classic relaunch.
        if (standby && g_DualSupport.keptToOne(uuid, host->appVersion)) {
            respond(HttpResponse::json(
                QJsonObject{{"status", QStringLiteral("dual_unavailable")},
                            {"reason", QStringLiteral("host kept to one session")}},
                200));
            return;
        }

        // A multi-user backend gives each device its own identity and its own
        // session upstream — Wolf pairs a certificate per device — so one
        // device's launch must not evict another's. Same-device take-over is
        // untouched: the frontend relies on it for quality switches and
        // transport fallback.
        bool backendIsMultiUser = false;
        bool backendConcurrentApps = false;
        bool backendResumable = false;
        QString backendType;
        if (auto probe = computerManager.backendForHost(uuid)) {
            backendIsMultiUser = probe->capabilities().multiUser;
            backendConcurrentApps = probe->capabilities().concurrentApps;
            backendResumable = probe->capabilities().resumableApps;
            backendType = probe->type();
        }
        // The viewer's "Quit the app when the stream stops" setting (it rides
        // along with the other streaming settings): this stream ending on its
        // own then still closes the app, as it always did.
        const bool quitAppOnEnd = body["quit_app_on_stop"].toBool(false);
        // The pool stores the raw request value, so compare against the same.
        const QString reqDevice = body["client_uniqueid"].toString();
        const int reqAppId = body["appId"].toInt(0);
        auto slotHeldByAnotherDevice = [&](int i) {
            return backendIsMultiUser && g_Pool.live(i) && g_Pool.at(i).hostUuid == uuid &&
                   !g_Pool.at(i).clientUniqueId.isEmpty() &&
                   g_Pool.at(i).clientUniqueId != reqDevice;
        };
        // A live slot on THIS host that streams a DIFFERENT app, on a backend
        // where apps genuinely run side by side.
        //
        // This is what lets one browser stream two displays of the native host
        // from two tabs. Both tabs send the same client_uniqueid — it lives in
        // localStorage, so it is per-browser, not per-tab — and the app is what
        // tells the two streams apart. Everywhere else this stays false and the
        // take-over below is unchanged.
        auto slotStreamsAnotherApp = [&](int i) {
            return backendConcurrentApps && g_Pool.live(i) && g_Pool.at(i).hostUuid == uuid &&
                   g_Pool.at(i).appId != 0 && g_Pool.at(i).appId != reqAppId;
        };

        // ── Several devices on one stream (multi_session_enabled, issue #68) ──
        // Someone else's stream on this host stays theirs: a start that would
        // end, replace or share it is told to join it instead
        // (MultiSessionGate). Asked before anything is counted, claimed or torn
        // down; the start then holds its place until it answers.
        bool standbyPassedGate = false;
        StreamOwner standbyRequester;
        // A start of its own let through (never a standby): it may ride its
        // app's feed on a ticket after its cut (OwnerFeed::Relaunch, below),
        // as the one who asked.
        bool startPassedGate = false;
        StreamOwner startRequester;
        if (req.multiSession) {
            using GateAction = MultiSessionGate::Action;
            const GateAction action = MultiSessionGate::startAction(body, standby);
            // Every stream of this host, but one this start leaves beside it:
            // another device's own session upstream, or another screen where
            // apps run side by side (the screen it captures, whatever app
            // shows it).
            const QString device = sanitizeClientUniqueId(reqDevice);
            const QString reqScreen = captureKeyFor(backendType, reqAppId);
            const GateCall call =
                streamGate(req, uuid, action, [&](const MultiSessionGate::Candidate& c) {
                    if (backendIsMultiUser && !c.device.isEmpty() && c.device != device)
                        return false;
                    return !(backendConcurrentApps && c.stream.appId != 0 &&
                             !MultiSessionGate::sameScreen(c.stream.appId, c.screen, reqAppId,
                                                           reqScreen));
                });
            // A start refused here leaves the sign-in screen to the others:
            // only this request's own reservation goes.
            const auto dropSignInReservation = [signInReservationId]() {
                if (signInReservationId != 0 && g_SignInReservation.id == signInReservationId)
                    g_SignInReservation = {};
            };
            if (auto refused = gateRefusal(call)) {
                dropSignInReservation();
                respond(*refused);
                return;
            }
            // The stream join PIN, after the gate (a start told to join is
            // asked for it by the join route) and before anything is counted,
            // claimed or launched (StartPin). Asked once per request: one the
            // route asked before bringing the session back from Remote
            // Desktop, or a start this server begins again on its own
            // (g_StartHostAgain), was asked already.
            const StartPin::Key pinKey{call.requester, uuid, reqAppId};
            if (pinChecked == StartPin::Checked::No) {
                StartPin::Ask pinAsk;
                pinAsk.action = action;
                pinAsk.key = pinKey;
                pinAsk.lanHttp = req.lanHttp;
                pinAsk.waived = startPins.waives(req, call.requester);
                pinAsk.expected = serverPin();
                pinAsk.body = body;
                pinAsk.addressKey = AuthManager::rateLimitKey(
                    AuthManager::attemptAddress(req.clientAddress, req.headers));
                if (auto refused = startPins.check(pinAsk, liveStartKeys())) {
                    dropSignInReservation();
                    respond(*refused);
                    return;
                }
            } else if (pinChecked == StartPin::Checked::Typed) {
                // Typed for the card it asked for: the pass goes to the
                // screen it streams, which its fallbacks name.
                startPins.grant(pinKey);
            }
            // A standby let through as such: it may ride the shared feed
            // (OwnerFeed::mayJoin, below), as the one who asked.
            if (standby && action == GateAction::Standby) {
                standbyPassedGate = true;
                standbyRequester = call.requester;
            }
            if (!standby) {
                startPassedGate = true;
                startRequester = call.requester;
            }
            // In reach of the next start from here until this one answers.
            const quint64 pendingId = ++gatePendingSeq;
            gatePendingStarts.insert(pendingId, {uuid, reqAppId, device, call.requester,
                                                 QDateTime::currentMSecsSinceEpoch(), reqScreen});
            respond = [respond, pendingId, &gatePendingStarts](HttpResponse r) {
                gatePendingStarts.remove(pendingId);
                respond(std::move(r));
            };
        }
        // Under way for the idle sweep, key or not, until it answers.
        {
            const quint64 inFlightId = ++startsInFlightSeq;
            startsInFlight.insert(inFlightId, {uuid, -1, sanitizeClientUniqueId(reqDevice),
                                               InputActivity::monotonicMs()});
            respond = [respond, inFlightId, &startsInFlight](HttpResponse r) {
                startsInFlight.remove(inFlightId);
                respond(std::move(r));
            };
        }

        // How many devices this host already carries, counted by device rather
        // than by slot: the owner's standby slot is the same viewer as its
        // primary, and a quality switch or a transport fallback must not read
        // as a newcomer. A standby launch is skipped entirely — it belongs to a
        // device that is already counted.
        if (!standby && workerMode) {
            // Counted by device, except where one device may legitimately hold
            // several streams of the same host: there the unit is the STREAM
            // (device + app), or a browser opening tab after tab would never
            // reach the cap and would exhaust the slot pool instead.
            QSet<QString> streamsOnHost;
            auto streamKey = [&](const QString& device, int app, int slot) {
                // A slot still setting up has no device id yet; give it a key of
                // its own so it cannot be waved through.
                const QString dev = device.isEmpty() ? QStringLiteral("#%1").arg(slot) : device;
                return backendConcurrentApps ? QStringLiteral("%1/%2").arg(dev).arg(app) : dev;
            };
            for (int i = 0; i < g_Pool.size(); ++i) {
                if (!g_Pool.live(i) || g_Pool.at(i).hostUuid != uuid) continue;
                streamsOnHost.insert(streamKey(g_Pool.at(i).clientUniqueId, g_Pool.at(i).appId, i));
            }
            streamsOnHost.insert(
                streamKey(reqDevice.isEmpty() ? QStringLiteral("#new") : reqDevice, reqAppId, -1));

            const int cap = concurrentSessionCap(backendType);
            if (streamsOnHost.size() > cap) {
                qWarning() << "[Session] Host" << uuid << "already serves"
                           << (streamsOnHost.size() - 1)
                           << (backendConcurrentApps ? "streams" : "devices") << "— cap for backend"
                           << backendType << "is" << cap;
                respond(HttpResponse::error(
                    503, backendConcurrentApps
                             ? QStringLiteral("This host already runs %1 streams, which is all it "
                                              "is set up to serve at once — stop one first")
                                   .arg(cap)
                             : QStringLiteral("This host already streams to %1 devices, which is "
                                              "all it is set up to serve at once — stop one first")
                                   .arg(cap)));
                return;
            }

            const bool slot0Busy = (g_Pool.live(0) && !g_Pool.at(0).hostUuid.isEmpty() &&
                                    g_Pool.at(0).hostUuid != uuid) ||
                                   slotHeldByAnotherDevice(0) || slotStreamsAnotherApp(0);
            if (slot0Busy) {
                // Already streaming this host from this browser? Reuse that slot
                // rather than opening a second one for the same viewer.
                //
                // "Already streaming" means the same APP too where apps run side
                // by side: a second tab on another display is a new stream, not
                // the same viewer coming back, and reusing the slot would end
                // the first one.
                int mine = g_Pool.indexOfClientUniqueId(body["client_uniqueid"].toString());
                if (mine < 0 || g_Pool.at(mine).hostUuid != uuid) mine = -1;
                if (mine >= 0 && slotStreamsAnotherApp(mine)) mine = -1;
                reqSlot = mine >= 0 ? mine : g_Pool.acquire();
                if (reqSlot < 0) {
                    respond(HttpResponse::error(
                        503, "All stream slots are busy — stop a running session first"));
                    return;
                }
                // Two reasons to be here now, and they read very differently in
                // a log: another host holds slot 0, or the same host is already
                // streaming a different app of its own.
                if (slotStreamsAnotherApp(0))
                    qInfo() << "[Session] Host" << uuid << "already streams app"
                            << g_Pool.at(0).appId << "in slot 0 — app" << reqAppId << "gets slot"
                            << reqSlot;
                else
                    qInfo() << "[Session] Host" << uuid << "differs from slot 0 ("
                            << g_Pool.at(0).hostUuid << ") — using slot" << reqSlot;
            }
        }

        // ── Back after a worker crash ──────────────────────────────────────────
        // The page lost its link, asked why (stream-state below) and heard that
        // the worker crashed: it starts the stream again, naming the one it
        // lost. Checked again here, before the take-over tears anything down,
        // since the answer may have changed meanwhile: the page only ever comes
        // back for its own stream, and a stream started on this host after the
        // crash (another device's) keeps the host.
        const QString reconnectOf = standby ? QString() : body["reconnect_of"].toString();
        if (!reconnectOf.isEmpty()) {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const StreamEnds::Entry lost = g_StreamEnds.find(reconnectOf, now);
            QString refused;
            if (lost.state != StreamEnds::State::Crashed)
                refused = QStringLiteral("that stream did not crash (%1)")
                              .arg(StreamEnds::name(lost.state));
            else if (!StreamEnds::askedByItsPage(lost, uuid, ShareManager::isPlayerSlot(lost.slot),
                                                 HttpServer::streamTokenFromRequest(req),
                                                 req.lanHttp))
                refused = QStringLiteral("that stream was not this page's");
            for (int i = 0; refused.isEmpty() && i < kOwnerSlots; ++i) {
                if (!g_Pool.live(i) || g_Pool.at(i).hostUuid != uuid) continue;
                if (slotHeldByAnotherDevice(i) || slotStreamsAnotherApp(i)) continue;
                // This browser's own: an earlier try of this very restart.
                if (g_Pool.at(i).clientUniqueId == reqDevice) continue;
                const auto* w = g_Pool.workerAs<StreamWorkerHost>(i);
                const StreamEnds::Entry there =
                    g_StreamEnds.find(w ? w->streamId() : QString(), now);
                if (there.state == StreamEnds::State::Live && there.atMs > lost.atMs)
                    refused = QStringLiteral("this host has streamed elsewhere since");
            }
            if (!refused.isEmpty()) {
                qInfo() << "[Session] Reconnect after a worker crash refused:" << refused;
                respond(HttpResponse::json(
                    QJsonObject{{"error", QStringLiteral("reconnect_refused")}}, 409));
                return;
            }
            qInfo() << "[Session] Reconnecting after a worker crash (host" << uuid << ", slot"
                    << lost.slot << ")";
        }

        // Back after a cut.
        // The page lost its link with the stream still live, or dropped a
        // moment ago (StreamEnds::Dropped), and is online again: it takes its
        // own stream back, naming it (rejoin_of). Never on standby, never with
        // reconnect_of, never for a crash; only the page that started it, on
        // a host nobody else started a stream on since, twice in five minutes
        // at most. Every check is made before anything is stopped, and any
        // refusal reads the same to the page. Accepted, the stream it names is
        // stopped (it is taken back once) and the launch goes on as its own
        // device's take-over.
        const QString rejoinOf = body["rejoin_of"].toString();
        if (!rejoinOf.isEmpty()) {
            if (standby || !body["reconnect_of"].toString().isEmpty()) {
                respond(
                    HttpResponse::json(QJsonObject{{"error", QStringLiteral("bad_request")}}, 400));
                return;
            }
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const StreamEnds::Entry lost = g_StreamEnds.find(rejoinOf, now);
            QString refused = StreamEnds::rejoinRefusal(
                lost,
                StreamEnds::askedByItsPage(lost, uuid, ShareManager::isPlayerSlot(lost.slot),
                                           HttpServer::streamTokenFromRequest(req), req.lanHttp));
            for (int i = 0; refused.isEmpty() && i < kOwnerSlots; ++i) {
                if (!g_Pool.live(i) || g_Pool.at(i).hostUuid != uuid) continue;
                if (slotHeldByAnotherDevice(i) || slotStreamsAnotherApp(i)) continue;
                if (g_Pool.at(i).clientUniqueId == reqDevice) continue;
                const auto* w = g_Pool.workerAs<StreamWorkerHost>(i);
                const StreamEnds::Entry there =
                    g_StreamEnds.find(w ? w->streamId() : QString(), now);
                if (there.state == StreamEnds::State::Live && there.atMs > lost.atMs)
                    refused = QStringLiteral("this host has streamed elsewhere since");
            }
            if (!refused.isEmpty()) {
                qInfo() << "[Session] Rejoin after a cut refused:" << refused;
                respond(HttpResponse::json(QJsonObject{{"error", QStringLiteral("rejoin_refused")}},
                                           409));
                return;
            }
            if (!g_RejoinLimit.take(QStringLiteral("owner:") + reqDevice, now)) {
                qInfo() << "[Session] Rejoin after a cut refused: too many";
                respond(HttpResponse::json(
                    QJsonObject{{"error", QStringLiteral("rejoin_too_soon")}}, 429));
                return;
            }
            g_StreamEnds.end(rejoinOf, StreamEnds::State::Stopped, now);
            qInfo() << "[Session] Rejoining after a cut (host" << uuid << ", slot" << lost.slot
                    << ")";
        }
        // Back after a crash that the checks above accepted: a Linux native
        // host encodes this one stream on the CPU, in case the GPU's encoder
        // is what crashed. The next stream tries the GPU again. Never on
        // standby, whose reconnectOf is always empty.
        const bool cpuAfterCrash = !reconnectOf.isEmpty();
        Q_ASSERT(!standby || !cpuAfterCrash);

        // ── Take-over: this backend streams ONE session at a time ──────────────
        // moonlight-common-c is a process-global singleton and the signaling port
        // is fixed, so a second Web stream cannot coexist with an active one.
        // Rather than fail (and freeze the first), the newcomer takes over: notify
        // the live client so it shows a graceful exit, then tear its relay down
        // locally WITHOUT quitting Sunshine — the /launch→/resume below reclaims
        // the same session (Sunshine reassigns the RTSP stream on /resume). No
        // /cancel is sent. The relay's sessionEnded is disconnected first so the
        // auto-quit lambda never fires during the take-over.
        //
        // A CONNECTED relay means another device is live-streaming → real take-over
        // (send the notice). A non-connected relay is a dying same-browser fallback
        // attempt → tear it down silently, no notice (avoids a false exit animation
        // mid transport-fallback).
        //
        // Keyed on the typed relay pointers (reliably valid for the whole stream —
        // g_ActiveSession self-clears once streaming starts). Teardown mirrors the
        // proven /quit path: stop moonlight + relay, deleteLater the relay. Its
        // destroyed() later frees the signaling port + moonlight singleton, which
        // is exactly what the deferred start() below waits on. sessionEnded is
        // severed first so the auto-/cancel lambda never cancels the Sunshine
        // session the newcomer is about to /resume.
        //
        // Worker mode: a fresh (non-standby) launch keeps the same take-over
        // semantics — every slot's child is torn down (no Sunshine /cancel, the
        // newcomer /resumes). A STANDBY launch tears down only its own slot's
        // remnant and leaves the live stream untouched.
        //
        // Player slots (2..5) are never touched here: an owner relaunch — a
        // quality switch, a transport fallback — must leave invited players
        // streaming. Only an explicit Stop ends their session.
        StreamWorkerHost* previousWorker = nullptr;
        if (standby) {
            previousWorker = detachWorkerSlot(reqSlot, false);
        } else {
            for (int i = 0; i < kOwnerSlots; ++i) {
                // Take over only what streams the SAME host. A session on
                // another host is somebody else's — evicting it was the old
                // one-stream-at-a-time rule, not something callers want.
                const QString slotHost = g_Pool.at(i).hostUuid;
                if (g_Pool.live(i) && !slotHost.isEmpty() && slotHost != uuid) continue;
                // Same host, but another device on a multi-user backend: it owns
                // a separate session upstream, so tearing it down would be taking
                // over a stranger's stream rather than reclaiming our own.
                if (slotHeldByAnotherDevice(i)) continue;
                // Same host, same device, but a different app on a backend where
                // apps run side by side — a second display of the native host.
                // Reclaiming it would end a stream the user is still watching in
                // another tab, which is exactly what the take-over must not do.
                if (slotStreamsAnotherApp(i)) continue;
                StreamWorkerHost* w = detachWorkerSlot(i, true);
                // Serialize the new worker behind whichever child still holds
                // the ports for the slot we are about to use.
                if (i == reqSlot) previousWorker = w;
            }
            // Slot claimed above kOwnerSlots (a second host): only its own
            // remnant is in the way.
            if (reqSlot >= kOwnerSlots) previousWorker = detachWorkerSlot(reqSlot, true);
        }
        if (!standby && g_ActiveRelay) {
            DataChannelRelay* old = g_ActiveRelay;
            g_ActiveRelay = nullptr;
            qInfo() << "[Session] Take-over: tearing down active DataChannelRelay" << old;
            if (old->isConnected()) old->notifyClientTakenOver();
            QObject::disconnect(old, &DataChannelRelay::sessionEnded, nullptr, nullptr);
            if (old->mediaEngine()) old->mediaEngine()->stopConnection();
            old->stop();
            old->deleteLater();
        }
        if (!standby && g_ActiveMediaTrackRelay) {
            MediaTrackRelay* old = g_ActiveMediaTrackRelay;
            g_ActiveMediaTrackRelay = nullptr;
            qInfo() << "[Session] Take-over: tearing down active MediaTrackRelay" << old;
            if (old->isConnected()) old->notifyClientTakenOver();
            QObject::disconnect(old, &MediaTrackRelay::sessionEnded, nullptr, nullptr);
            if (old->mediaEngine()) old->mediaEngine()->stopConnection();
            old->stop();
            old->deleteLater();
        }
        if (!standby && g_ActiveStreamRelay) {
            StreamRelay* old = g_ActiveStreamRelay;
            g_ActiveStreamRelay = nullptr;
            qInfo() << "[Session] Take-over: tearing down active StreamRelay" << old;
            if (old->isClientConnected()) old->notifyClientTakenOver();
            QObject::disconnect(old, &StreamRelay::sessionEnded, nullptr, nullptr);
            if (old->mediaEngine()) old->mediaEngine()->stopConnection();
            old->stop();
            old->deleteLater();
        }
        if (!standby) {
            g_ActiveSession = nullptr;
            g_ActiveClientUniqueId.clear();
            g_ActiveSessionToken.clear();
            g_ActiveHostUuid.clear();
        }

        int appId = reqAppId;
        if (appId <= 0) {
            respond(HttpResponse::error(400, "Missing or invalid appId"));
            return;
        }

        // Identify the authenticated session behind this stream. Remote clients
        // send the mw_session cookie; empty for localhost (no session row to flag).
        // A TV on plain HTTP: its own key, never a mw_session (HttpServer kept
        // nothing else on its request).
        const QString sessionToken = HttpServer::streamTokenFromRequest(req);
        // And who that is, for the slot to keep: this machine, that session, or
        // Unknown — never "this machine" read off an empty token.
        const StreamOwner streamOwner = StreamOwner::of(req.isThisMachine, sessionToken);
        // The same for its stream's role, nullopt when nobody can tell.
        const std::optional<StreamDesk::Entry> starter = starterOf(req, streamOwner);
        // Where each device has its own session upstream, no stream is shared:
        // none has a PIN, nor a role.
        StreamDesk* const desk = backendIsMultiUser ? nullptr : streamDesk.get();

        // ── Per-request streaming settings ─────────────────────────────────────
        // The browser sends its per-browser preferences (from localStorage)
        // alongside the launch request. These override AppSettings defaults
        // for this session only.
        VideoCodec reqCodec = appSettings.videoCodec();
        if (body.contains("video_codec"))
            reqCodec = AppSettings::videoCodecFromString(body["video_codec"].toString());

        bool reqGamingMode =
            body.contains("gaming_mode") ? body["gaming_mode"].toBool() : appSettings.gamingMode();

        int reqBitrate = body.contains("stream_bitrate") && body["stream_bitrate"].toInt() > 0
                             ? body["stream_bitrate"].toInt()
                             : appSettings.streamBitrate();

        // Height 0 is "the display's own size", which only the native host can
        // answer (SessionConfig::height); asked of any other host it is the
        // default, since GameStream needs a size on the wire. The browser's
        // "Same as the remote PC" sends it only to a native host anyway.
        int reqHeight = body.contains("stream_height") && body["stream_height"].toInt() > 0
                            ? body["stream_height"].toInt()
                        : body["stream_height"].isDouble() && body["stream_height"].toInt() == 0 &&
                                backendType == QStringLiteral("native")
                            ? 0
                            : appSettings.streamHeight();

        // Aspect ratio → explicit width. Fix the height, derive the width from
        // the host's actual screen format so a non-16:9 host streams without the
        // black bars Sunshine would otherwise encode into the picture.
        //
        // The browser always sends a concrete "W:H" here: its Settings override,
        // or the ratio its AspectProbe measured from those very bars at stream
        // start (see frontend/js/stream/AspectProbe.js). Sunshine's serverinfo
        // carries no DisplayMode at all, so the "auto" branch below is only a
        // last-resort net for a backend that does report one — on Sunshine it
        // falls through to 16:9.
        QString reqAspect =
            body.contains("stream_aspect") && !body["stream_aspect"].toString().isEmpty()
                ? body["stream_aspect"].toString()
                : appSettings.streamAspect();
        double aspect = 16.0 / 9.0;
        if (reqAspect.contains(':')) {
            const QStringList parts = reqAspect.split(':');
            int w = parts.value(0).toInt(), h = parts.value(1).toInt();
            if (w > 0 && h > 0) aspect = static_cast<double>(w) / h;
        } else if (!host->displayModes.isEmpty()) {
            // "auto": displayModes are sorted largest-first → native host format.
            const NvDisplayMode& top = host->displayModes.first();
            if (top.width > 0 && top.height > 0)
                aspect = static_cast<double>(top.width) / top.height;
        }
        // Even width (encoders require it), 0 height stays native (width 0).
        int reqWidth = (reqHeight > 0) ? (static_cast<int>(reqHeight * aspect + 0.5) & ~1) : 0;
        // How a native host reads that size: a box to fit (the display's shape
        // inside it) rather than a height to keep, and — for a client asking
        // for its own screen's size — the one case it may upscale. The
        // browser's "Same as your device" and "Custom" resolutions; absent
        // (an older frontend, a fixed rung) → today's reading. Every other
        // host gets the explicit width and height above regardless.
        bool reqFitBox = body["stream_fit_box"].toBool(false);
        const bool reqAllowUpscale = reqFitBox && body["stream_allow_upscale"].toBool(false);
        // "Match my screen": the native host puts its display in that very
        // mode for the session, when its driver lists one.
        const bool reqMatchDisplay = reqFitBox && body["stream_match_display"].toBool(false);
        // …and the box it fits instead (Auto's) when it cannot. Bounded like a
        // custom size; 0 = fit the request itself.
        const auto boxSide = [&body](const char* key) {
            const int v = body[QLatin1String(key)].toInt(0);
            return v >= AppSettings::kCustomSizeMin && v <= AppSettings::kCustomSizeMax ? v & ~1
                                                                                        : 0;
        };
        int reqFallbackW = reqMatchDisplay ? boxSide("stream_fallback_width") : 0;
        int reqFallbackH = reqMatchDisplay ? boxSide("stream_fallback_height") : 0;

        // The administrator's ceilings (server.json max_allowed_*, issue
        // #53), on every host, the native one and its virtual display
        // included. The browser holds itself to them already; this is what
        // makes them hold for an older page, or one that ignores them.
        const AppSettings::StreamLimits limits = appSettings.streamLimits();
        // What the size cost in pixels, for an automatic bitrate (below).
        const qint64 pixelsAsked = qint64(reqWidth) * reqHeight;
        qint64 pixelsLimited = pixelsAsked;
        {
            const AppSettings::LimitedSize limited = AppSettings::limitStreamSize(
                limits, reqWidth, reqHeight, reqFitBox, reqMatchDisplay,
                backendType == QStringLiteral("native"), reqFallbackW, reqFallbackH);
            if (limited.changed) {
                qInfo().noquote() << "[Session] Resolution limit"
                                  << AppSettings::streamResolutionText(limits.width, limits.height)
                                  << ":" << reqWidth << "x" << reqHeight
                                  << (reqFitBox ? "(box)" : "") << "→" << limited.width << "x"
                                  << limited.height << (limited.fitBox ? "(box)" : "");
                reqWidth = limited.width;
                reqHeight = limited.height;
                reqFitBox = limited.fitBox;
                reqFallbackW = limited.fallbackWidth;
                reqFallbackH = limited.fallbackHeight;
                pixelsLimited = qint64(reqWidth) * reqHeight;
            }
        }
        // The Performance and Balanced presets' floor: the fewest lines the
        // native host may stream, at its display's shape (see
        // mw::native::SessionConfig::minFrameHeight). With a plain box only,
        // and under the administrator's height ceiling. A width ceiling turns
        // it off: raised at a shape this server does not know, the frame
        // could come out wider than the ceiling.
        int reqMinFrameH = reqFitBox && !reqMatchDisplay ? boxSide("stream_min_height") : 0;
        if (limits.height > 0) reqMinFrameH = qMin(reqMinFrameH, limits.height & ~1);
        if (limits.width > 0) reqMinFrameH = 0;
        qInfo() << "[Session] Aspect" << reqAspect << "→" << reqWidth << "x" << reqHeight
                << (reqMatchDisplay ? "(box, the display's mode)"
                    : reqFitBox     ? (reqAllowUpscale ? "(box, may upscale)" : "(box)")
                                    : "");
        if (reqMinFrameH > 0)
            qInfo() << "[Session] Floor:" << reqMinFrameH << "lines at the display's shape";
        // Players joining this host's share inherit it (see g_HostAspect).
        if (reqAspect.contains(':')) g_HostAspect[host->uuid] = reqAspect;

        // The client's own screen, in whole frames per second: 59 940 mHz is
        // 60, 164 800 is 165 (the browser measures it unrounded — see
        // frontend/js/util/RefreshRate.js). 0 when it did not measure.
        const auto clientFps = [](int milliHz) {
            if (milliHz <= 0) return 0;
            const int hz = (milliHz + 500) / 1000;
            return hz < 24 ? 24 : hz > 240 ? 240 : hz;
        };
        const int reqClientFps = clientFps(body["client_refresh_mhz"].toInt(0));

        // Frame rate. 0 — "Auto", the default — is the client's own screen
        // rate: one frame per refresh of the screen the stream lands on, no
        // more (wasted) and no less (judder). A client that measured nothing,
        // or an older one that sends no rate at all, streams at 60.
        int reqFps =
            body.contains("stream_fps") ? body["stream_fps"].toInt() : appSettings.streamFps();
        if (reqFps <= 0) reqFps = reqClientFps > 0 ? reqClientFps : 60;

        // The ceiling the browser states when the rate above is ITS choice and
        // not the viewer's ("Auto", and anything the pixel budget cut down —
        // see frontend/js/util/StreamResolution.js). The native host may not
        // align past it, which it otherwise would: a vsync client is served
        // the nearest divisor of its own refresh within a fifth of the rate,
        // and a 144 Hz panel would answer an Auto 120 with 144. Absent — an
        // older frontend, a rate the viewer named — means no ceiling, and the
        // alignment keeps the freedom it was designed with.
        int reqFpsCeiling = qMax(0, body["stream_fps_max"].toInt(0));

        // The administrator's frame rate: the stream's, and the ceiling the
        // native host's alignment may not cross either.
        const int fpsAsked = reqFps;
        if (limits.fps > 0) {
            if (reqFps > limits.fps) {
                qInfo() << "[Session] Frame rate limit" << limits.fps << ":" << reqFps << "→"
                        << limits.fps << "fps";
                reqFps = limits.fps;
            }
            reqFpsCeiling = reqFpsCeiling > 0 ? qMin(reqFpsCeiling, limits.fps) : limits.fps;
        }

        // A page that did not hold itself to the ceilings sized its automatic
        // bitrate for the rate and the pixels asked — linear in both before
        // v0.4.2 — so what a ceiling took of them comes off it too, or the
        // frames would get the bits of a stream twice as fast. Today's page
        // applies the ceilings before its estimate (util/StreamLimits.js,
        // then util/AutoBitrate.js), and nothing is taken here. A bitrate the
        // viewer set is theirs, under the administrator's own ceiling like
        // everything else.
        const bool reqBitrateAuto = body.contains("stream_bitrate_auto")
                                        ? body["stream_bitrate_auto"].toBool(true)
                                        : appSettings.streamBitrateAuto();
        if (reqBitrateAuto && !body["power_save"].toBool(false)) {
            double ratio = 1.0;
            if (reqFps < fpsAsked) ratio *= double(reqFps) / fpsAsked;
            if (pixelsAsked > 0 && pixelsLimited > 0 && pixelsLimited < pixelsAsked)
                ratio *= double(pixelsLimited) / pixelsAsked;
            if (ratio < 1.0) {
                const int scaled = qMax(1000, static_cast<int>(reqBitrate * ratio));
                qInfo() << "[Session] Automatic bitrate follows the limits:" << reqBitrate << "→"
                        << scaled << "kbps";
                reqBitrate = scaled;
            }
        }
        if (limits.bitrateMbps > 0 && reqBitrate > limits.bitrateMbps * 1000) {
            qInfo() << "[Session] Bitrate limit" << limits.bitrateMbps << "Mbps:" << reqBitrate
                    << "→" << limits.bitrateMbps * 1000 << "kbps";
            reqBitrate = limits.bitrateMbps * 1000;
        }

        bool reqYuv444 = body.contains("chroma_444_enabled") ? body["chroma_444_enabled"].toBool()
                                                             : appSettings.chroma444Enabled();

        bool reqHdr =
            body.contains("hdr_enabled") ? body["hdr_enabled"].toBool() : appSettings.hdrEnabled();

        // Mobile clients request lower-bandwidth audio (10ms Opus frames).
        bool reqLowAudio = body.contains("low_audio") && body["low_audio"].toBool();

        // The viewer's microphone, opt-in per device (Settings). Whether it is
        // granted is the session's call (StreamSession::setMicRequested).
        const bool reqMic = body["mic_enabled"].toBool(false);

        // Mute host PC speakers while streaming (localAudioPlayMode). Default true.
        bool reqMuteHost = body.contains("mute_host_audio") ? body["mute_host_audio"].toBool()
                                                            : appSettings.muteHostAudio();

        // Which sound the stream carries: the browser's choice, else the host's
        // default.
        const QString reqAudioSource =
            streamableAudioSource(body.contains("audio_source") ? body["audio_source"].toString()
                                                                : appSettings.audioSource());

        // Video enhancement (WebGPU): the browser renders via canvas, so when it
        // is on the transport negotiation must avoid webrtc-media (<video>).
        bool reqVideoEnhancement = body.contains("video_enhancement")
                                       ? (body["video_enhancement"].toString() == "on")
                                       : (appSettings.videoEnhancement() == "on");

        // Per-browser Sunshine unique ID (from the browser's localStorage).
        // Sanitized to hex (max 32 chars) before it reaches the launch URL.
        // Empty → StreamSession falls back to the shared Moonlight unique ID.
        const QString reqClientUniqueId =
            sanitizeClientUniqueId(body["client_uniqueid"].toString());

        // This browser is back for the session its last worker left behind.
        if (!reqClientUniqueId.isEmpty() && dropPendingHostCancel(reqClientUniqueId, host->uuid))
            qInfo() << "[Session] Relaunch within the grace window — keeping the host session "
                       "(no /cancel)";

        qInfo() << "[Session] Per-request streaming settings:"
                << "codec=" << AppSettings::videoCodecToString(reqCodec)
                << "gaming=" << reqGamingMode << "bitrate=" << reqBitrate << "height=" << reqHeight
                << "fps=" << reqFps << "yuv444=" << reqYuv444 << "hdr=" << reqHdr
                << "videoEnhancement=" << reqVideoEnhancement << "mic=" << reqMic;

        // Determine signaling host from the browser's Host header.
        // Works for both LAN (localhost:443) and remote access via moonlightweb.top.
        QString serverHost = req.headers.value("host");
        int colon = serverHost.indexOf(':');
        if (colon >= 0) serverHost = serverHost.left(colon);

        // Is the streaming client inside a network we control? True for
        // loopback / RFC1918, which also covers a LAN client reaching us
        // through the public URL: the router source-NATs the hairpinned
        // connection to a private gateway IP (e.g. 10.0.0.254). Also true
        // for the tunnel range — a mesh VPN peer is inside our own network, and
        // suppressing its host candidate is what silently forced the media back
        // out to the public IP. When true, the relay may advertise its private
        // host ICE candidate so a local client can connect directly (routers
        // rarely hairpin UDP); never for a public peer, so the LAN IP is not
        // leaked.
        // Classify the browser's own address once, here, where we still have it.
        // The stream worker cannot redo this: its signaling WebSocket arrives
        // through the local HTTP proxy, so every client looks like loopback to
        // it — which is what silently denied internet sessions their STUN
        // server. Hand the verdict down instead of a derived bool, so the two
        // questions it answers (need STUN? may we show the LAN candidate?)
        // cannot drift apart again. A reverse proxy is seen through here too
        // (streamClientKind).
        const NetClassify::Kind clientKind = streamClientKind(req);
        const bool clientSameNetwork =
            streamClientSameNetwork(req, clientKind, {routerPorts.publicIp()});
        // Its line in the connection history, once its picture starts.
        ConnectionHistory::Entry historyLine;
        historyLine.address = AuthManager::cleanClientAddress(req.clientAddress);
        historyLine.internet = streamFromInternet(req, clientKind);

        // ── Session census ─────────────────────────────────────────────────────
        // The shape of this session, for the aggregate counts (SessionMetrics.h:
        // no host, no account, no application, and nothing at all unless the
        // instance allows it). Codec and transport are only known once the host
        // has answered, so the handlers below finish filling this in; the start
        // timestamp stays 0 until a session is actually counted, which is what
        // keeps the end report paired with a start.
        auto sessionFacts = std::make_shared<SessionMetrics::Facts>();
        sessionFacts->height = reqHeight;
        sessionFacts->fps = reqFps;
        sessionFacts->bitrateKbps = reqBitrate;
        sessionFacts->hdr = reqHdr;
        sessionFacts->yuv444 = reqYuv444;
        sessionFacts->backend = backendType.isEmpty() ? QStringLiteral("gamestream") : backendType;
        sessionFacts->net = QString::fromLatin1(NetClassify::toString(clientKind));
        sessionFacts->client = SessionMetrics::clientClass(req.headers.value("user-agent"));
        sessionFacts->kind = QStringLiteral("owner");
        auto sessionStartedAt = std::make_shared<qint64>(0);

        // ================================================================
        // Resolve transport mode (from AppSettings).
        //
        // transport_mode values:
        //   "auto"                 → automatic fallback chain (see below)
        //   "all"                  → same chain as "auto"; only makes the admin
        //                            selector offer "wss" as well
        //   "webrtc-media-udp"     → MediaTrack + UDP only
        //   "webrtc-dc-udp"       → DataChannel + UDP only
        //   "webrtc-media-tcp"    → MediaTrack + UDP+TCP
        //   "webrtc-dc-tcp"       → DataChannel + UDP+TCP
        //   "wss"                 → StreamRelay (WebSocket, always works)
        // ================================================================
        QString transportMode = appSettings.transportMode();
        if (transportMode.isEmpty()) transportMode = "auto";

        // A per-request transport_mode (sent by the browser) overrides the admin
        // setting. The browser does NOT normally send it; it only sends
        // transport_index to walk the fallback chain on relaunch.
        if (body.contains("transport_mode") && !body["transport_mode"].toString().isEmpty())
            transportMode = body["transport_mode"].toString();
        if (transportMode == QStringLiteral("all")) transportMode = QStringLiteral("auto");

        // Index into the fallback chain that this attempt targets (the browser
        // increments it and relaunches when a transport fails to connect).
        int reqTransportIndex =
            body.contains("transport_index") ? body["transport_index"].toInt(0) : 0;

        // ── Auto-mode: priority-ordered transport list from header ─────
        // hostSupportsCodec / filterTransportsByCodec are file-level helpers so
        // a player's join builds its chain with the very same rules.

        // ── Build the ordered transport fallback chain ─────────────────────────
        // The chain is the single source of truth, computed once and echoed back
        // to the browser. The browser drives the fallback by relaunching with the
        // next index when a transport fails to establish a connection.
        //
        //   - "auto"      → the priority-ordered list (enhancement-aware, codec-
        //                   filtered).
        //   - explicit X  → X first; if X is a "-udp" mode, its "-tcp" sibling is
        //                   promoted to second (prefer the same transport family
        //                   before switching), then the rest of the auto order.
        QStringList autoOrder = filterTransportsByCodec(
            TransportPriorities::orderedTransports(reqVideoEnhancement), reqCodec, host);

        QStringList transportChain;
        if (transportMode == "auto") {
            transportChain = autoOrder;
        } else {
            transportChain.append(transportMode); // forced mode first
            // Keep the same transport family on first fallback: a forced "-udp"
            // mode prefers its "-tcp" sibling second (e.g. webrtc-media-udp →
            // webrtc-media-tcp) before falling through to other transports.
            QString sibling;
            if (transportMode.endsWith(QStringLiteral("-udp")))
                sibling = transportMode.left(transportMode.length() - 4) + QStringLiteral("-tcp");
            if (!sibling.isEmpty() && autoOrder.contains(sibling)) transportChain.append(sibling);
            for (const QString& m : autoOrder)
                if (m != transportMode && m != sibling) transportChain.append(m);
        }
        // The legacy WebSocket relay carries video over the same TLS connection
        // that serves the page. A browser reached through the rendezvous has no
        // such connection — that is the point of the architecture — so the mode
        // comes out of the chain entirely, including when it was asked for by
        // name: leaving it in would cost the user a relaunch to discover that a
        // transport requiring an open port cannot work without one. Blocked UDP
        // is covered here by ICE-TCP instead.
        // Asked for by name and taken away: the session that runs is NOT the one
        // the user selected. Silence here reads as "wss works, and it is slow" —
        // 2026-08-30, a whole transport comparison was charged to wss when every
        // run had actually been DataChannel/UDP. Name it, in the log and to the
        // browser.
        QString transportDropped;
        if (req.viaTunnel && transportChain.contains(QStringLiteral("wss"))) {
            transportChain.removeAll(QStringLiteral("wss"));
            if (transportMode == QStringLiteral("wss")) {
                transportDropped = QStringLiteral("wss");
                qInfo() << "[Session] wss was requested but cannot run through the rendezvous"
                        << "(it needs the TLS connection that serves the page) — falling back to"
                        << transportChain;
            }
        }
        dropUdpRungsWhenBlocked(transportChain, body, clientKind, req.viaTunnel);
        const bool wants443 = streamWants443(body, clientKind, req.viaTunnel);
        // A TV on plain HTTP (issue #42): its page has no WebCodecs, so the
        // picture goes to a <video> element, and its input travels on that
        // stream's data channel. Never the WebSocket relay, which would carry
        // input on another socket, and never a DataChannel video it cannot
        // decode.
        if (req.lanHttp)
            transportChain.removeIf(
                [](const QString& m) { return !m.startsWith(QLatin1String("webrtc-media-")); });

        qInfo() << "[Session] Transport chain:" << transportChain
                << "requested index=" << reqTransportIndex;

        if (transportChain.isEmpty() || reqTransportIndex < 0 ||
            reqTransportIndex >= transportChain.size()) {
            qWarning() << "[Session] Transport index out of range — chain exhausted";
            respond(HttpResponse::error(502, "All transport modes failed"));
            return;
        }

        // Resolve the mode for this attempt → internal transport + ICE config.
        QString chainMode = transportChain[reqTransportIndex];
        bool enableIceTcp = chainMode.endsWith(QStringLiteral("-tcp"));
        QString internalTransport;
        if (chainMode.startsWith(QStringLiteral("webrtc-media")))
            internalTransport = QStringLiteral("webrtc-media");
        else if (chainMode.startsWith(QStringLiteral("webrtc-dc")))
            internalTransport = QStringLiteral("webrtc");
        else
            internalTransport = QStringLiteral("wss");
        qInfo() << "[Session] Attempt" << (reqTransportIndex + 1) << "/" << transportChain.size()
                << ":" << chainMode << "internal=" << internalTransport
                << "iceTcp=" << enableIceTcp;
        // The rungs the page says it tried before this one: only names of this
        // chain and their whole seconds are kept (StreamPath.h); a malformed
        // field is not heard, and never fails the start.
        {
            const QList<streampath::Failed> failed =
                streampath::readFailed(body.value(QStringLiteral("failed_rungs")), transportChain);
            sessionFacts->failed = static_cast<int>(failed.size());
            if (!failed.isEmpty())
                qInfo().noquote() << "[Session] Rungs that failed before this one:"
                                  << streampath::describe(failed);
        }
        sessionFacts->via = streampath::viaOfMode(chainMode);

        // The browser's codec (Settings → Video codec, « PyroWave (Wired LAN
        // only) »): asked as ultra_codec by a page that decodes it, for a native
        // Windows host that codes it (NativeHostBackend::pyrowaveSupported, on
        // its card), when the frames reach the page (the DataChannel's
        // transport, not the <video> of webrtc-media). Anything else streams
        // as if it had not been asked: the codec the page sent beside it. Its
        // frames ride the audio road (ultra-lan-poc.md §6.41), and it codes
        // 8-bit SDR only: no HDR asked. A bench's own native_tuning and
        // rtp_video still come after.
        const bool nativePyrowave = backendType == QStringLiteral("native") &&
                                    body["ultra_codec"].toString() == QLatin1String("pyrowave") &&
                                    internalTransport == QLatin1String("webrtc") &&
                                    NativeHostBackend::pyrowaveSupported();
        QString nativeTuningSpec = appSettings.nativeTuning();
        QString rtpVideoSpec = appSettings.rtpVideo();
        if (nativePyrowave) {
            reqHdr = false;
            nativeTuningSpec = QStringLiteral("pipeline=d3d12,enc12=pyrowave") +
                               (nativeTuningSpec.isEmpty() ? QString() : "," + nativeTuningSpec);
            if (rtpVideoSpec.isEmpty()) rtpVideoSpec = QStringLiteral("native:h264+hevc+av1+aroad");
            qInfo() << "[Session] PyroWave (the browser's codec, wired LAN): D3D12, audio road";
        }

        // ── The GPU this viewer chose on the card (EncodeGpuAsk) ───────────────
        // To encode a physical display, or to draw our virtual display: one the
        // server's own probe offers, for a start that runs a new encoder on
        // that screen (another stream's encoder is never moved; this owner's
        // quality switch keeps its pick). Kept by the browser alone: never
        // written here, never logged.
        QJsonObject askedEncodeGpu;
        QString askedVirtualGpu;
        if (host->backendType == NativeHostBackend::typeName()) {
            const QJsonValue asked = body.value(QStringLiteral("encodeGpu"));
            const bool virtualCard = NativeHostBackend::usesVirtualDisplay(appId);
            const bool physicalCard = !virtualCard && NativeHostBackend::isDisplayCard(appId) &&
                                      NativeHostBackend::encodeGpuChoiceOffered();
            if (EncodeGpuAsk::isAsked(asked) && (virtualCard || physicalCard)) {
                if (!EncodeGpuAsk::mayAsk(g_Pool, reqSlot, host->uuid, appId,
                                          captureKeyFor(host->backendType, appId), standby,
                                          streamOwner)) {
                    qInfo() << "[Session] a GPU asked on a screen that streams already: "
                               "its encoder keeps its GPU";
                } else if (virtualCard) {
                    const std::optional<QJsonArray> names =
                        NativeHostBackend::virtualDisplayGpuOptions();
                    askedVirtualGpu =
                        names ? EncodeGpuAsk::virtualDisplay(asked, *names) : QString();
                    if (askedVirtualGpu.isEmpty())
                        qInfo() << "[Session] a GPU asked that this PC does not offer: Auto";
                } else {
                    QString why;
                    const std::optional<QJsonArray> options =
                        NativeHostBackend::encodeGpuOptionsFor(
                            NativeHostBackend::displayKeyForApp(appId, &why));
                    askedEncodeGpu =
                        options ? EncodeGpuAsk::physical(asked, *options) : QJsonObject{};
                    if (askedEncodeGpu.isEmpty())
                        qInfo() << "[Session] a GPU asked that this PC does not offer: Auto";
                }
            }
        }

        // ── Helper: attach lifecycle relay tracking for a new session ───────────
        // Adds the standard relay-created and session-ended connections that
        // maintain the global relay pointers (g_ActiveRelay, etc.) and send a
        // best-effort HTTPS quit to Sunshine when a session ends unexpectedly.
        auto attachRelayTracking = [&](StreamSession* s) {
            // Per-browser uniqueid so an unexpected-end auto-quit cancels only THIS
            // browser's Sunshine session (keyed like /launch), never a co-located
            // iOS/Qt client's session. Empty → shared id (legacy fallback).
            const QString& quitUid = reqClientUniqueId;

            // WSS mode: StreamRelay tracking
            QObject::connect(
                s, &StreamSession::streamRelayCreated,
                [&g_ActiveStreamRelay, &g_ActiveRelayRoot, &g_ActiveClientUniqueId,
                 &g_ActiveSessionToken, &g_ActiveHostUuid, &computerManager, &authManager,
                 sessionToken, host, quitUid](StreamRelay* r) {
                    qInfo() << "[main] streamRelayCreated, relay=" << r;
                    g_ActiveStreamRelay = r;
                    g_ActiveRelayRoot = r;
                    g_ActiveClientUniqueId = quitUid;
                    g_ActiveSessionToken = sessionToken;
                    g_ActiveHostUuid = host->uuid;
                    authManager.setSessionStreaming(sessionToken, true);

                    // Context = qApp so the lambda runs on the main thread: the relay
                    // emits sessionEnded from its dedicated thread, but quitAppAsync()
                    // touches the shared QNAM that lives on the main thread.
                    QObject::connect(
                        r, &StreamRelay::sessionEnded, qApp,
                        [r, &g_ActiveStreamRelay, &computerManager, &authManager, sessionToken,
                         host, quitUid]() {
                            qInfo() << "[main] StreamRelay sessionEnded";
                            authManager.setSessionStreaming(sessionToken, false);
                            if (host->takesHostCancel()) {
                                auto* identity = IdentityManager::get();
                                auto* quitReply = computerManager.http()->quitAppAsync(
                                    host->activeAddress, host->activeHttpsPort,
                                    identity->getCertificate(), identity->getPrivateKey(),
                                    host->serverCertPem, quitUid);
                                QObject::connect(quitReply, &QNetworkReply::finished, quitReply,
                                                 &QNetworkReply::deleteLater);
                            }
                            // The StreamSession is ephemeral (self-deletes once
                            // streaming starts), so its own sessionEnded->quit()
                            // handler is gone by the time the client disconnects —
                            // this qApp lambda is the only surviving teardown owner.
                            // Stop the shim FIRST (while the relay is alive) so
                            // moonlight stops calling back before destruction (no
                            // UAF), then stop + deleteLater. destroyed() frees the
                            // signaling port and lets a deferred start() proceed.
                            if (r->mediaEngine()) r->mediaEngine()->stopConnection();
                            r->stop();
                            r->deleteLater();
                            if (g_ActiveStreamRelay == r) g_ActiveStreamRelay = nullptr;
                        });
                });

            // WebRTC DataChannel mode: DataChannelRelay tracking
            QObject::connect(
                s, &StreamSession::relayCreated,
                [&g_ActiveRelay, &g_ActiveRelayRoot, &g_ActiveClientUniqueId, &g_ActiveSessionToken,
                 &g_ActiveHostUuid, &computerManager, &authManager, sessionToken, host,
                 quitUid](DataChannelRelay* r) {
                    qInfo() << "[main] relayCreated, relay=" << r;
                    g_ActiveRelay = r;
                    g_ActiveRelayRoot = r;
                    g_ActiveClientUniqueId = quitUid;
                    g_ActiveSessionToken = sessionToken;
                    g_ActiveHostUuid = host->uuid;
                    authManager.setSessionStreaming(sessionToken, true);

                    // Context = qApp: see StreamRelay note above (run on main thread).
                    QObject::connect(
                        r, &DataChannelRelay::sessionEnded, qApp,
                        [r, &g_ActiveRelay, &computerManager, &authManager, sessionToken, host,
                         quitUid]() {
                            qInfo() << "[main] sessionEnded fired, relay=" << r;
                            authManager.setSessionStreaming(sessionToken, false);
                            if (host->takesHostCancel()) {
                                auto* identity = IdentityManager::get();
                                auto* quitReply = computerManager.http()->quitAppAsync(
                                    host->activeAddress, host->activeHttpsPort,
                                    identity->getCertificate(), identity->getPrivateKey(),
                                    host->serverCertPem, quitUid);
                                QObject::connect(quitReply, &QNetworkReply::finished, quitReply,
                                                 &QNetworkReply::deleteLater);
                            }
                            // The StreamSession is ephemeral (self-deletes once
                            // streaming starts), so its own sessionEnded->quit()
                            // handler is gone by the time the client disconnects —
                            // this qApp lambda is the only surviving teardown owner.
                            // Stop the shim FIRST (while the relay is alive) so
                            // moonlight stops calling back before destruction (no
                            // UAF), then stop + deleteLater. destroyed() frees the
                            // signaling port and lets a deferred start() proceed.
                            if (r->mediaEngine()) r->mediaEngine()->stopConnection();
                            r->stop();
                            r->deleteLater();
                            if (g_ActiveRelay == r) {
                                g_ActiveRelay = nullptr;
                            }
                        });
                });

            // WebRTC Media Track mode: MediaTrackRelay tracking
            QObject::connect(
                s, &StreamSession::mediaTrackRelayCreated,
                [&g_ActiveMediaTrackRelay, &g_ActiveRelayRoot, &g_ActiveClientUniqueId,
                 &g_ActiveSessionToken, &g_ActiveHostUuid, &computerManager, &authManager,
                 sessionToken, host, quitUid](MediaTrackRelay* r) {
                    qInfo() << "[main] mediaTrackRelayCreated, relay=" << r;
                    g_ActiveMediaTrackRelay = r;
                    g_ActiveRelayRoot = r;
                    g_ActiveClientUniqueId = quitUid;
                    g_ActiveSessionToken = sessionToken;
                    g_ActiveHostUuid = host->uuid;
                    authManager.setSessionStreaming(sessionToken, true);

                    // Context = qApp: see StreamRelay note above (run on main thread).
                    QObject::connect(
                        r, &MediaTrackRelay::sessionEnded, qApp,
                        [r, &g_ActiveMediaTrackRelay, &computerManager, &authManager, sessionToken,
                         host, quitUid]() {
                            qInfo() << "[main] MediaTrackRelay sessionEnded, relay=" << r;
                            authManager.setSessionStreaming(sessionToken, false);
                            if (host->takesHostCancel()) {
                                auto* identity = IdentityManager::get();
                                auto* quitReply = computerManager.http()->quitAppAsync(
                                    host->activeAddress, host->activeHttpsPort,
                                    identity->getCertificate(), identity->getPrivateKey(),
                                    host->serverCertPem, quitUid);
                                QObject::connect(quitReply, &QNetworkReply::finished, quitReply,
                                                 &QNetworkReply::deleteLater);
                            }
                            // The StreamSession is ephemeral (self-deletes once
                            // streaming starts), so its own sessionEnded->quit()
                            // handler is gone by the time the client disconnects —
                            // this qApp lambda is the only surviving teardown owner.
                            // Stop the shim FIRST (while the relay is alive) so
                            // moonlight stops calling back before destruction (no
                            // UAF), then stop + deleteLater. destroyed() frees the
                            // signaling port and lets a deferred start() proceed.
                            if (r->mediaEngine()) r->mediaEngine()->stopConnection();
                            r->stop();
                            r->deleteLater();
                            if (g_ActiveMediaTrackRelay == r) g_ActiveMediaTrackRelay = nullptr;
                        });
                });
        };

        // ── Helper: create a session with the given transport mode and attach tracking ─
        // transportMode: full mode string ("webrtc-media-udp", "wss", etc.)
        // iceTcp: whether to enable ICE-TCP candidates
        auto createSession = [&](const QString& transportMode, bool iceTcp, ResponseCallback rsp,
                                 VideoCodec codecOverride = VideoCodec::Auto) -> StreamSession* {
            // Map transport mode to internal transport string
            QString internal;
            if (transportMode == "webrtc-media-udp" || transportMode == "webrtc-media-tcp")
                internal = "webrtc-media";
            else if (transportMode == "webrtc-dc-udp" || transportMode == "webrtc-dc-tcp")
                internal = "webrtc";
            else
                internal = transportMode; // "wss"

            auto* s = new StreamSession(
                host, appId, computerManager.http(), std::move(rsp), signalingPort, serverHost,
                (codecOverride != VideoCodec::Auto) ? codecOverride : reqCodec, reqGamingMode,
                internal, stunServer, reqHeight, reqWidth, reqFps, reqBitrate, reqYuv444, reqHdr);
            s->setHttpsPort(server.activeHttpsPort());
            // Set from the request, never guessed: this machine's port means
            // nothing to a browser that reached us through the rendezvous.
            s->setTunnelArrival(req.viaTunnel);
            s->setStreamRelayPort(signalingPort + 1);
            s->setMediaPort(slotMediaPort(0));
            s->setTransportMode(transportMode); // Full mode for response
            s->setEnableIceTcp(iceTcp);
            s->setIceTcpPassive(AppSettings().iceTcpPassive());
            s->setDebugIceDropUdp(AppSettings().debugIceDropUdp());
            s->setLowAudio(reqLowAudio);
            s->setMuteHostAudio(reqMuteHost);
            s->setAudioSource(reqAudioSource);
            s->setMicRequested(reqMic);
            s->setMicAllowed(appSettings.viewerMicAllowed());
            s->setMicDevice(appSettings.micDevice());
            s->setClientUniqueId(reqClientUniqueId);
            // The browser opts in: it decodes through a gap rather than asking
            // for a keyframe, which is what makes intra-refresh worth its cost.
            // Absent means today's behaviour, so an older cached frontend — and
            // every non-native host — is unaffected.
            s->setRideOutLoss(body["ride_out_loss"].toBool(false));
            // The browser's decoder falls silent under reference repairs: one
            // reference and keyframes for it. Absent (every other client, an
            // older frontend) → the engine's own repairs, as before.
            s->setRefInvalidation(body["ref_invalidation"].toBool(true));
            // The browser cuts each decoded frame to the size the host says:
            // an encoder may then pad the frame. Absent (an older frontend) →
            // the picture is kept on the encoder's grid, as before.
            s->setCropsToFrame(body["crops_to_frame"].toBool(false));
            // The browser reads MWSR's zones: the native host's frames carry
            // them. Absent (an older frontend, or one that keeps the law) →
            // none, as before.
            s->setMwsrZones(body["mwsr_map"].toBool(false));
            // The client's screen: its measured refresh and whether it paints
            // on vsync. Absent (an older frontend) → unknown, no alignment.
            // And whether its tearing is real (Chromium on Windows): absent →
            // no, and no admission window after a press.
            s->setClientPresentation(body["client_refresh_mhz"].toInt(0),
                                     body["client_vsync"].toBool(false),
                                     body["client_tearing_real"].toBool(false));
            // A rate chosen FOR the viewer states the ceiling it was chosen
            // against; one the viewer named states none.
            s->setMaxFps(reqFpsCeiling);
            // And the administrator's, which the native session holds to
            // mid-stream too (cadence steps, the bitrate following the frame).
            s->setStreamLimits(limits.fps, limits.bitrateMbps * 1000);
            // The viewer's aspect is "Auto": a native stream follows the
            // display's shape when it changes. Absent → the size is kept.
            s->setFollowDisplayShape(body["follow_display_shape"].toBool(false));
            // The viewer's codec is "Auto", whatever codec the browser named.
            s->setCodecAuto(body["codec_auto"].toBool(false));
            // The viewer's bitrate is "Auto": it follows a frame streamed
            // smaller than asked. One set by hand stays the one set.
            s->setBitrateFollowsFrame(reqBitrateAuto);
            s->setFrameFit(reqFitBox, reqAllowUpscale, reqMatchDisplay, reqFallbackW, reqFallbackH,
                           reqMinFrameH);
            s->setClientKind(clientKind);
            s->setClientSameNetwork(clientSameNetwork);
            // See the worker path: the administrator-window gate.
            s->setViewerAdmin(req.isLocal);
            // The desktop portal consent this installation already holds, and
            // where a fresh one goes. In-process, so the settings file is right
            // here; the worker path does the same trip through a JSON event.
            // The virtual display card holds a consent of its own (Linux).
            const bool portalVirtual = host->backendType == NativeHostBackend::typeName() &&
                                       NativeHostBackend::usesVirtualDisplay(appId);
            s->setPortalRestoreToken(appSettings.portalRestoreToken(portalVirtual));
            // The owner's virtual display is the desktop's primary while it
            // streams, as the server makes it on Windows and macOS.
            s->setVirtualPrimary(portalVirtual);
            // One of the owner's apps in gamescope (Linux): what it runs.
            {
                QString gsName, gsCommand;
                if (host->backendType == NativeHostBackend::typeName() &&
                    NativeHostBackend::gamescopeAppFor(appId, &gsName, &gsCommand))
                    s->setGamescopeApp(gsName, gsCommand);
            }
            // The admin's picture chain for a native Windows session.
            s->setNativeVideoPipeline(appSettings.nativeVideoPipeline());
            s->setCpuAfterCrash(cpuAfterCrash);
            // The GPU this viewer chose on the display's card, as the worker path.
            if (!askedEncodeGpu.isEmpty())
                s->setEncodeGpu(askedEncodeGpu.value("name").toString(),
                                askedEncodeGpu.value("number").toInt(1));
            // The bench's knobs, when someone added them to the settings file.
            s->setNativeTuning(nativeTuningSpec);
            s->setRtpVideo(rtpVideoSpec);
            QObject::connect(s, &StreamSession::portalGrantReceived, qApp,
                             [&appSettings, portalVirtual](const QString& token) {
                                 appSettings.setPortalRestoreToken(token, portalVirtual);
                                 qInfo() << "[Session] Desktop portal consent stored — this "
                                            "machine will not ask again";
                             });
            // Which provider drives this host: plain GameStream unless it was
            // registered as a Wolf or MultiSeat backend.
            s->setBackend(std::shared_ptr<IStreamBackend>(
                computerManager.backendForHost(host->uuid).release()));
            attachRelayTracking(s);
            // Track the active session so a later take-over can quit() it (stops
            // the SignalingServer first → frees the fixed port). QPointer auto-
            // nulls when the session self-destructs on normal end.
            g_ActiveSession = s;
            return s;
        };

        // ═════════════════════════════════════════════════════════════════════
        // Worker mode: hand the whole session (Sunshine launch + relay graph +
        // moonlight-common-c) to a --stream-worker child process bound to the
        // requested slot. Falls back to the in-process path when the child
        // cannot be spawned (never for a standby attempt — that one simply
        // reports dual_unavailable and the frontend keeps the legacy relaunch).
        // ═════════════════════════════════════════════════════════════════════
        if (workerMode) {
            VideoCodec effectiveCodec = reqCodec;
            bool codecOverridden = false;
            VideoCodec originalCodec = VideoCodec::Auto;
            if (internalTransport == "webrtc-media" &&
                (effectiveCodec == VideoCodec::HEVC || effectiveCodec == VideoCodec::AV1)) {
                qInfo() << "[Session] MediaTrack attempt but codec is"
                        << AppSettings::videoCodecToString(effectiveCodec)
                        << "- forcing H.264 (MediaTrack only supports H.264)";
                originalCodec = effectiveCodec;
                effectiveCodec = VideoCodec::H264;
                codecOverridden = true;
            }

            QJsonObject cfg;
            cfg["hostAddress"] = host->activeAddress.address();
            cfg["hostPort"] = static_cast<int>(host->activeAddress.port());
            cfg["hostHttpsPort"] = static_cast<int>(host->activeHttpsPort);
            cfg["hostName"] = host->name;
            cfg["hostUuid"] = host->uuid;
            cfg["appVersion"] = host->appVersion;
            cfg["gfeVersion"] = host->gfeVersion;
            cfg["serverCodecModeSupport"] = host->serverCodecModeSupport;
            // Which OS the host runs, decided here because only this process
            // holds what it is decided from (probe results, our own address
            // list). The worker needs it before the first scroll event and has
            // no way to work it out for itself. "unknown" is a valid answer.
            cfg["hostOs"] = HostOsProbe::toString(host->hostOs());
            // Which provider the worker should launch through. Empty means a
            // plain GameStream host, which is what the worker defaults to.
            cfg["backendType"] = host->backendType;
            cfg["backendApiUrl"] = host->backendApiUrl;
            cfg["backendApiToken"] = host->backendApiToken;
            // A seat can still be unpaired when the stream starts — the browser
            // may never have asked for an app list — and pairing it means
            // pushing a PIN to its own web UI, which needs these. They ride on
            // stdin with the rest of cfg, so no password reaches the argv list.
            cfg["backendPairUser"] = host->backendPairUser;
            cfg["backendPairPassword"] = host->backendPairPassword;
            // The worker rebuilds a bare NvComputer, and a backend refuses to
            // dial a host it believes unpaired. The pair state and the server
            // certificate have to travel with it.
            cfg["hostPairState"] = NvComputer::pairStateToString(host->pairState);
            cfg["hostServerCert"] = QString::fromUtf8(host->serverCertPem);
            cfg["appId"] = appId;
            cfg["codec"] = static_cast<int>(effectiveCodec);
            cfg["codecOverridden"] = codecOverridden;
            cfg["originalCodec"] = static_cast<int>(originalCodec);
            cfg["gamingMode"] = reqGamingMode;
            // The router hole ("upnpPublicIp"/"upnpExternalPort") is added
            // below, once the allocator has answered: a mapping only serves a
            // peer coming from the internet, and the allocator reads the UPnP
            // switch and the Internet Access consent live, so flipping the
            // admin toggle takes effect on the very next stream. A LAN-only
            // user who declined keeps streaming — same-subnet peers connect on
            // the host candidate, the router is never in the path.

            // MW-BIND-v1 (docs/design/pairing-signature.md): the worker signs the
            // DTLS fingerprint of its SDP offer, and verifies the browser's, so
            // that whoever relays the signaling cannot substitute either one and
            // land in the middle of a session that carries keyboard input.
            //
            // The private key travels on the worker's stdin, never on its command
            // line — a command line is world-readable in the process list.
            //
            // An empty browser key (localhost, which has no session row, or a
            // browser paired before this shipped) leaves the checks off. That is
            // server-side state no attacker can reach in to change, and neither
            // case has a relay in the path today.
            {
                const QByteArray hostKey = appSettings.hostSigningKeyPem();
                const QByteArray browserKey = authManager.sessionPairingKey(sessionToken);
                cfg["mwBindHostId"] = PairingCrypto::keyId(appSettings.hostSigningPublicKey());
                cfg["mwBindHostKey"] = QString::fromLatin1(hostKey.toBase64());
                cfg["mwBindBrowserKey"] = QString::fromLatin1(browserKey.toBase64());
            }
            cfg["internalTransport"] = internalTransport;
            cfg["transportMode"] = chainMode;
            cfg["stunServer"] = stunServer;
            cfg["height"] = reqHeight;
            cfg["width"] = reqWidth;
            cfg["fps"] = reqFps;
            cfg["bitrateKbps"] = reqBitrate;
            cfg["yuv444"] = reqYuv444;
            cfg["hdr"] = reqHdr;
            cfg["iceTcp"] = enableIceTcp;
            cfg["lowAudio"] = reqLowAudio;
            cfg["muteHostAudio"] = reqMuteHost;
            cfg["audioSource"] = reqAudioSource;
            cfg["audioReportApp"] = true;
            // The viewer's microphone; the device it plays into travels with
            // the other settings a SYSTEM worker cannot read (StreamWorkerHost).
            cfg["mic"] = reqMic;
            // The administrator's word on it (issue #69): a SYSTEM worker reads
            // another account's server.json, so it travels here too.
            cfg["micAllowed"] = appSettings.viewerMicAllowed();
            // The browser's opt-in to decode through a gap instead of demanding
            // a keyframe. The worker owns the media engine, so the flag has to
            // travel with the config — setting it on the in-process session
            // alone would never reach the encoder.
            cfg["rideOutLoss"] = body["ride_out_loss"].toBool(false);
            // And the reference repairs, the same way (setRefInvalidation).
            cfg["refInvalidation"] = body["ref_invalidation"].toBool(true);
            // And the cropping, the same way (setCropsToFrame).
            cfg["cropsToFrame"] = body["crops_to_frame"].toBool(false);
            // And MWSR's zones, the same way (setMwsrZones).
            cfg["mwsrZones"] = body["mwsr_map"].toBool(false);
            cfg["fpsCeiling"] = reqFpsCeiling;
            // The administrator's ceilings (setStreamLimits): a SYSTEM worker
            // reads another profile's server.json, so they travel here.
            cfg["fpsLimit"] = limits.fps;
            cfg["bitrateLimitKbps"] = limits.bitrateMbps * 1000;
            cfg["clientRefreshMilliHz"] = body["client_refresh_mhz"].toInt(0);
            cfg["clientVsync"] = body["client_vsync"].toBool(false);
            cfg["clientTearingReal"] = body["client_tearing_real"].toBool(false);
            cfg["followDisplayShape"] = body["follow_display_shape"].toBool(false);
            cfg["codecAuto"] = body["codec_auto"].toBool(false);
            cfg["bitrateFollowsFrame"] = reqBitrateAuto;
            cfg["fitRequestedBox"] = reqFitBox;
            cfg["allowUpscale"] = reqAllowUpscale;
            cfg["matchClientDisplay"] = reqMatchDisplay;
            cfg["fallbackWidth"] = reqFallbackW;
            cfg["fallbackHeight"] = reqFallbackH;
            cfg["minFrameHeight"] = reqMinFrameH;
            // Whether the viewer may drive windows that run as administrator.
            // This route is the owner's: the auth gate lets through only a
            // local caller or a signed-in session (the PIN), and guests join
            // through /api/share/player/*, which always says no. So the owner
            // is trusted wherever they sign in from — an iPhone on 4G included,
            // which the old test (admin privilege: loopback, host key or LAN
            // admin password) left staring at the "minimize" warning.
            cfg["viewerAdmin"] = !req.lanHttp;
            // A TV on plain HTTP (issue #42): gamepad, keyboard and mouse
            // (decision 40 = B), no HID device, no administrator window, and
            // plainHttp, by which the worker keeps it to a whitelist of
            // messages, to its data channel and to the user's own desktop,
            // whatever the policy says.
            if (req.lanHttp) {
                cfg["inputPolicy"] =
                    QJsonObject{{"gamepad", true}, {"keyboardMouse", true}, {"hid", false}};
                cfg["plainHttp"] = true;
            } else {
                // The owner's own stream: everything, named. A worker sends
                // nothing to the host that its config does not grant
                // (InputMsg::policyFromConfig).
                cfg["inputPolicy"] =
                    QJsonObject{{"gamepad", true}, {"keyboardMouse", true}, {"hid", true}};
            }
            // The consent the desktop portal already gave this installation.
            // Empty on every machine that reads its own scanout — which is all
            // of them but a Linux host with no capability (an AppImage).
            // The virtual display card holds a consent of its own (Linux).
            const bool portalVirtual = host->backendType == NativeHostBackend::typeName() &&
                                       NativeHostBackend::usesVirtualDisplay(appId);
            cfg["portalRestoreToken"] = appSettings.portalRestoreToken(portalVirtual);
            // The owner's virtual display is the desktop's primary while it
            // streams (Linux, where the session makes it; a guest never asks).
            cfg["virtualPrimary"] = portalVirtual;
            // One of the owner's apps in gamescope (Linux): what it runs.
            {
                QString gsName, gsCommand;
                if (host->backendType == NativeHostBackend::typeName() &&
                    NativeHostBackend::gamescopeAppFor(appId, &gsName, &gsCommand)) {
                    cfg["gamescopeApp"] = gsName;
                    cfg["gamescopeCommand"] = gsCommand;
                }
            }
            // A display's card: its display, resolved here, where the cards
            // are numbered — a SYSTEM worker does not read this settings file.
            if (host->backendType == NativeHostBackend::typeName() &&
                NativeHostBackend::isDisplayCard(appId)) {
                QString why;
                cfg["displayKey"] = NativeHostBackend::displayKeyToStream(appId, &why);
                if (!why.isEmpty())
                    qWarning() << "[Session] no display for app" << appId << ":" << why;
            }
            // One of the owner's apps: whether it is still in that file, for
            // the same reason. Its screen the worker finds by itself.
            if (host->backendType == NativeHostBackend::typeName() &&
                NativeHostBackend::isHostAppCard(appId))
                cfg["hostAppKnown"] = !NativeHostBackend::hostAppFor(appId).isEmpty();
            // The console's sign-in screen: through the launcher's sign-in
            // screen request alone (StreamWorkerHost::Launch::SignInScreen),
            // and its worker finds its display by itself.
            if (signInStream) {
                cfg["signInScreen"] = true;
                cfg["displayKey"] =
                    QString::fromLatin1(RemoteDesktopReturnPolicy::kSignInDisplayKey);
            }
            // The admin's picture chain for a native Windows session.
            cfg["nativeVideoPipeline"] = appSettings.nativeVideoPipeline();
            // Back after a crash: this one stream on the CPU (Linux).
            cfg["cpuAfterCrash"] = cpuAfterCrash;
            // The GPU this viewer chose on the display's card to encode it, as
            // the server's own entry (Windows; absent = Auto).
            EncodeGpuAsk::addTo(cfg, askedEncodeGpu);
            // The bench's knobs, read here: a SYSTEM worker's own AppData is
            // systemprofile's, where this settings file is not.
            cfg["nativeTuning"] = nativeTuningSpec;
            cfg["rtpVideo"] = rtpVideoSpec;
            cfg["clientUniqueId"] = reqClientUniqueId;
            cfg["clientKind"] = NetClassify::toString(clientKind);
            cfg["clientSameNetwork"] = clientSameNetwork;
            cfg["autoMode"] = true;
            // Straight to /resume when joining a live app session: every
            // standby joins the running app by definition, and any uid we know
            // to be live resumes its own session (Sunshine rejects /launch
            // while an app runs; the launch↔resume self-heal stays as backup).
            //
            // Where the app outlives the stream, the session asks the host which
            // app runs instead (Session::chooseByRunningApp): a uid known to be
            // live says nothing about WHICH app it would resume.
            cfg["preferResume"] =
                standby || (!backendResumable && g_LiveSunshineUids.contains(reqClientUniqueId));
            cfg["serverHost"] = serverHost;
            cfg["serverHttpsPort"] = static_cast<int>(server.activeHttpsPort());
            // Every slot owns a port pair so all children can listen at once
            // (HttpServer proxies /ws1../ws5 to them).
            cfg["signalingPort"] = static_cast<int>(slotSignalingPort(reqSlot));
            cfg["loopbackKey"] = QString::fromLatin1(mw::loopback::key());
            cfg["streamRelayPort"] = static_cast<int>(slotSignalingPort(reqSlot) + 1);
            cfg["mediaPort"] = static_cast<int>(slotMediaPort(reqSlot));
            cfg["wsPath"] = slotWsPath(reqSlot);
            QJsonArray chainArr;
            for (const QString& m : transportChain)
                chainArr.append(m);
            cfg["transportChain"] = chainArr;
            cfg["wants443"] = wants443;
            cfg["transportIndex"] = reqTransportIndex;

            auto* worker = new StreamWorkerHost(qApp);
            // The child self-deletes only once its process is gone — destroyed()
            // is the barrier a queued same-slot start waits on (ports are free).
            QObject::connect(worker, &StreamWorkerHost::exited, worker, &QObject::deleteLater);

            const QString hostUuidCopy = host->uuid;
            const QString hostAppVersion = host->appVersion;
            const QString hostName = host->name;
            const QString uid = reqClientUniqueId;
            // The owner's standby while its app is shared: on the shared feed,
            // as the seamless successor of the owner's own live stream on the
            // other owner slot (OwnerFeed::mayRide): on the native host, and on
            // a GameStream host offered a second session, onto that app's feed
            // there. Anything else is a direct standby, as before. Decided
            // here, from the server's state only; the feed is joined as the
            // worker starts (startWorker).
            bool ownerMayRide = false;
            const QString provider = sharedfeedrules::providerOf(host->backendType);
            if (standby) {
                const int liveSlot = reqSlot == 0 ? 1 : 0;
                const SessionPool::Slot& live = g_Pool.at(liveSlot);
                const OwnerFeed::Leg wants =
                    ownerSwitchHost == hostUuidCopy && ownerSwitchApp == appId
                        ? ownerSwitch.wanted(InputActivity::monotonicMs())
                        : OwnerFeed::Leg::Direct;
                const bool thisAppsHostFeed = sharedFeed.hostFeed() &&
                                              sharedFeed.hostUuid() == hostUuidCopy &&
                                              sharedFeed.appId() == appId;
                const bool dualOffered = provider != NativeHostBackend::typeName() &&
                                         g_DualSupport.offered(hostUuidCopy, hostAppVersion);
                ownerMayRide = OwnerFeed::mayRide(
                    provider, thisAppsHostFeed, dualOffered,
                    {standbyPassedGate,
                     OwnerFeed::onHostNetwork(AuthManager::fromThisLan(req), clientSameNetwork),
                     reqSlot, standbyRequester, uid, hostUuidCopy, appId, sessionToken},
                    {g_Pool.live(liveSlot), liveSlot, live.hostUuid, live.appId, live.owner,
                     live.clientUniqueId, live.sessionToken},
                    wants);
            }
            // The owner's start after its stream ended beside its app's feed,
            // on a GameStream host of one session: it rides that feed on the
            // ticket the end left (OwnerFeed::Relaunch), taken here before the
            // feed is joined — two starts never ride on one — and weighed on
            // this request: the gate, its network, its owner and its device.
            bool ownerRidesAfterCut = false;
            if (!standby && reqSlot >= 0 && reqSlot < kOwnerSlots)
                ownerRidesAfterCut = ownerTickets.takes(
                    {startPassedGate, AuthManager::fromThisLan(req), req.lanHttp, reqSlot,
                     startRequester, uid, hostUuidCopy, appId, sessionToken},
                    InputActivity::monotonicMs());
            // Read only for a standby that may ride, and only ever toward
            // H.264: a page that decodes no HEVC (SharedFeed::join).
            const bool ownerFeedH264 =
                ownerMayRide && SharedStream::asksH264(body.value(QStringLiteral("feed_codec")));
            // Said with the owner's token to a GameStream host's feed, as a
            // guest's is (SharedFeed::join). A TV on plain HTTP takes no
            // standby nor ticket: false there in practice.
            const bool ownerFeedPlainHttp = (ownerMayRide || ownerRidesAfterCut) && req.lanHttp;
            // This request's network, from its peer's address (never a
            // header), and whether it is a TV on plain HTTP: its slot keeps
            // them (SessionPool::Slot::fromThisLan, onHostNetwork).
            const bool reqFromThisLan = AuthManager::fromThisLan(req);
            const bool reqOnHostNetwork =
                OwnerFeed::onHostNetwork(reqFromThisLan, clientSameNetwork);
            const bool reqLanHttp = req.lanHttp;
            // Whether it did ride: the page's answer says so (a boolean).
            auto ownerFed = std::make_shared<bool>(false);
            // Held by both handlers below rather than read back from the slot:
            // a take-over can hand this slot to somebody else before our ended()
            // runs, and reaping then has to close OUR session, not theirs.
            auto coopSessionId = std::make_shared<QString>();
            QObject::connect(worker, &StreamWorkerHost::coopSessionResolved, qApp,
                             [coopSessionId, &g_Pool, worker, reqSlot](const QString& id) {
                                 *coopSessionId = id;
                                 SessionPool::Slot& sl = g_Pool.at(reqSlot);
                                 if (sl.worker == worker) sl.coopSessionId = id;
                             });
            // The GPU this stream encodes on: what its display's card says
            // while it runs, kept on its slot alone (same take-over guard).
            QObject::connect(worker, &StreamWorkerHost::encodeGpuReported, qApp,
                             [&g_Pool, worker, reqSlot](const QString& name) {
                                 SessionPool::Slot& sl = g_Pool.at(reqSlot);
                                 if (sl.worker == worker) sl.encodeGpu = name;
                             });
            // What the stream itself revealed about the host's OS. Kept on the
            // live host so the NEXT session starts out knowing it, and NOT
            // persisted: the bench-mini dual-boots, and a TTL remembered across a
            // reboot would name the wrong system (see NvComputer::observedIpTtl).
            QObject::connect(worker, &StreamWorkerHost::hostIpTtlObserved, qApp,
                             [&computerManager, hostUuidCopy](int ttl) {
                                 NvComputer* h = computerManager.getHost(hostUuidCopy);
                                 if (h) h->observedIpTtl = ttl;
                             });
            // The user clicked "Share" in the desktop portal's dialog. Unlike
            // the TTL above this IS persisted — it is a decision the person
            // made, and losing it means asking them again for nothing.
            QObject::connect(worker, &StreamWorkerHost::portalGrantReceived, qApp,
                             [&appSettings, portalVirtual](const QString& token) {
                                 appSettings.setPortalRestoreToken(token, portalVirtual);
                                 qInfo() << "[Session] Desktop portal consent stored — this "
                                            "machine will not ask again";
                             });
            // The capture's word on the virtual display it held (plan glissade,
            // V): a rate above the 240 Hz every host runs, not held over the
            // stream's dense content, is kept — `vddmatch` stays under it for
            // a while from the next stream on (matchCapAfterRefusals), and a
            // stream that holds it again clears it. Only for our own display:
            // a physical one's rate is no choice of ours.
            QObject::connect(
                worker, &StreamWorkerHost::captureHoldReceived, qApp,
                [&appSettings, portalVirtual](const QJsonObject& verdict) {
                    const int milliHz = verdict["display_mhz"].toInt();
                    const bool held = verdict["held"].toBool(true);
                    qInfo().noquote()
                        << "[Session] capture" << (held ? "held" : "did not hold")
                        << "the display at" << VirtualDisplay::rateText(milliHz) << "Hz"
                        << (held ? QString()
                                 : QStringLiteral("(%1)").arg(verdict["why"].toString()));
                    if (!portalVirtual ||
                        milliHz <= VirtualDisplay::kRateMax * VirtualDisplay::kMilliHz)
                        return;
                    const QString gpu = verdict["gpu"].toString();
                    if (held) {
                        appSettings.clearVddMatchRefusal(gpu, milliHz);
                        return;
                    }
                    const int count = appSettings.addVddMatchRefusal(
                        gpu, milliHz, QCoreApplication::applicationVersion(),
                        QDateTime::currentMSecsSinceEpoch());
                    qInfo().noquote() << "[Session] vddmatch keeps the virtual display under"
                                      << VirtualDisplay::rateText(milliHz) << "Hz on this host for"
                                      << VirtualDisplay::refusalHoldMs(count) / 3600000
                                      << "h (refusal" << count << "in a row), then tries it again";
                });
            // One of the owner's apps (AppSettings::hostApps): opened on the
            // desktop once this stream shows it — the virtual display is on and
            // primary by then, so the program lands where the viewer looks.
            // Never by a standby leg: the stream it doubles already opened it.
            const QString hostAppCommand = host->backendType == NativeHostBackend::typeName()
                                               ? NativeHostBackend::desktopCommandFor(appId)
                                               : QString();
            // ... and closed again when that display goes off.
            const bool hostAppOnVirtual =
                !hostAppCommand.isEmpty() && NativeHostBackend::usesVirtualDisplay(appId);
            const QString hostAppCloseCommand =
                hostAppOnVirtual
                    ? NativeHostBackend::hostAppFor(appId).value("quit_command").toString()
                    : QString();
            // Back after a crash, the app is still open where the crashed
            // stream left it, unless that display went with the worker (a
            // portal's), whose going closed it.
            const bool hostAppStillOpen =
                !reconnectOf.isEmpty() && !(hostAppOnVirtual && VirtualDisplay::livesInStream());
            // What the page knows this stream by, to ask how it ended.
            const QString streamId = StreamEnds::newId();
            worker->setStreamId(streamId);
            // The sign-in screen's audit line (RemoteDesktopReturnPolicy): who
            // opened it, and how it ended — signed in, stopped by another
            // account signing in on the PC, or closed. Never what was typed.
            if (signInStream) {
                // The device name and the id are the browser's own words: no
                // control, format or line character of theirs reaches the log,
                // where it could pass for a line of its own.
                const auto logSafe = [](QString text, int maxChars) {
                    text.removeIf([](QChar c) {
                        const QChar::Category cat = c.category();
                        return cat == QChar::Other_Control || cat == QChar::Other_Format ||
                               cat == QChar::Separator_Line || cat == QChar::Separator_Paragraph;
                    });
                    return text.left(maxChars);
                };
                const QString device = logSafe(authManager.sessionMachineName(sessionToken), 64);
                const QString who =
                    QStringLiteral("\"%1\" (%2, device %3)")
                        .arg(device.isEmpty() ? QStringLiteral("a paired browser") : device,
                             logSafe(req.clientAddress, 64), logSafe(uid, 8));
                qInfo().noquote() << "[signin]" << who << "opened this PC's sign-in screen";
                const qint64 openedAt = QDateTime::currentMSecsSinceEpoch();
                QObject::connect(worker, &StreamWorkerHost::exited, qApp, [who, openedAt]() {
                    // The session reaches the screen a moment after the
                    // sign-in screen's session ends, the worker with it.
                    QTimer::singleShot(3000, qApp, [who, openedAt]() {
                        qInfo().noquote()
                            << "[signin] the sign-in screen opened by" << who << "ended after"
                            << (QDateTime::currentMSecsSinceEpoch() - openedAt - 3000) / 1000
                            << "s:" << RemoteDesktopReturn::signInOutcomeNow();
                    });
                });
            }
            // The pair this stream settled on, for the end report and the log;
            // a standby leg says nothing of the stream it stands in for.
            if (!standby)
                QObject::connect(worker, &StreamWorkerHost::pairReported, qApp,
                                 [sessionFacts, chainMode](const QString& via) {
                                     sessionFacts->via = via;
                                     qInfo().noquote()
                                         << "[Session] Stream path:" << chainMode << "over" << via;
                                 });
            QObject::connect(
                worker, &StreamWorkerHost::responseReady, qApp,
                [respond, worker, &g_Pool, &g_DualSupport, hostAppVersion, hostName,
                 &g_LiveSunshineUids, &g_StreamEnds, &authManager, &sessionMetrics, sessionFacts,
                 sessionStartedAt, reqSlot, standby, hostUuidCopy, uid, sessionToken, streamId,
                 hostAppCommand, hostAppOnVirtual, hostAppCloseCommand, hostAppStillOpen,
                 signInStream, historyLine, &historyBegin, ownerFed, &sharedFeed, &ownerRiders,
                 desk, starter, slotsChanged](int code, QJsonObject bodyObj) {
                    const bool ok =
                        code == 200 && bodyObj["status"].toString() == QLatin1String("streaming");
                    // Count a session once it actually carries a picture, and
                    // once only: a standby leg is the same viewer continuing a
                    // stream that was already counted, so it is skipped here and
                    // in the end report below.
                    if (!standby) {
                        sessionFacts->codec = bodyObj["videoCodec"].toString();
                        sessionFacts->transport = bodyObj["transport_mode"].toString();
                        if (ok) {
                            *sessionStartedAt = QDateTime::currentMSecsSinceEpoch();
                            sessionMetrics.reportStart(*sessionFacts);
                        } else {
                            sessionMetrics.reportFailure(*sessionFacts, code);
                        }
                    }
                    if (ok) {
                        bodyObj["slot"] = reqSlot;
                        // A standby on the shared feed says nothing of the
                        // host's two sessions (server/OwnerFeed.h).
                        if (standby && !*ownerFed) g_DualSupport.accepted(hostUuidCopy);
                        bodyObj["dual_supported"] =
                            g_DualSupport.offered(hostUuidCopy, hostAppVersion);
                        // Which stream it shows: the shared feed (a standby, or
                        // a start after its cut) or its own encoder
                        // (server/OwnerFeed.h). A boolean only.
                        bodyObj["fed"] = *ownerFed;
                        bodyObj["stream_id"] = streamId;
                        g_StreamEnds.begin(streamId, hostUuidCopy, reqSlot, uid, sessionToken,
                                           QDateTime::currentMSecsSinceEpoch(), signInStream);
                        // Up: its stream has a number and a PIN from here on.
                        if (desk && g_Pool.at(reqSlot).worker == worker) {
                            SessionPool::Slot& own = g_Pool.at(reqSlot);
                            if (!desk->runs(own.streamNumber))
                                own.streamNumber = desk->started(
                                    {hostUuidCopy, own.screenKey, own.appId}, starter);
                            desk->refresh();
                            // A level given while this slot had no number yet.
                            desk->holdStarter(own.streamNumber);
                        }
                        authManager.setSessionStreaming(sessionToken, true);
                        if (hostUuidCopy == NativeHostBackend::hostUuid())
                            historyBegin(streamId, historyLine, sessionToken, QString());
                        // A TV on plain HTTP: its address, once its picture runs.
                        if (const SessionInfo tv = authManager.sessionForToken(sessionToken);
                            tv.lanHttp)
                            Logger::info(QString("[LanHttp] Stream started for %1 over plain HTTP")
                                             .arg(tv.boundIp));
                        g_LiveSunshineUids.insert(uid);
                        // A standby answered as streaming has its first picture
                        // to show within the wait, while the live stream beside
                        // it still runs; if not, its host is kept to one
                        // session. Only this server's own view of the two
                        // workers counts (server/DualSupport.h).
                        if (standby && !*ownerFed) {
                            const SessionPool::Slot& other = g_Pool.at(1 - reqSlot);
                            const QPointer<StreamWorkerHost> standbyLeg = worker;
                            const QPointer<StreamWorkerHost> liveLeg =
                                other.hostUuid == hostUuidCopy
                                    ? qobject_cast<StreamWorkerHost*>(other.worker.data())
                                    : nullptr;
                            QTimer::singleShot(
                                DualSupport::kFirstFrameWaitMs, qApp,
                                [standbyLeg, liveLeg, &g_DualSupport, hostUuidCopy, hostAppVersion,
                                 hostName]() {
                                    DualSupport::Watch seen;
                                    seen.firstFrame = standbyLeg && standbyLeg->firstFrameSeen();
                                    seen.standbyStreaming =
                                        standbyLeg && standbyLeg->stillStreaming();
                                    seen.liveStreaming = liveLeg && liveLeg->stillStreaming();
                                    seen.quitting = mw::quitting();
                                    if (!DualSupport::keepsToOne(seen)) return;
                                    if (g_DualSupport.keep(hostUuidCopy, hostAppVersion))
                                        qWarning().noquote()
                                            << "[dual] A standby on" << hostName
                                            << "showed no picture in"
                                            << DualSupport::kFirstFrameWaitMs / 1000
                                            << "s: this host is kept to one session for a day";
                                });
                        }
                        if (!standby && !hostAppStillOpen && !hostAppCommand.isEmpty()) {
                            QString why;
                            const bool opened =
                                hostAppOnVirtual
                                    ? HostAppLauncher::openOnVirtualDisplay(hostAppCommand, &why)
                                    : HostAppLauncher::open(hostAppCommand, &why);
                            if (!opened)
                                qWarning().noquote()
                                    << "[Session] the app could not be opened:" << why;
                            else if (!hostAppCloseCommand.isEmpty() &&
                                     !g_HostAppCloseOnRelease.contains(hostAppCloseCommand))
                                g_HostAppCloseOnRelease.append(hostAppCloseCommand);
                        }
                        respond(HttpResponse::json(bodyObj, 200));
                        return;
                    }
                    if (standby) {
                        // Probe outcome: the host refused (or failed) a second
                        // concurrent session. Report it as a distinct status —
                        // NOT an HTTP error — so the frontend can fall back to
                        // the legacy relaunch without treating it as a failed
                        // launch, and remember the answer for this host.
                        // On the shared feed, the feed proves nothing about two
                        // sessions: its place there goes back, and that is all.
                        if (*ownerFed) {
                            if (ownerRiders.ended(reqSlot, streamId)) {
                                sharedFeed.release(reqSlot);
                            }
                        } else {
                            g_DualSupport.refused(hostUuidCopy);
                        }
                        QJsonObject r;
                        r["status"] = QStringLiteral("dual_unavailable");
                        r["reason"] = bodyObj.contains("error")
                                          ? bodyObj["error"].toString()
                                          : QStringLiteral("code %1").arg(code);
                        SessionPool::Slot& sl = g_Pool.at(reqSlot);
                        if (sl.worker == worker) {
                            sl.worker = nullptr;
                            sl.clientUniqueId.clear();
                            sl.hostUuid.clear();
                            sl.sessionToken.clear();
                            sl.owner = StreamOwner{};
                            sl.streamOwner = StreamOwner{};
                            sl.screenKey.clear();
                            sl.streamNumber = 0;
                            sl.encodeGpu.clear();
                            sl.fromThisLan = sl.onHostNetwork = sl.lanHttp = false;
                            slotsChanged();
                        }
                        respond(HttpResponse::json(r, 200));
                        return;
                    }
                    respond(HttpResponse::json(bodyObj, code));
                });

            QObject::connect(
                worker, &StreamWorkerHost::ended, qApp,
                [worker, &g_Pool, &g_DualSupport, &g_LastStandbyStartMs, &g_LiveSunshineUids,
                 &g_PendingHostCancels, &g_StreamEnds, &dropPendingHostCancel, &anyOtherSlotLive,
                 &computerManager, &authManager, &reapCoopSession, &sessionMetrics, sessionFacts,
                 sessionStartedAt, reqSlot, host, hostUuidCopy, uid, sessionToken, streamId,
                 coopSessionId, backendResumable, quitAppOnEnd, &quitsPerDevice, &quitDeviceApp,
                 &releaseSeatIfIdle, &historyEnd, &sharedFeed, &ownerRiders, appId, streamOwner,
                 ownerLegLeft, slotsChanged, &streamDesk]() {
                    qInfo() << "[main] Stream worker ended (slot" << reqSlot
                            << ", uid=" << uid.left(4) << ")";
                    // On the shared feed: its place there goes back with it,
                    // however it ended — promoted and later retired, never
                    // shown, refused or crashed. Only this worker's: a newer
                    // one on the slot holds a token of its own.
                    const bool rode = ownerRiders.ended(reqSlot, streamId);
                    if (rode) {
                        sharedFeed.release(reqSlot);
                    }
                    // A crash under a stream that was flowing brings its page
                    // back: it asks how this stream ended and starts it again,
                    // and what the stream held waits longer for it below. One
                    // that never streamed is a failed launch, as before.
                    // A link that went under a flowing stream (a network cut)
                    // is held for its page the same way, longer (kDropGraceMs).
                    const qint64 endedAt = QDateTime::currentMSecsSinceEpoch();
                    const bool wasLive =
                        g_StreamEnds.find(streamId, endedAt).state == StreamEnds::State::Live;
                    const bool comesBack = worker->crashed() && wasLive;
                    const bool dropped = !worker->crashed() && worker->linkLost() && wasLive;
                    noteLanHttpStreamEnd(authManager, g_StreamEnds, streamId, sessionToken,
                                         endedAt);
                    historyEnd(streamId, worker->crashed() ? ConnectionHistory::EndedBy::Server
                                                           : ConnectionHistory::EndedBy::Client);
                    g_StreamEnds.end(streamId, endStateOf(worker->crashed(), dropped), endedAt);
                    const int holdMs = holdMsOf(comesBack, dropped, kHostCancelGraceMs);
                    // Pairs with the start above: a non-zero timestamp is proof
                    // this leg was the one counted.
                    if (*sessionStartedAt > 0) {
                        const qint64 ms = QDateTime::currentMSecsSinceEpoch() - *sessionStartedAt;
                        sessionMetrics.reportEnd(*sessionFacts, static_cast<int>(ms / 1000));
                        *sessionStartedAt = 0;
                    }
                    // Unconditional, unlike the /cancel below: a co-op session is
                    // this seat's alone, so closing it never takes the app away
                    // from a sibling slot the way a shared-app /cancel would.
                    reapCoopSession(hostUuidCopy, *coopSessionId);
                    // Pathological probe outcome: the LIVE stream died within
                    // ~3s of a standby launch — the host "took over" instead of
                    // adding a session. Remember no-dual for this host.
                    // Not a leg on the shared feed (server/OwnerFeed.h).
                    const qint64 sinceStandbyMs =
                        g_LastStandbyStartMs > 0 ? endedAt - g_LastStandbyStartMs : -1;
                    if (OwnerFeed::marksHostOneSession(rode, reqSlot, sinceStandbyMs)) {
                        qWarning() << "[main] Live stream died right after a standby launch — "
                                      "marking host no-dual";
                        g_DualSupport.refused(hostUuidCopy);
                    }
                    // The same, for its app's GameStream feed: the host took
                    // this stream's place for the feed's session, which had
                    // just come up beside it. Only that session and this end
                    // weigh here (OwnerFeed::feedTookThePlace), never a guest.
                    const bool besideFeed = sharedFeed.hostFeed() &&
                                            sharedFeed.hostUuid() == hostUuidCopy &&
                                            sharedFeed.appId() == appId;
                    if (besideFeed &&
                        OwnerFeed::feedTookThePlace(rode, reqSlot, sharedFeed.sessionUpForMs())) {
                        qWarning() << "[dual] the host took slot" << reqSlot
                                   << "'s place for the shared feed: one session for now";
                        g_DualSupport.refused(hostUuidCopy);
                    }
                    // Beside that feed on a host of one session: the owner's
                    // next start rides it (OwnerFeed::Relaunch).
                    ownerLegLeft(reqSlot, rode, streamOwner, sessionToken, uid, hostUuidCopy,
                                 appId);
                    authManager.setSessionStreaming(sessionToken, false);
                    // Best-effort Sunshine /cancel (mirrors the legacy
                    // sessionEnded auto-quit) — but ONLY when no sibling slot
                    // is still streaming: Sunshine sessions share the running
                    // app, and a /cancel would terminate it for the survivor.
                    //
                    // Held back for a grace window rather than sent now. A
                    // worker that ends on its own — an ICE timeout, a launch
                    // that failed — is usually one rung of the browser's
                    // transport chain, and the browser relaunches at once,
                    // retiring the old leg and expecting to /resume the app.
                    // A /cancel sent then crosses that relaunch: Sunshine
                    // answers it before its teardown is done, the /launch that
                    // follows (the uid no longer counts as live) arrives in the
                    // middle of it, and Sunshine stops answering /launch at all
                    // — every later rung timed out, 2026-09-21 on an Arch host
                    // and reproduced on mw-debian. The /start that comes back
                    // drops the cancel (dropPendingHostCancel); a browser that
                    // does not come back still gets its app closed.
                    const bool siblingLive = anyOtherSlotLive(reqSlot, hostUuidCopy);
                    // Where the app outlives the stream, nothing is cancelled:
                    // the viewer resumes it from its card, or quits it there —
                    // unless they asked for the app to close with the stream.
                    // Nor under another owner of the stream, though it be on its
                    // way back after a cut (StreamDesk::ownedByAnother).
                    const bool keepApp =
                        (backendResumable && !quitAppOnEnd) ||
                        (streamDesk && streamDesk->ownedByAnother(streamOwner, hostUuidCopy));
                    // Each device on its own seat: the other devices streaming
                    // this host are on other seats, and the app to quit is on
                    // this device's — through the backend, never the machine.
                    const bool perDevice = quitsPerDevice(hostUuidCopy);
                    if (keepApp) {
                        qInfo() << "[main] Stream ended — the app keeps running on the host "
                                   "for a later resume";
                        if (!siblingLive) computerManager.refreshRunningApp(hostUuidCopy);
                        // Its seat goes back to the pool if the game ended too.
                        if (perDevice) releaseSeatIfIdle(hostUuidCopy, uid);
                    } else if (perDevice) {
                        // Same grace as below, for the same relaunch: a transport
                        // rung that failed comes back within it.
                        dropPendingHostCancel(uid, hostUuidCopy);
                        QTimer::singleShot(
                            holdMs, qApp,
                            [&g_Pool, &g_LiveSunshineUids, quitDeviceApp, releaseSeatIfIdle,
                             hostUuidCopy, uid]() {
                                for (int i = 0; i < g_Pool.size(); ++i) {
                                    const SessionPool::Slot& s = g_Pool.at(i);
                                    if (s.worker && s.hostUuid == hostUuidCopy &&
                                        s.clientUniqueId == uid) {
                                        qInfo() << "[main] The device came back — its seat's app "
                                                   "stays";
                                        return;
                                    }
                                }
                                g_LiveSunshineUids.remove(uid);
                                quitDeviceApp(
                                    hostUuidCopy, uid,
                                    [releaseSeatIfIdle, hostUuidCopy, uid](bool ok, QString why) {
                                        if (!ok) qWarning() << "[main] Seat quit failed:" << why;
                                        releaseSeatIfIdle(hostUuidCopy, uid);
                                    });
                            });
                    } else if (!siblingLive && !host->takesHostCancel()) {
                        // The native host is not a GameStream server: there is
                        // no /cancel to send, and its engine stopped with the
                        // worker.
                        dropPendingHostCancel(uid, hostUuidCopy);
                        g_LiveSunshineUids.remove(uid);
                    } else if (!siblingLive) {
                        const int graceMs = holdMs;
                        dropPendingHostCancel(uid, hostUuidCopy);
                        auto* timer = new QTimer(qApp);
                        timer->setSingleShot(true);
                        g_PendingHostCancels.insert(uid, {timer, hostUuidCopy});
                        QObject::connect(
                            timer, &QTimer::timeout, qApp,
                            [timer, &g_PendingHostCancels, &g_LiveSunshineUids, &computerManager,
                             &anyOtherSlotLive, reqSlot, hostUuidCopy, uid, graceMs]() {
                                timer->deleteLater();
                                auto it = g_PendingHostCancels.find(uid);
                                if (it == g_PendingHostCancels.end() || it->timer != timer) return;
                                g_PendingHostCancels.erase(it);
                                NvComputer* h = computerManager.getHost(hostUuidCopy);
                                if (!h) return;
                                // Checked again: a sibling may have started since.
                                if (anyOtherSlotLive(reqSlot, hostUuidCopy)) {
                                    qInfo() << "[main] Sibling slot streaming now — dropping the "
                                               "held Sunshine /cancel";
                                    return;
                                }
                                if (graceMs > 0)
                                    qInfo() << "[main] No relaunch within" << graceMs / 1000
                                            << "s — sending the held Sunshine /cancel";
                                auto* identity = IdentityManager::get();
                                auto* quitReply = computerManager.http()->quitAppAsync(
                                    h->activeAddress, h->activeHttpsPort,
                                    identity->getCertificate(), identity->getPrivateKey(),
                                    h->serverCertPem, uid);
                                // Report the outcome. This /cancel used to be
                                // pure fire-and-forget, so a refused or failed
                                // one left Sunshine holding the app with nothing
                                // in the log to say so.
                                QObject::connect(
                                    quitReply, &QNetworkReply::finished, quitReply, [quitReply] {
                                        quitReply->deleteLater();
                                        if (quitReply->error() != QNetworkReply::NoError)
                                            qWarning() << "[main] Sunshine /cancel failed:"
                                                       << quitReply->errorString();
                                        else
                                            qInfo() << "[main] Sunshine /cancel OK, body="
                                                    << quitReply->readAll().left(200);
                                    });
                                g_LiveSunshineUids.remove(uid);
                            });
                        timer->start(graceMs);
                        if (graceMs > 0)
                            qInfo() << "[main] Holding the Sunshine /cancel for" << graceMs / 1000
                                    << "s in case this browser relaunches";
                    } else {
                        qInfo() << "[main] Sibling slot still streaming — skipping Sunshine "
                                   "/cancel (shared app session)";
                    }
                    SessionPool::Slot& sl = g_Pool.at(reqSlot);
                    const bool onVirtualDisplay =
                        host->backendType == NativeHostBackend::typeName() &&
                        NativeHostBackend::usesVirtualDisplay(sl.appId);
                    if (sl.worker == worker) {
                        sl.worker = nullptr;
                        sl.clientUniqueId.clear();
                        sl.hostUuid.clear();
                        sl.sessionToken.clear();
                        sl.owner = StreamOwner{};
                        sl.streamOwner = StreamOwner{};
                        sl.screenKey.clear();
                        sl.streamNumber = 0;
                        sl.encodeGpu.clear();
                        sl.fromThisLan = sl.onHostNetwork = sl.lanHttp = false;
                        sl.coopSessionId.clear();
                        sl.appId = 0;
                        sl.videoHeight = sl.videoWidth = 0;
                        slotsChanged();
                    }
                    // The last stream on "MoonlightWeb Virtual Display" turns
                    // it off again — after a grace, so a reload comes back to
                    // a display that never went. Whether another stream still
                    // shows it is the grace's own question, as on the guests'
                    // path: a sibling streaming ANOTHER app of this host does
                    // not keep it, and nobody else would ask again. Gated on
                    // siblingLive until 04/10/2026, the virtual display stayed
                    // on behind every stream that ran beside Display 1.
                    if (onVirtualDisplay)
                        VirtualDisplayJob::instance().releaseSoon(holdMsOf(comesBack, dropped, 0));
                    // A real display kept with the others off: back on once
                    // no stream is left on it (VDEXCLALL).
                    if (g_RestoreKeptSoon && !VirtualDisplayJob::keptDisplay().isEmpty())
                        g_RestoreKeptSoon(holdMsOf(comesBack, dropped, kKeptReleaseGraceMs));
                });

            const bool virtualStream = host->backendType == NativeHostBackend::typeName() &&
                                       NativeHostBackend::usesVirtualDisplay(appId);
            auto startWorker = [worker, respond, standby, reqSlot, appId, &g_Pool,
                                &g_LastStandbyStartMs, hostUuidCopy, uid, sessionToken, streamOwner,
                                virtualStream, signInReservationId, &heldStreams, ownerMayRide,
                                ownerRidesAfterCut, ownerFeedH264, ownerFeedPlainHttp, ownerFed,
                                &sharedFeed, &ownerRiders, streamId, reqFromThisLan,
                                reqOnHostNetwork, reqLanHttp, provider, &ownerDirectRunning,
                                directKey, ownerDirectGone, desk, starter, slotsChanged,
                                ownerBackend = host->backendType](QJsonObject cfg) {
                // Quitting: no new worker (common/QuitSignals.h).
                if (mw::quitting()) return;
                // The gate let this start through a while ago: whose stream is
                // there by then decides, in the pass this one takes its slot.
                StreamDesk::Start onStream{true, 0};
                if (desk)
                    onStream = desk->starting(
                        {hostUuidCopy, captureKeyFor(ownerBackend, appId), appId}, starter);
                if (!onStream.allowed) {
                    if (signInReservationId != 0 && g_SignInReservation.id == signInReservationId)
                        g_SignInReservation = {};
                    g_SlotLaunchingSinceMs.remove(reqSlot);
                    worker->deleteLater();
                    qInfo() << "[Session] A start refused: the stream there is somebody else's";
                    if (standby)
                        respond(HttpResponse::json(
                            QJsonObject{{"status", QStringLiteral("dual_unavailable")},
                                        {"reason", QStringLiteral("not this device's stream")}},
                            200));
                    else
                        respond(HttpResponse::json(
                            QJsonObject{{"error", QStringLiteral("stream_in_use")},
                                        {"owner", QString()},
                                        {"app_id", appId},
                                        {"join_offered", starter.has_value()}},
                            409));
                    return;
                }
                // The level an owner gave it on this stream holds for each of its
                // starts there, until an owner makes it one again.
                const QString levelGiven =
                    desk ? desk->roles().levelGiven(onStream.stream, streamOwner) : QString();
                const ShareManager::Permissions given = multiSessionPermissionsFor(levelGiven);
                if (!levelGiven.isEmpty()) cfg["inputPolicy"] = given.toJson();
                // On our virtual display: the display it took the primary role
                // from, which turning it on (below) has just recorded in this
                // settings file — a SYSTEM worker does not read it.
                if (virtualStream) cfg["previousPrimary"] = NativeHostBackend::previousPrimary();
                // The owner's standby on the shared feed: its own token on the
                // feed's pipe, started exactly as the feed runs (as a guest's
                // worker is), the rights of the owner's stream unchanged — a
                // native host's pipe gives it pictures and sound only; a
                // GameStream host's feed plays its input as the owner's. A slot
                // that had a rider already gets a new token: that worker is not
                // this one. When it cannot ride, it is a direct standby, as before.
                // The owner's start on a ticket after its cut rides the same
                // way, onto the feed even while it waits for that cut
                // (SharedFeed::joinAfterCut); when it cannot, it streams
                // directly, as before.
                bool started = false;
                *ownerFed = false;
                if (ownerMayRide || ownerRidesAfterCut) {
                    if (ownerRiders.replacing(reqSlot)) {
                        sharedFeed.release(reqSlot);
                    }
                    SharedFeed::Ticket ticket;
                    const bool joined = ownerRidesAfterCut
                                            ? sharedFeed.joinAfterCut(hostUuidCopy, appId, reqSlot,
                                                                      ticket, ownerFeedPlainHttp)
                                            : sharedFeed.join(hostUuidCopy, appId, reqSlot, ticket,
                                                              ownerFeedH264, ownerFeedPlainHttp);
                    if (joined) {
                        if (!levelGiven.isEmpty())
                            sharedFeed.setRights(reqSlot, given.gamepad, given.keyboardMouse);
                        QJsonObject fed = cfg;
                        fed["feedPipe"] = ticket.pipe;
                        fed["feedToken"] = QString::fromLatin1(ticket.token);
                        fed["feedSlot"] = reqSlot;
                        fed["feedOwner"] = true;
                        fed["rideOutLoss"] = true;
                        started = worker->startAs(fed, ticket.launch);
                        if (started) {
                            *ownerFed = true;
                            ownerRiders.rode(reqSlot, streamId);
                            if (ownerRidesAfterCut)
                                qInfo() << "[OwnerFeed] slot" << reqSlot
                                        << "rides the shared feed after its cut";
                        } else {
                            qWarning() << "[OwnerFeed] slot" << reqSlot
                                       << "could not start as the shared feed runs — it streams "
                                          "directly";
                            sharedFeed.release(reqSlot);
                        }
                    }
                }
                if (!*ownerFed) started = worker->start(cfg);
                // The sign-in screen's reservation ends here: its worker is in
                // its slot just below, where the live check sees it, or it
                // failed to start. Only this request's own (a later one keeps
                // what it set).
                if (signInReservationId != 0 && g_SignInReservation.id == signInReservationId)
                    g_SignInReservation = {};
                if (!started) {
                    worker->deleteLater();
                    // Spawn failure. For a standby attempt just report
                    // dual_unavailable; a primary launch has already torn the
                    // old session down, so surface the error (the in-process
                    // fallback would need the whole legacy block — the frontend
                    // retries and the next attempt hits the same code path).
                    QJsonObject r;
                    if (standby) {
                        r["status"] = QStringLiteral("dual_unavailable");
                        r["reason"] = QStringLiteral("worker spawn failed");
                        respond(HttpResponse::json(r, 200));
                    } else if (cfg["signInScreen"].toBool(false) &&
                               RemoteDesktopReturnPolicy::consoleTaken(
                                   RemoteDesktopReturn::consoleUserNow())) {
                        // Somebody signed in on the PC since the gate asked:
                        // the launcher refused the worker (its log says
                        // why), and the page says it as the gate would.
                        respond(HttpResponse::error(
                            409,
                            QString::fromLatin1(RemoteDesktopReturnPolicy::kSomebodySignedInCode)));
                    } else {
                        respond(HttpResponse::error(500, "Failed to spawn stream worker"));
                    }
                    return;
                }
                SessionPool::Slot& sl = g_Pool.at(reqSlot);
                sl.worker = worker;
                g_SlotLaunchingSinceMs.remove(reqSlot);
                // The host's word now, which may have changed since its config
                // was written (issue #69): every change after reaches it too.
                worker->setMicAllowed(MicUplink::hostAllows());
                sl.clientUniqueId = uid;
                sl.hostUuid = hostUuidCopy;
                sl.sessionToken = sessionToken;
                sl.owner = streamOwner;
                sl.appId = appId;
                // As the worker was told: the ceilings held already.
                sl.videoHeight = cfg["height"].toInt(0);
                sl.videoWidth = cfg["width"].toInt(0);
                sl.screenKey = captureKeyFor(ownerBackend, appId);
                sl.streamNumber = onStream.stream;
                sl.fromThisLan = reqFromThisLan;
                sl.onHostNetwork = reqOnHostNetwork;
                sl.lanHttp = reqLanHttp;
                // An owner's direct stream on a GameStream host: its session
                // there is gone with its worker, which a feed held for the
                // owner's cut waits for (SharedFeed::ownerCut).
                if (!*ownerFed && reqSlot < kOwnerSlots &&
                    provider == QLatin1String("gamestream")) {
                    ++ownerDirectRunning[directKey(hostUuidCopy, appId)];
                    QObject::connect(worker, &StreamWorkerHost::exited, qApp,
                                     [ownerDirectGone, hostUuidCopy, appId]() {
                                         ownerDirectGone(hostUuidCopy, appId);
                                     });
                }
                // An owner's stream on that screen again: the note of a stream
                // left to its guests there goes (MultiSessionGate::HeldStreams).
                heldStreams.forget(hostUuidCopy, sl.screenKey);
                slotsChanged();
                // Outlives the slot — see the declaration.
                g_LastOwnerHostUuid = hostUuidCopy;
                g_LastOwnerAppId = appId;
                // Not a standby on the shared feed: it starts nothing on the
                // host, so the live stream ending beside it says nothing of
                // the host's two sessions (server/OwnerFeed.h).
                if (standby && !*ownerFed)
                    g_LastStandbyStartMs = QDateTime::currentMSecsSinceEpoch();
            };

            // The router hole for this slot, claimed before the child exists
            // so it can be told which external port the browser will aim at.
            // Instant when the slot's hole is already held from an earlier
            // session; one SOAP round trip otherwise; nothing at all (STUN
            // only, as before) when there is no gateway or UPnP is off.
            //
            // A newer /start for this slot may arrive while the router is being
            // asked — a quality switch, a reload. It never saw this worker in
            // the pool, so it could not tear it down; this one stands down
            // instead, before spawning anything.
            // A real display's stream has the other displays off: only that
            // display may be launched until it ends — ours or another one
            // would be shown black, or take its place (VDEXCLALL).
            const QString launchScreenKey = host->backendType == NativeHostBackend::typeName()
                                                ? screenKeyForApp(appId)
                                                : QString();
            const QString keptKey = host->backendType == NativeHostBackend::typeName()
                                        ? VirtualDisplayJob::keptDisplay()
                                        : QString();
            // The owner's card of a display that stream turned off, every
            // refusal above passed (VDGRACE, 16/11/2026): once no stream is
            // left on the display kept — its grace running, or a crash's —
            // and none is launching, the others come back first, through the
            // display job (two /start share one). The launch then starts
            // again from the top, once the card's display is active by the
            // same device path. A standby leg asks nothing of the displays.
            if (!keptKey.isEmpty() && !standby && launchScreenKey.isEmpty() &&
                NativeHostBackend::isDisplayCard(appId) && g_KeptStreamed && g_StartHostAgain) {
                bool launching = false;
                const bool streamed = g_KeptStreamed(keptKey, &launching);
                const QString darkKey = NativeHostBackend::darkDisplayKey(appId);
                if (VirtualDisplay::launchWhileKept(
                        VirtualDisplay::Asker::Owner, keptKey, launchScreenKey, darkKey,
                        streamed || launching) == VirtualDisplay::KeptLaunch::RestoreThenLaunch) {
                    worker->deleteLater();
                    qInfo() << "[Session] display card" << appId
                            << "was turned off by a stream that is gone — the other displays "
                               "back on first";
                    VirtualDisplayJob::instance().restoreLayout([req, respond, appId, darkKey](
                                                                    bool ok, const QString& error) {
                        if (!ok || !VirtualDisplayJob::keptDisplay().isEmpty()) {
                            qWarning().noquote()
                                << "[Session] the other displays did not come back:" << error;
                            respond(HttpResponse::error(
                                409, QStringLiteral(
                                         "The PC's other screens could not be turned back on")));
                            return;
                        }
                        QString why;
                        if (NativeHostBackend::displayKeyForApp(appId, &why) != darkKey) {
                            respond(HttpResponse::error(
                                409, QStringLiteral("That display is no longer connected")));
                            return;
                        }
                        // The server began to quit while the displays came
                        // back: no stream starts (QuitRefusal.h).
                        if (mw::quitting()) {
                            respond(mw::quittingRefusal());
                            return;
                        }
                        g_StartHostAgain(req, respond);
                    });
                    return;
                }
                // Refused while the kept display is streamed, or not one that
                // stream turned off: the refusal below, as before.
            }
            if (host->backendType == NativeHostBackend::typeName() &&
                VirtualDisplay::launchBlockedByKeep(keptKey, launchScreenKey,
                                                    NativeHostBackend::usesVirtualDisplay(appId))) {
                worker->deleteLater();
                respond(HttpResponse::error(
                    409, "The PC's other screens are off for another stream until it ends"));
                return;
            }
            g_SlotLaunchingSinceMs[reqSlot] = QDateTime::currentMSecsSinceEpoch();
            const quint64 generation = ++g_SlotLaunchGeneration[reqSlot];
            auto claimThenStart = [&routerPorts, startWorker, cfg, reqSlot, generation, worker,
                                   respond, standby]() {
                // On the server's shared ports the stream has no port of its
                // own to be forwarded to: the shared ports have their holes.
                // Unless its worker ends up on one of its own all the same.
                if (streamSharesPorts(cfg)) {
                    claimOwnHoleWhenAsked(routerPorts, worker, reqSlot, generation, {});
                    startWorker(withSharedPortsAnnounced(cfg));
                    return;
                }
                routerPorts.claimMediaPort(
                    reqSlot, slotMediaPort(reqSlot), qApp,
                    [&routerPorts, startWorker, cfg, reqSlot, generation, worker, respond,
                     standby](const RouterPortAllocator::Claim& claim, const QString& why) {
                        if (g_SlotLaunchGeneration.value(reqSlot) != generation) {
                            qInfo() << "[Session] Launch on slot" << reqSlot
                                    << "superseded by a newer one while its router hole was "
                                       "claimed — not spawning";
                            worker->deleteLater();
                            if (standby) {
                                respond(HttpResponse::json(
                                    QJsonObject{{"status", QStringLiteral("dual_unavailable")},
                                                {"reason", QStringLiteral("superseded")}},
                                    200));
                            } else {
                                respond(HttpResponse::error(409, "Superseded by a newer launch"));
                            }
                            return;
                        }
                        QJsonObject withHole = cfg;
                        if (claim.external != 0) {
                            withHole["upnpPublicIp"] = routerPorts.announcedPublicIp();
                            withHole["upnpExternalPort"] = static_cast<int>(claim.external);
                        } else {
                            qInfo() << "[Session] No router hole for this stream —" << why;
                        }
                        startWorker(withHole);
                    });
            };

            // "MoonlightWeb Virtual Display" is off between streams: a /start
            // on its card turns it on first — enable, mode, primary — and the
            // worker is spawned once the engine can see it. Several viewers
            // opening it at once share the one operation.
            //
            // "Match my screen" names a size for it: a display nobody sees
            // can be made at the client's own, phone shape and all, instead of
            // the 1080p default. So does any stream larger than that default
            // (a 1440p or 2160p choice, the browser's or a TV's): it gets a
            // desktop of its size rather than 1080p scaled up, or 1080p left
            // as it is under a box (VirtualDisplay::sizeForStream). A smaller
            // stream passes 0 and takes the mode that is there.
            const VirtualDisplay::ModeSize vdSize =
                VirtualDisplay::sizeForStream(reqWidth, reqHeight, reqMatchDisplay);
            const int vdWidth = vdSize.width;
            const int vdHeight = vdSize.height;
            // The other displays off while it runs: allowed by the admin, and
            // chosen in this browser's streaming settings ("others_off"). A
            // browser that never chose sends nothing and gets the PC's
            // inherited default (issue #39).
            const bool vdOthersOff = [&body]() {
                AppSettings settings;
                return VirtualDisplay::ownerWantsOthersOff(
                    settings.virtualDisplayExclusive(), body,
                    settings.virtualDisplayExclusiveInherited());
            }();
            // Its refresh rate, on Windows, is 240 Hz whatever the stream's
            // (decision A of plan framerate-hote, 30/09/2026), or a whole
            // multiple of the client's screen under vddmatch (below). A
            // picture the host renders waits for the compositor's next refresh
            // before the capture sees it: up to a whole frame of a 60 Hz
            // display, 4.2 ms at 240. The stream keeps its own cadence — the
            // client's screen rate under "Auto" — and takes the first present
            // of each of its intervals, so nothing more is encoded or sent.
            // Measured: 6 to 17 ms off the age of what the client shows behind
            // an Arc or an iGPU, neutral behind an RTX (bench §8p.4 sexies).
            // Linux too, where the stream makes the portal's monitor itself and
            // the engine applies the same rule (SessionConfig::virtualRefreshHz).
            // Elsewhere (macOS), the stream's own rate: a display nobody looks
            // at runs at the cadence of the frames it exists to produce;
            // unmeasured (0) leaves the display's default rate.
            //
            // MW_VDD_REFRESH (bench only) sets it apart from both, up to the
            // driver's own 500 Hz. Never set by the product.
            constexpr bool vdFaster = VirtualDisplay::kFasterThanStream;
            const int vdBenchRefresh = qEnvironmentVariableIntValue("MW_VDD_REFRESH");
            int vdRefresh = VirtualDisplay::refreshForStream(reqFps, vdBenchRefresh, vdFaster) *
                            VirtualDisplay::kMilliHz;
            if (host->backendType == NativeHostBackend::typeName() &&
                NativeHostBackend::usesVirtualDisplay(appId)) {
                const char* why = vdBenchRefresh > 0 ? "(MW_VDD_REFRESH)"
                                  : vdFaster         ? "(faster than the stream)"
                                                     : "";
                // Under `vddmatch` (plan glissade, section V; the product's on
                // Windows since 16/10/2026), a whole multiple of the client's
                // screen instead, to the millihertz: 240.000 beats against a
                // "120 Hz" panel that runs at 119.872 and loses a picture
                // every 7.8 s; 239.744 does not. Windows, where the
                // display runs faster than the stream; never over the bench's
                // MW_VDD_REFRESH. A display already on at a rate this process
                // gave it stays at that rate: another stream may be on it.
                QString matchWhy;
                if (vdFaster && vdBenchRefresh <= 0) {
                    mw::native::EncoderTuning vdTuning;
                    int vdGpu = -1;
                    QString vdTuningError;
                    parseEncoderTuningSpec(effectiveTuningSpec(nativeTuningSpec), vdTuning, vdGpu,
                                           vdTuningError);
                    const bool vdMatch = vdTuning.vddMatch < 0 ? VirtualDisplay::kVddMatchProduct
                                                               : vdTuning.vddMatch == 1;
                    if (vdMatch) {
                        const int clientMilliHz = body["client_refresh_mhz"].toInt(0);
                        // Under the rates this host's capture did not hold
                        // (captureHoldReceived above), on a GPU it still has;
                        // the bench's vddmatchmax says it all by itself.
                        int cap = VirtualDisplay::kMatchedRateMaxHz;
                        if (vdTuning.vddMatchMaxHz > 0) {
                            cap = vdTuning.vddMatchMaxHz;
                        } else {
                            QStringList gpus;
                            for (const mw::native::GpuInfo& g :
                                 NativeProbeService::instance().snapshot().gpus)
                                gpus << QString::fromStdString(g.name);
                            cap = VirtualDisplay::matchCapAfterRefusals(
                                cap, appSettings.vddMatchRefused(),
                                QCoreApplication::applicationVersion(), gpus,
                                QDateTime::currentMSecsSinceEpoch());
                        }
                        const bool capLowered =
                            vdTuning.vddMatchMaxHz <= 0 && cap < VirtualDisplay::kMatchedRateMaxHz;
                        const int matched =
                            VirtualDisplay::matchedRefreshMilliHz(clientMilliHz, reqFps, cap);
                        const int active = VirtualDisplayJob::instance().activeRefreshMilliHz();
                        if (active > 0 && VirtualDisplay::probe().active) {
                            vdRefresh = active;
                            matchWhy = QStringLiteral("(vddmatch: already on at that rate)");
                        } else if (matched > 0) {
                            vdRefresh = matched;
                            matchWhy =
                                QStringLiteral("(vddmatch: %1 x the client's %2 Hz%3)")
                                    .arg(matched / clientMilliHz)
                                    .arg(VirtualDisplay::rateText(clientMilliHz))
                                    .arg(capLowered
                                             ? QStringLiteral(", under %1 Hz: the capture did not "
                                                              "hold more on this host")
                                                   .arg(cap)
                                             : QString());
                        } else {
                            matchWhy = QStringLiteral(
                                           "(vddmatch: nothing fits a %1 Hz client, up to %2 Hz)")
                                           .arg(VirtualDisplay::rateText(qMax(0, clientMilliHz)))
                                           .arg(cap);
                        }
                    }
                }
                qInfo().noquote() << "[Session] virtual display at"
                                  << VirtualDisplay::rateText(vdRefresh) << "Hz for a" << reqFps
                                  << "fps stream"
                                  << (matchWhy.isEmpty() ? QString::fromLatin1(why) : matchWhy);
            }
            // HDR asked (the native host asks it whenever this screen can show
            // it): a Mac makes its display EDR-capable then, and only then.
            const bool vdHdr = reqHdr;
            std::function<void()> readyThenStart = claimThenStart;
            if (host->backendType == NativeHostBackend::typeName() &&
                NativeHostBackend::usesVirtualDisplay(appId)) {
                readyThenStart = [claimThenStart, worker, respond, standby, reqSlot, generation,
                                  vdWidth, vdHeight, vdRefresh, vdHdr, vdOthersOff,
                                  askedVirtualGpu]() {
                    VirtualDisplayJob::instance().activate(
                        vdWidth, vdHeight, vdRefresh, vdHdr, vdOthersOff, askedVirtualGpu,
                        [claimThenStart, worker, respond, standby, reqSlot,
                         generation](bool ok, const QString& error) {
                            if (g_SlotLaunchGeneration.value(reqSlot) != generation) {
                                worker->deleteLater();
                                respond(HttpResponse::error(409, "Superseded by a newer launch"));
                                return;
                            }
                            if (!ok) {
                                worker->deleteLater();
                                if (standby) {
                                    respond(HttpResponse::json(
                                        QJsonObject{{"status", QStringLiteral("dual_unavailable")},
                                                    {"reason", error}},
                                        200));
                                } else {
                                    respond(HttpResponse::error(
                                        500,
                                        "The virtual display could not be turned on: " + error));
                                }
                                return;
                            }
                            claimThenStart();
                        });
                };
            }
#ifdef Q_OS_WIN
            if (host->backendType == NativeHostBackend::typeName() &&
                !NativeHostBackend::usesVirtualDisplay(appId)) {
                // Why the other displays go off or stay on, said once per
                // launch: a stream that leaves them on says nothing otherwise.
                const std::optional<bool> said = VirtualDisplay::othersOffChoice(body);
                const QString choice = !said   ? QStringLiteral("none")
                                       : *said ? QStringLiteral("on")
                                               : QStringLiteral("off");
                qInfo().noquote() << "[Session] the other displays: app" << appId << "screen"
                                  << (launchScreenKey.isEmpty() ? QStringLiteral("unknown")
                                                                : QStringLiteral("known"))
                                  << "choice" << choice << "wanted" << vdOthersOff << "standby"
                                  << standby;
            }
            // One of the PC's real displays, the owner's: the other displays
            // off while it streams, when the admin allows it and this browser
            // has not said no — and no other stream runs or is launching,
            // which would lose its picture (VDEXCLALL, 16/11/2026). A standby
            // leg rides its main stream's choice and asks nothing.
            if (host->backendType == NativeHostBackend::typeName() && !standby &&
                !launchScreenKey.isEmpty() && vdOthersOff) {
                const bool otherStream = g_OtherStreamOn && g_OtherStreamOn(reqSlot);
                if (VirtualDisplay::screenOthersGoOff(VirtualDisplay::Asker::Owner, vdOthersOff,
                                                      otherStream)) {
                    readyThenStart = [claimThenStart, launchScreenKey]() {
                        VirtualDisplayJob::instance().keepOnly(
                            launchScreenKey, [claimThenStart](bool ok, const QString& error) {
                                // The stream goes ahead either way: the
                                // displays staying on takes nothing from it.
                                if (!ok)
                                    qWarning().noquote()
                                        << "[Session] the other displays stay on:" << error;
                                // Armed again under this layout: a launch that
                                // ends with no stream still brings them back.
                                if (ok && g_RestoreKeptSoon) g_RestoreKeptSoon(kKeptReleaseGraceMs);
                                claimThenStart();
                            });
                    };
                } else {
                    qInfo() << "[Session] the other displays stay on: another stream runs on "
                               "this PC";
                }
            }
#endif

            // Serialize with whatever still holds this slot's ports: a previous
            // worker child (wait for its process to die) or a legacy in-process
            // relay (wait for its destruction) — same rationale as the deferred
            // start below.
            if (previousWorker) {
                qInfo() << "[Session] Previous slot" << reqSlot
                        << "worker still tearing down — deferring worker start";
                QObject::connect(previousWorker, &QObject::destroyed, qApp, readyThenStart);
            } else if (reqSlot == 0 && g_ActiveRelayRoot) {
                qInfo() << "[Session] Previous in-process relay still tearing down — "
                           "deferring worker start";
                QObject::connect(g_ActiveRelayRoot, &QObject::destroyed, qApp, readyThenStart);
            } else {
                readyThenStart();
            }
            return;
        }

        // ═════════════════════════════════════════════════════════════════════
        // Single attempt for chainMode (transportChain[reqTransportIndex]).
        //
        // The browser owns the fallback loop: when a transport fails to connect,
        // it relaunches with transport_index+1. The full chain is echoed back in
        // the response so the browser knows how far it can go. This is required
        // because the signaling response is sent BEFORE the ICE connection is
        // established — connection failures are only observable on the client.
        // ═════════════════════════════════════════════════════════════════════
        {
            // MediaTrack only carries H.264 → force it if the user selected
            // HEVC/AV1 (MediaTrackRelay cannot encode those).
            VideoCodec effectiveCodec = reqCodec;
            bool codecOverridden = false;
            VideoCodec originalCodec = VideoCodec::Auto;

            if (internalTransport == "webrtc-media" &&
                (effectiveCodec == VideoCodec::HEVC || effectiveCodec == VideoCodec::AV1)) {
                qInfo() << "[Session] MediaTrack attempt but codec is"
                        << AppSettings::videoCodecToString(effectiveCodec)
                        << "- forcing H.264 (MediaTrack only supports H.264)";
                originalCodec = effectiveCodec;
                effectiveCodec = VideoCodec::H264;
                codecOverridden = true;
            }

            auto* session =
                createSession(chainMode, enableIceTcp, std::move(respond), effectiveCodec);
            if (codecOverridden) {
                session->setCodecOverridden(true, originalCodec);
            }
            session->setTransportChain(transportChain, reqTransportIndex);
            session->setTransportDropped(transportDropped);
            // Disable the in-session WS fallback: the browser drives the chain
            // (… → wss is a distinct relaunch, not an in-session reroute).
            session->setAutoMode(true);

            // Serialize with any previous relay still tearing down. The signaling
            // port and the moonlight singleton (one LiStartConnection at a time)
            // are released only when the old relay graph is fully DESTROYED (after
            // the slow moonlight LiStopConnection). Defer start() until then —
            // this is the real fix for "second session won't start": it covers
            // both take-over and a self-disconnect immediately followed by a
            // relaunch. start() then runs on the main thread (qApp context).
            //
            // And before start(), the router hole for slot 0 — see the worker
            // path, generation guard included. The session is looked up through
            // a QPointer: a take-over can have destroyed it while the router
            // was being asked.
            const QPointer<StreamSession> guarded(session);
            const quint64 generation = ++g_SlotLaunchGeneration[0];
            auto claimThenStart = [&routerPorts, guarded, generation]() {
                routerPorts.claimMediaPort(
                    0, slotMediaPort(0), qApp,
                    [&routerPorts, guarded, generation](const RouterPortAllocator::Claim& claim,
                                                        const QString& why) {
                        if (!guarded) return;
                        if (g_SlotLaunchGeneration.value(0) != generation) {
                            qInfo() << "[Session] In-process launch superseded by a newer one "
                                       "while its router hole was claimed — not starting";
                            guarded->deleteLater();
                            return;
                        }
                        if (claim.external != 0)
                            guarded->setUpnpMapping(routerPorts.announcedPublicIp(),
                                                    claim.external);
                        else
                            qInfo() << "[Session] No router hole for this stream —" << why;
                        guarded->start();
                    });
            };
            if (g_ActiveRelayRoot) {
                qInfo() << "[Session] Previous relay" << g_ActiveRelayRoot.data()
                        << "still tearing down — deferring start() until destroyed";
                QObject::connect(g_ActiveRelayRoot, &QObject::destroyed, qApp, claimThenStart);
            } else {
                claimThenStart();
            }
        }
    };
    // The challenges a launch, a Stop and a closing page's ticket are signed
    // over (LaunchGate). Not with the sharing board's: a launch never depends
    // on sharing being built.
    launchGate.registerRoutes(*server.router());

    // "This PC's screen", the card of a session Remote Desktop left without a
    // screen (Windows): opening it brings the session back to the PC's screen,
    // locked, and the stream then starts on its primary display — the lock
    // screen, unlocked from the stream. Nothing else ever brings it back
    // (RemoteDesktopReturn). A launch that finds the session back already (a
    // quality switch, a second tab) streams that display straight away.
    // "This PC's sign-in screen", the card offered in its place, streams the
    // console's sign-in screen instead; once the user has signed in through
    // it, the same card streams the PC's screen the same way.
    // A launch that brought the other displays back first starts again
    // from the top (VDGRACE): see where startHost refuses a launch while a
    // real display is kept.
    // That start was asked for the stream join PIN on its way in: once is
    // enough (StartPin).
    g_StartHostAgain = [startHost](const HttpRequest& req, ResponseCallback respond) {
        startHost(req, std::move(respond), StartPin::Checked::Passed);
    };
    // Quitting: no stream starts, nothing is touched on the host (QuitRefusal.h).
    // Asked before LaunchGate: a launch that cannot succeed spends no challenge
    // and counts no refusal.
    const auto refusedWhileQuitting = [](AsyncRouteHandler inner) -> AsyncRouteHandler {
        return [inner = std::move(inner)](const HttpRequest& req, ResponseCallback respond) {
            if (mw::quitting()) {
                respond(mw::quittingRefusal());
                return;
            }
            inner(req, std::move(respond));
        };
    };
    server.router()->postAsync(
        "/api/hosts/:id/start",
        refusedWhileQuitting(
            launchGate.guardStart([&computerManager, startHost, &startPins, liveStartKeys,
                                   serverPin](const HttpRequest& req, ResponseCallback respond) {
                NvComputer* host = computerManager.getHost(req.pathParams.value("id"));
                const QJsonObject body = QJsonDocument::fromJson(req.body).object();
                const bool native = host && host->backendType == NativeHostBackend::typeName();
                const int appId = body["appId"].toInt(0);
                const bool signInCard = native && appId == NativeHostBackend::signInScreenAppId();
                if (!native ||
                    (appId != NativeHostBackend::remoteDesktopReturnAppId() && !signInCard)) {
                    startHost(req, std::move(respond));
                    return;
                }
                // "This PC's sign-in screen" (RemoteDesktopReturnPolicy): never in a
                // version that does not offer it, never from a kiosk. startHost asks
                // the rest again where the stream starts.
                if (signInCard && (!RemoteDesktopReturnPolicy::kSignInOffered || req.adminLocked)) {
                    respond(HttpResponse::error(
                        req.adminLocked ? 403 : 409,
                        QStringLiteral("This PC's sign-in screen cannot be streamed: ") +
                            (req.adminLocked ? QStringLiteral("not from a kiosk")
                                             : QStringLiteral("this version does not offer it"))));
                    return;
                }
                // The displays come with the session, a moment after it reaches the
                // console: asked again every 100 ms, for up to 3 s.
                const auto streamPrimary = [startHost, req, body,
                                            respond](StartPin::Checked pinChecked) {
                    auto attempt = std::make_shared<std::function<void(int)>>();
                    const std::weak_ptr<std::function<void(int)>> weak = attempt;
                    *attempt = [startHost, req, body, respond, weak, pinChecked](int triesLeft) {
                        QString why;
                        const int appId = NativeHostBackend::primaryDisplayAppId(&why);
                        if (appId > 0) {
                            QJsonObject onScreen = body;
                            onScreen["appId"] = appId;
                            HttpRequest again = req;
                            again.body = QJsonDocument(onScreen).toJson(QJsonDocument::Compact);
                            qInfo().noquote()
                                << "[rdp] streaming this PC's screen (display card" << appId << ")";
                            startHost(again, respond, pinChecked);
                            return;
                        }
                        const auto self = weak.lock();
                        if (triesLeft <= 0 || !self) {
                            respond(HttpResponse::error(
                                503, QStringLiteral(
                                         "This PC's session is back on its screen, locked, but "
                                         "no display showed up: ") +
                                         why));
                            return;
                        }
                        QTimer::singleShot(100, qApp,
                                           [self, triesLeft]() { (*self)(triesLeft - 1); });
                    };
                    (*attempt)(30);
                };
                if (signInCard) {
                    // The session as it is now, not as the last tick saw it: a launch
                    // right after the user signed in through the sign-in screen (the
                    // page starts the card again, StreamEnds::nameFor) streams the
                    // PC's screen, which the session is back on.
                    RemoteDesktopReturn::instance().refreshNow();
                    if (RemoteDesktopReturn::instance().leftByRemoteDesktop())
                        startHost(req, respond);
                    else
                        streamPrimary(StartPin::Checked::No);
                    return;
                }
                if (!RemoteDesktopReturn::instance().leftByRemoteDesktop()) {
                    streamPrimary(StartPin::Checked::No);
                    return;
                }
                // Bringing the session back ends Remote Desktop's: it asks
                // the stream join PIN as a new stream does, whatever the page
                // says (StartPin::asNewStream), before the gate has looked.
                // startHost then asks it no more.
                StartPin::Checked pinChecked = StartPin::Checked::No;
                if (req.multiSession) {
                    StartPin::Ask pinAsk;
                    pinAsk.key = StartPin::Key{
                        StreamOwner::of(req.isThisMachine, HttpServer::streamTokenFromRequest(req)),
                        req.pathParams.value("id"), appId};
                    pinAsk.lanHttp = req.lanHttp;
                    pinAsk.waived = startPins.waives(req, pinAsk.key.owner);
                    pinAsk.expected = serverPin();
                    pinAsk.body = body;
                    pinAsk.addressKey = AuthManager::rateLimitKey(
                        AuthManager::attemptAddress(req.clientAddress, req.headers));
                    bool typed = false;
                    if (auto refused = startPins.check(StartPin::asNewStream(pinAsk),
                                                       liveStartKeys(), &typed)) {
                        respond(*refused);
                        return;
                    }
                    pinChecked = typed ? StartPin::Checked::Typed : StartPin::Checked::Passed;
                }
                RemoteDesktopReturn::instance().bringBack(
                    [streamPrimary, respond, pinChecked](bool ok, const QString& error) {
                        if (!ok) {
                            respond(HttpResponse::error(409, error));
                            return;
                        }
                        streamPrimary(pinChecked);
                    });
            })));

    // Phase 5: Quit running app
    server.router()->postAsync(
        "/api/hosts/:id/quit",
        launchGate.guardQuit([&computerManager, &g_ActiveRelay, &g_ActiveStreamRelay,
                              &g_ActiveMediaTrackRelay, &g_ActiveSession, &g_ActiveClientUniqueId,
                              &g_ActiveSessionToken, &g_ActiveHostUuid, &g_Pool,
                              &g_LiveSunshineUids, &g_DualSupport, &dropPendingHostCancel,
                              &detachWorkerSlot, &appOutlivesStream, &anyOtherSlotLive,
                              &endPlayerSessions, &quitsPerDevice, &quitDeviceApp,
                              &releaseSeatIfIdle, &reapCoopSession, &streamGate, &gateRefusal,
                              &seatRefusal, &ownerTickets, &g_StreamEnds, &streamDesk](
                                 const HttpRequest& req, const ResponseCallback& respond) {
            QString uuid = req.pathParams.value("id");
            qInfo() << "[quit] ENTER — uuid=" << uuid << "relay=" << g_ActiveRelay.data()
                    << "relay valid=" << (!g_ActiveRelay.isNull());

            if (uuid.isEmpty()) {
                qWarning() << "[quit] Empty uuid, returning 400";
                respond(HttpResponse::error(400, "Missing host ID"));
                return;
            }

            NvComputer* host = computerManager.getHost(uuid);
            if (!host) {
                qWarning() << "[quit] Host not found for uuid=" << uuid;
                respond(HttpResponse::error(404, "Host not found"));
                return;
            }
            qInfo() << "[quit] Host found:" << host->name << host->activeAddress.address() << ":"
                    << host->activeHttpsPort;

            // Per-browser unique ID so the cancel targets this browser's own
            // session (must match the one used at /launch). Sanitized to hex.
            QJsonObject qbody = QJsonDocument::fromJson(req.body).object();
            const QString quitUniqueId =
                sanitizeClientUniqueId(qbody["client_uniqueid"].toString());
            // Where each device has a seat of its own, the seat named is the
            // asking device's, or the administrator's call. Before anything of
            // the host is touched.
            if (auto refused = seatRefusal(req, host->uuid, qbody["client_uniqueid"].toString(),
                                           SeatClaims::Use::Quit)) {
                respond(*refused);
                return;
            }
            // Stop pressed while this page waited out a cut: its stream of
            // this host is not held for it any more.
            {
                const QString token = HttpServer::streamTokenFromRequest(req);
                g_StreamEnds.stopDroppedWhere(
                    [&uuid, &token](const StreamEnds::Entry& e) {
                        return !token.isEmpty() && e.hostUuid == uuid &&
                               !ShareManager::isPlayerSlot(e.slot) && e.sessionToken == token;
                    },
                    QDateTime::currentMSecsSinceEpoch());
            }

            // ── Worker-mode sessions ───────────────────────────────────────
            // session_slot present → tear down ONLY that slot's child (the
            // frontend's seamless switcher retires one leg of the dual stream
            // while the other keeps playing). Absent → legacy semantics: stop
            // every slot this uniqueid owns (empty ids keep legacy behaviour).
            // keep_host_session: retire = disconnect only, NO Sunshine /cancel
            // — sessions share the running app, a /cancel would kill the
            // surviving leg's stream too.
            const int quitSlot = qbody.contains("session_slot")
                                     ? qBound(0, qbody["session_slot"].toInt(0), kOwnerSlots - 1)
                                     : -1;
            // Where the app outlives the stream (issue #24), a Stop is a
            // disconnect like Moonlight's: the app keeps running for a later
            // resume, and every guest keeps playing. quit_app — the viewer's
            // "Quit the app when the stream stops" setting — asks for the old
            // Stop, which ends the app for everyone.
            // A TV on plain HTTP stops its own stream and nothing else: never
            // the app under another device or a guest (issue #42).
            bool quitApp = !req.lanHttp && qbody["quit_app"].toBool(false);
            // The page retiring one leg (a relaunch, a seamless switch, a cut),
            // as opposed to its Stop.
            const bool pageRetires = qbody["keep_host_session"].toBool(false);
            bool keepHostSession = pageRetires || (appOutlivesStream(host->uuid) && !quitApp);

            // The authenticated device asking to quit, read the same way /start
            // records it. Empty for localhost.
            const QString quitSessionToken = HttpServer::streamTokenFromRequest(req);

            // The streams this Stop ends, as the loops below pick them: an
            // owner slot of the asking device (one leg, when the page names
            // it), and the app slots of that device on this host.
            const int rawSlot =
                qbody.contains("session_slot") ? qbody["session_slot"].toInt(-1) : -1;
            const auto stopReachesOwnerSlot = [&](int i) {
                const SessionPool::Slot& sl = g_Pool.at(i);
                if (quitSlot >= 0 && i != quitSlot) return false;
                const bool slotOwned = sl.clientUniqueId.isEmpty() || quitUniqueId.isEmpty() ||
                                       quitUniqueId == sl.clientUniqueId;
                if (!slotOwned) {
                    qInfo() << "[quit] Slot" << i << "owned by another uniqueid — skipping";
                    return false;
                }
                // Second, stronger guard: the authenticated device. A browser
                // picks its own uniqueid, so it alone cannot keep one device
                // from ending another's stream once sessions are independent.
                // Either side empty means "unknown" (localhost has no session
                // row), which keeps today's single-owner behaviour intact.
                if (!quitSessionToken.isEmpty() && !sl.sessionToken.isEmpty() &&
                    quitSessionToken != sl.sessionToken) {
                    qInfo() << "[quit] Slot" << i << "belongs to another device session — skipping";
                    return false;
                }
                // A TV: its own slot only, its token on both sides.
                if (req.lanHttp &&
                    (quitSessionToken.isEmpty() || sl.sessionToken != quitSessionToken)) {
                    qInfo() << "[quit] Slot" << i << "is not this TV's — skipping";
                    return false;
                }
                return true;
            };
            const auto stopReachesAppSlot = [&](int i) {
                if (!g_Pool.quitReachesAppSlot(i, host->uuid, quitUniqueId, quitSessionToken,
                                               rawSlot))
                    return false;
                return !req.lanHttp || (!quitSessionToken.isEmpty() &&
                                        g_Pool.at(i).sessionToken == quitSessionToken);
            };

            // Several devices on one stream (issue #68): a Stop is this device
            // leaving. While anyone else still streams the host — another
            // device, one that joined, a guest — the app stays and nobody else
            // is touched: no cancel, no guest sent away, and "Quit the app
            // when the stream stops" is left for the last one out. The
            // administrator's Stop too; stop-session is the way to end them all.
            // The page is told it only left, and how many devices stay when
            // that is known.
            bool onlyLeft = false;
            std::optional<int> othersOnStream;
            if (req.multiSession && !keepHostSession) {
                MultiSessionEnd::Input end;
                end.keyOn = true;
                end.appPerDevice = quitsPerDevice(host->uuid);
                QList<MultiSessionEnd::OtherStream> others;
                for (int i = 0; i < g_Pool.size(); ++i) {
                    const SessionPool::Slot& sl = g_Pool.at(i);
                    if (sl.worker.isNull()) continue;
                    // A slot with no host yet is still setting up: counted, as
                    // anyOtherSlotLive counts it.
                    if (!sl.hostUuid.isEmpty() && sl.hostUuid != host->uuid) continue;
                    const bool own =
                        i < kOwnerSlots ? stopReachesOwnerSlot(i) : stopReachesAppSlot(i);
                    if (!own) others.append({i < kOwnerSlots, sl.clientUniqueId});
                }
                // Another owner of the stream on its way back after a cut has
                // no stream just now, and the app stays for it.
                const bool ownerComesBack =
                    others.isEmpty() && streamDesk &&
                    streamDesk->ownedByAnother(StreamOwner::of(req.isThisMachine, quitSessionToken),
                                               host->uuid);
                end.othersStay = !others.isEmpty() || ownerComesBack;
                if (MultiSessionEnd::leavesOnly(end)) {
                    qInfo() << "[quit] Others still stream this host — this device leaves, the app "
                               "stays";
                    keepHostSession = true;
                    quitApp = false;
                    onlyLeft = true;
                    if (!ownerComesBack) othersOnStream = MultiSessionEnd::othersOnStream(others);
                }
            }

            // Several devices on one stream: a Stop ends the caller's own
            // streams only (MultiSessionGate). The browser's id is the page's
            // word, so it never names a stream to end on its own: one it
            // reaches that is someone else's refuses the whole Stop, its
            // /cancel included. And a Stop that ends the host's app for
            // everyone (the host-wide /cancel below) reaches every stream
            // there, whatever id it names. Asked before anything of the host
            // is touched or remembered.
            if (req.multiSession) {
                const auto ask = [&](bool endsTheApp) {
                    return streamGate(
                        req, host->uuid, MultiSessionGate::Action::Quit,
                        [endsTheApp, &quitUniqueId](const MultiSessionGate::Candidate& c) {
                            return MultiSessionGate::quitReaches(endsTheApp, quitUniqueId,
                                                                 c.device);
                        });
                };
                const bool endsTheApp =
                    !keepHostSession && host->takesHostCancel() && !quitsPerDevice(host->uuid);
                GateCall call = ask(endsTheApp);
                // Only the app's end reached someone else's stream (a start on
                // its way, the stream this process runs itself): the device
                // leaves, and the app stays for them.
                if (endsTheApp && !call.decision.allowed()) {
                    GateCall leaving = ask(false);
                    if (leaving.decision.allowed()) {
                        qInfo() << "[quit] Another's stream is on its way — this device leaves, "
                                   "the app stays";
                        keepHostSession = true;
                        quitApp = false;
                        // A start under way: nobody can say yet how many stay.
                        onlyLeft = true;
                        othersOnStream.reset();
                        call = leaving;
                    }
                }
                if (auto refused = gateRefusal(call)) {
                    qInfo() << "[quit] Refused: it reaches another's stream";
                    respond(*refused);
                    return;
                }
            }

            // The page retiring a standby it saw no picture on: counted only.
            // Whether the host is kept to one session is this server's own
            // call, made from what it saw of that standby (server/DualSupport.h).
            if (qbody["dual_failed"].toBool(false))
                qInfo() << "[quit] the page reported a standby without a picture —"
                        << g_DualSupport.notePageReport() << "this run";

            // Anything that is not a retire ends with a Sunshine /cancel, which
            // kills the app for everyone — so the players invited to this host
            // go first. Their workers must be gone before the owner's last slot
            // ends, or anyOtherSlotLive() would suppress that /cancel and leave
            // the game running with nobody attached. (A retire — keep_host_session
            // — is one leg of the owner's dual stream stepping aside; the app, and
            // every player on it, carries on.)
            //
            // Only the stop of the device whose stream this host carries. One
            // that was taken over may still send a late /quit, and the host's
            // stream — with the guests on it — is another device's by then: it
            // is asked before any slot is touched, while the pool still says
            // who holds what. And only where a stop ends the app: on a host that
            // takes no /cancel (the native host) the guests' picture outlives the
            // owner's stream, and only quitting the app ends it for them.
            const bool hostHeldByAnother =
                g_Pool.hostHeldByAnother(host->uuid, quitSessionToken, quitUniqueId, kOwnerSlots);
            if (hostHeldByAnother)
                qInfo() << "[quit] Host" << host->name
                        << "streams for another device — its guests stay";
            const bool guestsEnd = !req.lanHttp && !keepHostSession && !hostHeldByAnother &&
                                   (host->takesHostCancel() || quitApp);
            if (guestsEnd) endPlayerSessions(host->uuid, ShareManager::EndReason::OwnerStop);

            bool workerStopped = false;
            // The co-op sessions (Wolf) of the slots this Stop ends, read before
            // the detach clears them. Not on a retire: the surviving leg is on
            // the same session.
            QVector<QPair<QString, QString>> stoppedCoop;
            auto takeCoopSession = [&stoppedCoop, keepHostSession](SessionPool::Slot& sl) {
                const QString id = sl.coopSessionId;
                sl.coopSessionId.clear();
                const QPair<QString, QString> entry{sl.hostUuid, id};
                if (!keepHostSession && !id.isEmpty() && !stoppedCoop.contains(entry))
                    stoppedCoop.append(entry);
            };
            for (int i = 0; i < kOwnerSlots; ++i) {
                SessionPool::Slot& sl = g_Pool.at(i);
                if (!sl.worker) continue;
                if (!stopReachesOwnerSlot(i)) continue;
                qInfo() << "[quit] Stopping stream worker slot" << i
                        << (keepHostSession ? "(keeping host session)" : "");
                // The native host's apps outlive their stream (HostAppLauncher);
                // quitting one runs its own way out, when it has one — Steam
                // leaves Big Picture.
                if (quitApp && host->backendType == NativeHostBackend::typeName()) {
                    const QString quitCommand =
                        NativeHostBackend::hostAppFor(sl.appId).value("quit_command").toString();
                    QString why;
                    if (!quitCommand.isEmpty() && !HostAppLauncher::open(quitCommand, &why))
                        qWarning().noquote() << "[quit] the app's quit command failed:" << why;
                    g_HostAppCloseOnRelease.removeAll(quitCommand);
                }
                // Suppressed ended-cleanup: this handler owns the Sunshine
                // /cancel decision (keyed by quitUniqueId below; none at all
                // when retiring) — and the co-op session the ended handler
                // would have closed, gathered here.
                takeCoopSession(sl);
                detachWorkerSlot(i, false);
                workerStopped = true;
                // The owner stopped: no start of theirs rides a feed on a
                // ticket an earlier end left (OwnerFeed::Relaunch).
                if (!pageRetires) ownerTickets.clear();
            }
            // A stream of this device on this host in a slot past the owner's
            // two — an app slot (the virtual display beside Display 1, a second
            // MultiSeat device, a second device on a Wolf) — is this device's
            // too. session_slot is taken as sent here: the owner bound above
            // would turn slot 5 into 1. The page sends the slot's derived id,
            // not always the one its launch carried, so the slot it names from
            // the session that started it is enough (12/11/2026: a second Wolf
            // device's Stop found nothing and left its lobby running).
            for (int i = kOwnerSlots; i < g_Pool.size(); ++i) {
                if (!stopReachesAppSlot(i)) continue;
                SessionPool::Slot& sl = g_Pool.at(i);
                qInfo() << "[quit] Stopping stream worker slot" << i << "(app slot of this device)";
                takeCoopSession(sl);
                detachWorkerSlot(i, false);
                workerStopped = true;
            }
            // A Stop is its device leaving its streams there. The page retiring
            // a leg is not, nor a page that closed (its ticket, or a body that
            // names no device): that one may be reloading.
            if (streamDesk && !pageRetires && !qbody.contains("quit_ticket") &&
                qbody.contains("client_uniqueid"))
                streamDesk->leave(StreamOwner::of(req.isThisMachine, quitSessionToken), host->uuid);
            // The Stop's own end of the co-op sessions those slots held (Wolf),
            // with the lobby each leaves running for nobody. The GameStream
            // /cancel below cannot do it: the session was launched under the
            // seat's certificate, not ours, and Wolf kept it and its lobby
            // after every Stop (UM790Pro, 07-08/11/2026). Not a session a slot
            // still streams — two legs of one seat share it.
            for (const auto& [coopHost, coopId] : stoppedCoop) {
                bool stillStreamed = false;
                for (int i = 0; i < g_Pool.size(); ++i) {
                    const SessionPool::Slot& s = g_Pool.at(i);
                    if (s.worker && s.hostUuid == coopHost && s.coopSessionId == coopId)
                        stillStreamed = true;
                }
                if (stillStreamed)
                    qInfo() << "[quit] Co-op session" << coopId << "still streamed — kept";
                else
                    reapCoopSession(coopHost, coopId, /*ownerStop*/ true);
            }

            // Ownership guard: a client that was taken over by another device may
            // still send a late /quit. The relay teardown below acts on the GLOBAL
            // active relay — which is now the NEW owner's session — so tearing it
            // down would kill the wrong stream. Only stop the relay when this request
            // owns the active session (matching uniqueid). The quitAppAsync below is
            // keyed by uniqueid and harmlessly cancels only the requester's own
            // (already-gone) Sunshine session. Empty ids (localhost) keep legacy
            // behaviour.
            bool ownsSession = g_ActiveClientUniqueId.isEmpty() || quitUniqueId.isEmpty() ||
                               quitUniqueId == g_ActiveClientUniqueId;
            if (!ownsSession) {
                qInfo() << "[quit] Stale quit from non-owner uniqueid=" << quitUniqueId.left(4)
                        << "(active owner=" << g_ActiveClientUniqueId.left(4)
                        << ") — skipping relay teardown";
            }

            // Stop the transport relay first (closes PeerConnection or WS)
            bool relayStopped = false;

            if (ownsSession && g_ActiveRelay) {
                qInfo() << "[quit] WebRTC relay exists, stopping relay=" << g_ActiveRelay.data();
                DataChannelRelay* relay = g_ActiveRelay;
                g_ActiveRelay = nullptr;
                // Explicitly stop the media engine before relay cleanup so its shutdown
                // runs on the main thread, not deferred to the relay destructor.
                if (relay->mediaEngine()) relay->mediaEngine()->stopConnection();
                relay->stop();
                relay->deleteLater();
                relayStopped = true;
            }

            if (ownsSession && g_ActiveMediaTrackRelay) {
                qInfo() << "[quit] MediaTrackRelay exists, stopping relay="
                        << g_ActiveMediaTrackRelay.data();
                MediaTrackRelay* relay = g_ActiveMediaTrackRelay;
                g_ActiveMediaTrackRelay = nullptr;
                // Explicitly stop the media engine before relay cleanup.
                if (relay->mediaEngine()) relay->mediaEngine()->stopConnection();
                relay->stop();
                relay->deleteLater();
                relayStopped = true;
            }

            if (ownsSession && g_ActiveStreamRelay) {
                qInfo() << "[quit] StreamRelay exists, stopping relay="
                        << g_ActiveStreamRelay.data();
                StreamRelay* relay = g_ActiveStreamRelay;
                g_ActiveStreamRelay = nullptr;
                relay->stop();
                relay->deleteLater();
                relayStopped = true;
            }

            // Drop the active-session handle too (its relay was just torn down above)
            // so a later take-over never calls quit() on a session whose relay is
            // already gone. The session shell self-destructs here.
            if (ownsSession && g_ActiveSession) {
                g_ActiveSession->deleteLater();
                g_ActiveSession = nullptr;
                g_ActiveClientUniqueId.clear();
                g_ActiveSessionToken.clear();
                g_ActiveHostUuid.clear();
            }

            if (!relayStopped && !workerStopped) {
                qInfo() << "[quit] No active relay (already stopped or never started)";
            }

            // Retire (keep_host_session): the transport is closed, the Sunshine
            // app session stays alive for the surviving leg — respond directly.
            if (keepHostSession) {
                qInfo() << "[quit] EXIT — retired without Sunshine /cancel";
                // Say at once that the app still runs: the host poll pauses
                // while a stream runs, so its last answer predates the launch.
                // Not while another leg streams — it would only add a request
                // to a host that is encoding.
                if (!anyOtherSlotLive(-1, host->uuid))
                    computerManager.refreshRunningApp(host->uuid);
                // A seat whose game already ended goes back to the pool.
                releaseSeatIfIdle(host->uuid, quitUniqueId);
                QJsonObject quit{{"status", "quit"}};
                // Several devices on one stream: this one only left it.
                if (onlyLeft) {
                    quit["left"] = true;
                    if (othersOnStream) quit["others_on_stream"] = *othersOnStream;
                }
                respond(HttpResponse::json(quit));
                return;
            }

            // Sent here and now, so a /cancel still held for this browser is moot.
            dropPendingHostCancel(quitUniqueId, host->uuid);
            if (quitsPerDevice(host->uuid)) {
                // The device's own seat, under its certificate (see quitDeviceApp).
                g_LiveSunshineUids.remove(quitUniqueId);
                const QString hostUuid = host->uuid;
                quitDeviceApp(
                    hostUuid, quitUniqueId,
                    [respond, releaseSeatIfIdle, hostUuid, quitUniqueId](bool ok, QString why) {
                        if (!ok) {
                            qWarning() << "[quit] Quitting the seat's app failed:" << why;
                            respond(HttpResponse::error(502, "Quit failed: " + why));
                            return;
                        }
                        qInfo() << "[quit] EXIT — the device's seat quit its app";
                        releaseSeatIfIdle(hostUuid, quitUniqueId);
                        respond(HttpResponse::json(QJsonObject{{"status", "quit"}}));
                    });
                return;
            }
            if (!host->takesHostCancel()) {
                // Stopping the worker above was the whole of it.
                g_LiveSunshineUids.remove(quitUniqueId);
                qInfo() << "[quit] EXIT — native host, no Sunshine /cancel";
                respond(HttpResponse::json(QJsonObject{{"status", "quit"}}));
                return;
            }
            qInfo() << "[quit] Sending quitAppAsync to Sunshine ...";
            g_LiveSunshineUids.remove(quitUniqueId);
            auto* identity = IdentityManager::get();
            QNetworkReply* reply = computerManager.http()->quitAppAsync(
                host->activeAddress, host->activeHttpsPort, identity->getCertificate(),
                identity->getPrivateKey(), host->serverCertPem, quitUniqueId);
            qInfo() << "[quit] quitAppAsync reply=" << reply;

            // Wait for quit to complete, then respond
            const QString hostUuid = host->uuid;
            QObject::connect(
                reply, &QNetworkReply::finished, [reply, respond, &computerManager, hostUuid]() {
                    reply->deleteLater();
                    computerManager.refreshRunningApp(hostUuid);
                    if (reply->error() != QNetworkReply::NoError) {
                        qWarning() << "[quit] Sunshine quit failed: error=" << reply->error()
                                   << "errorString=" << reply->errorString();
                        qInfo() << "[quit] EXIT — returning 502";
                        respond(HttpResponse::error(502, "Quit failed: " + reply->errorString()));
                    } else {
                        QByteArray body = reply->readAll();
                        qInfo() << "[quit] Sunshine quit OK, body size=" << body.size()
                                << "body=" << body.left(200);
                        QJsonObject result;
                        result["status"] = "quit";
                        qInfo() << "[quit] EXIT — returning 200 OK";
                        respond(HttpResponse::json(result));
                    }
                });
        }));

    // GET /api/hosts/:id/running-app — which app the host runs right now.
    //
    // Asked of the host, not read from the last poll, which pauses while any
    // stream runs. The browser asks before launching on a host whose app
    // outlives the stream: another app running is a question for the viewer
    // (quit it, or resume it instead), and it has to be asked before /start,
    // whose take-over would already have ended someone else's stream.
    server.router()->getAsync(
        "/api/hosts/:id/running-app",
        [&computerManager, &seatRefusal](const HttpRequest& req, const ResponseCallback& respond) {
            const QString uuid = req.pathParams.value("id");
            if (!computerManager.getHost(uuid)) {
                respond(HttpResponse::error(404, "Host not found"));
                return;
            }
            // The device asking: where devices have seats of their own
            // (MultiSeat), the running app is the one on its seat, and only
            // that device reads it.
            if (auto refused = seatRefusal(req, uuid, req.queryParams.value("client_uniqueid"),
                                           SeatClaims::Use::RunningApp)) {
                respond(*refused);
                return;
            }
            const QString device = sanitizeClientUniqueId(req.queryParams.value("client_uniqueid"));
            computerManager.refreshRunningApp(
                uuid,
                [respond](bool ok, int appId) {
                    if (!ok) {
                        respond(HttpResponse::error(502, "The host did not say which app it runs"));
                        return;
                    }
                    respond(HttpResponse::json(QJsonObject{{"currentGameId", appId}}));
                },
                device);
        });

    // Every stream of a host ends, and every Sunshine session this process
    // knows there is cancelled: stop-session's way, and the idle timeout's.
    // It checks nothing and answers nobody: its callers have decided (the
    // stop-session route after its own checks, the idle sweep), and no route
    // reaches it otherwise. @p endDetail: what every page is told beyond
    // "ended" (TakeoverNotice); empty, the owner's streams quit as by their
    // Stop and the guests are told the owner ended theirs. @p done: once the
    // last cancel came back.
    const auto forceHostDown =
        [&computerManager, &g_Pool, &g_LiveSunshineUids, &detachWorkerSlot,
         &endPlayerSessions](NvComputer* host, ShareManager::EndReason reason,
                             const QJsonObject& endDetail, std::function<void()> done) {
            // This host's guests: the cancels below end their app too.
            endPlayerSessions(host->uuid, reason, endDetail);
            for (int i : g_Pool.slotsOnHost(host->uuid, kOwnerSlots)) {
                if (endDetail.isEmpty())
                    detachWorkerSlot(i, false);
                else
                    detachWorkerSlot(i, false, true, endDetail);
            }

            // Sunshine's /cancel is keyed by the uniqueid that launched the
            // session, so every live one has to be named. The set is emptied
            // either way: whatever is left after this is not ours any more. A
            // trailing empty-uid /cancel sweeps a session this process never saw
            // (a previous run, a crash) — the case the button exists for.
            QStringList cancelQueue;
            if (host->takesHostCancel()) {
                for (const QString& uid : g_LiveSunshineUids)
                    cancelQueue.append(uid);
                cancelQueue.append(QString()); // unscoped sweep, always last
            }
            g_LiveSunshineUids.clear();
            auto* identity = IdentityManager::get();

            // Send the cancels SEQUENTIALLY, and only report "stopped" once the
            // last one has come back. Sunshine's HTTPS server is single-threaded
            // and its session teardown is not instant: firing the cancels
            // concurrently races that teardown, so a leg can return before the
            // app is actually gone. The frontend then re-enables the tile and the
            // next /launch hits a still-running session — which Sunshine answers
            // by blocking, not erroring, so it stalls for the full launch timeout.
            // Serialising and awaiting means the host is genuinely free before the
            // caller can relaunch.
            auto sendNext = std::make_shared<std::function<void()>>();
            *sendNext = [&computerManager, host, identity, cancelQueue, sendNext, done,
                         idx = 0]() mutable {
                if (idx >= cancelQueue.size()) {
                    if (done) done();
                    return;
                }
                const QString uid = cancelQueue.at(idx++);
                auto* reply = computerManager.http()->quitAppAsync(
                    host->activeAddress, host->activeHttpsPort, identity->getCertificate(),
                    identity->getPrivateKey(), host->serverCertPem, uid);
                QObject::connect(reply, &QNetworkReply::finished, reply, [reply, sendNext]() {
                    reply->deleteLater();
                    (*sendNext)();
                });
            };
            (*sendNext)();
        };

    // Whether stop-session ends the streams of a host where everyone on it
    // shares its app (not quitsPerDevice), and the refusal when it does not:
    // the gate first (MultiSessionGate, every stream of the host in reach),
    // then a device that joined, which is somebody else's stream too though it
    // plays in a guest's slot, and so is one whose start is under way: only
    // the administrator ends them (issue #68). A guest of the owner's
    // invitation goes with the owner's stream, as ever. The route asks it with
    // @p log; the host list asks it without (hostStreamsSeen), and the gate's
    // reading comes back with it.
    struct StopSessionCheck
    {
        GateCall call;
        std::optional<HttpResponse> refusal;
    };
    const auto stopSessionCheck = [&streamGate, &gateRefusal, &shareManager, &g_Pool, &streamDesk,
                                   thisPcStops](const HttpRequest& req, const QString& hostUuid,
                                                bool log) {
        StopSessionCheck out;
        out.call = streamGate(req, hostUuid, MultiSessionGate::Action::StopSession, nullptr, log);
        out.refusal = gateRefusal(out.call);
        if (out.refusal) return out;
        QList<MultiSessionEnd::JoinedSeat> joined;
        for (int i = kOwnerSlots; i < kTotalSlots; ++i) {
            if (!shareManager.isBooth(i) || shareManager.hostForSlot(i) != hostUuid) continue;
            joined.append({!g_Pool.at(i).worker.isNull(), shareManager.joinedAt(i)});
        }
        // Another owner of a stream there, up or on its way back after a cut.
        const bool administrator = SeatClaims::adminEscape(req) || thisPcStops(req, hostUuid);
        if (MultiSessionEnd::stopSessionRefused(true, administrator, joined,
                                                QDateTime::currentSecsSinceEpoch()) ||
            (!administrator && streamDesk &&
             streamDesk->ownedByAnother(out.call.requester, hostUuid))) {
            if (log) qInfo() << "[stop-session] Refused: a device that joined streams this host";
            out.refusal = HttpResponse::json(
                QJsonObject{{QStringLiteral("error"), QStringLiteral("not_your_stream")}}, 403);
        }
        return out;
    };

    // The host list's word on the streams of a host where everyone on it
    // shares its app, several devices on one stream (issue #68): how many are
    // not the asking device's own (others_streaming), and whether its
    // stop-session would end them (stop_offered). Said only to the
    // administrator and to an owner with a stream there, or whose stream its
    // guests hold now (MultiSessionGate::concernedBy); never to a TV on plain
    // HTTP, nor to a device whose stream there is the sign-in screen. No
    // client_uniqueid is read: the asking device is its session. Decides
    // nothing, writes no gate line.
    hostStreamsSeen = [&quitsPerDevice, &stopSessionCheck, &g_Pool, isOwnerSlot,
                       thisPcStops](const HttpRequest& req, const QString& hostUuid) {
        QJsonObject out;
        if (!req.multiSession || hostUuid.isEmpty() || quitsPerDevice(hostUuid)) return out;
        const StopSessionCheck check = stopSessionCheck(req, hostUuid, false);
        bool own = false;
        bool signInOnly = true;
        for (int i = 0; i < g_Pool.size(); ++i) {
            const SessionPool::Slot& sl = g_Pool.at(i);
            if (!isOwnerSlot(i) || !g_Pool.live(i) || sl.hostUuid != hostUuid ||
                !check.call.requester.sameAs(sl.owner))
                continue;
            own = true;
            if (sl.appId != NativeHostBackend::signInScreenAppId()) signInOnly = false;
        }
        if (!MultiSessionGate::othersStreamingShown(req.multiSession, req.lanHttp,
                                                    own && signInOnly) ||
            !MultiSessionGate::concernedBy(
                check.call.requester, SeatClaims::adminEscape(req) || thisPcStops(req, hostUuid),
                check.call.inReach))
            return out;
        out[QStringLiteral("others_streaming")] =
            MultiSessionGate::othersStreaming(check.call.requester, check.call.inReach);
        out[QStringLiteral("stop_offered")] = !check.refusal.has_value();
        return out;
    };

    // POST /api/hosts/:id/stop-session — the escape hatch.
    //
    // The normal Stop is scoped to a browser's own session: it needs a live view
    // that knows its slot and uniqueid. When the owner cannot get back to their
    // stream — tab killed, machine rebooted, players holding the session open —
    // nothing in the UI can end the app any more, and Sunshine keeps it running.
    // This one is deliberately unscoped as to who: it drops every slot on this
    // host and cancels every Sunshine session we know to be live there,
    // whoever started it. Never another host's stream: a native stream left
    // running while a Sunshine session on the same PC is closed must survive.
    server.router()->postAsync(
        "/api/hosts/:id/stop-session",
        launchGate.guardStop([&computerManager, &g_Pool, &g_LiveSunshineUids, &detachWorkerSlot,
                              &forceHostDown, &quitsPerDevice, &quitDeviceApp, &releaseSeatIfIdle,
                              &streamGate, &gateRefusal, &seatRefusal, &stopSessionCheck](
                                 const HttpRequest& req, const ResponseCallback& respond) {
            NvComputer* host = computerManager.getHost(req.pathParams.value("id"));
            if (!host) {
                respond(HttpResponse::error(404, "Host not found"));
                return;
            }

            // Several devices on one stream: someone else's streams on this host
            // are never ended by this, unless the administrator asks
            // (MultiSessionGate). Where each device has a seat of its own, the
            // asking device's seat only; elsewhere, stopSessionCheck.
            if (req.multiSession && quitsPerDevice(host->uuid)) {
                const QJsonObject body = QJsonDocument::fromJson(req.body).object();
                const QString seat = sanitizeClientUniqueId(body["client_uniqueid"].toString());
                const GateCall call =
                    streamGate(req, host->uuid, MultiSessionGate::Action::StopSession,
                               [&seat](const MultiSessionGate::Candidate& c) {
                                   return seat.isEmpty() || c.device == seat;
                               });
                if (auto refused = gateRefusal(call)) {
                    respond(*refused);
                    return;
                }
            } else if (req.multiSession) {
                if (auto refused = stopSessionCheck(req, host->uuid, true).refusal) {
                    respond(*refused);
                    return;
                }
            }
            const auto endSlot = [&](int i) { detachWorkerSlot(i, false); };

            // A host where each device has its own seat: "Quit" is the asking
            // device's, on its seat. Its streams end, its seat's app is quit
            // under the seat's certificate, and nothing of another device's —
            // nor the machine's own GameStream server — is touched.
            if (quitsPerDevice(host->uuid)) {
                const QString uid = sanitizeClientUniqueId(
                    QJsonDocument::fromJson(req.body).object()["client_uniqueid"].toString());
                if (uid.isEmpty()) {
                    respond(HttpResponse::error(
                        400, "client_uniqueid is required: each device has its own seat here"));
                    return;
                }
                // The asking device's own seat, or the administrator's call.
                if (auto refused = seatRefusal(
                        req, host->uuid,
                        QJsonDocument::fromJson(req.body).object()["client_uniqueid"].toString(),
                        SeatClaims::Use::Quit)) {
                    respond(*refused);
                    return;
                }
                qInfo() << "[stop-session] Quitting the app on this device's seat";
                for (int i = 0; i < g_Pool.size(); ++i) {
                    const SessionPool::Slot& sl = g_Pool.at(i);
                    if (sl.worker && sl.hostUuid == host->uuid && sl.clientUniqueId == uid)
                        endSlot(i);
                }
                g_LiveSunshineUids.remove(uid);
                const QString hostUuid = host->uuid;
                quitDeviceApp(
                    hostUuid, uid,
                    [&computerManager, respond, releaseSeatIfIdle, hostUuid, uid](bool ok,
                                                                                  QString why) {
                        if (!ok) qWarning() << "[stop-session] Seat quit failed:" << why;
                        computerManager.refreshRunningApp(
                            hostUuid,
                            [respond, releaseSeatIfIdle, hostUuid, uid](bool known, int appId) {
                                QJsonObject out{{"status", QStringLiteral("stopped")}};
                                if (known) out["currentGameId"] = appId;
                                releaseSeatIfIdle(hostUuid, uid);
                                respond(HttpResponse::json(out));
                            },
                            uid);
                    });
                return;
            }

            qInfo() << "[stop-session] Forcing the host session down";
            forceHostDown(host, ShareManager::EndReason::OwnerStop, QJsonObject(),
                          [&computerManager, host, respond]() {
                              // Read back what the host runs now, so the card stops
                              // offering to resume at once. Sunshine's /cancel is
                              // synchronous, so this is 0 unless the app would not die.
                              const QString hostUuid = host->uuid;
                              computerManager.refreshRunningApp(
                                  hostUuid, [respond](bool ok, int appId) {
                                      QJsonObject out{{"status", QStringLiteral("stopped")}};
                                      if (ok) out["currentGameId"] = appId;
                                      respond(HttpResponse::json(out));
                                  });
                          });
        }));

    // ── The idle timeout (session_idle_timeout_minutes, issue #68) ─────────────────
    //
    // Under --noadmin, a stream nobody used for that long ends, and the app it
    // runs closes: every stream of the host where everyone on it shares the
    // app, the device's own seat where each device runs its own. Outside a
    // kiosk, with several devices on one stream, only the streams their owner
    // left to their guests, an owner's own never (IdleSweep::sweptGroups). "Used"
    // is a key, the mouse, a finger or a pad the stream's input policy let
    // through (InputActivity), on any stream of the group: a view-only guest,
    // or a page talking on its own, keeps nothing up. A start under way keeps
    // its host. Every page is told why. Streams that run in this process
    // rather than in a worker (stream_worker_enabled off) are not swept.
    //
    // And, whatever the mode, the seat of a device that joined a stream and
    // went without leaving is freed after two minutes with no stream on it,
    // so it does not count against the seven.
    //
    // Every time here is this process's own, on its steady clock, taken as it
    // heard of a stream or of its input (InputActivity::monotonicMs).
    IdleSweep::EmptySeats emptyJoinedSeats;
    auto* idleSweep = new QTimer(&app);
    idleSweep->setInterval(InputActivity::kReportMs);
    QObject::connect(
        idleSweep, &QTimer::timeout, &app,
        [&computerManager, &g_Pool, &g_LiveSunshineUids, &shareManager, &appSettings,
         &startsInFlight, &emptyJoinedSeats, &detachWorkerSlot, &noteEndedBy, &forceHostDown,
         &quitsPerDevice, &quitDeviceApp, &releaseSeatIfIdle, adminLocked, &server, &heldStreams,
         &pruneHeldStreams, &joinedLevels, isOwnerSlot, &startPins, liveStartKeys,
         revokeUnjoinedOnNewPin]() {
            const qint64 nowMs = InputActivity::monotonicMs();
            // The start passes: a stream that runs keeps its own; one gone
            // for more than StartPin::kGraceMs goes.
            startPins.sweep(liveStartKeys());
            // A PIN put in the settings file by hand is seen here too.
            revokeUnjoinedOnNewPin();

            // A level chosen for the devices that join a stream that is no
            // longer up, or is up under another owner now: gone. Up as the
            // join finds it (joinStreamOf): its owner's slot, or a guest's
            // seat still on it once the owner left it to them.
            joinedLevels.prune(
                [&g_Pool, isOwnerSlot](const QString& hostUuid, const StreamOwner& owner) {
                    for (int i = 0; i < g_Pool.size(); ++i) {
                        const SessionPool::Slot& sl = g_Pool.at(i);
                        if (!sl.worker || sl.hostUuid != hostUuid) continue;
                        if ((isOwnerSlot(i) ? sl.owner : sl.streamOwner).sameAs(owner)) return true;
                    }
                    return false;
                });

            // Starts under way; one older than the gate's window answers no more.
            QSet<QString> pendingHosts;
            QSet<int> pendingSeats;
            for (auto it = startsInFlight.begin(); it != startsInFlight.end();) {
                if (nowMs - it->sinceMs > kGatePendingMs) {
                    it = startsInFlight.erase(it);
                    continue;
                }
                pendingHosts.insert(it->hostUuid);
                if (it->slot >= 0) pendingSeats.insert(it->slot);
                ++it;
            }

            // Seats of devices that joined, gone without leaving.
            QList<IdleSweep::Seat> seats;
            for (int i = kOwnerSlots; i < kTotalSlots; ++i)
                if (shareManager.isBooth(i))
                    seats.append({i, !g_Pool.at(i).worker.isNull(), pendingSeats.contains(i),
                                  shareManager.joinedAt(i)});
            for (int slot : emptyJoinedSeats.abandoned(seats, nowMs)) {
                Logger::info(QStringLiteral("[Join] Slot %1: the device that joined went without "
                                            "leaving — seat freed")
                                 .arg(slot));
                shareManager.deactivate(slot, ShareManager::EndReason::GuestLeft);
            }

            // The seats a stream PIN made exist by multi_session_enabled alone:
            // with it off they end, and so do the notes of streams left to
            // guests. Then the notes of screens no guest is on any more.
            {
                QList<std::pair<int, bool>> joined;
                for (int i = kOwnerSlots; i < kTotalSlots; ++i)
                    joined.append({i, shareManager.isBooth(i)});
                for (int slot :
                     MultiSessionGate::seatsEndingWithoutKey(server.multiSession(), joined)) {
                    Logger::info(QStringLiteral("[Join] Slot %1: several devices on one stream is "
                                                "off — seat ended")
                                     .arg(slot));
                    if (g_Pool.at(slot).worker) detachWorkerSlot(slot, false, true);
                    shareManager.deactivate(slot, ShareManager::EndReason::StreamEnded);
                }
                if (!server.multiSession()) heldStreams.clear();
                pruneHeldStreams();
            }

            // Under --noadmin every stream; otherwise, with several devices on one
            // stream, those their owner left to their guests (IdleSweep::sweptGroups).
            const bool keyOn = server.multiSession();
            const int fileMinutes = appSettings.sessionIdleTimeoutMinutes();
            const int minutes = IdleSweep::sweptMinutes(adminLocked, keyOn, fileMinutes);
            if (minutes <= 0) return;

            // What ends together: the host, a device's own seat on it, or the
            // host's guests (IdleSweep::groupOf).
            QList<IdleSweep::Stream> live;
            QHash<QString, QList<int>> slotsOf;
            QHash<QString, QString> uidOf;
            QSet<QString> guestGroups;
            QSet<QString> pendingGroups;
            QSet<QString> hostsWithOwner;
            for (int i = 0; i < g_Pool.size(); ++i) {
                const auto* worker = g_Pool.workerAs<StreamWorkerHost>(i);
                if (!worker) continue;
                const SessionPool::Slot& sl = g_Pool.at(i);
                const QString hostUuid =
                    !sl.hostUuid.isEmpty() ? sl.hostUuid : shareManager.hostForSlot(i);
                if (hostUuid.isEmpty()) continue;
                const IdleSweep::Group group =
                    IdleSweep::groupOf(hostUuid, quitsPerDevice(hostUuid),
                                       i < kOwnerSlots || i >= kTotalSlots, sl.clientUniqueId);
                live.append({group, worker->lastInputMs(), worker->createdMs()});
                if (i < kOwnerSlots || i >= kTotalSlots) hostsWithOwner.insert(hostUuid);
                slotsOf[group.key].append(i);
                uidOf.insert(group.key, sl.clientUniqueId);
                if (group.guests) guestGroups.insert(group.key);
                // A start under way on the host keeps every stream of it.
                if (pendingHosts.contains(hostUuid)) pendingGroups.insert(group.key);
            }

            // The groups held by guests alone: no owner's stream left on their host.
            QSet<QString> heldGroups;
            for (const IdleSweep::Stream& st : live)
                if (!hostsWithOwner.contains(IdleSweep::hostOf(st.group.key)))
                    heldGroups.insert(st.group.key);
            for (const QString& group : IdleSweep::sweptGroups(
                     adminLocked, keyOn, fileMinutes, live, heldGroups, nowMs, pendingGroups)) {
                const QString hostUuid = IdleSweep::hostOf(group);
                const QJsonObject why = TakeoverNotice::idleEnd(minutes);
                for (int i : slotsOf.value(group))
                    noteEndedBy(i, ConnectionHistory::EndedBy::Server);
                NvComputer* host = computerManager.getHost(hostUuid);
                if (guestGroups.contains(group)) {
                    // The guests of a host where each device runs its own app:
                    // their streams, and nothing of a seat's app (a guest
                    // never closes the app, issue #68).
                    Logger::info(QStringLiteral("[Idle] Nobody used the guests' streams on host "
                                                "%1 for %2 min — ending them")
                                     .arg(hostUuid)
                                     .arg(minutes));
                    for (int i : slotsOf.value(group))
                        detachWorkerSlot(i, false, true, why);
                    continue;
                }
                if (group != hostUuid) {
                    const QString uid = uidOf.value(group);
                    // A device's own seat: its streams, and its seat's app.
                    Logger::info(QStringLiteral("[Idle] Nobody used a device's stream on host %1 "
                                                "for %2 min — ending it and quitting its app")
                                     .arg(hostUuid)
                                     .arg(minutes));
                    for (int i : slotsOf.value(group))
                        detachWorkerSlot(i, false, true, why);
                    g_LiveSunshineUids.remove(uid);
                    quitDeviceApp(hostUuid, uid,
                                  [releaseSeatIfIdle, hostUuid, uid](bool ok, QString failure) {
                                      if (!ok) qWarning() << "[Idle] Seat quit failed:" << failure;
                                      releaseSeatIfIdle(hostUuid, uid);
                                  });
                    continue;
                }
                Logger::info(QStringLiteral("[Idle] Nobody used the stream on host %1 for %2 min "
                                            "— ending it and closing the app")
                                 .arg(hostUuid)
                                 .arg(minutes));
                if (!host) {
                    // The host left the list: its streams end all the same.
                    for (int i : slotsOf.value(group))
                        detachWorkerSlot(i, false, true, why);
                    continue;
                }
                forceHostDown(host, ShareManager::EndReason::IdleTimeout, why,
                              [&computerManager, hostUuid]() {
                                  computerManager.refreshRunningApp(hostUuid);
                              });
            }
        });
    idleSweep->start();

    // ── Rendezvous line ──────────────────────────────────────────────────────
    //
    // The outbound connection that replaces the sub-domain: while it is held,
    // this machine is reachable at https://stream.{domain}/{id}; when it is
    // down, it simply is not. Nothing is published and nothing is polled.
    //
    // It follows internet_access_enabled, and that is the whole point of the
    // switch. The line tells a third party that this machine is online and
    // shows it a residential address on the socket — exactly the class of thing
    // the user opted into, so refusing consent must leave it closed, like every
    // other opening.
    RendezvousClient rendezvous(&appSettings);

    QObject::connect(&rendezvous, &RendezvousClient::onlineChanged, &app, [&](bool online) {
        qInfo() << "[main] rendezvous line" << (online ? "up" : "down")
                << (online ? rendezvous.entryUrl() : QString());
    });

    // The switch being on is not enough. A consent recorded for the retired DNS
    // mechanism left it on, and it never described an outbound line announcing
    // this machine — so the gate InternetAccessManager stops at applies here for
    // exactly the same reason.
    auto rendezvousShouldRun = [&]() {
        return appSettings.internetAccessEnabled() && !internetAccess.consentRequired();
    };

    // Everything below this line that the rendezvous touches lives further down;
    // it is declared here because the sharing deps need it, and a lambda holding
    // a reference to an object that does not exist yet is undefined behaviour.

    // ── Session sharing: the player side of the stream lifecycle ───────────
    // A player never launches anything: they resume into the app the owner is
    // already streaming, on a slot of their own. Everything that is not the
    // resolution is decided here — the browser on the other end is a stranger's.

    // The owner's live context (host + app), taken from an owner slot that is
    // up. Empty uuid means nothing is running and no player can join. The device
    // asking (its session) and the host its board is about decide which slot:
    // that device's own stream of that host first, so an owner streaming two
    // machines from two devices invites each guest to the machine they asked
    // from (SessionPool::ownerSlotFor).
    auto ownerContext = [&g_Pool, &g_LiveSunshineUids](const QString& session,
                                                       const QString& wantedHost) {
        const int i = g_Pool.ownerSlotFor(session, wantedHost, kOwnerSlots);
        if (i >= 0) return std::pair<QString, int>{g_Pool.at(i).hostUuid, g_Pool.at(i).appId};
        // No owner leg left — they pressed Leave, or their stream dropped. While
        // the session is still held on Sunshine, the app is still up: fall back
        // to what it was, on that host. Otherwise nothing runs, and the board's
        // own choice of host and app decides (S9.2, 11/10: the last stream's
        // display won over the one the owner had just picked, for every
        // invitation after it).
        if (!g_LastOwnerHostUuid.isEmpty() && !g_LiveSunshineUids.isEmpty() &&
            (wantedHost.isEmpty() || wantedHost == g_LastOwnerHostUuid))
            return std::pair<QString, int>{g_LastOwnerHostUuid, g_LastOwnerAppId};
        return std::pair<QString, int>{};
    };

    // What a guest would get by pressing Join, resolved on the host their
    // invitation is bound to. Not "is the owner watching": Leave
    // (keep_host_session) takes the owner's leg down without a /cancel exactly
    // so the guests carry on, and g_LiveSunshineUids is the registry of sessions
    // we hold and have not cancelled. This mirrors startPlayerStream's
    // resolution on purpose, so the page never promises a launch the join then
    // turns into a resume, or the other way round.
    auto joinTarget = [&g_Pool, &g_LiveSunshineUids, &shareManager,
                       &computerManager](int slot) -> std::pair<QString, bool> {
        const QString hostUuid = shareManager.hostForSlot(slot);
        if (hostUuid.isEmpty()) return {};
        int appId = shareManager.appForSlot(slot);
        bool live = false;
        for (int i = 0; i < kOwnerSlots; ++i)
            if (g_Pool.at(i).worker && g_Pool.at(i).hostUuid == hostUuid) {
                appId = g_Pool.at(i).appId;
                live = true;
                break;
            }
        if (!live && g_LastOwnerHostUuid == hostUuid && !g_LiveSunshineUids.isEmpty()) {
            if (appId <= 0) appId = g_LastOwnerAppId;
            live = true;
        }
        QString name;
        NvComputer* host = computerManager.getHost(hostUuid);
        if (host && appId > 0)
            for (const NvApp& app : host->appList)
                if (app.id() == appId) {
                    name = app.name();
                    break;
                }
        return {name, !live};
    };

    ShareRoutesDeps shareDeps;
    shareDeps.joinTarget = joinTarget;
    shareDeps.statsReporting = [&appSettings]() { return appSettings.sessionMetricsAllowed(); };
    shareDeps.guestPicture = [&computerManager, &appSettings](const QString& hostUuid) {
        ShareRoutesDeps::GuestPicture picture;
        NvComputer* host = computerManager.getHost(hostUuid);
        // The hosts whose guests share one feed: the native host and a plain
        // GameStream host.
        if (host &&
            sharedfeedrules::opensFor(sharedfeedrules::providerOf(host->backendType),
                                      SharedFeed::enabled(appSettings.sharedFeedEnabled()))) {
            picture.shared = true;
            // One feed, one height: the owner's. Without it each guest has an
            // encoder of their own and picks, as on every other host (issue
            // #67); the engine never upscales a guest's rung past its display.
            picture.ownerHeight = picture.shared;
        }
        return picture;
    };
    shareDeps.currentOwnerContext = ownerContext;
    // Off the tunnel the cookie is all a request carries; the board's rows that
    // hand out a guest's way in ask the session's pairing key for a proof there
    // (OwnerProof). Through the tunnel the line proved that key already.
    shareDeps.ownerProofKey = [&authManager](const HttpRequest& req) {
        if (req.viaTunnel) return QByteArray();
        return authManager.sessionPairingKey(HttpServer::sessionTokenFromRequest(req));
    };
    shareDeps.hostKeyId = [&appSettings]() {
        return PairingCrypto::keyId(appSettings.hostSigningPublicKey());
    };
    shareDeps.ownerWatching = [&g_Pool](const QString& hostUuid) {
        for (int i = 0; i < kOwnerSlots; ++i)
            if (g_Pool.at(i).worker && g_Pool.at(i).hostUuid == hostUuid) return true;
        return false;
    };
    shareDeps.hostAppExists = [&computerManager](const QString& hostUuid, int appId) {
        NvComputer* host = computerManager.getHost(hostUuid);
        if (!host || appId <= 0) return false;
        // An empty list means the host has not been polled yet, not that it has
        // no apps — do not refuse an invitation over a cache that never filled.
        if (host->appList.isEmpty()) return true;
        for (const NvApp& app : host->appList)
            if (app.id() == appId) return true;
        return false;
    };
    shareDeps.machineName = []() {
#ifdef Q_OS_WIN
        wchar_t buf[256];
        DWORD sz = static_cast<DWORD>(sizeof(buf) / sizeof(wchar_t));
        if (GetComputerNameW(buf, &sz)) return QString::fromWCharArray(buf, static_cast<int>(sz));
        return qEnvironmentVariable("COMPUTERNAME", QStringLiteral("PC"));
#else
        return QHostInfo::localHostName();
#endif
    };
    // The address a guest opens. One form, and the same one everybody else uses
    // to reach this machine.
    //
    // It used to be the public sub-domain, and a legacy instance still has one.
    // It is not offered here any more, for the reason the entry points below
    // give at length: two live addresses for one machine is an invitation to
    // hand out the one that stops renewing in January 2027 — and a share link is
    // precisely the address that leaves this machine and lives in somebody
    // else's chat window for weeks.
    //
    // The invitation travels in the FRAGMENT. A browser never sends that to the
    // server it fetched the page from, so the introduction server sees which
    // machine is wanted — it has to, that is the whole of its job — and not the
    // token to it. In the path it would be in that server's request line, and
    // from there in whatever it logs. The bootstrap carries it across the
    // handover for the same reason, and hands it to the application there.
    //
    // Not gated on the line being up at this instant, deliberately, and this is
    // where it differs from remoteLink() further down. That link is spent
    // the moment it is used, so handing out one that cannot work loses it. An
    // invitation is opened later — tonight, tomorrow — and refusing to mint one
    // over a thirty-second blip would be absurd. The board says when the machine
    // is not answering; the link itself stays valid and stays the same
    // characters.
    shareDeps.playerLink = [&rendezvous, rendezvousShouldRun](const QString& token) -> QString {
        if (!rendezvousShouldRun()) return {};
        // Empty until the identifier has been claimed: an address that answers
        // to nobody is worse than no address.
        const QString entry = rendezvous.entryUrl();
        if (entry.isEmpty()) return {};
        // The token alone. It used to be spelled out as "#p=/p&t=<token>", and
        // the first half of that said nothing the second half did not: the
        // guest page is the only page an invitation is ever for, so the
        // bootstrap infers it. Five characters off something a person pastes
        // into a message, and one thing in the link instead of two.
        return entry + QStringLiteral("#t=") + QString::fromLatin1(QUrl::toPercentEncoding(token));
    };
    shareDeps.remoteReachable = [&rendezvous]() { return rendezvous.isOnline(); };
    // The Sunshine identity of each player slot's latest join. A join on a later
    // rung of the transport chain is the same browser coming back after the
    // previous rung failed, and reuses it — the app session that rung left
    // behind is /resumed, not launched a second time over itself.
    QHash<int, QString> g_PlayerUids;
    // Who that latest join was (ShareManager::joinIdentity): the uid goes only
    // to the same invitation on the same device.
    QHash<int, QString> g_PlayerJoiners;
    // An invited player's router hole lasts as long as the guest does, not as
    // long as the process (an owner's slot keeps its hole until exit). Taken
    // off the router once the slot has had no worker for the same grace a
    // chain relaunch gets; a new start on the slot calls it off.
    QHash<int, QPointer<QTimer>> g_GuestHoleRelease;
    auto releaseGuestHoleSoon = [&g_GuestHoleRelease, &routerPorts, &g_Pool](int slot) {
        if (QTimer* pending = g_GuestHoleRelease.value(slot)) pending->deleteLater();
        auto* timer = new QTimer(qApp);
        timer->setSingleShot(true);
        g_GuestHoleRelease.insert(slot, timer);
        QObject::connect(timer, &QTimer::timeout, qApp,
                         [timer, slot, &g_GuestHoleRelease, &routerPorts, &g_Pool]() {
                             timer->deleteLater();
                             if (g_GuestHoleRelease.value(slot) != timer) return;
                             g_GuestHoleRelease.remove(slot);
                             // Back on the slot since: the hole is in use.
                             if (g_Pool.at(slot).worker) return;
                             routerPorts.releaseMediaPort(slot);
                         });
        timer->start(kHostCancelGraceMs);
    };
    auto keepGuestHole = [&g_GuestHoleRelease](int slot) {
        if (QTimer* pending = g_GuestHoleRelease.take(slot)) pending->deleteLater();
    };
    // A worker a guest left is out of the slot at once but still holds the
    // slot's ports until its process is gone. A join that follows straight
    // away — the codec fallback leaves, then rejoins — waits for it.
    QHash<int, QPointer<StreamWorkerHost>> g_PlayerRetiring;

    // A guest's Sunshine session, /cancelled once nothing else streams its
    // host — the app is shared — and held back for the grace: a guest that
    // went is usually one rung of its transport chain, or its codec fallback,
    // and the next join /resumes this uid (startPlayerStream drops it). The
    // native host has no app to keep, and nothing to /cancel.
    auto cancelGuestHostSessionSoon = [&g_PendingHostCancels, &dropPendingHostCancel,
                                       &g_LiveSunshineUids, &computerManager, &anyOtherSlotLive,
                                       &appOutlivesStream, &g_Pool](
                                          int slot, const QString& boundHost, const QString& uid,
                                          int graceMs = kHostCancelGraceMs) {
        NvComputer* host = computerManager.getHost(boundHost);
        const bool othersStay = anyOtherSlotLive(slot, boundHost);
        if (!host || uid.isEmpty() || othersStay) {
            g_LiveSunshineUids.remove(uid);
            return;
        }
        // The last guest leaving is not a reason to end the owner's game: the
        // owner may have stepped away (Stop) and resume it later. A device
        // that joined is a guest here: it never closes the app (issue #68).
        if (!MultiSessionEnd::closesApp(MultiSessionEnd::Leaver::Guest, othersStay, false,
                                        appOutlivesStream(boundHost))) {
            qInfo() << "[share] Last guest left — the app keeps running for the owner";
            computerManager.refreshRunningApp(boundHost);
            return;
        }
        dropPendingHostCancel(uid, boundHost);
        // The native host has no GameStream server to /cancel.
        if (!host->takesHostCancel()) {
            g_LiveSunshineUids.remove(uid);
            return;
        }
        auto* timer = new QTimer(qApp);
        timer->setSingleShot(true);
        g_PendingHostCancels.insert(uid, {timer, boundHost});
        QObject::connect(timer, &QTimer::timeout, qApp,
                         [timer, &g_PendingHostCancels, &g_LiveSunshineUids, &computerManager,
                          &anyOtherSlotLive, &g_Pool, slot, boundHost, uid]() {
                             timer->deleteLater();
                             auto it = g_PendingHostCancels.find(uid);
                             if (it == g_PendingHostCancels.end() || it->timer != timer) return;
                             g_PendingHostCancels.erase(it);
                             g_LiveSunshineUids.remove(uid);
                             NvComputer* h = computerManager.getHost(boundHost);
                             if (!h || anyOtherSlotLive(slot, boundHost)) return;
                             // A new guest on the same slot since, under a new uid: the
                             // app is theirs now.
                             if (g_Pool.at(slot).worker && g_Pool.at(slot).hostUuid == boundHost)
                                 return;
                             auto* identity = IdentityManager::get();
                             auto* quitReply = computerManager.http()->quitAppAsync(
                                 h->activeAddress, h->activeHttpsPort, identity->getCertificate(),
                                 identity->getPrivateKey(), h->serverCertPem, uid);
                             QObject::connect(quitReply, &QNetworkReply::finished, quitReply,
                                              &QNetworkReply::deleteLater);
                         });
        timer->start(graceMs);
    };
    // @p why: what its page is told beyond the end itself (TakeoverNotice).
    const auto stopGuestStream = [&g_Pool, &detachWorkerSlot, &shareManager, &g_PlayerRetiring,
                                  &g_PlayerUids, &reapCoopSession, &cancelGuestHostSessionSoon,
                                  &sharedFeed, &g_StreamEnds](int slot, bool notifyEnded,
                                                              const QJsonObject& why) {
        if (slot < kOwnerSlots || slot >= kTotalSlots) return;
        // A stream of this slot still waiting after a cut is over too: the
        // guest left, or the owner ended it.
        g_StreamEnds.stopDroppedOn(slot, QDateTime::currentMSecsSinceEpoch());
        // Read before its token goes: a guest on a GameStream host's feed has
        // no session there to end.
        const bool cancelsHost = sharedFeed.guestCancelsHost(slot);
        sharedFeed.release(slot);
        if (!g_Pool.at(slot).worker) return;
        // Read before the detach clears the slot. Leaving by this door skips
        // the worker's ended handler, so what it would have closed on the
        // host is closed here — without it, a guest who left a cold start
        // left the game running on a screen nobody watches.
        const QString boundHost = g_Pool.at(slot).hostUuid;
        const QString coopSessionId = g_Pool.at(slot).coopSessionId;
        g_Pool.at(slot).coopSessionId.clear();
        g_PlayerRetiring.insert(slot, detachWorkerSlot(slot, false, notifyEnded, why));
        reapCoopSession(boundHost, coopSessionId);
        if (cancelsHost) cancelGuestHostSessionSoon(slot, boundHost, g_PlayerUids.value(slot));
        // detachWorkerSlot severs the worker's ended() handlers, so the state
        // has to be settled here: without it a player who left would stay
        // "streaming" forever and never be able to rejoin their own slot.
        shareManager.setStreaming(slot, false);
    };
    shareDeps.stopPlayerStream = [stopGuestStream](int slot, bool notifyEnded) {
        stopGuestStream(slot, notifyEnded, QJsonObject());
    };
    shareDeps.streamState = [&g_StreamEnds](int slot, const QString& streamId,
                                            const QString& cookie) {
        const StreamEnds::Entry e =
            g_StreamEnds.find(streamId, QDateTime::currentMSecsSinceEpoch());
        if (e.slot != slot) return StreamEnds::name(StreamEnds::State::Unknown);
        // A stream waiting after a cut is told only to the device that
        // started it: another device of the invitation has nothing to take back.
        if (e.state == StreamEnds::State::Dropped && !StreamEnds::askedByItsDevice(e, slot, cookie))
            return StreamEnds::name(StreamEnds::State::Unknown);
        return StreamEnds::name(e.state);
    };
    shareDeps.rejoinRefusal = [&g_StreamEnds](int slot, const QString& streamId,
                                              const QString& cookie) {
        const StreamEnds::Entry e =
            g_StreamEnds.find(streamId, QDateTime::currentMSecsSinceEpoch());
        return StreamEnds::rejoinRefusal(e, StreamEnds::askedByItsDevice(e, slot, cookie));
    };
    shareDeps.takeRejoin = [&g_RejoinLimit](const QString& cookie) {
        return g_RejoinLimit.take(QStringLiteral("guest:") + StreamEnds::deviceKey(cookie),
                                  QDateTime::currentMSecsSinceEpoch());
    };
    shareDeps.retireStream = [&g_StreamEnds](const QString& streamId) {
        g_StreamEnds.end(streamId, StreamEnds::State::Stopped, QDateTime::currentMSecsSinceEpoch());
    };
    shareDeps.startPlayerStream = [&computerManager, &g_Pool, &g_LiveSunshineUids, &shareManager,
                                   &detachWorkerSlot, &reapCoopSession, &slotSignalingPort,
                                   &slotWsPath, &server, &appSettings, &sessionMetrics,
                                   signalingPort, stunServer, &g_HostAspect, &routerPorts,
                                   &g_PlayerUids, &g_PlayerJoiners, &cancelGuestHostSessionSoon,
                                   &dropPendingHostCancel, &releaseGuestHoleSoon, &keepGuestHole,
                                   &g_PlayerRetiring, &g_StreamEnds, &sharedFeed, &historyBegin,
                                   &historyEnd, &startsInFlight, &startsInFlightSeq,
                                   &guestStreamOwner, &streamingOwnerSlot, &heldStreams,
                                   &ownerBeside, &streamDesk, eachItsOwnSession, isOwnerSlot,
                                   slotsChanged](int slot, int height, QString aspect,
                                                 ShareManager::Permissions perms,
                                                 QString serverHost, int transportIndex,
                                                 const HttpRequest& req, ResponseCallback respond) {
        // The share is bound to ONE host at activation (ShareManager::activate).
        // A player is routed there and nowhere else — never to "whichever owner
        // slot is up", which is what let a link minted on one host reach a
        // different machine. Resolve the bound host, then require the owner to
        // actually be streaming it right now.
        const QString hostUuid = shareManager.hostForSlot(slot);
        if (hostUuid.isEmpty()) {
            respond(HttpResponse::json(QJsonObject{{"error", "session_ended"}}, 409));
            return;
        }
        // Under way for the idle sweep, which leaves this seat be until it
        // answers.
        {
            const quint64 inFlightId = ++startsInFlightSeq;
            startsInFlight.insert(inFlightId,
                                  {hostUuid, slot, QString(), InputActivity::monotonicMs()});
            respond = [respond, inFlightId, &startsInFlight](HttpResponse r) {
                startsInFlight.remove(inFlightId);
                respond(std::move(r));
            };
        }
        // The seat this start is for: its worker takes the slot for no other.
        const QString seatOpening = shareManager.opening(slot);
        int appId = shareManager.appForSlot(slot);
        bool ownerOnBoundHost = false;
        // Where each stream has a PIN of its own, the seat is on one of them:
        // that one's app, never another's on the same host, and nothing once
        // it is over.
        StreamDesk* const desk = eachItsOwnSession(hostUuid) ? nullptr : streamDesk.get();
        const quint64 seatStream = desk ? desk->streamOf(slot) : 0;
        if (desk && seatStream == 0) {
            qInfo() << "[Session] Player slot" << slot << ": its stream is over, not started";
            respond(HttpResponse::json(QJsonObject{{"error", "session_ended"}}, 409));
            return;
        }
        if (seatStream != 0) {
            for (int i = 0; i < g_Pool.size() && !ownerOnBoundHost; ++i) {
                const SessionPool::Slot& sl = g_Pool.at(i);
                if (!isOwnerSlot(i) || !sl.worker || sl.streamNumber != seatStream) continue;
                appId = sl.appId;
                ownerOnBoundHost = true;
            }
        } else {
            for (int i = 0; i < kOwnerSlots; ++i)
                if (g_Pool.at(i).worker && g_Pool.at(i).hostUuid == hostUuid) {
                    appId = g_Pool.at(i).appId; // the app currently up on that host
                    ownerOnBoundHost = true;
                    break;
                }
        }
        // Owner pressed Leave but kept the Sunshine session alive for guests:
        // the owner's leg is gone, the session on the bound host is not.
        if (!ownerOnBoundHost && g_LastOwnerHostUuid == hostUuid && !g_LiveSunshineUids.isEmpty()) {
            if (appId < 0) appId = g_LastOwnerAppId;
            ownerOnBoundHost = true;
        }
        NvComputer* host = computerManager.getHost(hostUuid);
        if (!host) {
            // The host this invitation was bound to is gone from the list.
            respond(HttpResponse::json(QJsonObject{{"error", "session_ended"}}, 409));
            return;
        }
        // The console's sign-in screen is the owner's alone, never a guest's,
        // cold or beside the owner (RemoteDesktopReturnPolicy).
        if (!RemoteDesktopReturnPolicy::guestMayStream(
                host->backendType == NativeHostBackend::typeName(), appId)) {
            qInfo() << "[signin] a guest refused: the sign-in screen is never shared";
            respond(HttpResponse::json(QJsonObject{{"error", "session_ended"}}, 409));
            return;
        }

        // Nothing up on the bound host: this invitation was opened cold, and
        // the guest's arrival is what starts the app it was opened on. The
        // owner chose that app when they opened the row — the guest never
        // picks, and never reaches anything else on the machine.
        const bool coldStart = !ownerOnBoundHost;
        if (coldStart) {
            // The app may have been renamed away, or removed from Sunshine,
            // in the hours since the link was handed out. Say so now, to the
            // person looking at the screen, rather than letting the launch
            // fail somewhere they cannot read.
            bool appStillThere = appId > 0;
            if (appStillThere && !host->appList.isEmpty()) {
                appStillThere = false;
                for (const NvApp& app : host->appList)
                    if (app.id() == appId) {
                        appStillThere = true;
                        break;
                    }
            }
            if (!appStillThere) {
                qWarning() << "[main] Player slot" << slot << "cold start refused — app" << appId
                           << "is no longer on host" << hostUuid;
                respond(HttpResponse::json(QJsonObject{{"error", "app_unavailable"}}, 409));
                return;
            }
        }

        // A player joining twice replaces its own worker, never anyone
        // else's — the slot is theirs alone. (The join route refuses while
        // the slot is streaming, so this only ever collects a remnant; the
        // state is settled anyway since detaching severs ended().)
        StreamWorkerHost* previousWorker = detachWorkerSlot(slot, false);
        if (previousWorker) shareManager.setStreaming(slot, false);
        // Or the one the guest just left, if its process is still going.
        if (!previousWorker) previousWorker = g_PlayerRetiring.value(slot).data();
        g_PlayerRetiring.remove(slot);

        // Fixed profile: 60 fps, SDR, 4:2:0, HEVC→H.264 (Auto never resolves
        // to AV1). The width follows the HOST's screen aspect ("W:H", 16:9
        // fallback), which the owner's session already worked out for this
        // host — a guest has no way to know it, and the stream is the host's
        // picture: a guest's own shape would only add bars inside it. Auto's
        // height (0 from the join route) is the guest's screen at that shape
        // (GuestProfile, issue #67). The bitrate, the owner's Auto rule on the
        // guest's network, is set below with that network.
        if (!aspect.contains(':')) aspect = g_HostAspect.value(hostUuid);
        double aspectRatio = 16.0 / 9.0;
        if (aspect.contains(':')) {
            const QStringList parts = aspect.split(':');
            int aw = parts.value(0).toInt(), ah = parts.value(1).toInt();
            if (aw > 0 && ah > 0) aspectRatio = static_cast<double>(aw) / ah;
        }
        // Auto's height for this guest, never taller than the host's own
        // screen where the host says which it is: a picture scaled up there
        // is only more of the same pixels to carry (issue #67, G3). This
        // machine's native host names the very display the app streams (its
        // probe; it lists no modes); another host, its tallest mode. Worked
        // out on a rung too: a shared feed the owner later leaves to Auto
        // weighs it (SharedFeed::Spec::wantHeight).
        const QJsonObject joinBody = QJsonDocument::fromJson(req.body).object();
        QList<int> modeHeights;
        for (const NvDisplayMode& mode : host->displayModes)
            modeHeights.append(mode.height);
        const int hostScreenHeight =
            mw::guestprofile::shownScreenHeight(host->backendType == NativeHostBackend::typeName()
                                                    ? NativeHostBackend::displayHeightForApp(appId)
                                                    : 0,
                                                modeHeights);
        const int guestAutoHeight = mw::guestprofile::capToHost(
            mw::guestprofile::autoHeight(mw::guestprofile::parseScreen(joinBody), aspectRatio,
                                         mw::guestprofile::requestFromTv(joinBody)),
            hostScreenHeight);
        if (height <= 0) {
            height = guestAutoHeight;
            qInfo() << "[Session] Player slot" << slot << "Auto:" << height << "lines";
        }

        // H.264 when the guest's browser could not decode what Auto picked —
        // their codec fallback, the only codec choice a guest has.
        const bool h264 = QJsonDocument::fromJson(req.body).object().value(
                              QStringLiteral("codec")) == QStringLiteral("h264");
        const VideoCodec codec = h264 ? VideoCodec::H264 : VideoCodec::Auto;

        // Players always get the enhancement-aware ordering: their profile
        // runs SGSR1 until it proves too expensive (frontend governor). The
        // H.264 rungs are the same list with the MediaTrack ones appended, so
        // an index into one names the same transport in the other.
        QStringList chain =
            filterTransportsByCodec(TransportPriorities::orderedTransports(true), codec, host);
        // Same rule as the owner's chain: through the rendezvous there is no
        // TLS connection of ours to carry the wss rung.
        if (req.viaTunnel) chain.removeAll(QStringLiteral("wss"));
        dropUdpRungsWhenBlocked(chain, QJsonDocument::fromJson(req.body).object(),
                                streamClientKind(req), req.viaTunnel);
        const bool wants443 = streamWants443(QJsonDocument::fromJson(req.body).object(),
                                             streamClientKind(req), req.viaTunnel);
        // A TV on plain HTTP, as on its own stream: a <video> picture and its
        // input on that stream's data channel, nothing else (plainHttp).
        if (req.lanHttp)
            chain.removeIf(
                [](const QString& m) { return !m.startsWith(QLatin1String("webrtc-media-")); });
        if (chain.isEmpty()) {
            respond(HttpResponse::error(502, "No usable transport"));
            return;
        }
        // Past the end: the guest's browser walked every rung.
        if (transportIndex >= chain.size()) {
            respond(
                HttpResponse::json(QJsonObject{{"error", QStringLiteral("no_transport")}}, 502));
            return;
        }
        const QString mode = chain.at(transportIndex);
        qInfo() << "[Session] Player slot" << slot << "transport chain:" << chain << "attempt"
                << transportIndex + 1 << "/" << chain.size() << ":" << mode;

        // Its own Sunshine identity: a distinct uniqueid is what makes
        // Sunshine build a separate session_t instead of reassigning the
        // owner's stream. 32 hex chars, like the browser-side ids. A later
        // rung — or the codec fallback — keeps the one the stream started
        // with, and gets back the app session it left: its /cancel is held
        // (see the ended handler) and dropped here.
        // So does a guest back after its worker crashed (the join route
        // checked that it did). All three are the guest's own word, so the uid
        // is kept for the same invitation on the same device only: a new
        // guest on a row the owner closed and reopened, or another device of
        // the invitation, joining within the grace, would otherwise call off
        // the last guest's /cancel and pick up their app.
        // A step of the guest's congestion ladder is a fourth (issue #67, step
        // 2): the same stream one step lower or higher.
        const bool reconnect = !joinBody.value("reconnect_of").toString().isEmpty() ||
                               !joinBody.value("rejoin_of").toString().isEmpty();
        const bool ladderStep = mw::guestprofile::asksLadderStep(joinBody);
        // The device the stream is started from, kept with it: only this one
        // takes it back after a cut (rejoin_of).
        const QString startedByDevice = StreamEnds::deviceKey(
            HttpServer::cookieFromRequest(req, QLatin1String(ShareManager::kPlayerCookie)));
        const QString joiner = shareManager.joinIdentity(
            slot, HttpServer::cookieFromRequest(req, QLatin1String(ShareManager::kPlayerCookie)));
        const bool sameJoiner = !joiner.isEmpty() && g_PlayerJoiners.value(slot) == joiner;
        QString uid = (transportIndex > 0 || h264 || reconnect || ladderStep) && sameJoiner
                          ? g_PlayerUids.value(slot)
                          : QString();
        const bool chainRelaunch = !uid.isEmpty();
        if (!chainRelaunch) uid = QUuid::createUuid().toString(QUuid::Id128);
        g_PlayerUids.insert(slot, uid);
        g_PlayerJoiners.insert(slot, joiner);
        if (chainRelaunch && dropPendingHostCancel(uid, hostUuid))
            qInfo() << "[Session] Player relaunch within the grace window — keeping the host "
                       "session (no /cancel)";

        // Session census, guest leg. Same rules as the owner's (see the
        // /start route): shape only, and nothing at all unless the instance
        // allows it. The network is the guest's, as the config below reads it.
        const NetClassify::Kind clientKind = streamClientKind(req);
        const bool clientSameNetwork =
            streamClientSameNetwork(req, clientKind, {routerPorts.publicIp()});
        // The owner's Auto bitrate, whole (issue #67, I67-part A): the LAN rule
        // for a guest on this machine's network — as /api/settings/streaming's
        // viewer_lan reads it for the owner's page — the Internet one for
        // everyone else: 10 Mbps at 1080p, and less above it. The native
        // host's shared feed takes the same Auto rule, on its guests' networks
        // together (SharedFeed, issue #67 step 2): this is this guest's part of it.
        const bool guestOnLan = clientKind == NetClassify::Kind::Loopback ||
                                clientKind == NetClassify::Kind::Private || clientSameNetwork;
        const bool onSharedFeed =
            !req.lanHttp &&
            sharedfeedrules::opensFor(sharedfeedrules::providerOf(host->backendType),
                                      SharedFeed::enabled(appSettings.sharedFeedEnabled()));
        int bitrateKbps = mw::guestprofile::autoBitrateKbps(height, aspectRatio, guestOnLan);
        // The guest's congestion ladder (issue #67, step 2): the picture at
        // each step from this one, worked out here and sent to the page, which
        // only ever names a step back. Not on the shared feed: one picture for
        // every guest, which the host's governor already holds to the slowest.
        QJsonArray ladderSteps;
        if (!onSharedFeed) {
            const mw::guestprofile::Picture base{height, bitrateKbps};
            const int degrade = mw::guestprofile::readDegrade(joinBody);
            for (int n = 0; n <= mw::guestprofile::kDegradeMax; ++n) {
                const mw::guestprofile::Picture p =
                    mw::guestprofile::degraded(base, aspectRatio, guestOnLan, n);
                ladderSteps.append(QJsonObject{{QStringLiteral("height"), p.height},
                                               {QStringLiteral("bitrate_kbps"), p.bitrateKbps}});
            }
            if (degrade > 0) {
                const mw::guestprofile::Picture p =
                    mw::guestprofile::degraded(base, aspectRatio, guestOnLan, degrade);
                qInfo() << "[Session] Player slot" << slot << "ladder step" << degrade << ":"
                        << p.height << "lines," << p.bitrateKbps << "kbps";
                height = p.height;
                bitrateKbps = p.bitrateKbps;
            }
        }
        const QJsonObject guestLadder{
            {QStringLiteral("degrade"), onSharedFeed ? 0 : mw::guestprofile::readDegrade(joinBody)},
            {QStringLiteral("steps"), ladderSteps}};
        const int width = static_cast<int>(height * aspectRatio + 0.5) & ~1;
        // As the owner's: its line in the connection history.
        ConnectionHistory::Entry historyLine;
        historyLine.address = AuthManager::cleanClientAddress(req.clientAddress);
        historyLine.internet = streamFromInternet(req, clientKind);
        auto sessionFacts = std::make_shared<SessionMetrics::Facts>();
        sessionFacts->height = height;
        sessionFacts->fps = 60;
        sessionFacts->bitrateKbps = bitrateKbps;
        sessionFacts->backend =
            host->backendType.isEmpty() ? QStringLiteral("gamestream") : host->backendType;
        sessionFacts->net = QString::fromLatin1(NetClassify::toString(clientKind));
        sessionFacts->kind = QStringLiteral("player");
        auto sessionStartedAt = std::make_shared<qint64>(0);

        QJsonObject cfg;
        cfg["hostAddress"] = host->activeAddress.address();
        cfg["hostPort"] = static_cast<int>(host->activeAddress.port());
        cfg["hostHttpsPort"] = static_cast<int>(host->activeHttpsPort);
        cfg["hostName"] = host->name;
        cfg["hostUuid"] = host->uuid;
        cfg["appVersion"] = host->appVersion;
        cfg["gfeVersion"] = host->gfeVersion;
        cfg["serverCodecModeSupport"] = host->serverCodecModeSupport;
        // See the owner path: worked out here, because only here can it be.
        cfg["hostOs"] = HostOsProbe::toString(host->hostOs());
        // Which provider the worker should launch through. Empty means a
        // plain GameStream host, which is what the worker defaults to.
        cfg["backendType"] = host->backendType;
        cfg["backendApiUrl"] = host->backendApiUrl;
        cfg["backendApiToken"] = host->backendApiToken;
        // See the owner path: a seat may still need pairing at stream time.
        cfg["backendPairUser"] = host->backendPairUser;
        cfg["backendPairPassword"] = host->backendPairPassword;
        // The worker rebuilds a bare NvComputer, and a backend refuses to
        // dial a host it believes unpaired. The pair state and the server
        // certificate have to travel with it.
        cfg["hostPairState"] = NvComputer::pairStateToString(host->pairState);
        cfg["hostServerCert"] = QString::fromUtf8(host->serverCertPem);
        cfg["appId"] = appId;
        cfg["codec"] = static_cast<int>(codec);
        cfg["codecOverridden"] = false;
        cfg["originalCodec"] = static_cast<int>(VideoCodec::Auto);
        cfg["gamingMode"] = true;
        // The router hole ("upnpPublicIp"/"upnpExternalPort") is added below,
        // once the allocator has answered — the slot's own, as for the owner.
        cfg["internalTransport"] =
            mode.startsWith(QStringLiteral("webrtc-media")) ? QStringLiteral("webrtc-media")
            : mode.startsWith(QStringLiteral("webrtc-dc"))  ? QStringLiteral("webrtc")
                                                            : QStringLiteral("wss");
        cfg["transportMode"] = mode;
        cfg["stunServer"] = stunServer;
        cfg["height"] = height;
        cfg["width"] = width;
        cfg["fps"] = 60;
        cfg["bitrateKbps"] = bitrateKbps;
        // A guest's rate is the server's estimate for its height, never a hand's.
        cfg["bitrateFollowsFrame"] = true;
        cfg["yuv444"] = false;
        cfg["hdr"] = false;
        cfg["iceTcp"] = mode.endsWith(QStringLiteral("-tcp"));
        cfg["lowAudio"] = false;
        cfg["muteHostAudio"] = false;
        // A guest hears what the host's default stream would.
        cfg["audioSource"] = streamableAudioSource(appSettings.audioSource());
        // The guest's browser decodes through a gap, as the owner's /start
        // says it (ride_out_loss): a native host then refreshes their stream
        // in a wave, and a lost frame costs no keyframe. The shared feed sets
        // it below anyway; a guest encoding on its own — every guest of a
        // Linux host — took keyframes on demand without it, one per loss
        // (UM790Pro, 01/10/2026: 17 and 22 asked in 24 and 42 s). Absent, from
        // an older cached player page: as before.
        cfg["rideOutLoss"] = QJsonDocument::fromJson(req.body)
                                 .object()
                                 .value(QStringLiteral("ride_out_loss"))
                                 .toBool(false);
        // A guest's width already follows the host's shape (above), and a
        // native host's display changing mode mid-stream is theirs to follow
        // as well: the encoder is rebuilt at the new shape, their decoder picks
        // it up on the keyframe. Without it the frame kept its size, and the
        // desktop came out stretched across it on Windows, letterboxed on
        // macOS. Other engines ignore the flag.
        cfg["followDisplayShape"] = true;
        cfg["clientUniqueId"] = uid;
        // Where the guest is, read off their join request exactly as the
        // owner's /start reads theirs — a proxy in front included.
        cfg["clientKind"] = NetClassify::toString(clientKind);
        cfg["clientSameNetwork"] = clientSameNetwork;
        cfg["autoMode"] = true;
        // Resume into whatever the owner has up — Sunshine refuses /launch
        // while an app runs, and a guest joining a live session has no
        // business starting another. On a cold start there is nothing to
        // resume into, so this one guest does launch the app their
        // invitation names, and only that one — once: a later rung of their
        // chain resumes what the first one launched.
        cfg["preferResume"] = !coldStart || (chainRelaunch && g_LiveSunshineUids.contains(uid));
        // The host the player typed, so the signaling URL they get back
        // points at the same place — an empty one made the browser fall
        // back to /ws and land on the owner's signaling server.
        cfg["serverHost"] = serverHost;
        cfg["serverHttpsPort"] = static_cast<int>(server.activeHttpsPort());
        cfg["signalingPort"] = static_cast<int>(slotSignalingPort(slot));
        cfg["loopbackKey"] = QString::fromLatin1(mw::loopback::key());
        cfg["streamRelayPort"] = static_cast<int>(slotSignalingPort(slot) + 1);
        cfg["mediaPort"] = static_cast<int>(slotMediaPort(slot));
        cfg["wsPath"] = slotWsPath(slot);
        // What this player may send. Enforced in the worker, where a forged
        // datachannel message cannot get around it.
        cfg["inputPolicy"] = perms.toJson();
        // A TV on plain HTTP that joined somebody's stream, as on its own
        // (the owner path): no HID device whatever its level, and plainHttp,
        // by which the worker keeps it to a whitelist of messages, to its
        // data channel and to the user's own desktop.
        if (req.lanHttp) {
            QJsonObject policy = perms.toJson();
            policy["hid"] = false;
            cfg["inputPolicy"] = policy;
            cfg["plainHttp"] = true;
        }
        cfg["guest"] = true;
        // A device that joined the owner's stream (multi_session_enabled) may
        // send its microphone as the owner does, when its page asks with
        // `mic: true` and nothing else; an invitation's guest never, whatever
        // its body says. The worker checks again, against the seat's level as
        // it is then and at each change (MicUplink::senderRefusal).
        {
            const bool joinedSeat = shareManager.isBooth(slot);
            cfg["joinedSeat"] = joinedSeat;
            cfg["mic"] = mw::guestprofile::asksMicrophone(joinBody, joinedSeat);
            cfg["micAllowed"] = appSettings.viewerMicAllowed();
        }
        // An invited player is not this machine's administrator, whatever the
        // owner ticked on the board: the host's administrator windows stay
        // closed to them — unless the owner opened them to every guest in the
        // settings file (share_guests_admin_windows, wiki Security §6.4c). The
        // policy above still decides whether they have a keyboard and a mouse
        // at all; this only lifts the "policy" gate for those who do.
        cfg["viewerAdmin"] = !req.lanHttp && appSettings.shareGuestsAdminWindows();
        // See the owner path. The consent belongs to the MACHINE, not to the
        // viewer, so an invited player's session replays it too — otherwise
        // the host's own screen would raise a dialog nobody is there to answer.
        const bool portalVirtual = host->backendType == NativeHostBackend::typeName() &&
                                   NativeHostBackend::usesVirtualDisplay(appId);
        cfg["portalRestoreToken"] = appSettings.portalRestoreToken(portalVirtual);
        // An app of the owner's in gamescope: the guest joins its session,
        // found by its name (GamescopeSession.h), and would start it the same.
        {
            QString gsName, gsCommand;
            if (host->backendType == NativeHostBackend::typeName() &&
                NativeHostBackend::gamescopeAppFor(appId, &gsName, &gsCommand)) {
                cfg["gamescopeApp"] = gsName;
                cfg["gamescopeCommand"] = gsCommand;
            }
        }
        // A display's card: its display, resolved here, as the owner path.
        if (host->backendType == NativeHostBackend::typeName() &&
            NativeHostBackend::isDisplayCard(appId)) {
            QString why;
            cfg["displayKey"] = NativeHostBackend::displayKeyToStream(appId, &why);
            if (!why.isEmpty()) qWarning() << "[Session] no display for app" << appId << ":" << why;
        }
        // An app of the owner's: whether it is still there, as the owner path.
        if (host->backendType == NativeHostBackend::typeName() &&
            NativeHostBackend::isHostAppCard(appId))
            cfg["hostAppKnown"] = !NativeHostBackend::hostAppFor(appId).isEmpty();
        // The host's own setting, whoever the viewer is: the chain is the
        // machine's, not the session's.
        cfg["nativeVideoPipeline"] = appSettings.nativeVideoPipeline();
        // The machine's bench knobs too, as the owner path.
        cfg["nativeTuning"] = appSettings.nativeTuning();
        cfg["rtpVideo"] = appSettings.rtpVideo();
        // Gamepads from different sessions would all arrive as controller 0;
        // offset each player so they land on distinct virtual pads. A native
        // host's session owns its pads and keeps the browser's numbers
        // (NativeMediaEngine::setControllerOffset).
        cfg["gamepadOffset"] = slot - kOwnerSlots + 1;
        QJsonArray chainArr;
        for (const QString& m : chain)
            chainArr.append(m);
        cfg["transportChain"] = chainArr;
        cfg["wants443"] = wants443;
        cfg["transportIndex"] = transportIndex;

        // The guests' shared feed (plan « flux commun des invités »): on this
        // machine's native host every guest watches one stream, encoded once
        // by a worker of its own, instead of a capture and an encoder each.
        // The guest's worker carries its pictures, and rides out a loss where
        // the feed refreshes by intra-refresh (nobody's loss costs everyone a
        // keyframe; elsewhere the keyframes are grouped and rationed). Wolf,
        // MultiSeat, and the setting turned off keep the encoder per guest
        // exactly as it was. Joined once the display is there (below): the
        // feed's worker looks for it as it starts.
        // A plain GameStream host's guests share one too
        // (sharedfeedrules::opensFor); a TV on plain HTTP never rides one,
        // decided here rather than left to its worker's refusal (onSharedFeed,
        // above).
        const bool feedWanted = onSharedFeed;
        if (!feedWanted) {
            // Each guest here encodes its own stream: said once it is many.
            int encodes = 1; // this guest
            for (int i = kOwnerSlots; i < kTotalSlots; ++i)
                if (i != slot && g_Pool.live(i) && g_Pool.at(i).hostUuid == hostUuid) ++encodes;
            if (encodes > kGuestEncodesWarn)
                qWarning() << "[Share]" << encodes << "guests each encode their own stream on host"
                           << hostUuid << "— the GPU encoder may refuse sessions past this";
        }
        SharedFeed::Spec feedSpec;
        if (feedWanted) {
            feedSpec.hostUuid = hostUuid;
            feedSpec.appId = appId;
            feedSpec.backendType = sharedfeedrules::providerOf(host->backendType);
            // What this guest may send up a GameStream host's feed: what its
            // own worker would let through (cfg["inputPolicy"]).
            feedSpec.rights = sharedfeedrules::rightsFor(perms.gamepad, perms.keyboardMouse);
            feedSpec.plainHttp = req.lanHttp;
            if (host->backendType != NativeHostBackend::typeName()) {
                // The host as this guest's worker reaches it. Its feed is H.264
                // (feedSpec.h264 below).
                feedSpec.hostFields = sharedfeedrules::hostFieldsOf(cfg);
            }
            feedSpec.height = height;
            feedSpec.width = width;
            feedSpec.bitrateKbps = bitrateKbps;
            // Auto (issue #67, step 2): this guest's height is what it would
            // like, and the feed follows its guests (SharedFeed::acquire).
            feedSpec.autoHeight = true;
            feedSpec.wantHeight = guestAutoHeight;
            feedSpec.aspectRatio = aspectRatio;
            feedSpec.lan = guestOnLan;
            feedSpec.hostScreenHeight = hostScreenHeight;
            feedSpec.h264 = h264 || host->backendType != NativeHostBackend::typeName();
            feedSpec.videoPipeline = appSettings.nativeVideoPipeline();
            feedSpec.tuning = appSettings.nativeTuning();
            feedSpec.portalToken = appSettings.portalRestoreToken(portalVirtual);
            // The guests' sound, as each guest's own session takes it.
            feedSpec.audioSource = streamableAudioSource(appSettings.audioSource());
            // Several devices on one stream (multi_session_enabled, issue #68):
            // the feed is the app's one stream, at the size of the owner's
            // stream on that screen (none streaming: the host's own) under the
            // shared stream's ceilings. This device's network is the
            // authentication's own rule, read on this request: never anything
            // its browser says.
            if (req.multiSession) {
                feedSpec.shared = true;
                const int owner =
                    streamingOwnerSlot(hostUuid, captureKeyFor(host->backendType, appId), appId);
                // The administrator's ceilings hold it too, after its own.
                const AppSettings::StreamLimits limits = appSettings.streamLimits();
                // In kb/s, counted wide and kept to an int whatever the file held.
                const qint64 maxKbps =
                    std::clamp<qint64>(static_cast<qint64>(limits.bitrateMbps) * 1000, 0,
                                       std::numeric_limits<int>::max());
                feedSpec.base = SharedStream::withLimits(
                    owner >= 0 ? SharedStream::ownerBase(g_Pool.at(owner).videoHeight,
                                                         g_Pool.at(owner).videoWidth)
                               : SharedStream::ownerBase(0, 0),
                    limits.height, limits.width, limits.fps, static_cast<int>(maxKbps));
                // Its size and bitrate only: the host's own network, this LAN
                // or a public address that is this network's own
                // (OwnerFeed::onHostNetwork). Its rights read fromThisLan.
                feedSpec.lan =
                    OwnerFeed::onHostNetwork(AuthManager::fromThisLan(req), clientSameNetwork);
            }
        }
        auto feedTicket = std::make_shared<SharedFeed::Ticket>();
        auto onFeed = std::make_shared<bool>(false);
        auto joinFeed = [&sharedFeed, &ownerBeside, feedWanted, feedSpec, feedTicket, onFeed, slot,
                         appVersion = host->appVersion]() {
            if (!feedWanted) return;
            SharedFeed::Spec spec = feedSpec;
            // A GameStream host the owner streams, as it stands at this join:
            // on a host of one session the feed waits for the owner's cut, on
            // one offered a second it opens beside, ready to (ownerBeside).
            if (spec.backendType == QLatin1String("gamestream"))
                ownerBeside(spec.hostUuid, spec.appId, appVersion, &spec.holdForCut, &spec.beside);
            *onFeed = sharedFeed.acquire(spec, slot, *feedTicket);
        };

        auto* worker = new StreamWorkerHost(qApp);
        QObject::connect(worker, &StreamWorkerHost::exited, worker, &QObject::deleteLater);
        // As the owner's: what the guest's page asks about once its link goes.
        const QString streamId = StreamEnds::newId();
        worker->setStreamId(streamId);

        // The guest's browser has its picture's channels open: on a feed in
        // Auto, only now does this guest's screen count (issue #67, G1) — a
        // join that never connects raises nothing.
        // Only for the leg the slot holds: a worker the next join replaced
        // speaks for nobody.
        QObject::connect(worker, &StreamWorkerHost::viewerConnected, &sharedFeed,
                         [&sharedFeed, &g_Pool, onFeed, slot, worker]() {
                             if (*onFeed && g_Pool.at(slot).worker == worker)
                                 sharedFeed.guestConnected(slot);
                         });

        auto coopSessionId = std::make_shared<QString>();
        QObject::connect(worker, &StreamWorkerHost::coopSessionResolved, qApp,
                         [coopSessionId, &g_Pool, worker, slot](const QString& id) {
                             *coopSessionId = id;
                             SessionPool::Slot& sl = g_Pool.at(slot);
                             if (sl.worker == worker) sl.coopSessionId = id;
                         });

        // See the owner path: the observation outlives the stream, but not a
        // reboot into the host's other operating system.
        QObject::connect(worker, &StreamWorkerHost::hostIpTtlObserved, qApp,
                         [&computerManager, hostUuid](int ttl) {
                             NvComputer* h = computerManager.getHost(hostUuid);
                             if (h) h->observedIpTtl = ttl;
                         });

        // See the owner path: a grant is persisted wherever it turns up.
        QObject::connect(worker, &StreamWorkerHost::portalGrantReceived, qApp,
                         [&appSettings, portalVirtual](const QString& token) {
                             appSettings.setPortalRestoreToken(token, portalVirtual);
                             qInfo() << "[Session] Desktop portal consent stored — this "
                                        "machine will not ask again";
                         });

        // The pair the guest's stream settled on, for the end report and the log
        QObject::connect(worker, &StreamWorkerHost::pairReported, qApp,
                         [sessionFacts, slot](const QString& via) {
                             sessionFacts->via = via;
                             qInfo().noquote()
                                 << "[Session] Player slot" << slot << "stream path: over" << via;
                         });
        QObject::connect(
            worker, &StreamWorkerHost::responseReady, qApp,
            [respond, &g_LiveSunshineUids, &g_StreamEnds, &shareManager, &sessionMetrics,
             &sharedFeed, sessionFacts, sessionStartedAt, slot, uid, hostUuid, streamId,
             historyLine, &historyBegin, guestLadder,
             startedByDevice](int code, QJsonObject bodyObj) {
                const bool ok =
                    code == 200 && bodyObj["status"].toString() == QLatin1String("streaming");
                sessionFacts->codec = bodyObj["videoCodec"].toString();
                sessionFacts->transport = bodyObj["transport_mode"].toString();
                if (ok) {
                    *sessionStartedAt = QDateTime::currentMSecsSinceEpoch();
                    sessionMetrics.reportStart(*sessionFacts);
                } else {
                    sessionMetrics.reportFailure(*sessionFacts, code);
                }
                if (ok) {
                    bodyObj["slot"] = slot;
                    bodyObj["stream_id"] = streamId;
                    // The guest's ladder and the step it is on (issue #67,
                    // step 2); no steps on the shared feed, which has none.
                    bodyObj["guest_ladder"] = guestLadder;
                    g_StreamEnds.begin(streamId, hostUuid, slot, uid, QString(),
                                       QDateTime::currentMSecsSinceEpoch(), false, startedByDevice);
                    // A guest on a GameStream host's feed has no session of its
                    // own there to end later.
                    if (sharedFeed.guestCancelsHost(slot)) g_LiveSunshineUids.insert(uid);
                    shareManager.setStreaming(slot, true);
                    if (hostUuid == NativeHostBackend::hostUuid())
                        historyBegin(streamId, historyLine, QString(), shareManager.name(slot));
                }
                // A guest — invitation or booth — is not told why a Mac's
                // display is away (that it is locked says its owner is away):
                // a neutral sentence instead, the reason left to the log.
                if (!ok) DisplayAwayAnswer::forGuest(bodyObj);
                respond(HttpResponse::json(bodyObj, ok ? 200 : code));
            });

        QObject::connect(
            worker, &StreamWorkerHost::ended, qApp,
            [worker, &g_Pool, &shareManager, &reapCoopSession, &sessionMetrics, &g_StreamEnds,
             &cancelGuestHostSessionSoon, &sharedFeed, sessionFacts, sessionStartedAt, slot, host,
             uid, coopSessionId, streamId, &historyEnd, slotsChanged]() {
                qInfo() << "[main] Player worker ended (slot" << slot << ")";
                // As the owner's: a crash under a flowing stream brings the
                // guest's page back, and what the stream held waits longer.
                // A link that went under a flowing stream waits for the same
                // device, longer (kDropGraceMs).
                const qint64 endedAt = QDateTime::currentMSecsSinceEpoch();
                const bool wasLive =
                    g_StreamEnds.find(streamId, endedAt).state == StreamEnds::State::Live;
                const bool comesBack = worker->crashed() && wasLive;
                const bool dropped = !worker->crashed() && worker->linkLost() && wasLive;
                historyEnd(streamId, worker->crashed() ? ConnectionHistory::EndedBy::Server
                                                       : ConnectionHistory::EndedBy::Client);
                g_StreamEnds.end(streamId, endStateOf(worker->crashed(), dropped), endedAt);
                if (*sessionStartedAt > 0) {
                    const qint64 ms = QDateTime::currentMSecsSinceEpoch() - *sessionStartedAt;
                    sessionMetrics.reportEnd(*sessionFacts, static_cast<int>(ms / 1000));
                    *sessionStartedAt = 0;
                }
                // The share survives the stream: a dropped connection must
                // not end the invitation, only an owner action does.
                shareManager.setStreaming(slot, false);
                // Unlike the /cancel below, this is unconditional: a
                // co-op session belongs to this player alone, so closing
                // it cannot disturb whoever else is on the lobby.
                reapCoopSession(host->uuid, *coopSessionId);
                // Same rule as the owner slots, and as Leave: see
                // cancelGuestHostSessionSoon. Never for a guest on a GameStream
                // host's feed: it has no session there, and the app is the owner's.
                if (sharedFeed.guestCancelsHost(slot))
                    cancelGuestHostSessionSoon(slot, host->uuid, uid,
                                               holdMsOf(comesBack, dropped, kHostCancelGraceMs));
                SessionPool::Slot& sl = g_Pool.at(slot);
                const bool onVirtualDisplay = host->backendType == NativeHostBackend::typeName() &&
                                              NativeHostBackend::usesVirtualDisplay(sl.appId);
                if (sl.worker == worker) {
                    sl.worker = nullptr;
                    sl.clientUniqueId.clear();
                    sl.hostUuid.clear();
                    sl.sessionToken.clear();
                    sl.owner = StreamOwner{};
                    sl.streamOwner = StreamOwner{};
                    sl.screenKey.clear();
                    sl.streamNumber = 0;
                    sl.encodeGpu.clear();
                    sl.fromThisLan = sl.onHostNetwork = sl.lanHttp = false;
                    sl.coopSessionId.clear();
                    sl.appId = 0;
                    sl.videoHeight = sl.videoWidth = 0;
                    // Off the shared feed — this slot's, not a newer join's
                    // on it: the last guest leaving stops the feed soon.
                    sharedFeed.release(slot);
                    slotsChanged();
                }
                // Off after the grace unless a stream still shows it — the
                // grace's own question. Not skipped for a stream on another
                // app of this host: nobody would ask again, and the display a
                // guest turned on stayed on under the owner's.
                if (onVirtualDisplay)
                    VirtualDisplayJob::instance().releaseSoon(holdMsOf(comesBack, dropped, 0));
                // A real display kept with the others off: back on once no
                // stream is left on it (VDEXCLALL).
                if (g_RestoreKeptSoon && !VirtualDisplayJob::keptDisplay().isEmpty())
                    g_RestoreKeptSoon(holdMsOf(comesBack, dropped, kKeptReleaseGraceMs));
            });

        // However this worker goes — ended, left, ended by the owner — its
        // slot's router hole follows it off the router after the grace.
        QObject::connect(worker, &QObject::destroyed, qApp,
                         [slot, &releaseGuestHoleSoon]() { releaseGuestHoleSoon(slot); });

        const QString hostUuidCopy = host->uuid;
        const bool virtualStream = host->backendType == NativeHostBackend::typeName() &&
                                   NativeHostBackend::usesVirtualDisplay(appId);
        auto startWorker = [worker, respond, slot, appId, &g_Pool, hostUuidCopy, uid, onFeed,
                            feedTicket, &sharedFeed, virtualStream, &guestStreamOwner, &heldStreams,
                            desk, slotsChanged, seatOpening,
                            guestBackend = host->backendType](QJsonObject withHole) {
            // Quitting: no new worker (common/QuitSignals.h).
            if (mw::quitting()) return;
            // Its seat may have ended while this start was on its way, and the
            // stream it was on with it: then it starts nothing.
            quint64 onStream = 0;
            if (desk) {
                const std::optional<StreamDesk::Number> stream = desk->seatStream(
                    slot, seatOpening, {hostUuidCopy, captureKeyFor(guestBackend, appId), appId});
                if (!stream) {
                    qInfo() << "[Session] Player slot" << slot << ": its seat ended, not started";
                    if (*onFeed) sharedFeed.release(slot);
                    worker->deleteLater();
                    respond(HttpResponse::json(QJsonObject{{"error", "session_ended"}}, 409));
                    return;
                }
                onStream = *stream;
            }
            // On our virtual display: the display it took the primary role
            // from, as the owner path.
            if (virtualStream) withHole["previousPrimary"] = NativeHostBackend::previousPrimary();
            // On the shared feed, the guest's worker runs exactly as the feed's
            // does, or its pipe would not let it in; a guest that cannot be
            // started that way encodes on its own.
            bool started = false;
            if (*onFeed) {
                QJsonObject fed = withHole;
                fed["feedPipe"] = feedTicket->pipe;
                fed["feedToken"] = QString::fromLatin1(feedTicket->token);
                fed["feedSlot"] = slot;
                fed["rideOutLoss"] = true;
                started = worker->startAs(fed, feedTicket->launch);
                if (!started) {
                    qWarning() << "[Session] Player slot" << slot
                               << "could not start as the shared feed runs — encoding on its own";
                    sharedFeed.release(slot);
                    started = worker->start(withHole);
                }
            } else {
                started = worker->start(withHole);
            }
            if (!started) {
                worker->deleteLater();
                respond(HttpResponse::error(500, "Failed to spawn stream worker"));
                return;
            }
            SessionPool::Slot& sl = g_Pool.at(slot);
            sl.worker = worker;
            g_SlotLaunchingSinceMs.remove(slot);
            // The host's word now, as for the owner's slots (issue #69).
            worker->setMicAllowed(MicUplink::hostAllows());
            sl.clientUniqueId = uid;
            sl.hostUuid = hostUuidCopy;
            sl.appId = appId;
            sl.videoHeight = sl.videoWidth = 0;
            // Whose stream this seat shows, for the multi-session gate: it stays
            // that owner's once the owner has left it to the guests, and so does
            // the screen's, for a guest whose seat starts after.
            sl.screenKey = captureKeyFor(guestBackend, appId);
            sl.streamNumber = onStream;
            // A stream with a number says itself whose it is.
            sl.streamOwner = onStream != 0
                                 ? desk->owner(onStream)
                                 : guestStreamOwner(hostUuidCopy, sl.screenKey, appId, slot);
            heldStreams.note(hostUuidCopy, sl.screenKey, sl.streamOwner);
            slotsChanged();
        };

        // The slot's router hole, claimed before the child exists so it can be
        // told which external port the browser will aim at — the owner path's
        // sequence, generation guard included: a newer join on the slot while
        // the router is being asked stands this one down.
        // A real display's stream has the other displays off: a guest may
        // join that display only (VDEXCLALL).
        if (host->backendType == NativeHostBackend::typeName() &&
            VirtualDisplay::launchBlockedByKeep(VirtualDisplayJob::keptDisplay(),
                                                screenKeyForApp(appId),
                                                NativeHostBackend::usesVirtualDisplay(appId))) {
            worker->deleteLater();
            respond(HttpResponse::error(
                409, "The PC's other screens are off for another stream until it ends"));
            return;
        }
        g_SlotLaunchingSinceMs[slot] = QDateTime::currentMSecsSinceEpoch();
        const quint64 generation = ++g_SlotLaunchGeneration[slot];
        auto claimThenStart = [&routerPorts, &keepGuestHole, &releaseGuestHoleSoon, joinFeed,
                               startWorker, cfg, slot, generation, worker, respond]() {
            joinFeed();
            keepGuestHole(slot);
            // As the owner path: on the shared ports, no hole of its own,
            // unless its worker ends up on a socket of its own all the same.
            if (streamSharesPorts(cfg)) {
                // A guest's hole goes as a guest's does
                claimOwnHoleWhenAsked(
                    routerPorts, worker, slot, generation,
                    [&releaseGuestHoleSoon, slot]() { releaseGuestHoleSoon(slot); });
                startWorker(withSharedPortsAnnounced(cfg));
                return;
            }
            routerPorts.claimMediaPort(
                slot, slotMediaPort(slot), qApp,
                [&routerPorts, startWorker, cfg, slot, generation, worker,
                 respond](const RouterPortAllocator::Claim& claim, const QString& why) {
                    if (g_SlotLaunchGeneration.value(slot) != generation) {
                        qInfo() << "[Session] Player join on slot" << slot
                                << "superseded while its router hole was claimed — not spawning";
                        worker->deleteLater();
                        respond(HttpResponse::error(409, "Superseded by a newer join"));
                        return;
                    }
                    QJsonObject withHole = cfg;
                    if (claim.external != 0) {
                        withHole["upnpPublicIp"] = routerPorts.announcedPublicIp();
                        withHole["upnpExternalPort"] = static_cast<int>(claim.external);
                    } else {
                        qInfo() << "[Session] No router hole for this player stream —" << why;
                    }
                    startWorker(withHole);
                });
        };

        // "MoonlightWeb Virtual Display" is off between streams, and turned on
        // by the /start that opens it. A guest who opens an invitation on it
        // with no owner streaming — the cold start above — turns it on the
        // same way, or the worker found no display to show ("The virtual
        // display is not on") and the page could only say it could not join.
        // At the size of the picture the guests watch: nobody looks at this
        // display but them. At the rate the owner's /start would give it.
        // Already on — the owner's, another guest's, a grace running out — it
        // is left as it is: a new mode would take it from whoever watches it.
        std::function<void()> readyThenStart = claimThenStart;
        if (host->backendType == NativeHostBackend::typeName() &&
            NativeHostBackend::usesVirtualDisplay(appId)) {
            // As the owner's /start: 240 Hz on Windows whatever the stream's.
            const int vdRefresh =
                VirtualDisplay::refreshForStream(60, qEnvironmentVariableIntValue("MW_VDD_REFRESH"),
                                                 VirtualDisplay::kFasterThanStream) *
                VirtualDisplay::kMilliHz;
            readyThenStart = [claimThenStart, worker, respond, slot, generation, width, height,
                              vdRefresh]() {
                qInfo() << "[Session] Player slot" << slot << "on the virtual display — on at"
                        << width << "x" << height << "@" << VirtualDisplay::rateText(vdRefresh)
                        << "Hz unless it already is";
                VirtualDisplayJob::instance().activateIfOff(
                    width, height, vdRefresh,
                    [claimThenStart, worker, respond, slot, generation](bool ok,
                                                                        const QString& error) {
                        if (g_SlotLaunchGeneration.value(slot) != generation) {
                            worker->deleteLater();
                            respond(HttpResponse::error(409, "Superseded by a newer join"));
                            return;
                        }
                        if (!ok) {
                            qWarning() << "[Session] Player slot" << slot
                                       << "— the virtual display could not be turned on:" << error;
                            worker->deleteLater();
                            respond(HttpResponse::error(
                                500, "The virtual display could not be turned on: " + error));
                            return;
                        }
                        claimThenStart();
                    });
            };
        }

        // Wait for this slot's previous child to release its ports.
        if (previousWorker)
            QObject::connect(previousWorker, &QObject::destroyed, qApp, readyThenStart);
        else
            readyThenStart();
    };

    // ── Several devices on one stream (multi_session_enabled, issue #68) ─────
    // The owner stream of a host, as the join route needs it: on a named app
    // when one is (two people may stream two apps of a native host side by
    // side). With no owner's stream up there, a stream its owner left to its
    // guests, which stays its owner's (the gate tells a start to join it).
    const auto joinStreamOf = [&g_Pool, &computerManager, &streamDesk,
                               isOwnerSlot](const QString& hostUuid, int appId) {
        JoinRoutesDeps::Stream s;
        QString backend;
        if (NvComputer* host = computerManager.getHost(hostUuid)) {
            backend = host->backendType;
            // Each device has its own session there: there is nobody's to join.
            s.supported = backend != QLatin1String("wolf") && backend != QLatin1String("multiseat");
        }
        // The screen asked for, compared as the gate compares it.
        const QString screen = appId > 0 ? captureKeyFor(backend, appId) : QString();
        QList<MultiSessionGate::Candidate> streams;
        for (int i = 0; i < g_Pool.size(); ++i) {
            const SessionPool::Slot& sl = g_Pool.at(i);
            if (!sl.worker || sl.hostUuid != hostUuid) continue;
            if (isOwnerSlot(i))
                streams.append(MultiSessionGate::Candidate{
                    {sl.owner, sl.appId, i, MultiSessionGate::Reach::OwnerSlot},
                    sl.clientUniqueId,
                    sl.screenKey});
            else
                streams.append(MultiSessionGate::Candidate{
                    {sl.streamOwner, sl.appId, i, MultiSessionGate::Reach::GuestSlot},
                    sl.clientUniqueId,
                    sl.screenKey});
        }
        const int pick = MultiSessionGate::joinableStream(streams, appId, screen);
        if (pick >= 0) {
            s.live = true;
            s.appId = streams.at(pick).stream.appId;
            s.owner = streams.at(pick).stream.owner;
            if (streamDesk) {
                s.number = g_Pool.at(streams.at(pick).stream.slot).streamNumber;
                s.owner = streamDesk->owner(s.number);
            }
        }
        return s;
    };
    auto ownerProofs = std::make_shared<OwnerProof>();
    shareDeps.proofs = ownerProofs;
    // Sharing asks the stream PIN, typed each time, on the tries of a start
    // and a join (StartPin::askTyped): no pass opens the board.
    shareDeps.streamPinRefusal = [serverPin, &startPins, revokeUnjoinedOnNewPin](
                                     const HttpRequest& req, const QJsonObject& body) {
        revokeUnjoinedOnNewPin();
        const StreamOwner caller =
            StreamOwner::of(req.isThisMachine, HttpServer::sessionTokenFromRequest(req));
        return startPins.askTyped(
            caller, serverPin(), body,
            AuthManager::rateLimitKey(AuthManager::attemptAddress(req.clientAddress, req.headers)));
    };
    shareDeps.streamPinInForce = [serverPin]() { return !serverPin().isEmpty(); };
    shareDeps.streamPinTypedForLive = [serverPin, &startPins, liveStartKeys,
                                       revokeUnjoinedOnNewPin](const HttpRequest& req,
                                                               const QString& hostUuid) {
        revokeUnjoinedOnNewPin();
        return startPins.typedForLive(
            StreamOwner::of(req.isThisMachine, HttpServer::sessionTokenFromRequest(req)), hostUuid,
            serverPin(), liveStartKeys());
    };
    shareDeps.beforeGuestPin = revokeUnjoinedOnNewPin;
    if (streamDesk) {
        StreamDesk* desk = streamDesk.get();
        // Who asks about a link. Its session only once @p proven, and with a
        // pairing key: the route checked its proof, or the tunnel did as the
        // line opened. Without one it is this PC, or nobody.
        const auto linkCaller = [&authManager](const HttpRequest& req, bool proven) {
            const QString token = HttpServer::sessionTokenFromRequest(req);
            StreamCaller caller;
            if (proven && !authManager.sessionPairingKey(token).isEmpty()) caller.session = token;
            caller.thisPc = askedOnThisPc(req);
            caller.plainHttp = req.lanHttp;
            caller.booth = req.adminLocked;
            return caller;
        };
        shareDeps.linkRight = [desk, linkCaller, &g_Pool, &shareManager, isOwnerSlot,
                               eachItsOwnSession](const HttpRequest& req, const QString& hostUuid,
                                                  int appId, int slot) {
            const StreamCaller caller = linkCaller(req, true);
            StreamDesk::Link link;
            if (eachItsOwnSession(hostUuid)) {
                // Its own stream there, and the links it opened onto it.
                for (int i = 0; i < g_Pool.size(); ++i) {
                    const SessionPool::Slot& sl = g_Pool.at(i);
                    if (!isOwnerSlot(i) || !g_Pool.live(i) || sl.hostUuid != hostUuid) continue;
                    if (link.answer != StreamDesk::Link::Answer::Yes)
                        link.answer = StreamDesk::Link::Answer::NotYours;
                    if (caller.plainHttp || !caller.is(sl.owner) ||
                        (slot >= 0 && !caller.is(shareManager.seatOwner(slot))))
                        continue;
                    link = {StreamDesk::Link::Answer::Yes,
                            0,
                            {hostUuid, sl.screenKey, sl.appId},
                            sl.owner};
                }
            } else {
                link = slot >= 0 && !hostUuid.isEmpty() ? desk->linkOf(caller, slot)
                                                        : desk->newLink(caller, hostUuid, appId);
            }
            ShareRoutesDeps::LinkRight out;
            const auto refuse = [](const char* error, int status) {
                HttpResponse r = HttpResponse::json(
                    QJsonObject{{QStringLiteral("error"), QLatin1String(error)}}, status);
                r.headers[QStringLiteral("Cache-Control")] = QStringLiteral("no-store");
                return r;
            };
            switch (link.answer) {
            case StreamDesk::Link::Answer::NoStream: out.refused = refuse("no_stream", 409); break;
            case StreamDesk::Link::Answer::NotYours: out.refused = refuse("not_owner", 403); break;
            case StreamDesk::Link::Answer::Yes:
                out.hostUuid = link.place.hostUuid;
                out.appId = link.place.appId;
                out.owner = link.owner;
                out.stream = link.stream;
                break;
            }
            return out;
        };
        shareDeps.tieLink = [desk, linkCaller](const HttpRequest& req, int slot, quint64 stream) {
            return desk->tieLink(slot, stream, linkCaller(req, true));
        };
        shareDeps.linkGiven = [desk, linkCaller](const HttpRequest& req, int slot) {
            return desk->linkGiven(slot, linkCaller(req, true));
        };
        shareDeps.mayEndLink = [desk, linkCaller](const HttpRequest& req, int slot, bool proven) {
            return desk->mayEndLink(linkCaller(req, proven), slot);
        };
        shareDeps.seatWaits = [desk](int slot) { return desk->waitsFor(slot); };
    }

    registerShareRoutes(server, shareManager, shareDeps);

    JoinRoutesDeps joinDeps;
    joinDeps.sessionToken = [](const HttpRequest& req) {
        return HttpServer::sessionTokenFromRequest(req);
    };
    joinDeps.pairingKey = [&authManager](const QString& token) {
        return authManager.sessionPairingKey(token);
    };
    joinDeps.isEphemeral = [&authManager](const QString& token) {
        return !authManager.isLastingSession(token);
    };
    joinDeps.machineName = [&authManager](const QString& token) {
        const QString name = authManager.sessionMachineName(token);
        return name.isEmpty() ? authManager.lanHttpMachineName(token) : name;
    };
    joinDeps.lanHttpToken = [&authManager](const HttpRequest& req) {
        if (!req.lanHttp) return QString();
        const QString token = HttpServer::streamTokenFromRequest(req);
        return authManager.validateLanHttpSession(token, req.clientAddress) ? token : QString();
    };
    // One seat per TV: a seat it held before, on another host's stream, goes
    // first, its cookie ended with it.
    joinDeps.keepLanSeat = [&authManager, &lanSeats, &shareManager,
                            &shareDeps](const QString& token, int slot, const QString& cookie) {
        const QString id = authManager.sessionIdForToken(token);
        if (id.isEmpty()) return false;
        const LanSeats::Seat before = lanSeats.seatOf(id);
        if (before.held() && before.slot != slot && shareManager.isBooth(before.slot) &&
            shareManager.slotForCookie(before.cookie) == before.slot) {
            if (shareDeps.stopPlayerStream) shareDeps.stopPlayerStream(before.slot, true);
            shareManager.deactivate(before.slot, ShareManager::EndReason::GuestLeft);
        }
        lanSeats.hold(id, slot, cookie);
        return lanSeats.seatOf(id).slot == slot;
    };
    joinDeps.hostKeyId = [&appSettings]() {
        return PairingCrypto::keyId(appSettings.hostSigningPublicKey());
    };
    // The caller the server trusts: through a proxy on this machine, the
    // visitor it names; through the tunnel, the address ICE settled on.
    joinDeps.addressKey = [](const HttpRequest& req) {
        return AuthManager::rateLimitKey(
            AuthManager::attemptAddress(req.clientAddress, req.headers));
    };
    joinDeps.reportAuthFailure = [&server](const QString& address) {
        server.reportAuthFailure(address);
    };
    joinDeps.ownerStream = joinStreamOf;
    joinDeps.pin = serverPin;
    joinDeps.desk = streamDesk.get();
    joinDeps.pinAsked = streamPinAsked;
    joinDeps.ceiling = [&appSettings]() { return appSettings.multiSessionLevel(); };
    joinDeps.nowMs = []() { return QDateTime::currentMSecsSinceEpoch(); };
    // Its stream first, then the seat, then a TV's kept cookie for it: the
    // device cannot come back between the steps.
    const auto endSeatSaying = [&shareManager, stopGuestStream, &lanSeats](int slot,
                                                                           const QJsonObject& why) {
        stopGuestStream(slot, true, why);
        shareManager.deactivate(slot, ShareManager::EndReason::OwnerToggle);
        lanSeats.releaseSlot(slot);
    };
    joinDeps.endSeat = [endSeatSaying](int slot) { endSeatSaying(slot, QJsonObject()); };
    endJoinedSeat = joinDeps.endSeat;
    endSentAwaySeat = [endSeatSaying](int slot) {
        endSeatSaying(slot, TakeoverNotice::sentAway());
    };
    registerJoinRoutes(*server.router(), shareManager, joinPins, *ownerProofs, joinedLevels,
                       joinDeps);

    // A TV's seat on somebody else's stream lasts as long as the TV may be
    // here: its session live (not revoked, not out of time, its approver still
    // there) and its address still on lan_http_clients. Ended at once when
    // its session goes; the list, read from the settings file, is looked at
    // every 15 seconds. The seat's cookie ends with it.
    LanSeats::Sweep lanSeatsSweep;
    lanSeatsSweep.liveAddress = [&authManager](const QString& id) {
        return authManager.liveLanHttpAddress(id);
    };
    lanSeatsSweep.listed = [&server](const QString& address) {
        return server.lanHttpListed(address);
    };
    lanSeatsSweep.seatLive = [&shareManager](const LanSeats::Seat& seat) {
        return shareManager.isBooth(seat.slot) &&
               shareManager.slotForCookie(seat.cookie) == seat.slot;
    };
    lanSeatsSweep.close = [&shareManager, &shareDeps](int slot) {
        if (shareDeps.stopPlayerStream) shareDeps.stopPlayerStream(slot, true);
        shareManager.deactivate(slot, ShareManager::EndReason::OwnerToggle);
    };
    const auto closeLanSeats = [&lanSeats, lanSeatsSweep](const QString& goneId) {
        const int ended = lanSeats.sweep(goneId, lanSeatsSweep);
        if (ended > 0)
            Logger::info(QStringLiteral("[LanHttp] %1 seat(s) on another stream ended: the TV "
                                        "may no longer be here")
                             .arg(ended));
    };
    QObject::connect(
        &authManager, &AuthManager::sessionEnded, qApp,
        [closeLanSeats](const QString& id, AuthManager::SessionEnd) { closeLanSeats(id); });
    // A seat that changed (left, sent away, its stream ended, another device
    // on it since): a TV's row no longer good is forgotten at once.
    QObject::connect(&shareManager, &ShareManager::slotChanged, qApp,
                     [closeLanSeats, &lanSeats](int) {
                         if (lanSeats.size() > 0) closeLanSeats(QString());
                     });
    // Every session at once (an empty id): every seat is looked at now.
    QObject::connect(&authManager, &AuthManager::streamingSessionRevoked, qApp,
                     [closeLanSeats](const QString& id) { closeLanSeats(id); });
    QTimer lanSeatsTimer;
    lanSeatsTimer.setInterval(15000);
    QObject::connect(&lanSeatsTimer, &QTimer::timeout, qApp, [closeLanSeats, &lanSeats]() {
        if (lanSeats.size() > 0) closeLanSeats(QString());
    });
    lanSeatsTimer.start();

    // The stream join PIN on the admin page and the command line.
    JoinPinRoutesDeps joinPinDeps;
    // multi_session_enabled as this run reads it (HttpRequest::multiSession).
    joinPinDeps.shown = [&appSettings, multiSession]() {
        return multiSession && appSettings.multiSessionPinShown();
    };
    joinPinDeps.enabled = [&appSettings]() { return appSettings.multiSessionPinEnabled(); };
    joinPinDeps.setEnabled = [&appSettings, &startPins, liveStartKeys, &shareManager,
                              revokeUnjoinedOnNewPin, streamPinAsked, perStreamPin](bool on) {
        if (perStreamPin) {
            // Each stream's PIN, asked from here on or not (StreamDesk).
            appSettings.setMultiSessionPinEnabled(on);
            streamPinAsked();
            return;
        }
        // Turned on again: a pass of a stream that no longer runs goes, and so
        // does an invitation no device has come in by.
        if (on && !appSettings.multiSessionPinEnabled()) {
            startPins.dropNotLive(liveStartKeys());
            startPins.newEpoch();
            shareManager.deactivateUnjoined(ShareManager::EndReason::OwnerToggle);
        }
        appSettings.setMultiSessionPinEnabled(on);
        revokeUnjoinedOnNewPin();
    };
    joinPinDeps.code = [&appSettings]() { return appSettings.ensureMultiSessionPinCode(); };
    joinPinDeps.regenerate = [&appSettings]() { return appSettings.regenerateMultiSessionPin(); };
    joinPinDeps.resetEveryone = [&joinPins, &startPins, liveStartKeys, &shareManager,
                                 revokeUnjoinedOnNewPin]() {
        joinPins.resetEveryone();
        // A new PIN: the passes of streams that still run stay, the others go,
        // and so does an invitation no device has come in by.
        startPins.dropNotLive(liveStartKeys());
        startPins.newEpoch();
        shareManager.deactivateUnjoined(ShareManager::EndReason::OwnerToggle);
        revokeUnjoinedOnNewPin();
    };
    joinPinDeps.perStream = perStreamPin;
    registerJoinPinRoutes(*server.router(), joinPinDeps);

    // Diagnostics: the browsers' console (debug mode) and the "Download logs"
    // archive. Static: its thread must be joined after the event loop, and
    // before the Logger it reads the path of goes away.
    static LogArchive logArchive;
    // The names the archive replaces (LogScrubber): the hosts, this PC, the
    // instance and the account the server runs as (scrubNames, above).
    registerLogRoutes(server, logArchive, scrubNames);
    // The owner's "Send feedback" (Feedback.h).
    registerFeedbackRoutes(server, feedback);
    // A page's error lines at a stream's end; a guest's by its slot's cookie.
    registerErrorRoutes(server, errorReports, [&shareManager](const HttpRequest& req) {
        return shareManager.slotForCookie(
            HttpServer::cookieFromRequest(req, ShareManager::kPlayerCookie));
    });

    // /ws2../ws5 carry a player's video and input. Only the mw_player cookie
    // that matches THAT slot's live activation opens them — the session-cookie
    // check the owner's slots go through would reject every player.
    server.setPlayerSlotAuthorizer([&shareManager](const HttpRequest& req, int slot) {
        return shareManager.slotForCookie(
                   HttpServer::cookieFromRequest(req, QStringLiteral("mw_player"))) == slot;
    });

    if (!server.start(httpsPort)) return 1;

    // The ports taken (a fallback may stand for the one asked), except those
    // the command line gave for this run.
    {
        const quint16 activeHttps = server.activeHttpsPort();
        const quint16 activeHttp = server.httpPort();
        appSettings.keepListenerPorts(activeHttp, cliHttpPort != 0, activeHttps, cliHttpsPort != 0);

        // A port taken in place of the one asked for may be one of the
        // owner's list of router ports (router_ports_allowed): the list is
        // refused from here on, as it would have been at the start. No hole
        // already held can lead to this listener: a TCP forward of X to X
        // exists only while the mux holds X, and then HTTPS cannot bind X.
        const mw::routerports::AllowedPorts& allowed = mw::routerports::allowedPorts();
        for (const quint16 active : {activeHttp, activeHttps}) {
            if (active == 0 || !allowed.contains(active)) continue;
            mw::routerports::AllowedPorts refused;
            refused.state = mw::routerports::AllowedPorts::State::Invalid;
            refused.why = QStringLiteral("%1: %2 is this server's own port, taken in place of the "
                                         "one asked for")
                              .arg(QLatin1String(mw::routerports::kAllowedKey))
                              .arg(active);
            mw::routerports::setAllowedPorts(refused);
            qWarning().noquote() << "[Ports]" << refused.why
                                 << "— the whole list is refused: nothing more is asked of the "
                                    "router until it is mended";
            break;
        }
    }

    // Tell the manager which ports the server actually listens on, so its
    // hairpin test probes the right one.
    internetAccess.setPorts(server.httpPort(), server.activeHttpsPort());

    // Announce this server on the LAN (_moonlightweb._tcp), so the TV app finds
    // it without typing an address. Through the OS's own mDNS responder: binding
    // UDP 5353 ourselves for good is what ComputerManager avoids. Its TXT record
    // carries the name this install goes by, read here once: a rename in the
    // admin page reaches the announcement at the next start of the server.
    MdnsAdvertiser mdnsAdvertiser;
    mdnsAdvertiser.start(
        MdnsAdvertiser::instanceName(QSysInfo::machineHostName(), mw::edition::isDev()),
        server.activeHttpsPort(), PairingCrypto::keyId(appSettings.hostSigningPublicKey()),
        appSettings.displayName());

    // URL for the host machine's own entry points (Desktop shortcut, installer
    // post-install page, Dock, tray, startup open).
    //
    // Loopback. These entry points are, by construction, clicked by someone
    // sitting AT the machine, and loopback is the one address that is always
    // true for them: it needs no DNS, no certificate order, no port forwarding,
    // and no cooperation from the router. It is also the only address that
    // proves where the browser runs, so admin is granted by the connection
    // itself rather than by a key travelling in a URL.
    //
    // Some of them make an exception, and only when the internet way in has been
    // consented to AND answers when asked: both tray entries that lead into the
    // app — Open and Server Settings — the admin page opened at launch, and the
    // installer's "open the admin page" on its Finish page. They lead to pages
    // whose worth is in being readable without an interstitial, and the
    // rendezvous carries them under a certificate the browser trusts.
    //
    // What separates those from the rest is not which page they lead to, it is
    // WHEN the address is decided. They are resolved at the click, so the answer
    // can be "the internet, right now, and here is a key spent on this one
    // visit". The installer counts as one of them even though a [Run] entry is
    // declared long before it fires: it asks GET /api/server/remote-link over
    // loopback while its last progress page is still on screen, seconds before
    // the click it is preparing for. The shortcut and the tooltip are the ones
    // written down ahead of any click: a file on disk cannot hold a single-use
    // key, and an address that is sometimes right is worse than one that is
    // always plain. They stay on loopback.
    //
    // It used to prefer the public sub-domain whenever one was published,
    // trusted and reflected back to the LAN, on the reasoning that the host
    // machine should use the same address as everyone else. That reasoning is
    // gone: everyone else now arrives through the rendezvous, which deliberately
    // grants no local privilege (see HttpServer's Arrival::Tunnel), and the
    // sub-domain is a legacy path that stops renewing in January 2027. Sending the
    // owner to a dying address — with the host key in the query string, and
    // therefore in browser history — to reach a page that is one hop away is
    // three costs for no benefit. The rendezvous address is what the exceptions
    // above hand out, and it carries its key in the fragment instead.
    //
    // The cost, stated plainly: a legacy instance whose sub-domain has a real
    // certificate loses the warning-free page locally, because loopback is
    // served by the self-signed certificate. One acceptance, once per browser.
    auto entryUrl = [&](const QString& path) -> QString {
        quint16 p = server.activeHttpsPort();
        return p == 443 ? QStringLiteral("https://localhost%1").arg(path)
                        : QStringLiteral("https://localhost:%1%2").arg(p).arg(path);
    };
    // In booth mode there is no admin page to point at: the app's front door.
    auto adminUrl = [entryUrl, adminLocked]() -> QString {
        return entryUrl(adminLocked ? QString() : QStringLiteral("/admin"));
    };
    // First-run provisioning written by the installer (authorize Internet
    // Access, pair the local Sunshine). Runs before the auto-start below so a
    // freshly authorized instance brings Internet Access up immediately. When it
    // applied a provisioning.json, the installer is polling its status file: feed
    // the asynchronous A-record (domain ready) step into the live checklist.
    // applyOnce() opens that step itself, which is what the handlers below key
    // off — no need for its return value here.
    Provisioning::applyOnce(QCoreApplication::applicationDirPath(), appSettings, computerManager);

    // Close the internet-link checklist step once the link is up. The shortcut
    // is rewritten alongside because the active HTTPS port is known by then,
    // not because the link itself changes: it is loopback either way.
    //
    // Gated on the step being "running" rather than on `provisioned`: the
    // in-app setup wizard (macOS/Linux) opens the very same step from
    // /api/setup/apply.
    QObject::connect(&internetAccess, &InternetAccessManager::ready, &app,
                     [&adminUrl](const QString&, const QString&) {
                         writeAdminShortcut(adminUrl());
                         if (arecordRunning())
                             Provisioning::setStepStatus(QStringLiteral("arecord"),
                                                         QStringLiteral("done"));
                     });
    QObject::connect(&internetAccess, &InternetAccessManager::error, &app, [](const QString&) {
        if (arecordRunning())
            Provisioning::setStepStatus(QStringLiteral("arecord"), QStringLiteral("failed"));
    });

    // Auto-start Internet Access if it was enabled before last shutdown, so the
    // public IP is known and the router has been asked at boot without waiting
    // for the user to toggle the checkbox in the UI.
    if (appSettings.internetAccessEnabled()) {
        qInfo() << "[main] internet_access_enabled is true — auto-starting...";
        internetAccess.start();
        QJsonObject st = internetAccess.statusJson();
        qInfo() << "[main] auto-start completed — active:" << internetAccess.isActive()
                << "domain:" << st.value("domain").toString()
                << "lastError:" << st.value("last_error").toString();
        // start() may resolve synchronously (no 'ready' signal emitted): reflect
        // the final state into the installer checklist either way.
        if (arecordRunning())
            Provisioning::setStepStatus(QStringLiteral("arecord"), internetAccess.isActive()
                                                                       ? QStringLiteral("done")
                                                                       : QStringLiteral("failed"));
    }

    // ── Does the internet way in actually answer? ────────────────────────────
    //
    // The held line already says a great deal: it is pinged and watchdogged, so
    // "online" means a browser can reach this machine THROUGH the introduction
    // server. It does not cover the first half of the journey — the browser has
    // to fetch an entry page from that server over ordinary HTTPS first, which
    // is a different front and can be down on its own. So the address is asked
    // the question a browser would ask it.
    //
    // Asked in the background, never with a nested event loop. This runs on the
    // same thread that serves HTTP, and blocking it while connections come and
    // go is how a server acquires a rare crash — one of the callers below IS a
    // request handler. Everything reads the last verdict instead, and asking
    // for it refreshes it for next time.
    //
    // Unknown counts as "no". Loopback always works; the internet link, when
    // this check is wrong about it, is a dead page that has already spent a
    // single-use key.
    QNetworkAccessManager entryProbeNam;
    bool entryAnswers = false;
    // Whether any verdict has been reached since the line was last wanted, and
    // how long ago that was: together they say whether an empty link is an
    // answer or merely "not yet" (see remoteLinkPending below). "Wanted" is this
    // process starting, or the switch being turned on while it runs — which is
    // what the setup wizard does seconds before its last button asks for a link.
    bool entryVerdictReached = false;
    QElapsedTimer sinceLineWanted;
    sinceLineWanted.start();
    QNetworkReply* entryProbeReply = nullptr;
    QElapsedTimer entryProbedAt;
    auto probeEntry = [&]() {
        const QString url = rendezvous.entryUrl();
        if (url.isEmpty() || !rendezvous.isOnline() || entryProbeReply) return;
        if (entryProbedAt.isValid() && entryProbedAt.elapsed() < 60000) return;
        entryProbedAt.restart();

        QNetworkRequest req{QUrl(url)};
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
        AddressRace::enableOn(req);
        req.setTransferTimeout(5000);
        entryProbeReply = entryProbeNam.get(req);
        QObject::connect(entryProbeReply, &QNetworkReply::finished, &app, [&]() {
            const int status =
                entryProbeReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            // Below 400 only. A 404 means the introduction server does not know
            // this identity, which is precisely the failure being looked for.
            const bool ok =
                entryProbeReply->error() == QNetworkReply::NoError && status >= 200 && status < 400;
            if (ok != entryAnswers)
                qInfo() << "[main] the internet entry page"
                        << (ok ? "answers" : "does not answer — falling back to loopback")
                        << "status" << status << entryProbeReply->errorString();
            entryAnswers = ok;
            entryVerdictReached = true;
            entryProbedAt.restart();
            entryProbeReply->deleteLater();
            entryProbeReply = nullptr;
        });
    };
    QObject::connect(&rendezvous, &RendezvousClient::onlineChanged, &app, [&](bool online) {
        // A line that just dropped tells us nothing about the entry page, and a
        // line that just came up deserves a fresh answer rather than the one
        // from before it went away.
        entryAnswers = false;
        entryProbedAt.invalidate();
        if (online) probeEntry();
    });

    // The keys this machine's own links open a page with: each made for one
    // link, good once and for ten minutes, kept in memory and nowhere else
    // (server/HostKeyVault.h). An earlier version kept one key in settings.json;
    // what is left of it there opens nothing any more and is removed.
    HostKeyVault hostKeys;
    appSettings.forgetLocalKey();

    // Whether the internet link would work right now. Asked on its own by a
    // caller that only waits for it (--wait-link): no key is made for the answer.
    auto remoteReady = [&]() -> bool {
        if (!rendezvousShouldRun() || !rendezvous.isOnline()) return false;
        // Refreshes the verdict for next time; this call reads the last one.
        probeEntry();
        return entryAnswers && !rendezvous.entryUrl().isEmpty();
    };

    // The way into this machine's own pages under a certificate the browser
    // already trusts.
    //
    // The address is the ordinary rendezvous one — the same link anybody uses to
    // reach this machine — with the host key appended as a FRAGMENT. That is the
    // whole trick and it is worth stating why it is not a query: a browser never
    // sends the fragment to the server it fetches from, so the introduction
    // server sees the identifier and nothing else, while the key reaches this
    // machine inside the tunnel's own encryption. As a query it would be in the
    // introduction server's request line, and from there in whatever it logs.
    //
    // The fragment carries a second thing: which page to land on. The path of
    // the address itself is spent on the identifier, and the bootstrap frees it
    // only after it has handed over — so without this the owner asking for the
    // settings page would arrive at the front door and have to walk there. It is
    // read and validated by the bootstrap, which accepts one plain path segment.
    // An empty `path` means the front door, and then nothing is said at all.
    //
    // Empty whenever any part is missing or the internet is not an option here,
    // because a link that cannot work is worse than no link: it is single-use
    // and the user would have spent it. Every caller falls back to loopback.
    //
    // The target alone, without its key: the link is OwnerHandoff::linkWith()
    // of it and of a key made at that moment.
    using MaybeTarget = std::optional<OwnerHandoff::Target>;
    auto remoteTarget = [&, remoteReady](const QString& path) -> MaybeTarget {
        if (!remoteReady()) return std::nullopt;
        const QString entry = rendezvous.entryUrl();
        if (entry.isEmpty()) return std::nullopt;
        return OwnerHandoff::Target{entry,
                                    path.isEmpty() ? QString() : QStringLiteral("&p=") + path};
    };
    auto remoteLink = [&hostKeys, remoteTarget](const QString& path) -> QString {
        const std::optional<OwnerHandoff::Target> target = remoteTarget(path);
        // Made here, for this link, once every other reason to hand out none
        // has been ruled out: a key waits ten minutes for the click it was
        // made for, and is in no file.
        return target ? OwnerHandoff::linkWith(*target, hostKeys.mint()) : QString();
    };

    // The same page under this machine's own address, with a key of its own:
    // what an entry point opens when the internet link would not work. The key
    // is what tells the page it was opened by this machine's owner, here.
    auto localTarget = [entryUrl](const QString& path) -> OwnerHandoff::Target {
        return OwnerHandoff::Target{entryUrl(path), QString()};
    };
    auto localLink = [&hostKeys, localTarget](const QString& path) -> QString {
        return OwnerHandoff::linkWith(localTarget(path), hostKeys.mint());
    };
    // The link an entry point opens is the internet one when there is one that
    // works, this machine's own otherwise. Each carries a key made for it, so
    // it is asked for at the click and never kept: not in a file, not in a
    // shortcut, not in a log.

    // What a browser this machine starts is given for the owner's link: this
    // machine's handoff page, with a nonce made for that link's target and for
    // @p account, the account the browser runs as (server/OwnerHandoff.h). The
    // page trades the nonce for the link on its own loopback connection,
    // POST /api/auth/owner-handoff, answered here.
    //
    // Empty when no page can be made for that account (never root, never one
    // of the system's own) or no listener is up: the caller then opens what it
    // opened when no link could be made, this machine's address without a key.
    // On macOS a browser is given its link with no command line
    // (OpenInBrowser.h), and it is the owner's link itself.
    OwnerHandoff ownerHandoff;
    server.setOwnerHandoffTrade([&ownerHandoff, &hostKeys](const HttpRequest& req, bool direct) {
        return ownerHandoff.answer(
            req, direct, [&req]() { return OwnerHandoff::connectionAccount(req); },
            [&hostKeys]() { return hostKeys.mint(); });
    });
    auto openTarget = [&server, &ownerHandoff, &hostKeys,
                       localTarget](const std::optional<OwnerHandoff::Target>& remote,
                                    const QString& path, const MachineAccount& account) -> QString {
        const OwnerHandoff::Target target = remote ? *remote : localTarget(path);
#if defined(Q_OS_MACOS)
        Q_UNUSED(ownerHandoff);
        Q_UNUSED(server);
        Q_UNUSED(account);
        return OwnerHandoff::linkWith(target, hostKeys.mint());
#else
        Q_UNUSED(hostKeys);
        const quint16 httpPort = server.activeHttpPort();
        const quint16 httpsPort = server.activeHttpsPort();
        if (httpPort == 0 && httpsPort == 0) return {};
        const QString nonce = ownerHandoff.issue(target, account);
        if (nonce.isEmpty()) {
            Logger::warning(QStringLiteral("[OwnerHandoff] No page is made for the account that "
                                           "asked: what opens is this machine's address, "
                                           "without a key"));
            return {};
        }
        return OwnerHandoff::pageUrl(httpPort, httpsPort, nonce);
#endif
    };
    auto openLink = [openTarget, remoteTarget](const QString& path,
                                               const MachineAccount& account) -> QString {
        return openTarget(remoteTarget(path), path, account);
    };

    // An empty link that is only "not yet": the internet way in is wanted, but
    // the line has not come up and been checked since this process started.
    // A caller that can afford to wait — the installer, which restarts this
    // server seconds before asking — keeps asking instead of settling for
    // loopback. On a slow machine the line and its check take about eleven
    // seconds from launch (Snapdragon 7c, 13/09/2026), and the installer's old
    // fixed six-second budget, started before the server was even back up,
    // expired first on every update. Bounded, so a machine whose line never
    // comes up stops being "pending" and gets its honest loopback answer.
    auto remoteLinkPending = [&]() -> bool {
        return rendezvousShouldRun() && !entryVerdictReached && sinceLineWanted.elapsed() < 20000;
    };

    // GET /api/server/remote-link — the link an entry point opens, for the ones
    // that live in another process: the tray client, which decorates a server it
    // cannot see, the command line (--open-link), the installer's last page. The
    // internet link when there is one that works, this machine's own address
    // otherwise, each with a key made for it.
    //
    // The host machine only: this hands out a live credential, the one that says
    // "the host machine's own browser". Not a computer of the network that
    // unlocked the admin page with the password: it administers, and is not the
    // host.
    //
    // `?p=` names the page, absent means the front door. It is checked against
    // the shape the bootstrap will accept rather than passed through, so this
    // route can never be the thing that puts an arbitrary string into a link
    // this machine hands its owner.
    //
    // `pending` is true while the internet link is only "not yet"
    // (remoteLinkPending): the url is then empty, for a caller that can wait to
    // ask again rather than settle for this machine's own address.
    //
    // `?probe=1` asks that one thing and no link: the answer is `pending` alone,
    // and no key is made, for a caller that is still waiting (--wait-link) and
    // will ask for the link itself when it is opened.
    //
    // `?open=1` asks for what a browser is given instead (openTarget): the
    // handoff page, with a nonce made for the account of the program that asks,
    // read from the local channel. Asked over that channel and nowhere else:
    // the tray client and --open-link, which start the browser themselves.
    server.router()->get("/api/server/remote-link", [remoteLink, remoteReady, remoteLinkPending,
                                                     localLink, remoteTarget,
                                                     openTarget](const HttpRequest& req) {
        if (!req.isHostMachine)
            return HttpResponse::error(403, "Only available to the host "
                                            "machine");
        if (req.queryParams.value(QStringLiteral("probe")) == QLatin1String("1")) {
            HttpResponse resp = HttpResponse::json(
                QJsonObject{{QStringLiteral("pending"), !remoteReady() && remoteLinkPending()}});
            resp.headers["Cache-Control"] = "no-store";
            return resp;
        }
        const bool open = req.queryParams.value(QStringLiteral("open")) == QLatin1String("1");
        if (open && !req.localChannel)
            return HttpResponse::error(403, "Only asked by a program of this machine");
        const QString path = req.queryParams.value(QStringLiteral("p"));
        static const QRegularExpression shape(QStringLiteral("^/[A-Za-z0-9_-]{1,32}$"));
        if (!path.isEmpty() && !shape.match(path).hasMatch())
            return HttpResponse::error(400, "Bad page");
        if (open) {
            const std::optional<OwnerHandoff::Target> remote = remoteTarget(path);
            const bool pending = !remote && remoteLinkPending();
            const QString url =
                pending ? QString()
                        : openTarget(remote, path, OwnerHandoff::accountOf(req.localCaller));
            HttpResponse resp = HttpResponse::json(
                QJsonObject{{QStringLiteral("url"), url}, {QStringLiteral("pending"), pending}});
            resp.headers["Cache-Control"] = "no-store";
            return resp;
        }
        const QString remote = remoteLink(path);
        const bool pending = remote.isEmpty() && remoteLinkPending();
        const QString url = !remote.isEmpty() ? remote : pending ? QString() : localLink(path);
        HttpResponse resp = HttpResponse::json(
            QJsonObject{{QStringLiteral("url"), url}, {QStringLiteral("pending"), pending}});
        resp.headers["Cache-Control"] = "no-store";
        return resp;
    });

    // GET /api/server/stream-activity — who is streaming this screen, for the
    // tray client. Same snapshot the in-process tray reads straight from the
    // slot table; this is how the tray that lives in another process gets it.
    //
    // Local callers only. It names devices and the people invited on them, and
    // nothing outside this machine has any business asking.
    server.router()->get("/api/server/stream-activity",
                         [streamActivity](const HttpRequest& req) -> HttpResponse {
                             if (!req.isLocal && !(req.adminLocked && req.isHostMachine))
                                 return HttpResponse::error(403, "Only available from localhost");
                             return HttpResponse::json(streamActivity().toJson());
                         });

    // POST /api/server/stream-disconnect {"id"} — the tray's Disconnect (issue
    // #42). From the local channel (the tray of a server that runs as a
    // service), or from a host or administrator session with its key; for
    // anyone else it does not exist, a page on this machine without a session
    // included. Never a script's (LocalRequest).
    server.router()->post(
        "/api/server/stream-disconnect",
        [&authManager, disconnectStream](const HttpRequest& req) -> HttpResponse {
            const QString token = HttpServer::sessionTokenFromRequest(req);
            if (!StreamActivity::mayDisconnect(req.localChannel, req.isLocal, req.lanHttp,
                                               authManager.isHostSession(token),
                                               authManager.isAdminSession(token), req.adminLocked))
                return HttpResponse::error(404, "Not Found");
            const QString id =
                QJsonDocument::fromJson(req.body).object().value(QStringLiteral("id")).toString();
            if (disconnectStream(id) == 0)
                return HttpResponse::json(QJsonObject{{"error", "gone"}}, 404);
            return HttpResponse::json(QJsonObject{{"stopped", true}});
        });

    // POST /api/admin/connection-history — the connection history as a file
    // (issue #42), the administrator's alone (ConnectionHistory::mayDownload):
    // a POST, so that the admin key comes with it. Personal data, never kept
    // in a cache. A byte-order mark first, or a spreadsheet reads the names in
    // its own code page.
    server.router()->post(
        "/api/admin/connection-history",
        [&connectionHistory](const HttpRequest& req) -> HttpResponse {
            if (!ConnectionHistory::mayDownload(req.isLocal, req.localChannel, req.lanHttp))
                return HttpResponse::error(403, "Only available to the administrator");
            Logger::info(QStringLiteral("[ConnectionHistory] Downloaded from the admin page"));
            HttpResponse resp;
            resp.statusCode = 200;
            resp.contentType = "text/csv; charset=utf-8";
            resp.headers["Content-Disposition"] =
                "attachment; filename=\"moonlightweb-connections.csv\"";
            resp.headers["Cache-Control"] = "no-store";
            resp.body = QByteArrayLiteral("\xEF\xBB\xBF") +
                        connectionHistory.download(QDateTime::currentDateTime());
            return resp;
        });

    if (rendezvousShouldRun()) rendezvous.start();

    // Write the Desktop admin shortcut with the best URL known at this point.
    writeAdminShortcut(adminUrl());

    // Configure HttpServer to proxy WebSocket upgrades to the signaling server.
    // Both HTTPS and WebSocket signaling share the same port (443 by default).
    server.setSignalingPort(signalingPort);
    // Legacy WSS StreamRelay uses the next port for its local WS server.
    server.setStreamRelayPort(signalingPort + 1);
    // Concurrent stream slots: slot 1 is the owner's standby (dual-stream
    // seamless switching), slots 2.. belong to invited players. Each child
    // listens on +10*slot / +10*slot+1, proxied at /wsN and /wsN/stream.
    for (int slot = 1; slot < kTotalSlots; ++slot)
        server.setSlotPorts(slot, slotSignalingPort(slot), slotSignalingPort(slot) + 1);
    // Slots above kTotalSlots are created on demand, so their route is
    // registered as the pool hands them out rather than claimed for the whole
    // plan at startup. This runs inside the launch request that asked for the
    // slot, so the route exists before the response naming /wsN leaves — and
    // both ends live on the HTTP event loop, which is also the thread the WS
    // upgrade reads m_SlotPorts on, so no lock is involved.
    g_Pool.setOnSlotCreated([&server, &slotSignalingPort](int slot) {
        server.setSlotPorts(slot, slotSignalingPort(slot), slotSignalingPort(slot) + 1);
        qInfo() << "[Session] Slot" << slot << "opened —" << SessionPool::wsPath(slot) << "on"
                << slotSignalingPort(slot);
    });
    server.setFirstPlayerSlot(kOwnerSlots);
    // Player slots end at kTotalSlots; slots above it are the owner's own extra
    // sessions on a second host, so the WS-upgrade auth treats them as the owner
    // (session / local privilege), not as players demanding an mw_player cookie.
    server.setFirstExtraSlot(kTotalSlots);

    // Single-tab dedup control channel: every open app tab keeps a WebSocket
    // (proxied at /ws/control) open here. A second launch asks us — over
    // POST /api/local/focus — to surface the admin page: redirect a connected
    // tab (no duplicate) if any, else open a fresh browser tab.
    ControlChannel controlChannel(signalingPort + 2);
    controlChannel.start();
    server.setControlPort(controlChannel.port());

    server.router()->post(
        "/api/local/focus",
        [&controlChannel, openLink, entryUrl, adminLocked](const HttpRequest& req) -> HttpResponse {
            // Loopback only: this is the private IPC surface a second local
            // launch uses, never something a remote peer should trigger.
            if (!req.isLocal && !(req.adminLocked && req.isHostMachine))
                return HttpResponse::error(403, "local only");
            QJsonObject obj;
            const QString path = adminLocked ? QString() : QStringLiteral("/admin");
            const MachineAccount self = OwnerHandoff::thisProcess();
            if (controlChannel.hasClients()) {
                controlChannel.broadcastFocusAdmin();
                obj["delivered"] = true;
            } else if (!hasGuiSession() || !OwnerHandoff::mayOpenFor(self)) {
                // A browser this server started would run as its account, and
                // a service's is nobody's desktop. The program that asked runs
                // on one: it opens the page itself, as its own account.
                obj["delivered"] = false;
                obj["open_here"] = true;
            } else {
                // The handoff page, for this server's own account: the page
                // that opens is this machine's owner's.
                const QString url = openLink(path, self);
                mw::openInBrowser(url.isEmpty() ? entryUrl(path) : url);
                obj["delivered"] = false;
            }
            return HttpResponse::json(obj, 200);
        });

    // — Internet Access via PowerDNS —

    // The key of a link this machine handed its owner is spent where it was
    // made (hostKeys, above).
    registerSystemRoutes(
        server, appSettings, authManager, internetAccess, computerManager,
        [&hostKeys](const QString& key) { return hostKeys.spend(key); },
        [&rendezvous, rendezvousShouldRun, &entryVerdictReached, &sinceLineWanted](bool enabled) {
            if (enabled && rendezvousShouldRun()) {
                // A line that is not up yet restarts the "not yet" window, so
                // the wizard's button waits for it instead of settling for
                // loopback on a server that has been running for hours.
                if (!rendezvous.isOnline()) {
                    entryVerdictReached = false;
                    sinceLineWanted.restart();
                }
                rendezvous.start();
            } else
                rendezvous.stop();
        },
        [&rendezvous]() {
            // `url` is empty until the identity is claimed, and
            // `online` says whether the line is actually up.
            // They are separate answers on purpose: an address
            // that exists but is not being held is a link that
            // would fail, and showing it as if it worked is
            // worse than showing nothing.
            QJsonObject rdv{{QStringLiteral("url"), rendezvous.entryUrl()},
                            {QStringLiteral("online"), rendezvous.isOnline()}};
            // Only when the client gave up: `online: false` alone reads as
            // "the line is down, it will come back", and this is the case
            // where it will not.
            if (const QString err = rendezvous.lastError(); !err.isEmpty())
                rdv[QStringLiteral("error")] = err;
            return rdv;
        },
        [&routerPorts](const HttpRequest& req) {
            // The browser's way here, as a stream would plan it: on this
            // machine or its network (streamClientKind), or a public address
            // that is this network's own (streamClientSameNetwork, without its
            // log line: the page asks at every launch). A mesh VPN is not.
            const NetClassify::Kind kind = streamClientKind(req);
            if (kind == NetClassify::Kind::Loopback || kind == NetClassify::Kind::Private)
                return true;
            return kind == NetClassify::Kind::Public &&
                   NetClassify::sharesHostNetwork(req.clientAddress, {routerPorts.publicIp()},
                                                  QNetworkInterface::allAddresses());
        },
        [](const QString& why) {
            // Built below, and forgotten before it goes (ControlTunnelForgotten).
            if (g_ControlTunnel) g_ControlTunnel->dropAllPeers(why);
        });

    // A device asking in by the QR code it shows, approved by the administrator
    // (server/PhonePairing.h). Here, after the rendezvous client: the QR code
    // opens this machine's public link while its line is up, which is where the
    // administrator's phone holds its session.
    // This host's own links, where a paired device of the house answers from
    // (server/HouseLink.h): read on every answer, so that a cable plugged in or
    // a Wi-Fi joined since the start counts at once.
    const auto thisHostsLinks = []() {
        QList<QPair<QHostAddress, int>> subnets;
        for (const QNetworkInterface& i : QNetworkInterface::allInterfaces()) {
            const auto flags = i.flags();
            if (!flags.testFlag(QNetworkInterface::IsUp) ||
                flags.testFlag(QNetworkInterface::IsLoopBack))
                continue;
            for (const QNetworkAddressEntry& e : i.addressEntries())
                if (e.prefixLength() > 0) subnets.append({e.ip(), e.prefixLength()});
        }
        return subnets;
    };
    const std::function<bool()> qrPairingWaiting = registerPairRequestRoutes(
        *server.router(), authManager,
        {[&appSettings]() { return appSettings.hostSigningPublicKey(); },
         &HttpServer::sessionTokenFromRequest,
         [&server](const QString& address) { server.reportAuthFailure(address); },
         [&authManager, &geoIpService](const QString& token, const QString& address) {
             geoIpService.lookupIp(
                 address, [&authManager, token](const QString& city, const QString& country) {
                     authManager.setSessionGeo(token, city, country);
                 });
         },
         [&rendezvous]() { return rendezvous.isOnline() ? rendezvous.entryUrl() : QString(); },
         []() { return QDateTime::currentSecsSinceEpoch(); },
         [&appSettings]() { return appSettings.pairRequestInternet(); },
         [&appSettings]() { return appSettings.sessionLocationEnabled(); },
         [&geoIpService](const QString& address) {
             // Known, or asked for once: the answer lands in the cache, where
             // the administrator's next look finds it.
             const QString city = geoIpService.cachedLocation(address).first;
             if (city.isEmpty())
                 geoIpService.lookupIp(address, [](const QString&, const QString&) {});
             return city;
         },
         thisHostsLinks, &HttpServer::isLocalRequest});

    // A TV on plain HTTP (issue #42, server/LanHttp.h): one of the devices the
    // owner listed in lan_http_clients, let in by the code it shows. Its book
    // is its own, apart from the one above; its approval page is under the
    // same public link while the line is up, and on this LAN otherwise.
    LanHttpPairing lanHttpBook;
    registerLanHttpRoutes(
        *server.router(), authManager, lanHttpBook,
        {[]() { return QDateTime::currentSecsSinceEpoch(); },
         [&server](const QString& address) { server.reportAuthFailure(address); },
         &HttpServer::sessionTokenFromRequest,
         [&rendezvous]() { return rendezvous.isOnline() ? rendezvous.entryUrl() : QString(); },
         [&server]() { return server.activeHttpsPort(); },
         [&appSettings]() { return appSettings.hostSigningPublicKey(); }, thisHostsLinks,
         &HttpServer::isLocalRequest});
    server.setLanHttpClientsProvider([&appSettings]() { return appSettings.lanHttpClients(); });
    // The router's address, for the reverse proxies of the LAN. The allocator
    // writes it in onDiscovered(), which the UPnP worker queues onto this
    // (main) thread, and the server reads it here too: no other thread
    // touches it. Empty until UPnP found the router.
    {
        QPointer<RouterPortAllocator> ports(&routerPorts);
        server.setGatewayAddressProvider(
            [ports]() { return ports ? ports->gatewayAddress() : QString(); });
    }
    // And the one host it reaches, by every route that names one: this
    // machine's own (LanHttp::hostAllowed, security review 13/11).
    server.setLanHttpHostCheck([&computerManager](const QString& id) {
        const NvComputer* host = computerManager.getHost(id);
        return host &&
               LanHttp::hostAllowed(host->uuid, host->backendType, NativeHostBackend::hostUuid(),
                                    NativeHostBackend::typeName(), LanHttp::kStreamsThisPc);
    });
    // A TV opens the signalling socket of its own stream's slot, and no other.
    // A seat a TV holds on somebody else's stream, while that seat is still
    // the one its cookie names: anything else is forgotten, never served.
    const auto lanSeatOf = [&lanSeats, &shareManager](const QString& id) {
        const LanSeats::Seat seat = lanSeats.seatOf(id);
        if (!seat.held()) return LanSeats::Seat{};
        if (!shareManager.isBooth(seat.slot) ||
            shareManager.slotForCookie(seat.cookie) != seat.slot) {
            lanSeats.release(id);
            return LanSeats::Seat{};
        }
        return seat;
    };
    server.setLanHttpSeatCookie([lanSeatOf](const QString& id) { return lanSeatOf(id).cookie; });
    server.setLanHttpSlotAuthorizer(
        [&authManager, &g_Pool, lanSeatOf](const QString& token, int slot) {
            const QString id = authManager.sessionIdForToken(token);
            if (id.isEmpty()) return false;
            // Its own stream's slot, or the seat it holds on somebody else's.
            if (lanSeatOf(id).slot == slot) return true;
            return g_Pool
                .slotsOfSession([&id](const QString& t) { return AuthManager::isTokenOf(t, id); })
                .contains(slot);
        });

    // ── The application, carried to a browser that cannot reach us ───────────
    //
    // The line above makes this machine findable; this makes it usable. A
    // browser that loaded the bootstrap opens a WebRTC connection straight here,
    // and the interface, the API and the streaming signalling all travel over
    // it. Nothing is served by the introduction server but those first few
    // kilobytes, which is the entire point of the arrangement.
    //
    // It is created unconditionally: it does nothing at all until the rendezvous
    // line announces a browser, and the line only runs with consent.
    ControlTunnel controlTunnel(&server, &authManager, &appSettings, &rendezvous, &routerPorts);
    // This house's public IPv4, from this host's own STUN query: the address a
    // browser behind the same outer router shows (streaming/OuterLanCopy.h)
    controlTunnel.setHousePublicIpv4([&internetAccess]() { return internetAccess.publicIp(); });
    // The same for the streams on the shared ports (withSharedPortsAnnounced)
    g_HousePublicIpv4 = [&internetAccess]() { return internetAccess.publicIp(); };
    // What comes in on a shared port for one of its agents is taken by it
    // (the router's TCP 443). Declared after it, gone before it.
    g_ControlTunnel = &controlTunnel;
    struct ControlTunnelForgotten
    {
        ~ControlTunnelForgotten()
        {
            g_ControlTunnel = nullptr;
            g_HousePublicIpv4 = nullptr;
        }
    } controlTunnelForgotten;
    // A device that signed in, or a player holding a live invitation, keeps its
    // tunnel when the introduction server goes away under it (TunnelPeerPolicy).
    controlTunnel.setKnownCaller([&server, &shareManager](const HttpRequest& req) {
        return server.isAuthenticated(req) ||
               shareManager.slotForCookie(
                   HttpServer::cookieFromRequest(req, QStringLiteral("mw_player"))) >= 0;
    });

    // Phase N: System tray icon. Its entries open the public domain (with the
    // host key) once Internet Access is live, https://localhost otherwise.
    // Skipped under a service supervisor: Windows accepts a Shell_NotifyIcon
    // from session 0 and reports success, so the icon is "created" on a desktop
    // no one is logged into — a phantom that only ever showed up in the log.
    // The desktop session gets its tray from runTrayClient() instead.
    TrayManager trayManager(&server);
    trayManager.setUrlProvider([entryUrl](const QString& path) { return QUrl(entryUrl(path)); });
    // A click opens the owner's link, the internet one or this machine's own
    // address with its key, by way of the handoff page and a nonce made for the
    // account this server runs as, which the browser it starts runs as. The
    // plain address above is what is written down (the log line at start-up),
    // and what is left if no link could be made.
    trayManager.setRemoteLinkProvider(
        [openLink](const QString& path) { return openLink(path, OwnerHandoff::thisProcess()); });
    trayManager.setActivityProvider(streamActivity);
    trayManager.setDisconnectHandler(
        [disconnectStream](const QString& id) { return disconnectStream(id) > 0; });
    trayManager.setAdminLocked(adminLocked);
    if (hasGuiSession()) trayManager.init();
    // A login item an earlier version wrote may name the bare binary, which
    // comes back after a reboot unable to capture (Linux; see Autostart.h).
    if (Autostart::isSupported()) Autostart::refreshLoginItem();

    // Click-to-photon latency flag: the overlay and its click source live on
    // their own thread, only while the setting is on, and only where there is a
    // screen to draw on — see LatencyFlag.h.
    LatencyFlag::setEnabled(hasGuiSession() && appSettings.latencyFlagEnabled());

    // Keyboard diagnostics: one line per printable key press saying how it was
    // resolved and what the host makes of it. Off unless "keyboard_debug" was
    // added to server.json by hand — see AppSettings::keyboardDebug(). Both
    // halves are set here because they answer different halves of the question:
    // the codec knows what went on the wire, the native module knows what its
    // own layout did with it, and neither can speak for the other.
    if (appSettings.keyboardDebug()) {
        InputMsg::setDebug(true);
        InputMsg::setQuietProbe(&mw::native::NativeHost::secureDesktopHasInput);
        mw::native::NativeHost::setKeyboardDiagnostics(true);
        qInfo() << "[KBD] keyboard diagnostics on — one line per printable key press, never on "
                   "the secure desktop";
    }

    // The hairpin verdict decides between the domain and loopback, and it can
    // flip long after startup (router reconfigured, periodic re-test): rebuild
    // the shortcut rather than leaving it on an address that stopped working —
    // or on loopback when the nicer one became usable.
    QObject::connect(&internetAccess, &InternetAccessManager::hairpinChanged, &trayManager,
                     [adminUrl](bool) { writeAdminShortcut(adminUrl()); });

    // The app is windowless, so on a manual launch (Apps / Start-menu click) the
    // browser IS the app surface: open it — the setup wizard on first run
    // (macOS/Linux; Windows provisioning is owned by the Inno Setup installer),
    // the app page afterwards. Automatic launches (--autostart from the login
    // item / logon task / installer) and headless sessions stay silent.
    if (hasGuiSession() && !parser.isSet(autostartOption)) {
#ifdef Q_OS_WIN
        const QString path = adminLocked ? QString() : QStringLiteral("/admin");
#else
        const QString path = adminLocked                    ? QString()
                             : appSettings.setupCompleted() ? QStringLiteral("/admin")
                                                            : QStringLiteral("/setup");
#endif
        // The internet link when the option is on and it answers, HTTPS loopback
        // otherwise — the same rule the tray's Server Settings follows, and for
        // the same reason: reached that way the page arrives under a certificate
        // the browser already trusts, instead of an interstitial to accept.
        //
        // Only /admin has an internet form worth preferring. /setup is the
        // first-run wizard: it runs before any of this exists, and it configures
        // the local desktop anyway.
        //
        // Waiting, and why it is bounded: the line takes a moment to come up and
        // the entry page a moment more to be asked. About six seconds covers
        // both on an ordinary connection, and a machine with no internet does
        // not sit staring at nothing — it opens loopback, which is exactly what
        // it did before.
        //
        // The first-run wizard is the exception (macOS/Linux): plain HTTP on
        // loopback, without a key, so that a first launch shows the wizard and
        // not the self-signed certificate's warning (server/FirstRunLink.h).
        // Its last step moves to HTTPS. No plain listener: the HTTPS link.
#ifdef Q_OS_WIN
        const bool wizardOnHttp = false;
#else
        const bool wizardOnHttp = path == QStringLiteral("/setup");
#endif
        HttpServer* const plainServer = &server;
        const bool wantRemote = path == QStringLiteral("/admin") && rendezvousShouldRun();
        auto attemptsLeft = std::make_shared<int>(wantRemote ? 14 : 1);
        QTimer* opener = new QTimer(&app);
        opener->setInterval(400);
        QObject::connect(opener, &QTimer::timeout, &app, [=]() {
            const std::optional<OwnerHandoff::Target> remote =
                wantRemote ? remoteTarget(path) : std::nullopt;
            if (!remote && --(*attemptsLeft) > 0) return;
            opener->stop();
            opener->deleteLater();
            QString url =
                wizardOnHttp ? FirstRunLink::wizardUrl(plainServer->activeHttpPort()) : QString();
            // The handoff page, for the account this process runs as, which the
            // browser it starts runs as; with none to be made, this machine's
            // address without a key.
            if (url.isEmpty()) url = openTarget(remote, path, OwnerHandoff::thisProcess());
            if (url.isEmpty()) url = entryUrl(path);
            // Without its fragment: that is where the nonce rides.
            QUrl logged(url);
            logged.setFragment(QString());
            qInfo() << "[main] Opening web UI:" << logged.toString();
            mw::openInBrowser(url);
        });
        // Defer so the TLS listener is fully accepting before the browser hits it.
        QTimer::singleShot(1200, opener, [opener]() { opener->start(); });
    } else if (!appSettings.setupCompleted()) {
        qInfo() << "[main] Setup pending, browser not auto-opened — visit /setup";
    }

    // Every address the UI answers on, not just the loopback one. On a headless
    // or autostarted instance this block is the only thing that ever tells the
    // operator where to point a browser, and localhost is the one address that
    // is useless from anywhere but the host itself. Same three sections as
    // `moonlightweb --status`, so both agree on what is reachable.
    //
    // The port is taken from the ACTIVE listener rather than the configured one:
    // a second instance behind the same NAT rebinds to a fallback port, and
    // printing the configured 443 would send the user to the wrong place.
    {
        const quint16 activePort = server.activeHttpsPort();
        const QString portSuffix =
            activePort == 443 ? QString() : QStringLiteral(":%1").arg(activePort);

        Logger::info("Server ready. Open https://localhost" + portSuffix + " in your browser.");

        // Multi-homed hosts (Hyper-V, VirtualBox, WSL) get several: only one is
        // on the shared LAN, the others reach their own VMs. Which is which is
        // not ours to guess, so list them best-first and let the user pick.
        for (const QString& ip : internetAccess.localIps())
            Logger::info("  From another machine on this network: https://" + ip + portSuffix);

        // A fresh install has no domain and never will: it is reached through
        // the rendezvous server instead, and that address is published nowhere.
        // This block used to know only about the sub-domain, so such an instance
        // was told about localhost and its LAN — and nothing else, on a machine
        // whose whole point is being reachable from elsewhere.
        //
        // Deliberately without the "the line is down" caveat `--status` prints:
        // the line is opened moments after this, so at this instant it is down
        // by construction and saying so would be alarming and wrong. When it
        // comes up, `[main] rendezvous line up — <url>` says so.
        const QString rdvUrl = rendezvous.entryUrl();
        if (internetAccess.isActive() && !internetAccess.domain().isEmpty()) {
            quint16 extPort = internetAccess.externalHttpsPort();
            if (extPort == 0) extPort = activePort;
            Logger::info("  From the internet: https://" + internetAccess.domain() +
                         (extPort == 443 ? QString() : QStringLiteral(":%1").arg(extPort)));
            // A user-owned domain does not replace the rendezvous: it is the
            // one address that works when the router forwards nothing.
            if (!rdvUrl.isEmpty()) Logger::info("  From the internet: " + rdvUrl);
        } else if (!rdvUrl.isEmpty()) {
            Logger::info("  From the internet: " + rdvUrl);
        } else if (rendezvousShouldRun()) {
            Logger::info("  From the internet: claiming an address — it is logged when the line "
                         "comes up");
        }
        // Nothing is printed when Internet Access is off: the operator turned it
        // off, or never turned it on. --status is where that gets explained.
    }

    // The channel the other programs of this install reach this server by: the
    // tray icon of a server that runs as a service, the command line, a second
    // launch (server/LocalChannel.h). Open since the start, it is routed to the
    // server now, once every route it may ask for exists. A server that could
    // not open it says so and runs without one: it never shares a name
    // something else already holds.
    *localChannelRoute = [&server](const mw::localchannel::Request& request,
                                   mw::localchannel::Server::Respond respond) {
        server.serveLocal(request, std::move(respond));
    };
    localChannel.route();
    machineChannel.route();
    Logger::info(QStringLiteral("[LocalChannel] routed to the server"));

#ifndef Q_OS_WIN
    // A stop by signal (systemctl stop, the package's pkill, a shutdown, the
    // end of a session) quits as the quit route does, so that what is held on
    // the router is taken off below. No new stream worker after it: a signal
    // to the service reaches its workers too, and their browsers ask again.
    {
        QString why;
        const bool caught = mw::quitsignals::install(
            &app,
            [](int signal) {
                Logger::info(QStringLiteral("[System] Quit asked by %1")
                                 .arg(mw::quitsignals::nameOf(signal)));
                mw::beginQuit();
                mw::quitsignals::restoreDefaults();
                QCoreApplication::exit(0);
            },
            &why);
        if (!caught)
            Logger::warning(
                QStringLiteral("[System] Signals keep their default action: %1").arg(why));
    }
#else
    // Signing out of Windows, a restart or a shutdown: Windows may end this
    // process as soon as it has been told, so what is held on the router is
    // taken off right there, within a budget under the system's wait, before
    // the message is answered (common/SessionEnd.h). Then the loop is asked to
    // end, for the case where only this application is asked to close.
    {
        QString why;
        const bool watched = mw::sessionend::install(
            [&routerPorts](mw::sessionend::End end) {
                Logger::info(
                    QStringLiteral("[System] Quit asked by the end of the Windows session (%1%2%3)")
                        .arg(mw::sessionend::nameOf(end.kind),
                             end.forced ? QStringLiteral(", forced") : QString(),
                             end.byService ? QStringLiteral(", told by the service") : QString()));
                mw::beginQuit();
                routerPorts.releaseBeforeExit(mw::sessionend::kReleaseBudgetMs);
                QCoreApplication::exit(0);
            },
            &why);
        if (!watched)
            Logger::warning(
                QStringLiteral("[System] The end of the Windows session is not watched: %1")
                    .arg(why));
    }

    // A server in session 0 (a boot task, a service wrapper) gets no
    // WM_ENDSESSION before Windows ends it at a restart: the edition's worker
    // service tells it instead (common/ServiceEnding.h), and it quits the same
    // way, through the same once-only guard. Watched in every session: where
    // WM_ENDSESSION came first, the service's word calls nothing.
    const bool sessionZero = mw::serviceending::runsInSessionZero();
    mw::serviceending::Watch::Options endingOptions;
    endingOptions.sessionZero = sessionZero;
    mw::serviceending::Watch endingWatch(
        std::move(endingOptions), []() { mw::sessionend::endFromService(); },
        [sessionZero, &routerPorts](mw::serviceending::Watch::Note note,
                                    mw::endingevent::Trust trust) {
            using Note = mw::serviceending::Watch::Note;
            const QString service = WorkerService::serviceName();
            switch (note) {
            case Note::Watched:
                if (sessionZero)
                    Logger::info(
                        QStringLiteral("[System] In session 0: a restart is told by the %1 service")
                            .arg(service));
                else
                    Logger::debug(
                        QStringLiteral("[System] A restart is also told by the %1 service")
                            .arg(service));
                break;
            case Note::WatchedLate:
                Logger::info(
                    QStringLiteral("[System] In session 0: a restart is told by the %1 service now")
                        .arg(service));
                break;
            case Note::Refused:
                Logger::warning(
                    QStringLiteral("[System] The end-of-restart signal is not trusted (%1): it is "
                                   "ignored until the next start")
                        .arg(mw::endingevent::trustText(trust)));
                break;
            case Note::Missing:
                // Only for a run that may hold something on the router: not
                // LAN-only, UPnP and Internet Access on. Anywhere else there
                // is nothing to leave behind, and nothing to warn about.
                if (mw::edition::lanOnly() || !routerPorts.enabled()) {
                    Logger::debug(QStringLiteral("[System] In session 0 without the %1 service "
                                                 "(nothing is asked of the router here)")
                                      .arg(service));
                    break;
                }
                Logger::warning(
                    QStringLiteral("[System] In session 0 without the %1 service: at a restart, "
                                   "what this server holds on the router, if anything, stays "
                                   "there until its next start takes it back, or until its "
                                   "lease ends")
                        .arg(service));
                break;
            }
        });
    endingWatch.start();
#endif

    // The admin page's box "One shared port for streams" is applied by a
    // restart, once nothing it would cut runs (server/SharedPortsRestart.h).
    SharedPortsRestart sharedPortsRestart(SharedPortsRestart::Probes{
        [&appSettings]() { return appSettings.iceUdpMux(); },
        []() { return IceMux::shared() != nullptr; },
        [&g_Pool, &computerManager, &qrPairingWaiting, &lanHttpBook, &selfUpdater]() {
            return g_Pool.anyInUse() || computerManager.pairingUnderWay() || qrPairingWaiting() ||
                   lanHttpBook.pending(QDateTime::currentSecsSinceEpoch()) > 0 ||
                   Provisioning::anyStepRunning() || selfUpdater.busy() || mw::quitting();
        },
        []() {
            return mw::restart::now(
                QStringLiteral("to apply \"One shared port for streams\", no stream running"));
        }});
    SharedPortsRestart::setShared(&sharedPortsRestart);
    struct SharedPortsRestartForgotten
    {
        ~SharedPortsRestartForgotten() { SharedPortsRestart::setShared(nullptr); }
    } sharedPortsRestartForgotten;

    const int exitCode = app.exec();
    mw::beginQuit();
#ifndef Q_OS_WIN
    // Whatever ended the loop: a signal from here on ends the process at once,
    // rather than being written to a pipe nobody reads any more.
    mw::quitsignals::restoreDefaults();
    const int releaseBudgetMs = 4000;
#else
    // The window's procedure calls nothing from here on: what it would use
    // is torn down below. The end of a session that ended the loop through
    // another way is met by the release below, within the same short budget.
    mw::sessionend::stopWatching();
    const int releaseBudgetMs = mw::sessionend::mayEnd() ? mw::sessionend::kReleaseBudgetMs : 4000;
#endif
    MicUplink::setHostStateElsewhere(nullptr);
    // The router first, before anything else is torn down: what this host
    // holds there is taken off within a budget, so that an uninstall or an
    // update that asked this process to quit (--quit-server) leaves nothing
    // on the box. A router that does not answer in time leaves the rest to
    // the record, for the next start. Already done when the end of the
    // Windows session asked for it: this call then returns at once.
    routerPorts.releaseBeforeExit(releaseBudgetMs);
    // A stream still running as the server stops: its line says so.
    const QStringList stillOpen = g_HistoryOpen.keys();
    for (const QString& streamId : stillOpen)
        historyEnd(streamId, ConnectionHistory::EndedBy::Server);
    // Joins the overlay thread: a joinable std::thread left to a static
    // destructor would terminate the process on its way out.
    LatencyFlag::setEnabled(false);
    return exitCode;
}