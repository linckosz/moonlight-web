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

#include "TrayManager.h"
#include "Autostart.h"
#include "common/Edition.h"
#include "common/OpenInBrowser.h"
#include "server/HttpServer.h"
#include "server/ServerRestart.h"

#include <QApplication>
#include <QStyle>
#include <QUrl>
#include <QIcon>
#include <QFile>
#include <QProcess>
#include <QCoreApplication>
#include <QAction>
#include <QGuiApplication>
#include <QMenu>
#include <QFont>
#include <QPainter>
#include <QPolygonF>
#include <QSignalBlocker>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>

namespace {

// Do not disturb (A137). Windows 11 says nothing about it through any
// documented call: SHQueryUserNotificationState answers "accepts
// notifications", and the shell reports the balloon it then swallows as shown.
// The quiet-hours profile it publishes for its own shell is the one place it
// shows, in a WNF state that ntdll reads and no SDK header declares.
//
// What this does, and all it does (agreed with the security review): one read,
// each time a notice is due, of that one state name, through
// NtQueryWnfStateData found with GetProcAddress, into a fixed buffer whose
// returned size is checked before use. Never a write, never a subscription. No
// function, a failed read or an unexpected size or value is "unknown", and the
// notice is then left to SHQueryUserNotificationState alone, as before.
constexpr quint64 kQuietHoursProfile =
    0x0D83063EA3BF1C75ull; // WNF_SHEL_QUIETHOURS_ACTIVE_PROFILE_CHANGED

using NtQueryWnfStateDataFn = LONG(NTAPI*)(const quint64* stateName, const void* typeId,
                                           const void* explicitScope, ULONG* changeStamp,
                                           void* buffer, ULONG* bufferSize);

struct QuietRead
{
    bool found = false; // NtQueryWnfStateData exists in this ntdll
    LONG status = -1;
    ULONG size = 0;
    quint32 profile = 0;
};

QuietRead readQuietHours()
{
    static const NtQueryWnfStateDataFn query = [] {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        const FARPROC p = ntdll ? GetProcAddress(ntdll, "NtQueryWnfStateData") : nullptr;
        return reinterpret_cast<NtQueryWnfStateDataFn>(reinterpret_cast<void*>(p));
    }();
    QuietRead r;
    if (!query) return r;
    r.found = true;
    // Room for more than the 4 bytes expected: a longer record then comes back
    // as its own size, and is refused for it, instead of as a failed call.
    quint32 buffer[4] = {};
    ULONG size = sizeof(buffer);
    ULONG stamp = 0;
    const quint64 name = kQuietHoursProfile;
    r.status = query(&name, nullptr, nullptr, &stamp, buffer, &size);
    r.size = r.status >= 0 ? size : 0;
    r.profile = buffer[0];
    return r;
}

// One log line whenever what was read changes (the first read included): the
// value, never more often than it moves.
void sayQuietHours(const QuietRead& r, ViewerNotices::QuietHours q)
{
    static QString said;
    QString line;
    if (!r.found)
        line = QStringLiteral("unreadable (no NtQueryWnfStateData): notices follow Windows' "
                              "state alone");
    else if (r.status < 0)
        line = QStringLiteral("unreadable (status 0x%1): notices follow Windows' state alone")
                   .arg(static_cast<quint32>(r.status), 8, 16, QLatin1Char('0'));
    else if (q == ViewerNotices::QuietHours::Unknown)
        line = QStringLiteral("profile %1 in %2 bytes, not understood: notices follow Windows' "
                              "state alone")
                   .arg(r.profile)
                   .arg(r.size);
    else
        line = QStringLiteral("profile %1 (%2)")
                   .arg(r.profile)
                   .arg(q == ViewerNotices::QuietHours::On ? QStringLiteral("on")
                                                           : QStringLiteral("off"));
    if (line == said) return;
    said = line;
    qInfo().noquote() << "[TrayManager] Do not disturb:" << line;
}

} // namespace
#endif

TrayManager::TrayManager(HttpServer* server, QObject* parent)
    : QObject(parent)
    , m_Server(server)
    , m_TrayIcon(nullptr)
    , m_Menu(nullptr)
    , m_DockMenu(nullptr)
{}

