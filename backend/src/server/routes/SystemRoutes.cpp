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

#include "server/routes/SystemRoutes.h"
#include "server/routes/HostKeyRoute.h"
#include "server/routes/PairRequestRoutes.h"

#include "server/HttpServer.h"
#include "server/InternetAccessOff.h"
#include "server/LanHttp.h"
#include "server/RestRouter.h"
#include "server/AppSettings.h"
#include "common/DetachedProcess.h"
#include "server/AuthManager.h"
#include "server/Provisioning.h"
#include "server/RememberMeWrite.h"
#include "server/RouterSwitchesWrite.h"
#include "server/ServerRestart.h"
#include "server/SharedPortsRestart.h"
#include "network/IceMux.h"
#include "network/AllowedPorts.h"
#include "network/InternetAccessManager.h"
#include "network/RouterHoles.h"
#include "network/RouterPortAllocator.h"
#include "network/SharedPortsCheck.h"
#include "network/Tcp443Guard.h"
#include "backend/ComputerManager.h"
#include "backend/GamepadDriver.h"
#include "backend/VirtualDisplay.h"
#include "backend/VirtualDisplayJob.h"
#include "backend/SunshineInstaller.h"
#include "backend/SunshineRestClient.h"
#include "backend/streambackend/NativeHostBackend.h"
#include "backend/streambackend/NativeProbeService.h"
#include "streaming/ConsoleSession.h"
#include "streaming/MicUplink.h"
#include "server/AudioApps.h"
#include "streaming/RemoteDesktopReturnPolicy.h"
#include "streaming/StreamWorkerHost.h"
#include "streaming/WorkerService.h"
#include "mw/native/Capabilities.h"
#include "mw/native/HostKeyboardLayout.h"
#include "mw/native/VideoPipeline.h"
#include "Autostart.h"
#include "DisplaySleep.h"
#include "LatencyFlag.h"
#include "common/DesktopSession.h"
#include "common/Edition.h"
#include "common/Logger.h"
#include "common/PairingCrypto.h"
#include "common/QuitSignals.h"
#include "common/RunFlags.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QOperatingSystemVersion>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

#include <memory>

// Whether the admin's picture-chain choice means anything on this machine: a
// Windows host that offers itself, with a GPU whose encoder has a D3D12 route —
// NVENC, AMF or oneVPL. A Snapdragon's Media Foundation encoder has none, nor
// has a machine with no GPU encoder at all, and the admin hides the choice
// there rather than offer a switch that changes nothing.
// "Stream audio from" one app — the native Windows host's per-process loopback,
// which arrived in Windows build 20348 (Windows 11). Elsewhere the choice is
// shown locked: the stream carries the whole mix whatever is stored.
static bool audioSourceFocusedSupported()
{
#if defined(Q_OS_WIN)
    if (!NativeHostBackend::isEnabled()) return false;
    return QOperatingSystemVersion::current() >=
           QOperatingSystemVersion(QOperatingSystemVersion::Windows, 10, 0, 20348);
#else
    return false;
#endif
}

static bool nativeVideoPipelineSupported()
{
#if defined(Q_OS_WIN)
    if (!NativeHostBackend::isEnabled()) return false;
    const mw::native::Capabilities caps = NativeProbeService::instance().snapshot();
    for (const mw::native::GpuInfo& gpu : caps.gpus)
        for (mw::native::EncoderApi api : gpu.encoders)
            if (api == mw::native::EncoderApi::Nvenc || api == mw::native::EncoderApi::Amf ||
                api == mw::native::EncoderApi::Vpl)
                return true;
#elif defined(MW_NATIVE_LINUX_VULKAN)
    // Linux: VA-API or the Vulkan chain (plan Phase 13), wherever the engine
    // streams off a GPU. Vulkan is taken only on its pixel proof, and refused
    // by name otherwise — the choice never breaks a stream.
    if (!NativeHostBackend::isEnabled()) return false;
    return !NativeProbeService::instance().snapshot().gpus.empty();
#endif
    return false;
}

/// The values the admin offers, this OS's chains only.
static QJsonArray nativeVideoPipelineOptions()
{
#if defined(Q_OS_WIN)
    return {QStringLiteral("auto"), QStringLiteral("d3d11"), QStringLiteral("d3d12")};
#else
    return {QStringLiteral("auto"), QStringLiteral("vaapi"), QStringLiteral("vulkan")};
#endif
}