QIcon TrayManager::loadAppIcon()
{
    // Try the compile-time frontend path (development), then the
    // executable-relative bundle paths (installed artifact / macOS bundle).
    // PNG before .ico: QtGui decodes PNG natively, while .ico needs the
    // imageformats plugin which is not always deployed on Linux.
    // A DEV identity wears the blue variant, so a DEV install or a --dev
    // instance cannot be taken for the production one in the tray; the
    // production icon stays as a last resort rather than no icon at all.
    const QStringList roots = {
        QStringLiteral(FRONTEND_DIR),
        QCoreApplication::applicationDirPath() + QStringLiteral("/frontend/"),
        QCoreApplication::applicationDirPath() + QStringLiteral("/../Resources/frontend/"),
    };
    const QStringList names = {mw::edition::iconAsset(QStringLiteral("icon-512.png")),
                               mw::edition::iconAsset(QStringLiteral("favicon.ico")),
                               QStringLiteral("assets/icon-512.png"),
                               QStringLiteral("assets/favicon.ico")};
    for (const QString& root : roots) {
        for (const QString& name : names) {
            const QString path = root + name;
            if (!QFile::exists(path)) continue;
            QIcon icon(path);
            if (!icon.isNull()) return icon;
        }
    }
    return QIcon();
}

TrayManager::~TrayManager()
{
    if (m_TrayIcon) m_TrayIcon->hide();
    delete m_Menu;
    delete m_DockMenu;
}

bool TrayManager::init()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        qInfo() << "[TrayManager] System tray not available (headless or no desktop)";
        return false;
    }

    m_TrayIcon = new QSystemTrayIcon(this);
    m_Menu = new QMenu();

    QIcon icon = loadAppIcon();
    if (icon.isNull()) {
        qInfo() << "[TrayManager] app icon not found, using standard icon";
        icon = QApplication::style()->standardIcon(QStyle::SP_ComputerIcon);
    }
    m_Icon = icon;
    // Every count the tray may show, painted now rather than when it changes
    // during a stream (see noticeIcon for what drawing then costs).
    for (int http = 0; http < 2; ++http)
        for (int n = 1; n <= 10; ++n)
            m_CountIcons[http][n - 1] = withCount(icon, n, http == 1);
    m_WarnIcon = warningIcon();
    m_TrayIcon->setIcon(m_Icon);
    m_Clock.start();

    // The name, and — only while it is true — who is watching this screen. A
    // hover tooltip is read at a glance, by someone who is already at this
    // machine and about to click the menu that knows the right address;
    // spelling out a port there was a third place claiming to know the way in,
    // and the one least able to keep up with it. "Streaming (2)" is a different
    // kind of fact: it is about this machine right now, and there is nowhere
    // else it could be read without opening a page.
    refreshTooltip({});

    // Build context menu. In client mode the server is a service in another
    // session this process cannot see: the header says so, and Restart / Quit act
    // on that server (over loopback, via the handlers) rather than on this bare
    // tray — so they are named "… Server" to say whose lifetime they touch.
    if (m_ClientMode) {
        QAction* header = m_Menu->addAction(tr("Server runs as a system service"));
        header->setEnabled(false);
        m_Menu->addSeparator();
    }
    // Who is watching, above everything else, and only when someone is: an
    // entry that says "Streaming (2)" is news, and it leads to the one page
    // that can say more about it. It stays hidden the rest of the time rather
    // than showing "Streaming (0)" — a permanent entry reading zero is noise,
    // and the tooltip already answers "is anyone?" without a click.
    m_StreamingAction = m_Menu->addAction(tr("Streaming"));
    m_StreamingAction->setVisible(false);
    // Then one Disconnect per viewer (refreshViewerActions), inserted here.
    m_StreamingSeparator = m_Menu->addSeparator();
    m_StreamingSeparator->setVisible(false);
    connect(m_StreamingAction, &QAction::triggered, this, &TrayManager::onOpenSessions);

    QAction* openAction = m_Menu->addAction(tr("&Open"));
    QAction* controlPanelAction = m_Menu->addAction(tr("&Server Settings"));
    m_Menu->addSeparator();
    // Start at login: a tick that says whether the OS will launch this app at
    // the next logon, and flips it. Only where that is ours to do — a desktop
    // session with a mechanism behind it. Not in client mode: the server is a
    // service there, already up before anyone logs in, and a login item beside
    // it would only be another way into the very update trouble a service
    // install has. The tick is re-read from the OS each time the menu opens.
    if (!m_ClientMode && !m_AdminLocked && Autostart::isSupported()) {
        m_AutostartAction = m_Menu->addAction(tr("Start at &login"));
        m_AutostartAction->setCheckable(true);
        connect(m_AutostartAction, &QAction::toggled, this, &TrayManager::onAutostartToggled);
        connect(m_Menu, &QMenu::aboutToShow, this, &TrayManager::refreshAutostart);
        refreshAutostart();
    }
    QAction* restartAction =
        m_Menu->addAction(m_ClientMode ? tr("&Restart Server") : tr("&Restart"));
    m_Menu->addSeparator();
    QAction* quitAction = m_Menu->addAction(m_ClientMode ? tr("&Quit Server") : tr("&Quit"));

    connect(openAction, &QAction::triggered, this, &TrayManager::onOpen);
    connect(controlPanelAction, &QAction::triggered, this, &TrayManager::onOpenSettings);
    connect(restartAction, &QAction::triggered, this, &TrayManager::onRestart);
    connect(quitAction, &QAction::triggered, this, &TrayManager::onQuit);
    // Booth mode: nothing here may change or stop the server. Hidden rather
    // than left out, so the Dock menu below, which shares them, follows.
    if (m_AdminLocked) {
        controlPanelAction->setVisible(false);
        restartAction->setVisible(false);
        quitAction->setVisible(false);
    }
    connect(m_TrayIcon, &QSystemTrayIcon::activated, this, &TrayManager::onActivated);

    m_TrayIcon->setContextMenu(m_Menu);
    m_TrayIcon->show();
#ifdef Q_OS_WIN
    noticeIcon(); // rendered now, at startup, rather than at the first stream's start
#endif

#ifdef Q_OS_MACOS
    // Dock right-click menu — reuse the tray actions; macOS appends its own
    // Quit entry, so ours is omitted here.
    m_DockMenu = new QMenu();
    m_DockMenu->addAction(m_StreamingAction); // hides itself with the tray entry
    m_DockMenu->addAction(openAction);
    m_DockMenu->addAction(controlPanelAction);
    m_DockMenu->addSeparator();
    if (m_AutostartAction) {
        m_DockMenu->addAction(m_AutostartAction);
        connect(m_DockMenu, &QMenu::aboutToShow, this, &TrayManager::refreshAutostart);
    }
    m_DockMenu->addAction(restartAction);
    m_DockMenu->setAsDockMenu();

    // Clicking the Dock icon re-activates the app; with no native window the
    // expected result is the admin page in the browser. The app also activates
    // once at launch — filter that out with a short startup grace window.
    m_StartedAt.start();
    connect(qApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state == Qt::ApplicationActive && m_StartedAt.elapsed() > 3000)
                    onOpenSettings();
            });
#endif

    if (m_Activity) {
        m_ActivityTimer.setInterval(m_ActivityIntervalMs);
        connect(&m_ActivityTimer, &QTimer::timeout, this, &TrayManager::pollActivity);
        m_ActivityTimer.start();
        pollActivity(); // adopt whatever is already running, silently
    }

    // Query stripped: the entry URL carries the single-use host key (?mwk=...),
    // which has no business in a log file.
    QUrl logged = localUrl(QString());
    logged.setQuery(QString());
    qInfo() << "[TrayManager] System tray icon created" << (m_ClientMode ? "(client mode)" : "")
            << "for" << logged.toString();
    return true;
}

// "MoonlightWeb" alone when nobody is watching; the count on a second line when
// someone is, and a security notice on a third while a TV streams over plain
// HTTP. Windows shows them all, and every platform shows the first.
void TrayManager::refreshTooltip(const QList<StreamViewer>& viewers)
{
    if (!m_TrayIcon) return;
    m_TrayIcon->setToolTip(ViewerNotices::tooltip(mw::edition::displayName(), viewers));
}