void registerSystemRoutes(HttpServer& server, AppSettings& appSettings, AuthManager& authManager,
                          InternetAccessManager& internetAccess, ComputerManager& computerManager,
                          std::function<bool(const QString& key)> spendHostKey,
                          std::function<void(bool)> onInternetAccessToggled,
                          std::function<QJsonObject()> rendezvousStatus,
                          std::function<bool(const HttpRequest&)> viewerOnLan,
                          std::function<void(const QString& why)> dropTunnelPeers)
{
    // API route: get Internet Access status
    // rendezvousStatus captured BY VALUE, like the callbacks below: the
    // parameter dies when this function returns, the route lambda does not.
    server.router()->get("/api/internet/status", [&, rendezvousStatus](const HttpRequest& req) {
        QJsonObject obj = internetAccess.statusJson();
        obj[QStringLiteral("lan_only")] = mw::edition::lanOnly();
        const QJsonObject rdv = rendezvousStatus ? rendezvousStatus() : QJsonObject();
        if (rendezvousStatus) obj[QStringLiteral("rendezvous")] = rdv;
        // The admin UI runs on localhost and needs the full payload. Remote
        // sessions must not learn the internal network topology / file layout.
        //
        // The rendezvous block goes with them, for the reason `unique_id`
        // already did: it carries this instance's permanent identifier, and an
        // identifier that never changes is a tracking handle. It names the
        // machine rather than granting anything — losing it costs nobody access,
        // and a remote admin who needs the address has it in their own address
        // bar. Redaction stays keyed on isLocal so there is one rule here, not
        // two.
        //
        // One exception, and it is the one case where withholding the address
        // costs something real: a browser sitting on this LAN that reached us on
        // a socket, under this machine's own name. It is looking at a LAN IP and
        // a certificate warning, and it has no other way to learn the machine
        // has a public entrance — which is exactly what the hosts page tells it.
        // Not a tracking handle there either: the caller is already on the same
        // network as the machine it would be tracking. Anything arriving from
        // the internet keeps the redaction, and so does a tunnel arrival — that
        // one came in ON the address, so it has nothing to learn.
        if (!req.isLocal) {
            for (const char* key : {"local_ip", "local_ips", "public_ip", "unique_id", "cert_pem",
                                    "cert_key", "last_error", "rendezvous"})
                obj.remove(QLatin1String(key));

            const bool lanDirect =
                !req.viaTunnel && req.hostTrusted && AuthManager::isLanAddress(req.clientAddress);
            if (lanDirect && rendezvousStatus) obj[QStringLiteral("rendezvous")] = rdv;
        }
        // The link each TV listed in lan_http_clients opens over plain HTTP
        // (issue #42): this machine's address on the TV's own subnet, shown
        // after the local addresses on the admin page. Local only, like them,
        // and only while the plain HTTP port listens.
        if (req.isLocal) {
            QJsonArray tvLinks;
            if (const quint16 httpPort = server.activeHttpPort()) {
                QList<QPair<QHostAddress, int>> subnets;
                for (const QNetworkInterface& i : QNetworkInterface::allInterfaces()) {
                    const auto flags = i.flags();
                    if (!flags.testFlag(QNetworkInterface::IsUp) ||
                        flags.testFlag(QNetworkInterface::IsLoopBack))
                        continue;
                    for (const QNetworkAddressEntry& e : i.addressEntries())
                        if (e.prefixLength() > 0) subnets.append({e.ip(), e.prefixLength()});
                }
                for (const LanHttp::TvLink& l :
                     LanHttp::tvLinks(appSettings.lanHttpClients(), subnets, httpPort))
                    tvLinks.append(QJsonObject{{QStringLiteral("client"), l.client},
                                               {QStringLiteral("url"), l.url}});
            }
            obj[QStringLiteral("lan_http_links")] = tvLinks;
        }
        // The router keeps a TCP 443 forward this installation made under an
        // address this machine no longer has, and will not let it be removed
        // from here: the admin page says so, in words of its own. A yes or a
        // no, for whoever holds the admin's privilege and for nobody else.
        const RouterPortAllocator* ports = internetAccess.routerPorts();
        mw::tcp443::tellAdmin(obj, req.isLocal, ports && ports->tcp443StaleRemovalRefused());
        // The same of any other forward this installation made under such an
        // address: a key of its own, with words of its own on the page.
        mw::routerholes::tellAdmin(obj, req.isLocal, ports && ports->staleRemovalRefused());
        // The owner's list of the ports the router may forward
        // (router_ports_allowed) was refused: nothing is asked of the router.
        // A yes or a no, for the admin alone; the rule it breaks is in the log.
        mw::routerports::tellAdmin(obj, req.isLocal);
        return HttpResponse::json(obj);
    });

    // API route: is there a UPnP-IGD router willing to map our ports?
    //
    // `upnp_available` in /api/internet/status only becomes meaningful once
    // Internet Access has run a discovery, so a LAN-only install always reports
    // false there. This endpoint answers the question on demand — it is what
    // tells a headless operator whether opening the server to the internet will
    // configure itself or needs a manual port forward on the router.
    //
    // The router-port allocator's discovery — the process's only one — read
    // back, or asked for again after a miss and waited on (the M-SEARCH takes
    // ~2 s, on the allocator's thread). Localhost-only and never polled: it is
    // an explicit operator action (`moonlightweb --status`, the admin page).
    server.router()->getAsync(
        "/api/internet/upnp-probe",
        [&internetAccess](const HttpRequest& req, ResponseCallback respond) {
            if (!req.isLocal) {
                respond(HttpResponse::error(403, "Only available from localhost"));
                return;
            }
            if (mw::edition::lanOnly()) {
                respond(HttpResponse::error(409, mw::edition::lanOnlyRefusal()));
                return;
            }
            QPointer<RouterPortAllocator> ports = internetAccess.routerPorts();
            if (!ports) {
                respond(HttpResponse::json(QJsonObject{{"available", false}}));
                return;
            }
            auto answer = [ports]() {
                QJsonObject obj;
                const bool available =
                    ports && ports->gatewayState() == RouterPortAllocator::GatewayState::Ready;
                obj["available"] = available;
                if (available) {
                    obj["gateway"] = ports->gatewayAddress();
                    obj["lan_ip"] = ports->lanIp();
                    if (!ports->publicIp().isEmpty()) obj["external_ip"] = ports->publicIp();
                }
                return HttpResponse::json(obj);
            };
            ports->discover();
            if (ports->gatewayState() != RouterPortAllocator::GatewayState::Discovering) {
                respond(answer());
                return;
            }
            // One answer, whichever comes first: the router's, or the deadline.
            auto* waiter = new QObject(ports);
            auto done = std::make_shared<bool>(false);
            auto finish = [waiter, done, answer, respond]() {
                if (*done) return;
                *done = true;
                respond(answer());
                waiter->deleteLater();
            };
            QObject::connect(ports, &RouterPortAllocator::gatewayReady, waiter, finish);
            QObject::connect(ports, &RouterPortAllocator::gatewayMissing, waiter, finish);
            QTimer::singleShot(4000, waiter, finish);
        });

    // Every way this file turns Internet Access off, in one order
    // (server/InternetAccessOff.h): the switch and InternetAccessManager now, then
    // after the answer the browser tunnels already open, the router's holes and
    // the line. Captured by value by the routes, like the callbacks it holds.
    const auto turnInternetAccessOff = [&appSettings, &internetAccess, onInternetAccessToggled,
                                        dropTunnelPeers](const QString& why) {
        mw::internetoff::Steps steps;
        steps.writeOff = [&appSettings]() { appSettings.setInternetAccessEnabled(false); };
        steps.stopAccess = [&internetAccess]() { internetAccess.stop(); };
        steps.dropTunnels = dropTunnelPeers;
        steps.switchChanged = [&internetAccess]() {
            if (RouterPortAllocator* ports = internetAccess.routerPorts()) ports->switchChanged();
        };
        steps.lineOff = [onInternetAccessToggled]() {
            if (onInternetAccessToggled) onInternetAccessToggled(false);
        };
        steps.stillOff = [&appSettings]() { return !appSettings.internetAccessEnabled(); };
        mw::internetoff::turnOff(steps, qApp, why);
    };

    // API route: enable/configure Internet Access
    // onInternetAccessToggled captured BY VALUE: the parameter dies when this
    // registration function returns, but the route lambdas live on — the same
    // reason spendHostKey is captured that way below.
    server.router()->post("/api/internet/enable", [&, onInternetAccessToggled,
                                                   turnInternetAccessOff](const HttpRequest& req) {
        // Only localhost can modify internet access settings
        if (!req.isLocal)
            return HttpResponse::error(
                403, "Internet access settings can only be modified from localhost");

        QJsonDocument doc = QJsonDocument::fromJson(req.body);
        QJsonObject body = doc.object();

        // A LAN-only instance refuses before anything is written: no consent
        // recorded, no switch thrown, nothing started. Turning it off still works.
        if (mw::edition::lanOnly() && body.value("internet_access_enabled").toBool(false))
            return HttpResponse::error(409, mw::edition::lanOnlyRefusal());

        // unique_id is this instance's local identity and is immutable once
        // assigned. It is published nowhere — accepting it here only lets a
        // fresh install be given a readable name before it has generated one.
        if (body.contains("unique_id") && appSettings.uniqueId().isEmpty())
            appSettings.setUniqueId(body["unique_id"].toString().trimmed().toLower());
        if (body.contains("auto_ip_detection"))
            appSettings.setAutoIpDetection(body["auto_ip_detection"].toBool());
        if (body.contains("public_ip")) appSettings.setPublicIp(body["public_ip"].toString());

        const bool enabled =
            body.value("internet_access_enabled").toBool(appSettings.internetAccessEnabled());
        // Off is written by turnInternetAccessOff() below, with all that goes with it.
        if (enabled && body.contains("internet_access_enabled"))
            appSettings.setInternetAccessEnabled(true);
        if (body.contains("upnp_enabled"))
            appSettings.setUpnpEnabled(body["upnp_enabled"].toBool());
        if (enabled)
            if (RouterPortAllocator* ports = internetAccess.routerPorts()) ports->switchChanged();

        // Legal traceability: record the exact agreement text the user read when
        // they ticked the checkbox. The mechanism is decided here, not by the
        // client — and since 05/09/2026 there is only one: the rendezvous-era
        // behaviour (UPnP during sessions, peer-visible IP, no DNS record, no
        // certificate). An upgraded install no longer runs the DNS mechanism,
        // so it can no longer consent to it.
        if (body.value("internet_access_enabled").toBool(false) &&
            body.contains("consent_message")) {
            appSettings.setInternetConsent(body["consent_message"].toString(),
                                           QStringLiteral("admin"), QStringLiteral("rendezvous"));
        }

        if (enabled) {
            qInfo() << "[main] POST /api/internet/enable — calling internetAccess.start()...";
            internetAccess.start();
            if (onInternetAccessToggled) onInternetAccessToggled(true);
            QJsonObject obj = internetAccess.statusJson();
            qInfo() << "[main] internetAccess.start() completed — active:"
                    << internetAccess.isActive()
                    << "lastError:" << obj.value("last_error").toString();
            obj["status"] = "enabled";
            return HttpResponse::json(obj);
        } else {
            turnInternetAccessOff(QStringLiteral("POST /api/internet/enable"));
            QJsonObject obj;
            obj["status"] = "disabled";
            obj["internet_access_enabled"] = false;
            return HttpResponse::json(obj);
        }
    });

    // POST /api/auth/host-key — the browser on the host machine spends the key
    // of its owner's link (HostKeyRoute). The key was made for that one link
    // and is spent by being recognised. A key that opens nothing is counted
    // against the address it came from, where an address can be: never this
    // machine's own nor its network's, which several browsers share, so that
    // one of them cannot lock the others out.
    // spendHostKey captured by value: the parameter dies when this
    // registration function returns, but the route lambda lives on.
    registerHostKeyRoute(
        *server.router(), authManager,
        {spendHostKey, [&server](const QString& address) { server.reportAuthFailure(address); },
         [](const QString& address) { return HttpServer::isLocalRequest(address); },
         [&internetAccess]() { return internetAccess.publicIp(); },
         [&appSettings]() {
             const QByteArray spki = appSettings.hostSigningPublicKey();
             QJsonObject identity;
             identity["host_public_key"] = QString::fromLatin1(spki.toBase64());
             identity["host_id"] = PairingCrypto::keyId(spki);
             return identity;
         }});

    // The same address check, for a host session that takes the key of its
    // line after the fact (AuthManager::adoptLineKey).
    server.setHostAddressCheck([&internetAccess](const QString& address) {
        return plausiblyHostAddress(
            address, [](const QString& a) { return HttpServer::isLocalRequest(a); },
            internetAccess.publicIp());
    });

    // ── First-run setup wizard (localhost only) ──────────────────────────────
    // macOS/Linux ship without a native installer, so the app hosts the wizard
    // the Windows Inno Setup installer provides: authorize Internet Access,
    // install + pair the local Sunshine. Endpoints are localhost-only.

    // GET /api/setup/status — what the wizard needs to render its steps.
    // rendezvousStatus captured BY VALUE, for the reason given above.
    server.router()->get("/api/setup/status", [&, rendezvousStatus](const HttpRequest& req) {
        if (!req.isLocal) return HttpResponse::error(403, "Only available from localhost");

        QJsonObject obj;
#if defined(Q_OS_WIN)
        // Windows provisioning is owned by the Inno Setup installer — never show
        // the in-app wizard there.
        obj["setup_completed"] = true;
        obj["os"] = "Windows";
#elif defined(Q_OS_MACOS)
        obj["setup_completed"] = appSettings.setupCompleted();
        obj["os"] = "macOS";
#else
        obj["setup_completed"] = appSettings.setupCompleted();
        obj["os"] = "Linux";
#endif
        // No display server (server, container, systemd unit): the wizard hides
        // its Sunshine step entirely — nothing on this machine can capture a
        // screen or encode on a GPU. The install script reads the same flag.
        obj["headless"] = !mw::hasDesktopSession();

        // Can this machine host itself? Since the native engine reached macOS
        // and Linux (design §19, §20), a first launch there usually has nothing
        // to install: the app captures and encodes this desktop. The wizard
        // only offers Sunshine where it cannot.
        //
        // `available` alone would be the wrong question to ask on a first run.
        // macOS answers false until Screen Recording is granted, and that is the
        // one permission an installer is forbidden to grant — a machine one
        // checkbox away from streaming itself must not be sent to install a
        // second streaming server. So `possible` is the verdict the wizard
        // branches on: is the engine here, or only waiting for something the
        // user can give it? Every other reason (no capture API, no encoder, an
        // OS too old, a build with no backend — the AppImage, which can carry no
        // capability) means this machine genuinely needs a host beside it.
        //
        // An owner who turned the native host off (native_host_enabled) is
        // answered as if the machine could not host itself: `possible` false
        // sends the wizard down the "install a host beside it" branch, which is
        // precisely the setup that person is building.
        {
            QJsonObject nat;
            if (!NativeHostBackend::isEnabled()) {
                nat["available"] = false;
                nat["enabled"] = false;
                nat["reason"] = QStringLiteral("Disabled");
                nat["needs_permission"] = false;
                nat["needs_input_permission"] = false;
                nat["possible"] = false;
            } else {
                const mw::native::Capabilities caps = NativeProbeService::instance().snapshot();
                nat["available"] = caps.available;
                nat["enabled"] = true;
                nat["reason"] = QString::fromUtf8(mw::native::toString(caps.reason));
                nat["needs_permission"] =
                    caps.reason == mw::native::Unavailability::CapturePermission;
                // macOS Accessibility, asked by the probe at startup (§20.7).
                // Reported beside the capture grant and never folded into it:
                // the two are granted in two different panes, and a machine
                // that has one and not the other is the common case on an
                // update from an ad-hoc-signed build. False everywhere else.
                nat["needs_input_permission"] = !caps.inputPermission;
                // A machine with nothing attached is one virtual display away
                // from hosting itself: possible, and the wizard says which
                // step is missing rather than sending it to install Sunshine.
                nat["needs_display"] = caps.reason == mw::native::Unavailability::NoDisplay;
                // ...unless none is shipped here (Windows ARM64): the wizard
                // then never sends the user back to the installer for it.
                if (caps.reason == mw::native::Unavailability::NoDisplay)
                    nat["virtual_display_supported"] = VirtualDisplay::probe().supported;
                nat["possible"] = caps.available ||
                                  caps.reason == mw::native::Unavailability::CapturePermission ||
                                  caps.reason == mw::native::Unavailability::NoInteractiveSession ||
                                  caps.reason == mw::native::Unavailability::NoDisplay;
            }
            obj["native"] = nat;
        }

        SunshineInstaller::DetectResult sun = SunshineInstaller::detect();
        QJsonObject sunObj;
        sunObj["installed"] = sun.installed;
        sunObj["can_auto_install"] = SunshineInstaller::canAutoInstall();
        sunObj["running"] = sun.installed && SunshineInstaller::isRunning();
        // Paired = some known GameStream host is paired AND lives on this
        // machine. The address matching this used to do by hand is exactly what
        // NvComputer::isLocalMachine() does (loopback, or one of our own
        // interface addresses — mDNS may register the local Sunshine under its
        // LAN IP rather than 127.0.0.1), and it is surfaced as isLocalHost.
        //
        // The native card is excluded even though it is local and paired: this
        // key says whether the wizard's Sunshine step is settled, and a machine
        // that streams itself has not installed Sunshine. That distinction is no
        // longer theoretical — the native engine reached macOS and Linux, so the
        // machines this route answers for are exactly the ones that can have
        // both a native card and no Sunshine at all.
        bool paired = false;
        const QJsonArray hosts = computerManager.getHostsJson();
        for (const QJsonValue& v : hosts) {
            const QJsonObject h = v.toObject();
            if (h.value("pairState").toString() != QLatin1String("paired")) continue;
            if (h.value("backendType").toString() == QLatin1String("native")) continue;
            if (h.value("isLocalHost").toBool()) {
                paired = true;
                break;
            }
        }
        sunObj["paired"] = paired;
        obj["sunshine"] = sunObj;

        // Keep-the-display-awake offer. Only shown when this desktop actually
        // exposes the setting, and rendered as "already done" once it is set —
        // the wizard must never re-apply what the user already has (or claim it
        // can fix a desktop it has no knobs for). See DisplaySleep.h.
        QJsonObject disp;
        disp["supported"] = DisplaySleep::isSupported();
        disp["kept_awake"] = DisplaySleep::isDisplayKeptAwake();
        obj["display_sleep"] = disp;

        // Whether a login item can be written here at all (a desktop session,
        // never a service), and whether one is there: the wizard's last page
        // shows a box only for the first, ticked for the second.
        obj["autostart_supported"] = Autostart::isSupported();
        obj["autostart_installed"] = Autostart::isSupported() && Autostart::isLoginItemInstalled();
        // The wizard is served over http://localhost (no cert warning); its
        // "Open MoonlightWeb" button switches to the HTTPS origin for streaming.
        obj["https_port"] = static_cast<int>(server.activeHttpsPort());

        QJsonObject inet;
        inet["enabled"] = appSettings.internetAccessEnabled();
        inet["active"] = internetAccess.isActive();
        inet["domain"] = internetAccess.domain();
        inet["phase"] = internetAccess.statusJson().value("phase");
        // The address this machine is actually reached at. `domain` is empty on
        // every fresh install — the wizard had nothing else to show, so it
        // congratulated the user on an Internet link and named no address at
        // all. No redaction concern: this route is localhost-only.
        if (rendezvousStatus) inet["rendezvous"] = rendezvousStatus();
        obj["internet"] = inet;

        // Live checklist written by /api/setup/apply (reuses the installer's file).
        QFile f(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                "/provisioning.status.json");
        if (f.open(QIODevice::ReadOnly)) {
            obj["steps"] = QJsonDocument::fromJson(f.readAll()).object().value("steps").toObject();
            f.close();
        }
        return HttpResponse::json(obj);
    });

    // POST /api/setup/sunshine-check — do these credentials open the Sunshine
    // already installed on this machine? The wizard asks before moving on, so a
    // user who does not know them is stopped on the page (where they can still
    // skip the Sunshine step) instead of discovering a failed pairing at the end.
    server.router()->post("/api/setup/sunshine-check", [&](const HttpRequest& req) {
        if (!req.isLocal) return HttpResponse::error(403, "Only available from localhost");

        const QJsonObject body = QJsonDocument::fromJson(req.body).object();
        const QString user = body.value("username").toString();
        const QString pass = body.value("password").toString();
        QJsonObject result;
        if (user.isEmpty() || pass.isEmpty()) {
            result["ok"] = false;
            result["reason"] = "missing";
            return HttpResponse::json(result);
        }

        // Sunshine's web-UI/REST port is its GameStream base port + 1 (47990 by
        // default) — the same derivation Provisioning::pairSunshine makes.
        const int port = body.value("port").toInt(47990);
        SunshineRestClient rest;
        const SunshineRestClient::CredentialCheck check =
            rest.checkCredentials(user, pass, static_cast<quint16>(port));

        result["ok"] = check.outcome == SunshineRestClient::CredentialCheck::Accepted;
        if (check.outcome == SunshineRestClient::CredentialCheck::Rejected)
            result["reason"] = "unauthorized";
        else if (check.outcome == SunshineRestClient::CredentialCheck::Unreachable) {
            result["reason"] = "unreachable";
            result["error"] = check.error;
        }
        return HttpResponse::json(result);
    });

    // POST /api/setup/apply — run the wizard actions, then answer; the frontend
    // polls /api/setup/status meanwhile to animate the checklist.
    //
    // Async, and deferred to a later event-loop turn, for one reason: the work
    // below blocks for as long as the local Sunshine takes to pair (up to 65 s)
    // and drives a *nested* event loop while it waits. Run straight from the
    // request path, that nested loop let the server's own 30 s async timeout
    // fire underneath the handler — the 504 went out, the client hung up, and
    // the socket was destroyed while the frames owning it were still on the
    // stack. That is a segfault, and it is not hypothetical: it takes down the
    // backend on every host whose pairing does not complete (a Sunshine that
    // never accepts the PIN is enough). Answering from a fresh turn leaves
    // nothing of the request on the stack, and a response that arrives after
    // the timeout is discarded by HttpServer's pending-socket check, which is
    // already hardened for exactly that.
    server.router()->postAsync("/api/setup/apply", [&, onInternetAccessToggled,
                                                    rendezvousStatus](const HttpRequest& req,
                                                                      ResponseCallback respond) {
        if (!req.isLocal) {
            respond(HttpResponse::error(403, "Only available from localhost"));
            return;
        }
        // Copied out of the request: nothing of `req` may be read from the
        // deferred body — it is gone by the time that runs.
        const QJsonObject requestBody = QJsonDocument::fromJson(req.body).object();
        QTimer::singleShot(
            0, &server,
            [&, requestBody, onInternetAccessToggled, rendezvousStatus,
             respond = std::move(respond)]() {
                const QJsonObject& body = requestBody;
                const bool internetAuth = body.value("internet_access_authorized").toBool(false);
                const bool autostart = body.value("autostart").toBool(false);
                const bool keepAwake = body.value("keep_display_awake").toBool(false);
                // ⚠️ `native_host_enabled` is deliberately NOT accepted here,
                // nor anywhere else the application can reach. It is true on
                // every install and is turned off only by an administrator
                // editing server.json — documented in the wiki, mentioned
                // nowhere in the app or the installer. A route that wrote it
                // would be the first step towards a control that asks every
                // user a question almost none of them has a reason to answer.
                const QJsonObject sun = body.value("sunshine").toObject();
                const bool wantInstall = sun.value("install").toBool(false);
                const QString user = sun.value("username").toString();
                const QString pass = sun.value("password").toString();
                const bool haveCreds = !user.isEmpty() && !pass.isEmpty();

                SunshineInstaller::DetectResult det = SunshineInstaller::detect();

                // Seed the checklist so the frontend renders the full task list up front.
                Provisioning::setStepStatus("install", (wantInstall && !det.installed) ? "running"
                                                                                       : "skipped");
                Provisioning::setStepStatus("pairing", haveCreds ? "pending" : "skipped");
                Provisioning::setStepStatus("arecord", internetAuth ? "pending" : "skipped");

                QJsonObject result;

                // 1) Install Sunshine (macOS DMG / Linux .deb) when requested and not
                //    already present.
                if (wantInstall && !det.installed) {
                    const QString err = SunshineInstaller::install(user, pass);
                    if (err.isEmpty()) {
                        Provisioning::setStepStatus("install", "done");
                        det = SunshineInstaller::detect();
                        // Start Sunshine: on macOS this surfaces its Screen-Recording /
                        // Accessibility permission prompts (cannot be granted for it);
                        // everywhere it must be serving before the pairing below. Give
                        // the fresh process a moment to open its GameStream port.
                        if (SunshineInstaller::launch()) QThread::sleep(3);
                    } else {
                        Provisioning::setStepStatus("install", "failed");
                        result["sunshine_error"] = err;
                    }
                } else if (det.installed && haveCreds) {
                    // Already installed: (re)apply the provided credentials so the REST
                    // PIN push during pairing authenticates.
                    SunshineInstaller::setCredentials(user, pass);
                }

                // 2) Pair the local Sunshine over GameStream + its REST /api/pin.
                if (haveCreds && det.installed) {
                    Provisioning::setStepStatus("pairing", "running");
                    const bool ok = Provisioning::pairSunshine(computerManager, user, pass);
                    Provisioning::setStepStatus("pairing", ok ? "done" : "failed");
                    result["paired"] = ok;
                }

                // 3) Internet Access — flip the flag and bring the tunnel up.
                //    Refused on a LAN-only instance, with the reason for the wizard.
                if (internetAuth && mw::edition::lanOnly()) {
                    Provisioning::setStepStatus("arecord", "failed");
                    result["internet_active"] = false;
                    result["internet_error"] = mw::edition::lanOnlyRefusal();
                } else if (internetAuth) {
                    Provisioning::setStepStatus("arecord", "running");
                    // Legal traceability: the wizard sends the exact agreement text shown.
                    // Nothing is registered anywhere — the consent is for the
                    // rendezvous-era behaviour.
                    appSettings.setInternetConsent(body.value("consent_message").toString(),
                                                   QStringLiteral("setup"),
                                                   QStringLiteral("rendezvous"));
                    appSettings.setInternetAccessEnabled(true);
                    internetAccess.start();
                    // Whoever keeps router holes for as long as the server runs
                    // asks for them from now on, as after the admin's switch.
                    if (RouterPortAllocator* ports = internetAccess.routerPorts())
                        ports->switchChanged();
                    // The rendezvous line follows the same switch, and nothing else
                    // throws it: /api/internet/enable calls this, the wizard did not, so
                    // a machine set up here stayed unreachable from the internet until
                    // the next restart brought the line up at boot.
                    if (onInternetAccessToggled) onInternetAccessToggled(true);
                    const bool active = internetAccess.isActive();
                    Provisioning::setStepStatus("arecord", active ? "done" : "failed");
                    result["internet_active"] = active;
                    result["domain"] = internetAccess.domain();
                    // Usually empty right here: the claim is a round-trip that cannot
                    // run while this handler holds the event loop. The wizard picks the
                    // address up from /api/setup/status, which it is already polling.
                    if (rendezvousStatus) result["rendezvous"] = rendezvousStatus();
                }

                // Mark setup done even if an optional step failed: the user retries from
                // the admin page, and the wizard must not reappear on every launch.
                appSettings.setSetupCompleted(true);

                // Start at login (macOS LaunchAgent / Linux XDG autostart — GUI session,
                // keeps the tray icon). Mirrors the Windows installer's logon-task
                // checkbox: only when the wizard's checkbox was ticked. Best-effort.
                result["autostart"] = autostart ? Autostart::installLoginItem() : false;

                // Stop this desktop from blanking its screen, so Sunshine always has
                // something to capture (a blanked output makes every /launch answer 503).
                // Opt-in: it changes the user's own power settings, so only on an explicit
                // tick. The reason travels back for the "done" screen to show.
                if (keepAwake) {
                    const QString err = DisplaySleep::keepDisplayAwake();
                    result["display_kept_awake"] = err.isEmpty();
                    if (!err.isEmpty()) result["display_sleep_error"] = err;
                }

                result["status"] = "completed";
                respond(HttpResponse::json(result));
            });
    });

    // GET /api/native/status — can this machine stream itself, and on what.
    //
    // Two audiences, one route. Whether the native host is available, and the
    // one-line reason when it is not, is a fact any viewer is entitled to: it
    // explains why the "<hostname> — MoonlightWeb Host" card is or is not in
    // their list. Everything past that — the display names, the GPU, the
    // encoder and codec — names the machine's hardware, so it travels only to
    // a caller sitting at it, on the same reasoning as /internet/status
    // trimming its topology for a remote session.
    //
    // As a service the answer is the console-session probe snapshot, so this
    // also reports where the desktop is and who is on it, which is the whole
    // difference between "no encoder" and "nobody is logged in yet".
    server.router()->get("/api/native/status", [&appSettings](const HttpRequest& req) {
        const bool local = req.isLocal && !req.viaTunnel;

        // Switched off in server.json: the honest answer is "not offered",
        // and nothing below it applies — there is no probe to report, and the
        // machine's hardware is none of the caller's business when the engine
        // is not on offer in the first place.
        if (!NativeHostBackend::isEnabled()) {
            QJsonObject off;
            off["available"] = false;
            off["enabled"] = false;
            off["reason"] = QStringLiteral("Disabled");
            if (local)
                off["diagnostic"] =
                    QStringLiteral("disabled by native_host_enabled in server.json");
            return HttpResponse::json(off);
        }

        const mw::native::Capabilities caps = NativeProbeService::instance().snapshot();

        QJsonObject obj;
        obj["available"] = caps.available;
        obj["enabled"] = true;
        obj["reason"] = QString::fromUtf8(mw::native::toString(caps.reason));
        // Where the engine lives, so the page can say "log in at the PC" rather
        // than "unsupported" when that is the actual state.
        obj["remote_session"] = NativeProbeService::instance().remote();
        // Reported whether or not the engine is available: a Mac missing BOTH
        // grants must not answer "Screen Recording" alone and let the second
        // one be discovered at the first click of the first stream.
        obj["input_permission"] = caps.inputPermission;
        if (NativeProbeService::instance().remote()) {
            const ConsoleSession::Info console = NativeProbeService::instance().console();
            obj["user_present"] = console.userPresent;
            if (local && console.userPresent) obj["user"] = console.userName;
        }
        if (!caps.available) {
            // The English diagnostic is a log/host-machine detail; a remote
            // viewer gets the enum reason above, not the free-form text.
            if (local && !caps.diagnostic.empty())
                obj["diagnostic"] = QString::fromStdString(caps.diagnostic);
            return HttpResponse::json(obj);
        }

        if (!local) return HttpResponse::json(obj); // availability only, for a remote caller

        obj["capture"] = QString::fromUtf8(mw::native::toString(caps.capture));
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
        // The picture chain: the admin's setting here, and for each display
        // below what Auto means for the GPU that would encode it — what a
        // session started now would ask for, before anything its build refuses
        // (on Linux, Vulkan also waits for its pixel proof).
        obj["video_pipeline"] = appSettings.nativeVideoPipeline();
#else
        (void)appSettings;
#endif
        QJsonArray displays;
        for (const mw::native::DisplayInfo& d : caps.displays) {
            QJsonObject o;
            o["id"] = d.id;
            o["label"] = QString::fromStdString(d.label);
            o["detail"] = QString::fromStdString(d.detail);
            o["width"] = d.width;
            o["height"] = d.height;
            o["refresh_mhz"] = d.refreshMilliHz;
            o["hdr_active"] = d.hdrActive;
            // What would encode it — the GPU that drives it, or the first that
            // can when its own has no encoder (one cross-GPU copy).
            const mw::native::GpuInfo* gpu = caps.gpuFor(d);
            if (!gpu)
                for (const mw::native::GpuInfo& g : caps.gpus)
                    if (!g.encoders.empty()) {
                        gpu = &g;
                        break;
                    }
            if (gpu) o["gpu"] = QString::fromStdString(gpu->name);
            // The driver, which a regression report needs before anything else.
            if (gpu && gpu->driverVersion)
                o["gpu_driver"] =
                    QString::fromStdString(mw::native::driverVersionText(gpu->driverVersion));
            // What would actually encode this display. A GPU with an encoder
            // answers for itself; when no GPU in the machine has one, the
            // machine-level fallback tier does — and it must be NAMED, because
            // "available: true" beside an empty codec list reads as a host that
            // cannot stream, which is exactly the machine this tier exists for.
            const bool gpuEncodes = gpu && !gpu->encoders.empty();
            const mw::native::FallbackEncoder* fallback =
                gpuEncodes ? nullptr : mw::native::bestFallback(caps);
            static const std::vector<mw::native::Codec> kNone;
            const std::vector<mw::native::Codec>& codecList =
                gpuEncodes ? gpu->codecs : (fallback ? fallback->codecs : kNone);
            if (gpuEncodes)
                o["encoder"] = QString::fromUtf8(mw::native::toString(gpu->encoders.front()));
            else if (fallback) {
                o["encoder"] = QString::fromUtf8(mw::native::toString(fallback->api));
                // The transform's own name, and whether it reached silicon
                // after all: "no encoder on any GPU" and "encoding on the CPU"
                // are different answers to the user's real question, which is
                // whether this machine will keep up.
                o["encoder_name"] = QString::fromStdString(fallback->name);
                o["encoder_hardware"] = fallback->hardware;
                o["encoder_is_fallback"] = true;
            }
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
            if (gpuEncodes) {
#if defined(Q_OS_LINUX)
                // Linux's table goes by vendor: Vulkan Video on AMD (§32.28).
                mw::native::VideoPipeline autoPipeline =
                    mw::native::autoLinuxPipeline(gpu->vendorId);
#else
                mw::native::VideoPipeline autoPipeline =
                    mw::native::autoVideoPipeline(gpu->encoders.front());
#endif
                // A driver the D3D12 route stays off keeps D3D11, and says why.
                const std::string excluded =
                    autoPipeline == mw::native::VideoPipeline::D3d12
                        ? mw::native::d3d12DriverExcluded(gpu->vendorId, gpu->driverVersion)
                        : std::string();
                if (!excluded.empty()) {
                    autoPipeline = mw::native::VideoPipeline::D3d11;
                    o["video_pipeline_excluded"] = QString::fromStdString(excluded);
                }
                o["video_pipeline_auto"] = QString::fromUtf8(mw::native::toString(autoPipeline));
            }
#endif
            QString codecs;
            for (mw::native::Codec c : codecList)
                codecs += (codecs.isEmpty() ? QString() : QStringLiteral(", ")) +
                          QString::fromUtf8(mw::native::toString(c));
            o["codecs"] = codecs;
            displays.append(o);
        }
        obj["displays"] = displays;
        return HttpResponse::json(obj);
    });

    // POST /api/system/open-screen-recording — open macOS' Screen Recording
    // privacy pane. For whichever program is going to capture this screen: the
    // app itself when it hosts this Mac, or a local Sunshine when it does not
    // (Sunshine's log says "No screen capture permission!"). macOS forbids
    // granting it programmatically (TCC). Localhost-only + macOS-only: it acts
    // on the host, and only someone physically at that Mac can use the pane it
    // opens.
    server.router()->post("/api/system/open-screen-recording", [&](const HttpRequest& req) {
        if (!req.isLocal) return HttpResponse::error(403, "Only available from localhost");
#if defined(Q_OS_MACOS)
        mw::startDetached(
            QStringLiteral("/usr/bin/open"),
            {QStringLiteral(
                "x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture")});
        QJsonObject obj;
        obj["status"] = "opened";
        return HttpResponse::json(obj);
#else
        return HttpResponse::error(400, "Only available on macOS");
#endif
    });

    // POST /api/system/open-accessibility — the other half of the pair above:
    // macOS' Accessibility pane, the grant that lets the host post keyboard and
    // mouse events. Asked for by the probe at startup so the question arrives
    // with the install, but a prompt that was dismissed never comes back — this
    // is how the wizard and the hosts page can still walk someone to the switch.
    // Same guard, same reason: it acts on the host, and only someone at that Mac
    // can use the pane it opens.
    server.router()->post("/api/system/open-accessibility", [&](const HttpRequest& req) {
        if (!req.isLocal) return HttpResponse::error(403, "Only available from localhost");
#if defined(Q_OS_MACOS)
        mw::startDetached(
            QStringLiteral("/usr/bin/open"),
            {QStringLiteral(
                "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")});
        QJsonObject obj;
        obj["status"] = "opened";
        return HttpResponse::json(obj);
#else
        return HttpResponse::error(400, "Only available on macOS");
#endif
    });

    // POST /api/system/stop-sunshine — stop the local Sunshine server. Localhost-
    // only: it's a host-machine service action (and would kill any in-progress
    // stream), so only someone at/administering the host triggers it.
    server.router()->post("/api/system/stop-sunshine", [&](const HttpRequest& req) {
        if (!req.isLocal) return HttpResponse::error(403, "Only available from localhost");
        const bool ok = SunshineInstaller::stop();
        QJsonObject obj;
        obj["status"] = ok ? "stopped" : "not_running";
        return HttpResponse::json(obj);
    });

    // POST /api/system/start-sunshine — start the local Sunshine server. Localhost-
    // only (host-machine service action). Used by the admin page when Sunshine is
    // installed but not currently running.
    server.router()->post("/api/system/start-sunshine", [&](const HttpRequest& req) {
        if (!req.isLocal) return HttpResponse::error(403, "Only available from localhost");
        const bool ok = SunshineInstaller::launch();
        QJsonObject obj;
        obj["status"] = ok ? "started" : "failed";
        return HttpResponse::json(obj);
    });

    // GET /api/system/gamepad-driver — is the virtual gamepad bus there, and may
    // this caller be offered the one-click install.
    //
    // Answered for everyone, because "no gamepad on this host" is a fact a remote
    // viewer is entitled to (it explains why their pad does nothing). What is NOT
    // answered for everyone is `offer_install`: the driver would land on THIS
    // machine, so only a caller sitting at it may be shown the button. The verdict
    // is computed here and sent already decided — a browser must never derive it
    // from its own URL, which an SSH tunnel forges in one command.
    server.router()->get("/api/system/gamepad-driver", [](const HttpRequest& req) {
        const GamepadDriver::Status st = GamepadDriver::status();
        const NetClassify::Kind kind = NetClassify::classify(req.clientAddress);

        QJsonObject obj;
        obj["supported"] = st.supported;
        obj["installed"] = st.present;
        obj["offer_install"] = GamepadDriver::mayOffer(kind, req.viaTunnel, st);
        // False means the notice offers the upstream link rather than a button:
        // an unelevated instance would raise a UAC prompt on a desktop nobody is
        // necessarily looking at, and a prompt that fails in silence is worse
        // than no button at all.
        obj["can_install"] = GamepadDriver::canInstall();
        obj["download_url"] = GamepadDriver::downloadUrl();
        // Diagnostics name the machine's driver state; keep them for the machine.
        if (kind == NetClassify::Kind::Loopback && !req.viaTunnel && !st.diagnostic.isEmpty())
            obj["diagnostic"] = st.diagnostic;
        return HttpResponse::json(obj);
    });

    // POST /api/system/gamepad-driver/install — fetch and install ViGEmBus.
    //
    // Re-checks the same condition the notice was gated on rather than trusting
    // that the button could not have been shown: the button not being displayed
    // is a UI fact, and UI facts are not access control.
    server.router()->postAsync(
        "/api/system/gamepad-driver/install", [](const HttpRequest& req, ResponseCallback respond) {
            const GamepadDriver::Status st = GamepadDriver::status();
            const NetClassify::Kind kind = NetClassify::classify(req.clientAddress);
            if (!GamepadDriver::mayOffer(kind, req.viaTunnel, st)) {
                respond(HttpResponse::error(403, "Only available from the host machine itself"));
                return;
            }
            if (!GamepadDriver::canInstall()) {
                respond(HttpResponse::error(
                    400, "This instance is not elevated — install the driver manually"));
                return;
            }

            GamepadDriver::install([respond](GamepadDriver::Result result, QString error) {
                QJsonObject obj;
                switch (result) {
                case GamepadDriver::Result::Installed:
                    obj["status"] = "installed";
                    obj["installed"] = true;
                    break;
                case GamepadDriver::Result::RestartRequired:
                    // Not a failure: the driver is down, the bus comes up with
                    // the next boot. Its own answer so the page can say that
                    // rather than send someone chasing a solved problem.
                    obj["status"] = "restart_required";
                    obj["installed"] = false;
                    break;
                case GamepadDriver::Result::Failed:
                    obj["status"] = "failed";
                    obj["installed"] = false;
                    obj["error"] = error;
                    break;
                }
                respond(HttpResponse::json(obj));
            });
        });

    // ── Virtual display ─────────────────────────────────────────────────────
    //
    // GET /api/native/virtual-display — "MoonlightWeb Virtual Display" on this
    // machine: supported, installed, enabled (on), active (in the engine's
    // list), can_manage + method (task = the installer's elevated task,
    // elevated = this process already is, inprocess = macOS), and the
    // operation in flight, if any. Nothing here adds or removes it: the
    // installer does, and opening its card is what turns it on.
    server.router()->get("/api/native/virtual-display", [](const HttpRequest& req) {
        Q_UNUSED(req);
        QJsonObject obj = VirtualDisplay::toJson(VirtualDisplay::probe());
        obj["job"] = VirtualDisplayJob::instance().statusJson();
        return HttpResponse::json(obj);
    });

    // POST /api/system/restart — restart this MoonlightWeb process. Localhost-only.
    //
    // This is what lets the desktop tray restart a server that runs where the tray
    // cannot: the Windows service in session 0. The tray client (another session,
    // unelevated) drives it over loopback — no UAC, no SCM rights needed — because
    // the restart is the server exiting on its own and its supervisor bringing it
    // back. install-service.bat maps `AppExit Default Restart` / `AppExit 0 Exit`,
    // so any NON-zero exit means "come back". Off a supervisor (a plain desktop
    // run) nothing would respawn us, so relaunch a fresh copy ourselves first.
    server.router()->post("/api/system/restart", [](const HttpRequest& req) {
        if (!req.isLocal) return HttpResponse::error(403, "Only available from localhost");

        // A fresh copy that waits for this process to be gone, or the
        // supervisor's respawn (server/ServerRestart.h). The exit is delayed so
        // that this answer flushes over TLS before its socket dies.
        if (!mw::restart::now(QStringLiteral("asked over loopback")))
            return HttpResponse::error(500, "The server could not start a new copy of itself");

        QJsonObject obj;
        obj["status"] = "restarting";
        return HttpResponse::json(obj);
    });

    // POST /api/system/quit — stop this MoonlightWeb process. Localhost-only.
    //
    // A clean exit(0): under the service supervisor `AppExit 0 Exit` is a real
    // stop, so the server stays down (starting it again is `net start` / the
    // Services panel). Off a supervisor it simply ends. Drives the tray client's
    // "Quit Server" entry — the counterpart to Restart above.
    server.router()->post("/api/system/quit", [](const HttpRequest& req) {
        if (!req.isLocal) return HttpResponse::error(403, "Only available from localhost");
        Logger::info(QStringLiteral("[System] Quit requested over loopback"));
        // From here nothing new starts (common/QuitSignals.h): the 300 ms
        // below only let this answer leave, they are not a time to launch in.
        mw::beginQuit();
        QTimer::singleShot(300, qApp, []() { QCoreApplication::exit(0); });
        QJsonObject obj;
        obj["status"] = "quitting";
        return HttpResponse::json(obj);
    });

    // API route: disable Internet Access
    server.router()->post("/api/internet/disable", [turnInternetAccessOff](const HttpRequest& req) {
        // Only localhost can modify internet access settings
        if (!req.isLocal)
            return HttpResponse::error(
                403, "Internet access settings can only be modified from localhost");

        turnInternetAccessOff(QStringLiteral("POST /api/internet/disable"));

        QJsonObject obj;
        obj["status"] = "disabled";
        return HttpResponse::json(obj);
    });

    // API route: force refresh (re-detect the public IP, re-test NAT hairpin)
    server.router()->post("/api/internet/refresh", [&](const HttpRequest& req) {
        // Localhost only: it reaches out to STUN servers and to this host's own
        // public address, and must not be triggerable by a remote session.
        if (!req.isLocal) return HttpResponse::error(403, "Only available from localhost");
        if (mw::edition::lanOnly()) return HttpResponse::error(409, mw::edition::lanOnlyRefusal());

        internetAccess.forceRefresh();
        return HttpResponse::json(internetAccess.statusJson());
    });

    // — Admin settings (localhost only, server config) —

    server.router()->get("/api/admin/settings", [&server, &appSettings, &authManager,
                                                 &computerManager](const HttpRequest& req) {
        QJsonObject obj;
        obj["http_port"] = static_cast<int>(server.httpPort());
        // Report the persisted (canonical) HTTPS port, not the
        // primary listener's live port: after a port-parity
        // rebind the host adopts the router-side port (e.g.
        // 44729) as its single https_port — served locally by
        // the secondary listener on every interface — so the
        // admin UI's Local Access URL and port input must show
        // that port, matching the public-domain URL. In the
        // normal case main.cpp keeps this in sync with the
        // active listener at startup, so they are identical.
        obj["https_port"] = static_cast<int>(appSettings.httpsPort(server.activeHttpsPort()));
        obj["cert_auth_enabled"] = authManager.certAuthEnabled();
        // Whether a device may also ask to pair by its QR code from outside
        // the LAN (routes/PairRequestRoutes.cpp).
        obj["pair_request_internet"] = appSettings.pairRequestInternet();
        // Whether the desktop is told when someone streams this screen.
        obj["stream_notifications"] = appSettings.streamNotifications();
        // Whether a paired device may let a TV on plain HTTP in for a short
        // while, and for how many hours (issue #42, AuthManager::mayLetInShortly).
        obj["lan_http_short_approval"] = appSettings.lanHttpShortApproval();
        obj["lan_http_short_hours"] = appSettings.lanHttpShortHours();
        // Whether the stream's packets ask the Wi-Fi for its video queue.
        obj["packet_marking"] = appSettings.packetMarking();
        // Whether the other displays go off while a stream runs on the virtual
        // display — a Windows choice, offered once the display is installed.
#ifdef Q_OS_WIN
        obj["virtual_display_exclusive_supported"] = VirtualDisplay::probe().installed;
#else
        obj["virtual_display_exclusive_supported"] = false;
#endif
        obj["virtual_display_exclusive"] = appSettings.virtualDisplayExclusive();
        // A session left by Remote Desktop goes back to this PC's screen,
        // locked: offered where the launcher service can do it, in a version
        // that offers it (RemoteDesktopReturnPolicy::kReturnOffered).
#ifdef Q_OS_WIN
        obj["remote_desktop_return_supported"] = RemoteDesktopReturnPolicy::kReturnOffered &&
                                                 !ConsoleSession::launchesElsewhere() &&
                                                 WorkerService::available();
#else
        obj["remote_desktop_return_supported"] = false;
#endif
        obj["remote_desktop_return"] = appSettings.remoteDesktopReturn();
        // This PC's keyboard layout for the touch keyboard's text: offered when
        // this machine names a layout (Linux only, see HostKeyboardLayout) and a
        // host runs here other than the native one, which types text itself.
        // The layout is named on the box, for the owner to check it.
        {
            const auto layout = mw::native::HostKeyboardLayout::detect();
            bool hostHere = false;
            const QJsonArray hosts = computerManager.getHostsJson();
            for (const QJsonValue& v : hosts) {
                const QJsonObject h = v.toObject();
                if (h.value("backendType").toString() == QLatin1String("native")) continue;
                if (h.value("isLocalHost").toBool()) {
                    hostHere = true;
                    break;
                }
            }
            obj["keyboard_host_layout_offered"] = layout != nullptr && hostHere;
            obj["keyboard_host_layout_detected"] =
                layout ? QString::fromStdString(layout->name()) : QString();
            obj["keyboard_host_layout"] = appSettings.keyboardHostLayout();
        }
        // Start at login. Two facts, because the page has two decisions to
        // make: whether to show the box at all (a desktop session with a
        // login-item mechanism — never under a service supervisor), and
        // whether it is ticked. The second is read from the OS, not from
        // server.json: the installer, the tray and the user's own hands
        // all write the same login item, and the box must agree with them.
        obj["autostart_supported"] = Autostart::isSupported();
        obj["autostart_enabled"] = Autostart::isSupported() && Autostart::isLoginItemInstalled();
        // The name this install shows in the header of every browser paired
        // with it. Both halves are reported, and the difference is what the
        // field on screen needs: the stored one is what goes in the input
        // (empty when nothing was chosen), the machine's own is what goes in
        // the placeholder, so clearing the box visibly means "back to the PC
        // name" rather than "no name at all".
        obj["instance_name"] = appSettings.instanceName();
        obj["default_instance_name"] = AppSettings::machineName();
        obj["instance_name_max"] = AppSettings::kInstanceNameMaxLength;
        // The diagnostic modes (Advanced): each box shows the mode in force,
        // and is locked on when the command line turned it on for this run.
        obj["debug_mode"] = mw::run::debug();
        obj["debug_mode_cli"] = mw::run::debugFromCli();
        obj["verbose_logs"] = mw::run::verbose();
        obj["verbose_logs_cli"] = mw::run::verboseFromCli();
        // How long a remembered device stays signed in (issue #60): the value in
        // force, set in server.json only, and the one the owner acknowledged.
        // The page warns above the default until both are the same.
        obj["remember_me_days"] = authManager.rememberMeDays();
        obj["remember_me_days_default"] = AppSettings::kRememberMeDaysDefault;
        obj["remember_me_days_acknowledged"] = appSettings.rememberMeDaysAcknowledged();
        // The box of the router's ports (admin > Internet): what the file asks,
        // as resolved, and whether the shared ports run in this process. "One
        // shared port for streams" takes effect at the next start. TCP 443 has
        // no box: it is asked for when a browser needs it. No address and no
        // port here.
        obj["ice_udp_mux"] = appSettings.iceUdpMux();
        obj["shared_ports_running"] = IceMux::shared() != nullptr;
        // A restart that applies the box waits for the streams and pairings.
        obj["restart_pending"] =
            SharedPortsRestart::shared() && SharedPortsRestart::shared()->pending();
        // How far the shared ports reach from outside (network/SharedPortsCheck.h),
        // while they are in use: a word, whether a question is under way, and
        // how long until the page may ask again. For the admin alone; no
        // address and no outside port.
        if (req.isLocal) {
            if (const SharedPortsCheck* check = SharedPortsCheck::shared()) {
                obj["shared_ports_reach"] =
                    QLatin1String(mw::icemux::reach::name(check->verdict()));
                obj["shared_ports_reach_checking"] = check->checking();
                obj["shared_ports_reach_next_s"] = check->secondsBeforeNext();
            }
        }
        return HttpResponse::json(obj);
    });

    // "Check again", under "One shared port for streams": the server asks the
    // STUN server of server.json once more through each shared port. The admin
    // alone (a POST: the admin key, the guard against a cross-site request),
    // once a minute at most for the whole server, nothing when it runs on the
    // LAN only. The request names nothing: what is asked, and whom, is the
    // server's own (network/SharedPortsCheck.h).
    server.router()->post("/api/admin/shared-ports/check", [](const HttpRequest& req) {
        if (!req.isLocal)
            return HttpResponse::error(403, "Only the administrator can check the shared ports");
        SharedPortsCheck* check = SharedPortsCheck::shared();
        if (!check) return HttpResponse::error(409, "shared_ports_off");
        QJsonObject obj;
        switch (check->ask(SharedPortsCheck::Why::AdminPage)) {
        case SharedPortsCheck::Asked::Started:
        case SharedPortsCheck::Asked::Busy: obj["status"] = QStringLiteral("checking"); break;
        case SharedPortsCheck::Asked::TooSoon:
            obj["status"] = QStringLiteral("too_soon");
            obj["retry_after_s"] = check->secondsBeforeNext();
            return HttpResponse::json(obj, 429);
        case SharedPortsCheck::Asked::LanOnly: obj["status"] = QStringLiteral("lan_only"); break;
        case SharedPortsCheck::Asked::NoServer: return HttpResponse::error(409, "no_stun_server");
        }
        obj["shared_ports_reach"] = QLatin1String(mw::icemux::reach::name(check->verdict()));
        obj["shared_ports_reach_checking"] = check->checking();
        obj["shared_ports_reach_next_s"] = check->secondsBeforeNext();
        return HttpResponse::json(obj);
    });

    server.router()->post("/api/admin/settings", [&server, &appSettings, &authManager,
                                                  &internetAccess](const HttpRequest& req) {
        // Only localhost can modify server admin settings
        if (!req.isLocal)
            return HttpResponse::error(403, "Admin settings can only be modified from localhost");

        QJsonDocument doc = QJsonDocument::fromJson(req.body);
        QJsonObject body = doc.object();
        bool hadChange = false;
        QJsonObject obj;

        // ── The two boxes of admin > Internet: checked before anything is
        // written (RouterSwitchesWrite.h), written last (below): a value that
        // is not a boolean refuses the whole body.
        if (const QString why = mw::routerswitches::adminRefused(body); !why.isEmpty())
            return HttpResponse::error(400, why);

        // ── How long a remembered device stays signed in (issue #60) ─────
        // First, so a refused body changes nothing (RememberMeWrite.h).
        {
            QString error;
            switch (writeRememberMe(body, authManager.rememberMeDays(), appSettings, obj, &error)) {
            case RememberMeWrite::Refused: return HttpResponse::error(400, error);
            case RememberMeWrite::Written: hadChange = true; break;
            case RememberMeWrite::None: break;
            }
        }

        // ── Certificate authentication toggle ────────────────────────────
        if (body.contains("cert_auth_enabled")) {
            bool enabled = body["cert_auth_enabled"].toBool();
            authManager.setCertAuthEnabled(enabled);
            obj["cert_auth_enabled"] = enabled;
            hadChange = true;
        }

        // ── QR code pairing requests from the internet ───────────────────
        // Read by each request as it comes (routes/PairRequestRoutes.cpp).
        if (writePairRequestInternet(req, body, appSettings, obj)) hadChange = true;

        // ── Streaming notifications ──────────────────────────────────────
        // Read by the tray on its next poll (both the in-process one and the
        // client that decorates a service), so no restart and no signal.
        if (body.contains("stream_notifications")) {
            bool enabled = body["stream_notifications"].toBool();
            appSettings.setStreamNotifications(enabled);
            obj["stream_notifications"] = enabled;
            hadChange = true;
        }

        // ── A TV let in for a short while (issue #42) ────────────────────
        // The administrator's alone, like every setting here (isLocal above).
        // Turned off, the TVs let in this way go at once, their streams with
        // them (S6); the hours apply to the next approvals.
        // The hours first: refused, nothing of the two is applied.
        if (body.contains("lan_http_short_hours")) {
            const QJsonValue v = body["lan_http_short_hours"];
            if (!v.isDouble() || v.toDouble() != v.toInt() ||
                !appSettings.setLanHttpShortHours(v.toInt()))
                return HttpResponse::error(400, "lan_http_short_hours must be 2, 4, 8 or 12");
            obj["lan_http_short_hours"] = appSettings.lanHttpShortHours();
            hadChange = true;
        }
        if (body.contains("lan_http_short_approval")) {
            const bool enabled = body["lan_http_short_approval"].toBool();
            appSettings.setLanHttpShortApproval(enabled);
            obj["lan_http_short_approval"] = enabled;
            if (!enabled) authManager.endShortLanHttpSessions();
            hadChange = true;
        }

        // ── Network priority ─────────────────────────────────────────────
        // Read by each stream as it opens (PacketMarking::apply), so the next
        // stream follows; one already running keeps its marks.
        if (body.contains("packet_marking")) {
            bool enabled = body["packet_marking"].toBool();
            appSettings.setPacketMarking(enabled);
            obj["packet_marking"] = enabled;
            hadChange = true;
        }

        // ── Other displays off while streaming the virtual display ──────
        // Read as the next activation starts (VirtualDisplayJob), so the next
        // stream follows; one already running keeps its displays as they are.
        if (body.contains("virtual_display_exclusive")) {
            const bool enabled = body["virtual_display_exclusive"].toBool();
            appSettings.setVirtualDisplayExclusive(enabled);
            obj["virtual_display_exclusive"] = enabled;
            hadChange = true;
        }

        // ── A session left by Remote Desktop ─────────────────────────────
        // Read each time the card is listed or opened (RemoteDesktopReturn).
        if (body.contains("remote_desktop_return")) {
            const bool enabled = body["remote_desktop_return"].toBool();
            appSettings.setRemoteDesktopReturn(enabled);
            obj["remote_desktop_return"] = enabled;
            hadChange = true;
        }

        // ── This PC's keyboard layout for the touch keyboard ────────────
        // Read by each stream as it opens (StreamSession::applyKeyboardMode),
        // so the next stream follows; one already running keeps its keys.
        if (body.contains("keyboard_host_layout")) {
            const bool enabled = body["keyboard_host_layout"].toBool();
            appSettings.setKeyboardHostLayout(enabled);
            obj["keyboard_host_layout"] = enabled;
            hadChange = true;
        }

        // ── Diagnostic mode ──────────────────────────────────────────────
        // In force at once: pages read debug from /api/health when they load,
        // the log switches level on the spot, and the next stream worker is
        // told through its config line. Echoed back as the modes in force,
        // which --debug / --verbose may be holding on whatever the box says.
        // verbose_logs is the old second box, now the same one: a page from
        // before the two merged, still open, is heard as it meant.
        const QString diagKey = body.contains("debug_mode")     ? QStringLiteral("debug_mode")
                                : body.contains("verbose_logs") ? QStringLiteral("verbose_logs")
                                                                : QString();
        if (!diagKey.isEmpty()) {
            const bool enabled = body[diagKey].toBool();
            appSettings.setDebugMode(enabled);
            mw::run::setDebugSetting(enabled);
            mw::run::applyVerboseLogging();
            Logger::info(QStringLiteral("Debug mode %1 from the admin page")
                             .arg(enabled ? QStringLiteral("on") : QStringLiteral("off")));
            obj["debug_mode"] = mw::run::debug();
            obj["verbose_logs"] = mw::run::verbose();
            hadChange = true;
        }

        // ── Start at login ───────────────────────────────────────────────
        // Written straight to the OS (task, LaunchAgent, XDG entry) and echoed
        // back from it, so the page shows what was actually done. Refused
        // outright where there is no login item to write (a service install):
        // the page never offers the box there, so a request for it is not
        // one of ours.
        if (body.contains("autostart_enabled")) {
            if (!Autostart::isSupported())
                return HttpResponse::error(409, "Start at login is not available here");
            const bool enabled = body["autostart_enabled"].toBool();
            bool denied = false;
            const bool ok = enabled ? Autostart::installLoginItem(&denied)
                                    : Autostart::removeLoginItem(&denied);
            // Refused by the system: the login item was made with more rights
            // than this user has. The page says what to do about it.
            if (!ok && denied)
                return HttpResponse::json(
                    QJsonObject{{QStringLiteral("error"),
                                 QStringLiteral("Start at login was set up by the installer, "
                                                "with administrator rights")},
                                {QStringLiteral("code"), QStringLiteral("autostart_denied")}},
                    403);
            if (!ok)
                return HttpResponse::error(500, enabled ? "Could not enable start at login"
                                                        : "Could not disable start at login");
            obj["autostart_enabled"] = Autostart::isLoginItemInstalled();
            hadChange = true;
        }

        // ── Instance name ────────────────────────────────────────────────
        // Trimmed, clipped and echoed back, so the field on screen shows what
        // was actually kept rather than what was typed. An empty value is a
        // deliberate reset to the machine's own name, which is why the
        // response carries both halves the way the GET does.
        if (body.contains("instance_name")) {
            appSettings.setInstanceName(body["instance_name"].toString());
            obj["instance_name"] = appSettings.instanceName();
            obj["default_instance_name"] = AppSettings::machineName();
            obj["display_name"] = appSettings.displayName();
            hadChange = true;
        }

        // ── HTTPS port change ────────────────────────────────────────────
        if (body.contains("https_port")) {
            quint16 newPort = static_cast<quint16>(body["https_port"].toInt(443));
            quint16 oldPort = server.activeHttpsPort();

            appSettings.setHttpsPort(newPort);

            obj["https_port"] = static_cast<int>(newPort);

            if (newPort == oldPort || oldPort == 0) {
                obj["status"] = "saved";
            } else {
                obj["status"] = "saved";
                obj["port_changed"] = true;

                qInfo() << "[admin] Scheduled deferred HTTPS port change from" << oldPort << "to"
                        << newPort;

                QTimer::singleShot(0, [&server, &internetAccess, newPort, oldPort]() {
                    qInfo() << "[admin] Deferred: changing HTTPS port to" << newPort;
                    if (!server.changeHttpsPort(newPort)) {
                        qWarning() << "[admin] Port change failed, restoring" << oldPort;
                        server.changeHttpsPort(oldPort);
                    }
                    // Sync the active port to InternetAccessManager so statusJson()
                    // returns the correct https_port (used by the admin UI).
                    internetAccess.setPorts(server.httpPort(), server.activeHttpsPort());
                });
            }

            hadChange = true;
        }

        // ── The box of admin > Internet ──────────────────────────────────
        // Last, after every refusal of the body, so that a body refused above
        // writes nothing and asks for no restart. The box of the shared ports
        // takes effect at the next start, router included: nothing here
        // touches what runs.
        if (const auto boxes = mw::routerswitches::adminWrite(body, appSettings, obj);
            boxes.any()) {
            // The shared ports: by a restart, now or once nothing would be cut
            // (server/SharedPortsRestart.h). Asked last of all: "now" makes
            // this answer the last of this process; the page reconnects.
            if (boxes.sharedPorts) {
                if (SharedPortsRestart* restart = SharedPortsRestart::shared()) {
                    restart->asked();
                    obj["restart"] = mw::quitting()       ? QStringLiteral("now")
                                     : restart->pending() ? QStringLiteral("after_streams")
                                                          : QStringLiteral("none");
                }
            }
            hadChange = true;
        }

        if (!hadChange) return HttpResponse::error(400, "No supported settings provided");

        return HttpResponse::json(obj);
    });

    // — Streaming settings —

    // viewerOnLan captured BY VALUE, like rendezvousStatus above.
    const auto streamingSettings = [&appSettings, viewerOnLan](const HttpRequest& req) {
        QJsonObject obj;
        // Whether this browser reaches the host over its own network: the
        // page's automatic bitrate then takes the LAN rule. Read again at each
        // launch; false when nothing says (an internet target never overruns).
        obj["viewer_lan"] = viewerOnLan ? viewerOnLan(req) : false;

        // Normalise "auto" → "hevc" (the old "auto" default is replaced by explicit HEVC).
        // Existing server.json entries with "video_codec":"auto" are migrated on read.
        VideoCodec codec = appSettings.videoCodec();
        QString codecStr = AppSettings::videoCodecToString(codec);
        if (codecStr == "auto") codecStr = "hevc";
        obj["video_codec"] = codecStr;

        obj["gaming_mode"] = appSettings.gamingMode();
        obj["show_performance_stats"] = appSettings.showPerformanceStats();
        obj["upnp_enabled"] = appSettings.upnpEnabled();
        obj["stun_server"] = appSettings.stunServer();
        obj["internet_access_enabled"] = appSettings.internetAccessEnabled();
        QString transportMode = appSettings.transportMode();
        obj["transport_mode"] = transportMode;
        obj["media_track_only_h264"] =
            (transportMode == "webrtc-media-udp" || transportMode == "webrtc-media-tcp");
        // The picture chain of a native session (admin → Advanced), whether
        // this machine has a choice to make at all, and which.
        obj["native_video_pipeline"] = appSettings.nativeVideoPipeline();
        obj["native_video_pipeline_supported"] = nativeVideoPipelineSupported();
        obj["native_video_pipeline_options"] = nativeVideoPipelineOptions();
        obj["auto_ip_detection"] = appSettings.autoIpDetection();
        obj["stream_bitrate"] = appSettings.streamBitrate();
        obj["stream_height"] = appSettings.streamHeight();
        obj["stream_resolution"] = appSettings.streamResolution();
        // "" when the file comes from before presets: the browser reads which
        // preset its values are (frontend/js/util/StreamPreset.js).
        obj["stream_preset"] = appSettings.streamPreset();
        obj["stream_bitrate_preset"] = appSettings.streamBitratePreset();
        obj["stream_custom_width"] = appSettings.streamCustomWidth();
        obj["stream_custom_height"] = appSettings.streamCustomHeight();
        obj["stream_bitrate_auto"] = appSettings.streamBitrateAuto();
        obj["stream_aspect"] = appSettings.streamAspect();
        obj["stream_fps"] = appSettings.streamFps();
        // The administrator's ceilings, 0 for none: Settings offers nothing
        // above them, and a launch asks for nothing above them.
        {
            const AppSettings::StreamLimits limits = appSettings.streamLimits();
            obj["max_allowed_frame_rate"] = limits.fps;
            obj["max_allowed_bitrate"] = limits.bitrateMbps;
            obj["max_allowed_stream_width"] = limits.width;
            obj["max_allowed_stream_height"] = limits.height;
        }
        obj["hdr_enabled"] = appSettings.hdrEnabled();
        obj["mute_host_audio"] = appSettings.muteHostAudio();
        // Whether this host takes a viewer's microphone (issue #69): Settings
        // says so beside the list when it does not.
        obj["viewer_mic_allowed"] = appSettings.viewerMicAllowed();
        obj["audio_source"] = appSettings.audioSource();
        obj["audio_source_focused_supported"] = audioSourceFocusedSupported();
        obj["chroma_444_enabled"] = appSettings.chroma444Enabled();
        obj["video_enhancement"] = appSettings.videoEnhancement();
        obj["video_enhancement_algo"] = appSettings.videoEnhancementAlgo();
        // Audio time-stretch (WSOLA) — file-only setting, default false.
        obj["audio_time_stretch"] = appSettings.audioTimeStretch();
        // Click-to-photon latency flag: read-only here. It has no switch in the
        // UI and no write route — it is armed by hand in server.json and read
        // at startup, because it paints a tricolour band on the host's screen at
        // every click.
        //
        // Two fields, because they answer two questions and conflating them
        // costs an afternoon: _enabled is what the FILE says (the wish, which a
        // hand edit changes at once), _active is whether the overlay thread is
        // actually running (the fact, which only a restart changes). A bench
        // that reads "on" while nothing is armed measures clicks that never
        // raise a flag, and every sample comes back as a timeout that looks
        // like a broken pipeline.
        obj["latency_flag_enabled"] = appSettings.latencyFlagEnabled();
        obj["latency_flag_active"] = LatencyFlag::isEnabled();
        obj["latency_flag_supported"] = LatencyFlag::isSupported();
        obj["latency_flag_reason"] = QString::fromUtf8(LatencyFlag::unsupportedReason());
        // The screens kept free of the flag (LatencyFlag.h): a bench checks that
        // the one its client sits on is among them.
        obj["latency_flag_skip"] = qEnvironmentVariable("MW_LATENCY_FLAG_SKIP");
        // Debug build flag: the UI exposes the enhancement algo selector only in
        // debug builds (Qt Creator); production forces 'auto'.
#ifdef QT_DEBUG
        obj["debug_build"] = true;
#else
        obj["debug_build"] = false;
#endif
        // Debug mode (--debug, or its box in the admin page) shows the same
        // options on any build.
        obj["debug_mode"] = mw::run::debug();
        return HttpResponse::json(obj);
    };
    server.router()->get("/api/settings/streaming", streamingSettings);

    // — The apps "Stream audio from" can name —
    //
    // {"app": "huntgame.exe"} while a stream carries one app's sound, {"app": ""}
    // otherwise, from the stream worker's reports. Settings shows it beside
    // Automatic.
    server.router()->get("/api/audio/focused", [](const HttpRequest&) {
        QJsonObject obj;
        obj["app"] = StreamWorkerHost::audioFocusApp();
        obj["supported"] = audioSourceFocusedSupported();
        return HttpResponse::json(obj);
    });
    // The apps with sound on this PC, to pick one from.
    server.router()->get("/api/audio/apps", [](const HttpRequest&) {
        QJsonObject obj;
        obj["supported"] = audioSourceFocusedSupported();
        obj["apps"] = audioSourceFocusedSupported() ? AudioApps::list() : QJsonArray();
        return HttpResponse::json(obj);
    });

    server.router()->post("/api/settings/streaming", [&appSettings,
                                                      &internetAccess](const HttpRequest& req) {
        // Only localhost can modify server-side streaming settings
        if (!req.isLocal)
            return HttpResponse::error(403,
                                       "Streaming settings can only be modified from localhost");

        QJsonDocument doc = QJsonDocument::fromJson(req.body);
        QJsonObject body = doc.object();

        QJsonObject obj;
        bool hadChange = false;

        // UPnP: a value that is not a boolean refuses the whole body, and so
        // does a box of admin > Internet, written by POST /api/admin/settings
        // alone (RouterSwitchesWrite.h).
        if (const QString why = mw::routerswitches::streamingRefused(body); !why.isEmpty())
            return HttpResponse::error(400, why);

        // First, so that a bad value refuses the whole request before any of
        // its other keys is written. Refused rather than stored: a typo saved
        // would read back as "auto" and hide behind the default.
        if (body.contains("viewer_mic_allowed") && !body["viewer_mic_allowed"].isBool())
            return HttpResponse::error(400, "viewer_mic_allowed must be true or false");
        if (body.contains("native_video_pipeline")) {
            if (!appSettings.setNativeVideoPipeline(body["native_video_pipeline"].toString()))
                return HttpResponse::error(
                    400, "native_video_pipeline must be auto, d3d11, d3d12, vaapi or vulkan");
            obj["native_video_pipeline"] = appSettings.nativeVideoPipeline();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("video_codec")) {
            VideoCodec codec = AppSettings::videoCodecFromString(body["video_codec"].toString());
            appSettings.setVideoCodec(codec);
            obj["video_codec"] = AppSettings::videoCodecToString(codec);
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("gaming_mode")) {
            bool enabled = body["gaming_mode"].toBool();
            appSettings.setGamingMode(enabled);
            obj["gaming_mode"] = enabled;
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("show_performance_stats")) {
            bool enabled = body["show_performance_stats"].toBool();
            appSettings.setShowPerformanceStats(enabled);
            obj["show_performance_stats"] = enabled;
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("stream_bitrate")) {
            int kbps = body["stream_bitrate"].toInt(20000);
            appSettings.setStreamBitrate(kbps);
            obj["stream_bitrate"] = appSettings.streamBitrate();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("stream_height")) {
            int height = body["stream_height"].toInt(1080);
            appSettings.setStreamHeight(height);
            obj["stream_height"] = appSettings.streamHeight();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("stream_resolution")) {
            appSettings.setStreamResolution(body["stream_resolution"].toString());
            obj["stream_resolution"] = appSettings.streamResolution();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("stream_preset")) {
            appSettings.setStreamPreset(body["stream_preset"].toString());
            obj["stream_preset"] = appSettings.streamPreset();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("stream_bitrate_preset")) {
            appSettings.setStreamBitratePreset(body["stream_bitrate_preset"].toString());
            obj["stream_bitrate_preset"] = appSettings.streamBitratePreset();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("stream_bitrate_auto")) {
            appSettings.setStreamBitrateAuto(body["stream_bitrate_auto"].toBool(true));
            obj["stream_bitrate_auto"] = appSettings.streamBitrateAuto();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("stream_custom_width") || body.contains("stream_custom_height")) {
            appSettings.setStreamCustomSize(
                body["stream_custom_width"].toInt(appSettings.streamCustomWidth()),
                body["stream_custom_height"].toInt(appSettings.streamCustomHeight()));
            obj["stream_custom_width"] = appSettings.streamCustomWidth();
            obj["stream_custom_height"] = appSettings.streamCustomHeight();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("stream_aspect")) {
            appSettings.setStreamAspect(body["stream_aspect"].toString());
            obj["stream_aspect"] = appSettings.streamAspect();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("stream_fps")) {
            int fps = body["stream_fps"].toInt(60);
            appSettings.setStreamFps(fps);
            obj["stream_fps"] = appSettings.streamFps();
            obj["status"] = "saved";
            hadChange = true;
        }

        // The administrator's ceilings: no Settings control writes them, the
        // file and `moonlightweb --max-allowed-…` do (AppSettings.h). A value
        // that does not read is refused rather than stored as "no limit".
        const auto limitValue = [&body](const char* key) -> int {
            const QJsonValue v = body.value(QLatin1String(key));
            if (v.isDouble()) {
                const double d = v.toDouble();
                return d >= 0 && d <= AppSettings::kLimitMax && d == static_cast<int>(d)
                           ? static_cast<int>(d)
                           : -1;
            }
            bool ok = false;
            const int n = v.toString().trimmed().toInt(&ok);
            return ok && n >= 0 && n <= AppSettings::kLimitMax ? n : -1;
        };
        if (body.contains("max_allowed_frame_rate")) {
            const int fps = limitValue("max_allowed_frame_rate");
            if (fps < 0)
                return HttpResponse::error(400, "max_allowed_frame_rate must be a whole number "
                                                "of frames per second, 0 for no limit");
            appSettings.setMaxAllowedFrameRate(fps);
            obj["max_allowed_frame_rate"] = appSettings.streamLimits().fps;
            obj["status"] = "saved";
            hadChange = true;
        }
        if (body.contains("max_allowed_bitrate")) {
            const int mbps = limitValue("max_allowed_bitrate");
            if (mbps < 0)
                return HttpResponse::error(
                    400, "max_allowed_bitrate must be a whole number of Mbps, 0 for no limit");
            appSettings.setMaxAllowedBitrate(mbps);
            obj["max_allowed_bitrate"] = appSettings.streamLimits().bitrateMbps;
            obj["status"] = "saved";
            hadChange = true;
        }
        if (body.contains("max_allowed_stream_resolution")) {
            const QJsonValue v = body.value("max_allowed_stream_resolution");
            int width = 0, height = 0;
            if (!AppSettings::parseStreamResolution(
                    v.isDouble() ? QString::number(v.toDouble(), 'f', 0) : v.toString(), &width,
                    &height))
                return HttpResponse::error(400, "max_allowed_stream_resolution must be "
                                                "WIDTHxHEIGHT (1920x1080, 1920, 0x1440), 0 "
                                                "for no limit");
            appSettings.setMaxAllowedStreamResolution(width, height);
            const AppSettings::StreamLimits limits = appSettings.streamLimits();
            obj["max_allowed_stream_resolution"] =
                AppSettings::streamResolutionText(limits.width, limits.height);
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("hdr_enabled")) {
            bool enabled = body["hdr_enabled"].toBool();
            appSettings.setHdrEnabled(enabled);
            obj["hdr_enabled"] = enabled;
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("chroma_444_enabled")) {
            bool enabled = body["chroma_444_enabled"].toBool();
            appSettings.setChroma444Enabled(enabled);
            obj["chroma_444_enabled"] = enabled;
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("mute_host_audio")) {
            bool enabled = body["mute_host_audio"].toBool();
            appSettings.setMuteHostAudio(enabled);
            obj["mute_host_audio"] = enabled;
            obj["status"] = "saved";
            hadChange = true;
        }

        // The administrator's word on viewers' microphones (issue #69), from
        // the admin page or --allow-viewer-microphone. The next stream reads it,
        // and refusing also closes the ones already running.
        if (body.contains("viewer_mic_allowed")) {
            const bool allowed = body["viewer_mic_allowed"].toBool();
            appSettings.setViewerMicAllowed(allowed);
            // At once, streams already running too: their microphone closes
            // and the page is told why. Here and in every worker
            // (MicUplink::refuseAllByHost); allowing again is for new streams.
            if (allowed)
                MicUplink::allowAllByHost();
            else
                MicUplink::refuseAllByHost();
            obj["viewer_mic_allowed"] = allowed;
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("audio_source")) {
            appSettings.setAudioSource(body["audio_source"].toString());
            obj["audio_source"] = appSettings.audioSource();
            obj["status"] = "saved";
            hadChange = true;
        }

        // UPnP, applied at once.
        if (mw::routerswitches::streamingWrite(body, appSettings, obj)) {
            if (RouterPortAllocator* ports = internetAccess.routerPorts()) ports->switchChanged();
            hadChange = true;
        }

        // Transport chain preference. Lived on POST /api/internet/enable for
        // historical reasons; it is a streaming setting with no relation to
        // internet reachability, so it is written here with its siblings.
        if (body.contains("transport_mode")) {
            appSettings.setTransportMode(body["transport_mode"].toString());
            obj["transport_mode"] = appSettings.transportMode();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("video_enhancement")) {
            appSettings.setVideoEnhancement(body["video_enhancement"].toString());
            obj["video_enhancement"] = appSettings.videoEnhancement();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (body.contains("video_enhancement_algo")) {
            appSettings.setVideoEnhancementAlgo(body["video_enhancement_algo"].toString());
            obj["video_enhancement_algo"] = appSettings.videoEnhancementAlgo();
            obj["status"] = "saved";
            hadChange = true;
        }

        if (!hadChange) return HttpResponse::error(400, "No supported settings provided");

        return HttpResponse::json(obj);
    });
}