void TrayManager::refreshViewerActions(const QList<StreamViewer>& viewers)
{
    // The TVs on plain HTTP first, the others in the server's order.
    QList<StreamViewer> ordered;
    for (const StreamViewer& v : viewers)
        if (v.lanHttp) ordered.append(v);
    for (const StreamViewer& v : viewers)
        if (!v.lanHttp) ordered.append(v);
    const QStringList labels = ViewerNotices::disconnectLabels(ordered);
    QStringList key;
    for (qsizetype i = 0; i < ordered.size(); ++i)
        key.append(ordered.at(i).instance + QLatin1Char('|') + labels.at(i) +
                   (ordered.at(i).lanHttp ? QStringLiteral("|http") : QString()));
    if (key == m_ViewerKey) return;
    m_ViewerKey = key;

    qDeleteAll(m_ViewerActions);
    m_ViewerActions.clear();
    for (qsizetype i = 0; i < ordered.size(); ++i) {
        const StreamViewer& v = ordered.at(i);
        // A TV on plain HTTP says so on its one line, after its name, under the
        // warning icon.
        auto* line = new QAction(labels.at(i), m_Menu);
        if (v.lanHttp) line->setIcon(m_WarnIcon);
        // Booth mode changes nothing from here; a line without an id names no
        // stream.
        const QString instance = v.instance;
        line->setEnabled(!m_AdminLocked && m_Disconnect && !instance.isEmpty());
        connect(line, &QAction::triggered, this, [this, instance]() { onDisconnect(instance); });
        m_Menu->insertAction(m_StreamingSeparator, line);
        m_ViewerActions.append(line);
    }
}

void TrayManager::onDisconnect(const QString& instance)
{
    if (!m_Disconnect || instance.isEmpty()) return;
    // The server says which stream it stopped, in its log; the tray only says
    // when it was gone already.
    if (!m_Disconnect(instance))
        qWarning() << "[TrayManager] Disconnect: that stream had ended already";
}

void TrayManager::notify(const QString& text)
{
#ifdef Q_OS_WIN
    m_TrayIcon->showMessage(mw::edition::displayName(), text, noticeIcon(), 5000);
#else
    // Elsewhere the type itself is read: the icon name and the urgency of a
    // freedesktop notification come from it.
    m_TrayIcon->showMessage(mw::edition::displayName(), text, QSystemTrayIcon::Information, 5000);
#endif
}

// The information icon of a notification, rendered once per device pixel ratio.
//
// Handed the style's icon, Qt for Windows renders it anew for every notice, at
// up to 256 px. That work runs on two threads of Qt's GUI pool, which end 30 s
// later, each with a hidden window. A window created or destroyed anywhere in
// the session holds the next SendInput press for up to one DWM frame (D29,
// 07/11/2026). The arrival notice comes at a stream's start, so its two threads
// ended half a minute into the stream. Kept, the same pixmap shows the same
// notice and is never drawn again.
QIcon TrayManager::noticeIcon()
{
    const qreal dpr = qApp->devicePixelRatio();
    if (m_NoticeIcon.isNull() || m_NoticeIconDpr != dpr) {
        const QIcon style = QApplication::style()->standardIcon(QStyle::SP_MessageBoxInformation);
        // The size Qt for Windows asks of the icon a notice is given.
        m_NoticeIcon = QIcon(style.pixmap(style.actualSize(QSize(256, 256))));
        m_NoticeIconDpr = dpr;
    }
    return m_NoticeIcon;
}

// One poll, three consequences: the tooltip, the menu entry, and a notification
// for each viewer who arrived or left since the last one.
//
// The comparison is by viewer id, not by count: two people swapping places
// between two polls leaves the count at 1, and both facts are worth a word. And
// a viewer only ever produces one notification per event, so a stream that
// merely changes quality (the standby leg is the same person continuing) says
// nothing — the provider is what guarantees that, by reporting people rather
// than sessions.
void TrayManager::pollActivity()
{
    if (!m_Activity || !m_TrayIcon) return;
    const StreamActivity activity = m_Activity();
    if (!activity.valid) return; // no answer is not an answer — keep what we had

    const ViewerNotices::Changes changes =
        m_Notices.observe(activity.viewers, QDateTime::currentDateTime(), activity.notify);

    // Logged as well as shown, because whether the desktop actually DISPLAYS a
    // notification is not ours to decide: Do Not Disturb, focus assist and the
    // shell's own rate limiting all swallow them silently, and without a line
    // here "no notification appeared" cannot be told from "none was sent".
    if (activity.notify) {
        for (const StreamViewer& v : changes.arrived)
            qInfo() << "[TrayManager] Notifying: arrival of" << ViewerNotices::nameOf(v);
        for (const StreamViewer& v : changes.left)
            qInfo() << "[TrayManager] Notifying: departure of" << ViewerNotices::nameOf(v);
    }
    // A TV let in for a short while by a paired device: told once, for
    // information (issue #42, Q3). Its address in the log, never the name.
    for (const StreamActivity::LetIn& l : activity.letIn) {
        if (l.at < m_LetInAt || (l.at == m_LetInAt && l.seq <= m_LetInSeq)) continue;
        m_LetInAt = l.at;
        m_LetInSeq = l.seq;
        const QString by = l.by.isEmpty() ? tr("a paired device") : l.by;
        const QString until = ViewerNotices::letInUntil(QDateTime::fromSecsSinceEpoch(l.endsAt),
                                                        QDate::currentDate(), QLocale());
        m_Notices.queueLetIn(QString::number(l.at) + QLatin1Char('|') + QString::number(l.seq),
                             tr("Browser at %1 let in by %2 until %3, over unencrypted HTTP. You "
                                "can revoke it in Active sessions.")
                                 .arg(l.address, by, until));
        qInfo() << "[TrayManager] Notifying: a TV let in for a short while at" << l.address;
    }
    releaseNotice();

    // The count says "someone is watching" on its own, whatever became of the
    // notices: a wrong reading of Windows' state, or a balloon nobody saw,
    // still leaves it there until the last viewer has gone. Yellow while a TV
    // streams over plain HTTP (issue #42).
    const int count = activity.count();
    bool plainHttp = false;
    for (const StreamViewer& v : activity.viewers)
        plainHttp = plainHttp || v.lanHttp;
    const int iconKey = count == 0 ? 0 : (plainHttp ? 100 : 0) + qMin(count, 10);
    if (iconKey != m_IconKey) {
        m_IconKey = iconKey;
        m_TrayIcon->setIcon(count == 0 ? m_Icon
                                       : m_CountIcons[plainHttp ? 1 : 0][qMin(count, 10) - 1]);
    }

    refreshTooltip(activity.viewers);
    if (m_StreamingAction) {
        m_StreamingAction->setText(tr("Streaming (%1)").arg(count));
        m_StreamingAction->setVisible(count > 0);
    }
    refreshViewerActions(activity.viewers);
    if (m_StreamingSeparator) m_StreamingSeparator->setVisible(count > 0);
}

// One notice at a time, and only once Windows says it would show it.
//
// SHQueryUserNotificationState is read before each: a full-screen game, a
// presentation or quiet hours make the notice wait (A137). So does Do not
// disturb, which that call does not see: read beside it (see readQuietHours).
// Waiting is logged once when it starts, and each notice let out after a wait
// once — never with a name: who watched is the tray's to say, not the log's.
void TrayManager::releaseNotice()
{
    const qint64 nowMs = m_Clock.elapsed();
    if (!m_Notices.due(nowMs)) return;
#ifdef Q_OS_WIN
    QUERY_USER_NOTIFICATION_STATE state = QUNS_NOT_PRESENT;
    const bool ok = SUCCEEDED(SHQueryUserNotificationState(&state));
    const QuietRead read = readQuietHours();
    const ViewerNotices::QuietHours quiet =
        ViewerNotices::quietHours(read.found && read.status >= 0, read.size, read.profile);
    sayQuietHours(read, quiet);
    const bool dnd = quiet == ViewerNotices::QuietHours::On;
    const bool shows = ViewerNotices::windowsShows(ok, static_cast<int>(state)) && !dnd;
#else
    // Elsewhere the notification service applies its own do-not-disturb, and
    // there is no state to ask for: a notice always goes out.
    const int state = 5;
    const bool dnd = false;
    const bool shows = true;
#endif
    if (!shows) {
        if (m_Notices.hold())
            qInfo().nospace() << "[TrayManager] Notice held (state " << static_cast<int>(state)
                              << (dnd ? ", do not disturb" : "") << "), " << m_Notices.waiting()
                              << " waiting";
        return;
    }
    const bool wasHeld = m_Notices.nextWasHeld();
    notify(m_Notices.take(QDateTime::currentDateTime(), nowMs));
    if (wasHeld)
        qInfo() << "[TrayManager] Held notice released," << m_Notices.waiting() << "waiting";
    static int droppedSaid = 0;
    if (m_Notices.dropped() != droppedSaid) {
        droppedSaid = m_Notices.dropped();
        qWarning() << "[TrayManager]" << droppedSaid
                   << "waiting notice(s) dropped, oldest first, over" << ViewerNotices::kMaxPeople
                   << "people";
    }
}

// The app's icon with a count in its lower right corner, white-ringed so it
// reads on a dark taskbar and a light one alike: blue, or yellow with a dark
// figure while a TV streams over plain HTTP. Painted once, at init, for every
// size a tray asks for: never while somebody is streaming (see noticeIcon for
// what drawing then costs).
QIcon TrayManager::withCount(const QIcon& base, int count, bool plainHttp)
{
    const QColor fill = plainHttp ? QColor(0xFF, 0xC4, 0x00) : QColor(0x2F, 0x80, 0xD8);
    const QColor ink = plainHttp ? QColor(0x1B, 0x1B, 0x1B) : QColor(Qt::white);
    const QString figure = count > 9 ? QStringLiteral("9+") : QString::number(count);
    QIcon out;
    for (int size : {16, 20, 24, 32, 40, 48, 64}) {
        QPixmap pm = base.pixmap(size, size);
        if (pm.isNull()) continue;
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        const qreal d = size * 0.62;
        const QRectF badge(size - d, size - d, d, d);
        p.setPen(QPen(Qt::white, qMax<qreal>(1.0, size / 16.0)));
        p.setBrush(fill);
        p.drawEllipse(badge.adjusted(0.5, 0.5, -0.5, -0.5));
        QFont font = p.font();
        font.setBold(true);
        font.setPixelSize(qMax(5, static_cast<int>(d * (figure.size() > 1 ? 0.5 : 0.72))));
        p.setFont(font);
        p.setPen(ink);
        p.drawText(badge, Qt::AlignCenter, figure);
        p.end();
        out.addPixmap(pm);
    }
    return out.isNull() ? base : out;
}

QIcon TrayManager::warningIcon()
{
    QIcon out;
    for (int size : {16, 20, 24, 32}) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal s = size;
        const QPolygonF triangle(
            {QPointF(s * 0.5, s * 0.08), QPointF(s * 0.95, s * 0.9), QPointF(s * 0.05, s * 0.9)});
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xFF, 0xC4, 0x00));
        p.drawPolygon(triangle);
        p.setBrush(QColor(0x1B, 0x1B, 0x1B));
        p.drawRoundedRect(QRectF(s * 0.45, s * 0.35, s * 0.1, s * 0.3), s * 0.03, s * 0.03);
        p.drawEllipse(QPointF(s * 0.5, s * 0.76), s * 0.06, s * 0.06);
        p.end();
        out.addPixmap(pm);
    }
    return out;
}

void TrayManager::onActivated(QSystemTrayIcon::ActivationReason reason)
{
    // Double-click opens the browser (Windows convention for tray default action)
    if (reason == QSystemTrayIcon::DoubleClick) onOpen();
}

// Build a localhost URL, preferring HTTPS; fall back to plain HTTP when the
// TLS listener is down (e.g. cert generation failed) so the tray still works.
// A provider installed by main.cpp takes precedence (public domain + host key
// once Internet Access is live).
QUrl TrayManager::localUrl(const QString& path) const
{
    if (m_UrlProvider) {
        QUrl url = m_UrlProvider(path);
        if (!url.isEmpty()) return url;
    }

    if (!m_Server) return QUrl(); // client mode: the provider above is all there is

    quint16 httpsPort = m_Server->activeHttpsPort();
    if (httpsPort != 0)
        return QUrl(QStringLiteral("https://localhost:%1%2").arg(httpsPort).arg(path));

    quint16 httpPort = m_Server->httpPort();
    if (httpPort != 0) return QUrl(QStringLiteral("http://localhost:%1%2").arg(httpPort).arg(path));

    return QUrl();
}

// One entry, two possible addresses, and the choice is not the user's to make.
//
// The internet link is preferred whenever there is one, for a single reason: it
// is the only address that reaches these pages under a certificate the browser
// already trusts. Loopback never will be — it is served by the self-signed
// certificate, and every visit costs an acceptance or a scary interstitial.
//
// The provider answers empty whenever that link would not work: the option is
// off, the line is down, or the introduction server did not respond when asked.
// So the fallback is not a guess — by the time we reach it, the internet has
// already been tried and found wanting, and loopback is what is left that
// always works. Nothing is said about it either way; the owner asked for a page,
// not for a report on how it was reached.
void TrayManager::openAppPage(const QString& path)
{
    const QString link = m_RemoteLink ? m_RemoteLink(path) : QString();
    if (!link.isEmpty()) {
        // Logged without its fragment. What rides there, the handoff page's
        // nonce (server/OwnerHandoff.h), or on macOS the key itself, is
        // single-use, but it still opens the owner's pages, and a log file is
        // exactly the place it must not outlive its one use in.
        QUrl logged(link);
        logged.setFragment(QString());
        qInfo() << "[TrayManager] Opening" << (path.isEmpty() ? QStringLiteral("/") : path)
                << "by the owner's link" << logged.toString();
        mw::openInBrowser(link);
        return;
    }

    QUrl url = localUrl(path);
    if (url.isEmpty()) {
        qWarning() << "[TrayManager] Cannot open — no HTTP/HTTPS listener running";
        return;
    }
    qInfo() << "[TrayManager] Opening" << url.toString();
    mw::openInBrowser(url.toString(QUrl::FullyEncoded));
}

void TrayManager::onOpen()
{
    openAppPage(QString());
}

void TrayManager::onOpenSettings()
{
    if (m_AdminLocked) {
        onOpen(); // no settings page in booth mode: the Dock click lands here
        return;
    }
    openAppPage(QStringLiteral("/admin"));
}

// The admin page, scrolled to its Sessions table — which is the only place that
// answers the question the menu entry just raised: who, since when, from where.
//
// Its own path rather than a fragment on /admin: the internet link carries the
// single-use host key in the fragment, and there is exactly one of those.
void TrayManager::onOpenSessions()
{
    openAppPage(QStringLiteral("/sessions"));
}

// Blocked so the OS probe does not come back as a toggle: setChecked() emits
// toggled(), and that would (re)install what was only being read.
void TrayManager::refreshAutostart()
{
    if (!m_AutostartAction) return;
    const QSignalBlocker quiet(m_AutostartAction);
    m_AutostartAction->setChecked(Autostart::isLoginItemInstalled());
}

// The tick is the request, the OS is the answer: on failure the tick goes back
// to what is actually true, and the log says why — a box that stays ticked
// after a refused write would be a promise nobody made.
void TrayManager::onAutostartToggled(bool on)
{
    qInfo() << "[TrayManager]" << (on ? "Enabling" : "Disabling") << "start at login";
    bool denied = false;
    const bool ok =
        on ? Autostart::installLoginItem(&denied) : Autostart::removeLoginItem(&denied);
    if (!ok) {
        qWarning() << "[TrayManager] Start at login could not be" << (on ? "enabled" : "disabled")
                   << (denied ? "(refused)" : "");
        // Refused: the item was made with more rights than this user has, so
        // the notice says what to do about it instead of only that it failed.
        const QString text = denied ? tr("Start at login was set up by the installer, with "
                                         "administrator rights. Run the installer again to "
                                         "change it.")
                             : on   ? tr("Could not enable start at login")
                                    : tr("Could not disable start at login");
        if (m_TrayIcon)
            m_TrayIcon->showMessage(mw::edition::displayName(), text, QSystemTrayIcon::Warning,
                                    8000);
    }
    refreshAutostart();
}

void TrayManager::onRestart()
{
    // Client mode: the "server" is a service in another session. Ask it to
    // restart over loopback (its supervisor respawns it) and keep this tray alive
    // to redecorate the new instance — the port poll in runTrayClient follows it.
    if (m_ClientMode) {
        if (!m_RestartServer) {
            qWarning() << "[TrayManager] Restart requested but no server handler is set";
            return;
        }
        qInfo() << "[TrayManager] Asking the server to restart...";
        if (m_TrayIcon)
            m_TrayIcon->showMessage(mw::edition::displayName(), tr("Restarting the server…"),
                                    QSystemTrayIcon::Information, 3000);
        m_RestartServer();
        return;
    }

    // This tray belongs to the server itself: restart it the way the admin
    // page does. The new copy waits for this one to be gone before it takes
    // the lock and the ports; under a supervisor this one exits to be respawned.
    qInfo() << "[TrayManager] Restarting application...";
    if (!mw::restart::now(QStringLiteral("tray")))
        qWarning() << "[TrayManager] Restart failed — could not launch new process";
}

void TrayManager::onQuit()
{
    // Client mode: "Quit Server" stops the service over loopback, then this tray
    // (which only decorated it) closes too. With no handler wired, fall back to
    // just closing the tray — the old non-destructive "Hide Tray Icon" behavior.
    if (m_ClientMode && m_QuitServer) {
        qInfo() << "[TrayManager] Asking the server to stop...";
        m_QuitServer();
    } else {
        qInfo() << "[TrayManager] Quitting on user request";
    }
    QApplication::quit();
}
