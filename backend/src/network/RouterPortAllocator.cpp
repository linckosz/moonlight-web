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

#include "RouterPortAllocator.h"
#include "AllowedPorts.h"
#include "BoundedRun.h"
#include "RouterHoles.h"
#include "PortIdentity.h"
#include "RouterPortPools.h"
#include "SocketTables.h"
#include "Tcp443Guard.h"
#include "Tcp443Probe.h"
#include "UPNPClient.h"
#include "common/Edition.h"
#include "common/Logger.h"
#include "server/AppSettings.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QMap>
#include <QMetaObject>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>
#include <QTimer>
#include <QUdpSocket>

#include <chrono>
#include <memory>

namespace {

/// The router as UPNPClient exposes it, behind the policy's seam.
class UpnpGatewayAdapter : public IUpnpGateway
{
public:
    explicit UpnpGatewayAdapter(UPNPClient* client)
        : m_Client(client)
    {}

    QString lanAddress() const override { return QString::fromStdString(m_Client->lanAddress()); }

    QString addressNow() const override
    {
        return QString::fromStdString(m_Client->addressTowardsGateway());
    }

    /// The gateway found again, from the address this machine has now
    /// (RouterPortCore::followAddress()): the policy talks to it from here on.
    void setClient(UPNPClient* client) { m_Client = client; }

    bool add(uint16_t externalPort, uint16_t internalPort, uint32_t leaseSec,
             const QString& description, const QString& protocol) override
    {
        return m_Client->addPortMapping(externalPort, internalPort, leaseSec,
                                        description.toStdString(), protocol.toStdString());
    }

    Lookup entry(uint16_t externalPort, const QString& protocol, Entry& out) override
    {
        UPNPClient::MappingEntry found;
        switch (m_Client->portMapping(externalPort, protocol.toStdString(), found)) {
        case UPNPClient::Mapping::None: return Lookup::None;
        case UPNPClient::Mapping::Unknown: return Lookup::Unknown;
        case UPNPClient::Mapping::Found: break;
        }
        out.client = QString::fromStdString(found.internalClient);
        out.internalPort = portOf(found.internalPort);
        out.description = QString::fromStdString(found.description);
        bool number = false;
        const int seconds = QString::fromStdString(found.leaseDuration).trimmed().toInt(&number);
        out.leaseLeft = number && seconds >= 0 ? seconds : -1;
        return Lookup::Found;
    }

    bool remove(uint16_t externalPort, const QString& protocol) override
    {
        return m_Client->removePortMapping(externalPort, protocol.toStdString());
    }

private:
    /// A port as a router writes it: figures and nothing else. 0 for anything
    /// that is not one.
    static uint16_t portOf(const std::string& text)
    {
        if (text.empty() || text.size() > 5) return 0;
        unsigned value = 0;
        for (const char c : text) {
            if (c < '0' || c > '9') return 0;
            value = value * 10 + static_cast<unsigned>(c - '0');
        }
        return value <= 65535 ? static_cast<uint16_t>(value) : 0;
    }

    UPNPClient* m_Client;
};

/// What the worker thread is started with, read on the main thread.
struct Startup
{
    QString previousLan;
    /// Where the record of this host's router entries is kept.
    QString dataDir;
    bool devInstance = false;
    /// What a version that kept no such record remembers in the settings.
    mw::routerholes::Earlier earlier;
    /// What dials for the guard of TCP 443; null: this run never asks for it.
    mw::tcp443::Probe* probe443 = nullptr;
};

/// A clock that only goes forward, for what is paced.
quint64 monotonicMs()
{
    using namespace std::chrono;
    return static_cast<quint64>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

Startup startupOf(const AppSettings& settings)
{
    Startup s;
    s.previousLan = settings.routerLanIp();
    s.dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    s.devInstance = mw::portidentity::devPorts();
    s.earlier.lan = s.previousLan;
    s.earlier.tunnel = settings.rememberedTunnelPorts();
    s.earlier.media = settings.rememberedMediaPorts();
    return s;
}

/// A line of the record as the log names it: no address, and no tag.
QString holeName(const mw::routerholes::Hole& hole)
{
    QString what;
    switch (hole.kind) {
    case mw::routerholes::Kind::Tunnel: what = QStringLiteral("tunnel"); break;
    case mw::routerholes::Kind::Streams: what = QStringLiteral("streams' shared port"); break;
    case mw::routerholes::Kind::Media: what = QStringLiteral("media slot %1").arg(hole.slot); break;
    case mw::routerholes::Kind::Tcp443: what = QStringLiteral("streams over TCP 443"); break;
    }
    return QStringLiteral("%1 %2 (%3)")
        .arg(hole.tcp ? QStringLiteral("TCP") : QStringLiteral("UDP"))
        .arg(hole.external)
        .arg(what);
}

/// What became of an entry an earlier run left under an address this machine
/// had before. The LAN address it was noted under is said; never a public
/// address, never the tag.
void logSweptFormer(const mw::routerholes::Hole& hole, const RouterPortCore::SweepResult& result)
{
    using Swept = RouterPortCore::Swept;
    const QString name = holeName(hole);
    switch (result.outcome) {
    case Swept::RemovedFormer:
        Logger::info(
            QStringLiteral("[UPNP] Left at an old address: %1 at %2 removed from the router")
                .arg(name, hole.lan));
        break;
    case Swept::Stayed:
        Logger::warning(QStringLiteral("[UPNP] Left at an old address: %1 at %2 could not be taken "
                                       "off: it stays until the next start")
                            .arg(name, hole.lan));
        break;
    case Swept::NotOurs:
        Logger::info(QStringLiteral("[UPNP] Left at an old address: %1 now has another %2 on the "
                                    "router — left as it is")
                         .arg(name, result.detail));
        break;
    case Swept::Gone:
        Logger::info(QStringLiteral("[UPNP] Left at an old address: %1 is no longer on the router "
                                    "— nothing to take off")
                         .arg(name));
        break;
    default:
        Logger::info(QStringLiteral("[UPNP] Left at an old address: the router does not say what "
                                    "%1 is — left as it is, asked again at the next start")
                         .arg(name));
        break;
    }
}

/// What became of an entry an earlier run left on the router. Every removal
/// is said; so is every entry that was looked at and left.
void logSwept(const mw::routerholes::Hole& hole, const RouterPortCore::SweepResult& result)
{
    using Swept = RouterPortCore::Swept;
    if (result.former) {
        logSweptFormer(hole, result);
        return;
    }
    const QString name = holeName(hole);
    switch (result.outcome) {
    case Swept::Removed:
        Logger::info(QStringLiteral("[UPNP] Left by an earlier %1: %2 removed from the router")
                         .arg(hole.old ? QStringLiteral("version") : QStringLiteral("run"), name));
        break;
    case Swept::NotOurs:
        Logger::info(QStringLiteral("[UPNP] Left by an earlier run: %1 now has another %2 on the "
                                    "router — left as it is")
                         .arg(name, result.detail));
        break;
    case Swept::Unknown:
        Logger::info(QStringLiteral("[UPNP] Left by an earlier run: the router does not say what "
                                    "%1 is — left as it is, asked again at the next start")
                         .arg(name));
        break;
    case Swept::Stayed:
        Logger::warning(QStringLiteral("[UPNP] Left by an earlier run: %1 is still on the router "
                                       "after its removal was asked — asked again at the next "
                                       "start")
                            .arg(name));
        break;
    case Swept::InUse:
        if (result.detail == QLatin1String("listened"))
            Logger::info(QStringLiteral("[UPNP] Left by an earlier version: %1 leads to a port "
                                        "something on this machine listens on — left as it is")
                             .arg(name));
        else if (result.detail == QLatin1String("server"))
            Logger::info(QStringLiteral("[UPNP] Left by an earlier version: %1 has no tag, and "
                                        "another MoonlightWeb runs on this machine, whose it may "
                                        "be — left as it is, judged again at the next start")
                             .arg(name));
        else if (result.detail == QLatin1String("server unknown"))
            Logger::info(QStringLiteral("[UPNP] Left by an earlier version: %1 has no tag, and "
                                        "this system does not say whether another MoonlightWeb "
                                        "runs here — left as it is, judged again at the next "
                                        "start")
                             .arg(name));
        else
            Logger::info(QStringLiteral("[UPNP] Left by an earlier version: this system does not "
                                        "say whether anything listens on the port %1 leads to — "
                                        "left as it is")
                             .arg(name));
        break;
    // Said as well, in the same words as the others: port, protocol, kind,
    // never an address or a tag.
    case Swept::Gone:
        Logger::info(QStringLiteral("[UPNP] Left by an earlier run: %1 is no longer in the "
                                    "record, or no longer on the router — nothing to take off")
                         .arg(name));
        break;
    case Swept::OtherAddress:
        Logger::info(QStringLiteral("[UPNP] Left by an earlier run: %1 was noted under another "
                                    "address of this machine — left for later")
                         .arg(name));
        break;
    case Swept::HeldAgain:
        Logger::info(QStringLiteral("[UPNP] Left by an earlier run: %1 is held again by this run")
                         .arg(name));
        break;
    // Only ever of a line noted under another address: logSweptFormer()
    case Swept::RemovedFormer: break;
    }
}

/// Whether this machine can actually listen there. See RouterPortCore's
/// constructor for why it is asked before the mapping is made.
bool portIsFree(uint16_t port)
{
    QUdpSocket probe;
    return probe.bind(QHostAddress::AnyIPv4, port, QAbstractSocket::DontShareAddress);
}

QString purposeName(RouterPortCore::Purpose purpose, int slot)
{
    switch (purpose) {
    case RouterPortCore::Purpose::Tunnel: return QStringLiteral("tunnel");
    case RouterPortCore::Purpose::Mux:
        return slot == RouterPortCore::kMuxStandard
                   ? QStringLiteral("streams' shared port (conferencing)")
                   : QStringLiteral("streams' shared port (stream block)");
    case RouterPortCore::Purpose::Media: break;
    }
    return QStringLiteral("media slot %1").arg(slot);
}

QString skipLine(const RouterPortCore::Skipped& s)
{
    switch (s.reason) {
    case RouterPortCore::SkipReason::LocalBusy:
        return QStringLiteral("%1 (taken on this machine)").arg(s.port);
    case RouterPortCore::SkipReason::Foreign:
        return QStringLiteral("%1 (%2)").arg(s.port).arg(s.owner);
    case RouterPortCore::SkipReason::Refused:
        return QStringLiteral("%1 (refused by the router)").arg(s.port);
    case RouterPortCore::SkipReason::KeptElsewhere:
        return QStringLiteral("%1 (kept pointed at %2 after our write)").arg(s.port).arg(s.owner);
    case RouterPortCore::SkipReason::OtherInstallation:
        return QStringLiteral("%1 (another installation's on this machine)").arg(s.port);
    case RouterPortCore::SkipReason::FormerStays:
        return QStringLiteral("%1 (this host's old address %2: not taken off)")
            .arg(s.port)
            .arg(s.owner);
    }
    return QString::number(s.port);
}

} // namespace

// ── The thread that talks to the router ─────────────────────────────────────

class RouterPortAllocator::Worker : public QObject
{
public:
    explicit Worker(RouterPortAllocator* owner)
        : m_Owner(owner)
    {}

    ~Worker() override
    {
        // On this thread, where the client was created. What dials for TCP
        // 443 first: its thread is over, and tells nothing any more, before
        // anything it tells or anything a run stands on goes.
        if (m_Dialler443) m_Dialler443->stop();
        m_Guard443.reset();
        m_Dialler443.reset();
        m_Core.reset();
        m_Gateway.reset();
        m_Upnp.reset();
        // After the core, which goes by it. Its lock ends here.
        m_Record.reset();
    }

    void start(const Startup& startup)
    {
        if (m_Upnp) return;
        auto upnp = std::make_unique<UPNPClient>();
        if (!upnp->discover(2000)) {
            QMetaObject::invokeMethod(
                m_Owner,
                [o = m_Owner, none = upnp->noRouterAnswered()]() {
                    o->onDiscovered(false, {}, {}, {}, none);
                },
                Qt::QueuedConnection);
            return;
        }
        const QString publicIp = QString::fromStdString(upnp->getExternalIPAddress());
        const QString lan = QString::fromStdString(upnp->lanAddress());
        const QString gateway = upnp->gatewayAddress().toString();
        m_Upnp = std::move(upnp);
        m_Gateway = std::make_unique<UpnpGatewayAdapter>(m_Upnp.get());
        m_Core = std::make_unique<RouterPortCore>(*m_Gateway, &portIsFree);
        // A DHCP lease that renumbers this machine under a running server:
        // the router is looked for again from the new address before any
        // hole is written (RouterPortCore::followAddress())
        m_Core->setRediscover([this]() { return rediscover(); });
        // What this host writes on the router is noted, so that what a run
        // that was killed left there can be taken back (RouterHoles.h). Opened
        // once: its lock is this process's for as long as it lives.
        if (!m_RecordTried) {
            m_RecordTried = true;
            QString said;
            m_Record = mw::routerholes::File::open(startup.dataDir, startup.devInstance,
                                                   QSysInfo::machineUniqueId(), startup.earlier,
                                                   lan, &said);
            if (!said.isEmpty()) Logger::info(QStringLiteral("[UPNP] Note: ") + said);
            // Numbers only: what the record holds, never an address or a tag
            if (m_Record)
                Logger::info(QStringLiteral("[UPNP] Record: %1 line(s) of this kind of instance, "
                                            "%2 of the other kind")
                                 .arg(m_Record->holes().size())
                                 .arg(m_Record->otherKind()));
        }
        m_Core->setRecord(m_Record.get());
        m_Core->setListens(&mw::sockettables::listens);
        // Whether an untagged stream slot entry here may be another
        // edition's, in use (RouterPortCore::earlierOurs)
        m_Core->setOtherServer(&mw::sockettables::otherServer);
        m_Core->setDevInstance(startup.devInstance);
        // TCP 443 is asked for over the same router and the same record, and
        // only by a run that has something to dial with. The dials are made
        // on a thread of their own (a dial waits for seconds, and every claim
        // and renewal goes through this one); the router and the record stay
        // this thread's alone: what the dialler tells is a number and a yes
        // or a no, and all it does with them is post them here.
        if (startup.probe443) {
            m_Dialler443 = std::make_unique<mw::tcp443::Dialler>(
                *startup.probe443, [this](uint32_t run, bool result) {
                    QMetaObject::invokeMethod(
                        this, [this, run, result]() { dialled443(run, result); },
                        Qt::QueuedConnection);
                });
            m_Guard443 = std::make_unique<mw::tcp443::Keeper>(
                *m_Gateway, m_Record.get(), *m_Dialler443, [this]() {
                    return m_Upnp ? QString::fromStdString(m_Upnp->getExternalIPAddress())
                                  : QString();
                });
        }

        m_Renew = new QTimer(this);
        connect(m_Renew, &QTimer::timeout, this, [this]() { renew(); });
        m_Renew->start(mw::routerports::kRenewIntervalMs);

        QMetaObject::invokeMethod(
            m_Owner,
            [o = m_Owner, publicIp, lan, gateway]() {
                o->onDiscovered(true, publicIp, lan, gateway);
            },
            Qt::QueuedConnection);

        // What an earlier run left on the router. Queued, so that the claims
        // that waited for this discovery are served first, and one line at a
        // time, so that those that come meanwhile do not wait for the sweep.
        RouterPortCore::SweepCount count;
        m_Sweep = m_Core->sweepList(&count);
        // Numbers only, never which of this machine's addresses was seen
        if (m_Record)
            Logger::info(QStringLiteral("[UPNP] Sweep: %1 line(s) to look at, of %2; %3 noted "
                                        "under another address (%4 of them looked at), %5 held by "
                                        "this run")
                             .arg(m_Sweep.size())
                             .arg(count.lines)
                             .arg(count.elsewhere)
                             .arg(count.former)
                             .arg(count.held));
        if (!m_Sweep.isEmpty())
            QMetaObject::invokeMethod(this, [this]() { sweepFirst(); }, Qt::QueuedConnection);
    }

    /// The server quits: what is left of the sweep waits for the next start.
    void sweepCutShort()
    {
        if (m_Sweep.isEmpty()) return;
        Logger::info(QStringLiteral("[UPNP] Sweep cut short: the server quits, %1 line(s) left "
                                    "for the next start")
                         .arg(m_Sweep.size()));
        m_Sweep.clear();
    }

    void sweepFirst()
    {
        if (closing()) sweepCutShort();
        if (!m_Core || m_Sweep.isEmpty()) return;
        if (!m_Core->sweepBelieved(m_Sweep)) {
            Logger::info(QStringLiteral("[UPNP] Asked about a port no MoonlightWeb ever maps, the "
                                        "router did not answer that it has no such entry: "
                                        "nothing an earlier run left on it is removed"));
            m_Sweep.clear();
            sweepOver();
            return;
        }
        sweepNext();
    }

    void sweepNext()
    {
        if (closing()) sweepCutShort();
        if (!m_Core || m_Sweep.isEmpty()) return;
        const mw::routerholes::Hole hole = m_Sweep.takeFirst();
        logSwept(hole, m_Core->sweep(hole));
        tellStale();
        if (!m_Sweep.isEmpty())
            QMetaObject::invokeMethod(this, [this]() { sweepNext(); }, Qt::QueuedConnection);
        else
            sweepOver();
    }

    /// Nothing an earlier run left is to be looked at any more: the look at
    /// TCP 443 that waited for that is made, the latest one only.
    void sweepOver()
    {
        mw::tcp443::Situation now;
        bool ask = false;
        if (m_Waiting443.take(now, ask)) look443(now, ask);
    }

    void claim(quint64 token, const RouterPortCore::Request& request)
    {
        RouterPortCore::Result result;
        // Queued before the process began to quit, run after: nothing new.
        if (m_Core && !closing()) {
            // Towards the address this machine has now, should it have moved
            followAddress(false);
            if (m_Core->addressMoved())
                Logger::warning(QStringLiteral("[UPNP] This machine's address on the router's LAN "
                                               "changed and the router was not found again from "
                                               "the new one: no hole is asked for until it is"));
            result = m_Core->claim(request);
            tellStale();
        }
        QMetaObject::invokeMethod(
            m_Owner, [o = m_Owner, token, result]() { o->onClaimed(token, result); },
            Qt::QueuedConnection);
    }

    /// A renumbering of this machine under the running server is followed
    /// (RouterPortCore::followAddress()); the holes it could not move are
    /// told to the main thread as lost.
    void followAddress(bool again)
    {
        const QList<RouterPortCore::Lost> lost = m_Core->followAddress(again);
        if (!lost.isEmpty())
            QMetaObject::invokeMethod(
                m_Owner, [o = m_Owner, lost]() { o->onRenewed(lost); }, Qt::QueuedConnection);
    }

    /// The router is looked for again from the address this machine has now.
    /// The client of before is kept until a new one answers.
    bool rediscover()
    {
        Logger::info(QStringLiteral("[UPNP] This machine's address on the router's LAN is not the "
                                    "one the router was found from: looking for it again"));
        auto upnp = std::make_unique<UPNPClient>();
        if (!upnp->discover(2000)) {
            Logger::warning(QStringLiteral("[UPNP] This machine's address on the router's LAN "
                                           "changed, and the router does not answer from the new "
                                           "one: no hole is renewed until it does"));
            return false;
        }
        const QString lan = QString::fromStdString(upnp->lanAddress());
        m_Gateway->setClient(upnp.get());
        m_Upnp = std::move(upnp);
        QMetaObject::invokeMethod(
            m_Owner, [o = m_Owner, lan]() { o->onLanMoved(lan); }, Qt::QueuedConnection);
        return true;
    }

    /// Whether the router keeps an entry this installation wrote under an
    /// address this machine had before (RouterPortCore::formerStays()): told
    /// to the main thread when it changes, for the admin page, and said once
    /// per start, without an address.
    void tellStale()
    {
        if (!m_Core) return;
        const bool stays = m_Core->formerStays();
        if (stays && !m_StaleSaid) {
            m_StaleSaid = true;
            Logger::warning(QStringLiteral("[UPNP] The router keeps an entry this installation "
                                           "wrote under an address this machine no longer has, "
                                           "and will not remove it: it has to be removed on the "
                                           "router itself"));
        }
        if (stays == m_StaleTold) return;
        m_StaleTold = stays;
        QMetaObject::invokeMethod(
            m_Owner, [o = m_Owner, stays]() { o->onStale(stays); }, Qt::QueuedConnection);
    }

    void renew()
    {
        if (!m_Core || closing()) return;
        followAddress(true);
        const QList<RouterPortCore::Lost> lost = m_Core->renew();
        tellStale();
        if (m_Core->renewFailures() == 2 && m_Core->leaseSec() == 0)
            Logger::warning(QStringLiteral("[UPNP] Renewal failed twice — switching to permanent "
                                           "mappings"));
        if (!lost.isEmpty())
            QMetaObject::invokeMethod(
                m_Owner, [o = m_Owner, lost]() { o->onRenewed(lost); }, Qt::QueuedConnection);
        // TCP 443 after the holes it stands on, and with what the main thread
        // knows of them once it has heard of those that were lost
        if (m_Guard443)
            QMetaObject::invokeMethod(
                m_Owner, [o = m_Owner]() { o->consider443(); }, Qt::QueuedConnection);
    }

    /// TCP 443 on the router (Tcp443Guard), looked at again: when the holes
    /// are renewed, when the streams' shared block port gets its hole or
    /// loses it, when a switch changes. `ask`: the router may be asked;
    /// without (UPnP or Internet Access went off), an entry that is held is
    /// taken back and nothing else is done.
    void tcp443(mw::tcp443::Situation now, bool ask)
    {
        if (!m_Guard443 || !m_Upnp || !m_Core || closing()) return;
        // What an earlier run left on the router is looked at first, a line
        // at a time: an entry it left on 443 is that sweep's to take back,
        // and nothing is asked for there before it has. Until then this look
        // waits, in the place of any that waited before it (sweepOver()).
        if (!m_Sweep.isEmpty()) {
            m_Waiting443.put(now, ask);
            return;
        }
        look443(now, ask);
    }

    void look443(mw::tcp443::Situation now, bool ask)
    {
        if (!m_Guard443 || !m_Upnp || !m_Core || closing()) return;
        // What is due is the keeper's to decide (Tcp443Guard.h): renewed,
        // taken off, asked for, or left alone for now. A run it begins does
        // not end here: its dials are made elsewhere (dialled443()).
        now.leaseSec = m_Core->leaseSec();
        m_Last443 = now;
        // This machine's address moved and the router was not found again
        // from the new one: every write would name the address it had, which
        // may be another machine's by now. Until it is found, 443 is as with
        // a switch off: an entry held is taken off, nothing is asked for.
        if (m_Core->addressMoved()) ask = false;
        said443(m_Guard443->look(now, ask, monotonicMs()));
    }

    /// What a dial of the run under way found, posted here by the dialler:
    /// the run goes on, a step, on this thread.
    void dialled443(uint32_t run, bool result)
    {
        // Quitting: the run was given up with the release, its entry with it.
        if (!m_Guard443 || closing()) return;
        // The address moved since the run began (look443()): the run is given
        // up before its next step writes anything, and this answer is then
        // dropped as one of a run given up
        if (m_Core && m_Core->addressMoved())
            said443(m_Guard443->look(m_Last443, false, monotonicMs()));
        said443(m_Guard443->dialled(run, result, monotonicMs()));
    }

    /// What the keeper had to say goes to the log, and where 443 leads now
    /// to the main thread.
    void said443(const QList<mw::tcp443::Keeper::Line>& lines)
    {
        for (const mw::tcp443::Keeper::Line& line : lines) {
            if (line.warning)
                Logger::warning(QStringLiteral("[UPNP] ") + line.text);
            else
                Logger::info(QStringLiteral("[UPNP] ") + line.text);
        }
        const quint16 leadsTo = m_Guard443->leadsTo();
        // An entry of this installation's the router will not remove, at
        // this address or an earlier one: the admin page says so
        const bool refused = m_Guard443->removalRefused();
        // The last look made, and whether the guard is still at it: a run
        // under way, or a look that waits for the sweep
        const uint32_t look = m_Last443.look;
        const bool busy = m_Guard443->running() || m_Waiting443.waits();
        QMetaObject::invokeMethod(
            m_Owner,
            [o = m_Owner, leadsTo, refused, look, busy]() {
                o->onTcp443(leadsTo, refused, look, busy);
            },
            Qt::QueuedConnection);
    }

    void renew(uint16_t externalPort)
    {
        if (!m_Core || closing()) return;
        followAddress(false);
        const QList<RouterPortCore::Lost> lost = m_Core->renew(externalPort);
        tellStale();
        if (lost.isEmpty()) return;
        QMetaObject::invokeMethod(
            m_Owner, [o = m_Owner, lost]() { o->onRenewed(lost); }, Qt::QueuedConnection);
    }

    void release(const RouterPortCore::Claim& claim)
    {
        if (m_Core) m_Core->release(claim);
    }

    void releaseAll()
    {
        // TCP 443 before the port it leads to: held, or just written by a
        // run that waits for its last dial, which is given up. One that will
        // not go stays in the record, the next start takes it back, and that
        // is said. The dial under way is cancelled here and its thread ended
        // when this object goes.
        if (m_Guard443) {
            for (const mw::tcp443::Keeper::Line& line : m_Guard443->release()) {
                if (line.warning)
                    Logger::warning(QStringLiteral("[UPNP] ") + line.text);
                else
                    Logger::info(QStringLiteral("[UPNP] ") + line.text);
            }
        }
        if (m_Core) m_Core->releaseAll();
    }

    /// The process is quitting (RouterPortAllocator::releaseBeforeExit()).
    ///
    /// The main thread waits for this only until its budget is spent, then
    /// goes on tearing down while a call to the router may still run here.
    /// That is safe because nothing this thread touches belongs to the main
    /// thread: the client, the core, the record and what TCP 443 is checked
    /// with are this object's, the log is the process's, and m_Owner is only
    /// ever posted to (queued), and outlives this thread: its destructor
    /// ends the thread first. It must stay so: no direct connection from
    /// here to an object of the main thread, and no read of the settings.
    /// The main thread may wait for this from inside a window procedure
    /// (the end of the Windows session, common/SessionEnd.h), where it runs
    /// nothing else: anything this needed from it would only come after the
    /// budget, or never.
    void releaseBeforeExit(QDeadlineTimer deadline)
    {
        if (m_Renew) m_Renew->stop();
        sweepCutShort();
        mw::tcp443::Situation dropped;
        bool droppedAsk = false;
        m_Waiting443.take(dropped, droppedAsk);
        // TCP 443 before the port it leads to, as in releaseAll().
        if (m_Guard443) {
            for (const mw::tcp443::Keeper::Line& line : m_Guard443->release()) {
                if (line.warning)
                    Logger::warning(QStringLiteral("[UPNP] ") + line.text);
                else
                    Logger::info(QStringLiteral("[UPNP] ") + line.text);
            }
        }
        if (!m_Core) return;
        const RouterPortCore::Released out =
            m_Core->releaseBeforeExit([deadline]() { return deadline.hasExpired(); });
        if (out.released > 0)
            Logger::info(QStringLiteral("[UPNP] Before quitting: %1 hole(s) taken off the router")
                             .arg(out.released));
        if (!out.left.isEmpty()) {
            QMap<QString, int> byKind;
            for (const RouterPortCore::Claim& c : out.left)
                ++byKind[purposeName(c.purpose, c.slot)];
            QStringList kinds;
            for (auto it = byKind.cbegin(); it != byKind.cend(); ++it)
                kinds << QStringLiteral("%1 x%2").arg(it.key()).arg(it.value());
            Logger::warning(QStringLiteral("[UPNP] Before quitting: %1 hole(s) not taken off the "
                                           "router (%2): they stay in the record, and the next "
                                           "start takes them off")
                                .arg(out.left.size())
                                .arg(kinds.join(QStringLiteral(", "))));
        }
    }

private:
    /// The process began to quit: nothing new is asked of the router.
    bool closing() const { return m_Owner->m_Closing.load(); }

    RouterPortAllocator* m_Owner;
    std::unique_ptr<UPNPClient> m_Upnp;
    std::unique_ptr<UpnpGatewayAdapter> m_Gateway;
    /// Null when another process has it: this run then notes nothing.
    std::unique_ptr<mw::routerholes::File> m_Record;
    bool m_RecordTried = false;
    std::unique_ptr<RouterPortCore> m_Core;
    /// The thread the dials of TCP 443 are made on, with the façade's
    /// caller's probe. Before the keeper, which asks it for them.
    std::unique_ptr<mw::tcp443::Dialler> m_Dialler443;
    /// TCP 443 on the router: what decides, and when (Tcp443Guard.h).
    std::unique_ptr<mw::tcp443::Keeper> m_Guard443;
    /// The look at TCP 443 that waits for the sweep to be over: the latest.
    mw::tcp443::Waiting m_Waiting443;
    /// The lines of the record still to be looked at.
    QList<mw::routerholes::Hole> m_Sweep;
    QTimer* m_Renew = nullptr;
    /// What the main thread was last told of RouterPortCore::formerStays().
    bool m_StaleTold = false;
    /// Said once per start.
    bool m_StaleSaid = false;
    /// What TCP 443 was last looked at with (look443()).
    mw::tcp443::Situation m_Last443;
};

// ── The main-thread façade ──────────────────────────────────────────────────

RouterPortAllocator::RouterPortAllocator(AppSettings* settings, QObject* parent)
    : QObject(parent)
    , m_Settings(settings)
{}

RouterPortAllocator::~RouterPortAllocator()
{
    if (!m_Thread) return;
    // The mappings are removed on the way out — the numbers stay in the
    // settings, which is what makes the next start land on the same ones.
    // Already done within its budget when the process quit: what is left
    // is the record's, and only the thread is waited for (a call to the
    // router it may still be in cannot be cut).
    if (!m_Closing.load())
        QMetaObject::invokeMethod(
            m_Worker, [w = m_Worker]() { w->releaseAll(); }, Qt::BlockingQueuedConnection);
    m_Thread->quit();
    m_Thread->wait();
    delete m_Thread;
}

void RouterPortAllocator::releaseBeforeExit(int budgetMs)
{
    if (m_Closing.exchange(true)) return;
    if (!m_Thread || !m_Worker) return;
    const QDeadlineTimer deadline(budgetMs);
    const bool inTime = mw::runWithin(
        m_Worker, [w = m_Worker, deadline]() { w->releaseBeforeExit(deadline); }, budgetMs);
    if (!inTime)
        Logger::warning(QStringLiteral("[UPNP] Before quitting: the router did not answer within "
                                       "%1 ms; what was not taken off stays in the record, and "
                                       "the next start takes it off")
                            .arg(budgetMs));
}

bool RouterPortAllocator::enabled() const
{
    return m_Settings->upnpEnabled() && m_Settings->internetAccessEnabled();
}

void RouterPortAllocator::ensureStarted()
{
    if (m_State != GatewayState::Unknown) return;
    if (!enabled()) return;
    startWorker();
}

void RouterPortAllocator::discover()
{
    if (mw::edition::lanOnly() || m_Closing.load()) return;
    if (m_State == GatewayState::Unknown) {
        startWorker();
        return;
    }
    if (m_State != GatewayState::Missing) return;
    // Asked again: the worker keeps no client after a miss, so start() looks
    // for the router afresh.
    m_State = GatewayState::Discovering;
    Startup startup = startupOf(*m_Settings);
    startup.probe443 = m_Probe443;
    QMetaObject::invokeMethod(
        m_Worker, [w = m_Worker, startup]() { w->start(startup); }, Qt::QueuedConnection);
}

void RouterPortAllocator::startWorker()
{
    m_State = GatewayState::Discovering;
    m_Thread = new QThread(this);
    m_Thread->setObjectName(QStringLiteral("mw-upnp"));
    m_Worker = new Worker(this);
    m_Worker->moveToThread(m_Thread);
    connect(m_Thread, &QThread::finished, m_Worker, &QObject::deleteLater);
    m_Thread->start();

    Startup startup = startupOf(*m_Settings);
    startup.probe443 = m_Probe443;
    QMetaObject::invokeMethod(
        m_Worker, [w = m_Worker, startup]() { w->start(startup); }, Qt::QueuedConnection);
}

void RouterPortAllocator::onDiscovered(bool ok, const QString& publicIp, const QString& lanIp,
                                       const QString& gateway, bool noRouter)
{
    m_NoRouter = !ok && noRouter;
    if (!ok) {
        m_State = GatewayState::Missing;
        if (m_Misses == 0)
            Logger::info(QStringLiteral("[UPNP] No IGD — tunnel connections will rely on their "
                                        "reflexive address, streams on STUN alone; looking "
                                        "again in the background"));
        ++m_Misses;
        scheduleRediscovery();
        emit gatewayMissing();
        return;
    }
    if (m_Misses > 0)
        Logger::info(QStringLiteral("[UPNP] Gateway answered after %1 missed discover%2")
                         .arg(m_Misses)
                         .arg(m_Misses == 1 ? QStringLiteral("y") : QStringLiteral("ies")));
    m_Misses = 0;
    m_State = GatewayState::Ready;
    m_PublicIp = publicIp;
    m_LanIp = lanIp;
    m_GatewayAddress = gateway;
    Logger::info(QStringLiteral("[UPNP] Gateway found, public %1, this host %2")
                     .arg(publicIp.isEmpty() ? QStringLiteral("(unknown)") : publicIp, lanIp));
    if (!publicIp.isEmpty() && !mw::tcp443::publicIpv4(publicIp))
        Logger::info(QStringLiteral(
            "[UPNP] The router's outside address is not a public one (a second NAT is in "
            "front of it): its holes are kept, and streams announce what STUN sees instead"));
    // The address the remembered ports will have been obtained under, from
    // now on. The worker already took the previous one for the reclaim rule.
    m_Settings->setRouterLanIp(lanIp);
    emit gatewayReady(publicIp);
    // What an earlier run of this installation left on 443 under another
    // address is looked for now; 443 itself is asked for once the streams'
    // shared port has its hole
    consider443();
}

QString RouterPortAllocator::announcedPublicIp() const
{
    return mw::tcp443::publicIpv4(m_PublicIp) ? m_PublicIp : QString();
}

void RouterPortAllocator::consider443()
{
    if (!m_Probe443 || !m_Worker || m_State != GatewayState::Ready || m_Closing.load()) {
        // No look follows the line: what a later look takes off is said by
        // the guard, rather than by nobody
        m_Told443 = false;
        return;
    }
    mw::tcp443::Situation now;
    // The router may be asked while UPnP and Internet Access are on. Off, an
    // entry that is held is taken back, as every hole is, and nothing else.
    const bool ask = enabled();
    // Wanted while every switch it takes is on AND a browser needs it now
    // (need443(), Tcp443Demand). A switch that went off ends the demand: a
    // browser has to ask again once it is back on.
    const bool allowed = tcp443Allowed();
    if (!allowed && m_Demand443.off()) {
        // The one line said of it: the guard says nothing more of an entry
        // it takes off because it is no longer asked for. UPnP or Internet
        // Access off is said by the guard, as for every hole.
        if (ask) {
            Logger::info(QStringLiteral("[UPNP] TCP 443: a setting it needs is off, no longer "
                                        "asked for; taken off if held"));
            m_Told443 = true;
        }
        armGrace443();
    }
    now.wanted = allowed && m_Demand443.wanted();
    // Said once, for the look that follows the line, and only while unwanted
    now.toldOff = m_Told443 && !now.wanted;
    m_Told443 = false;
    now.look = ++m_Look443;
    if (m_PublicAddress) now.publicAddress = m_PublicAddress();
    // Where it would lead: the shared block port, once the router forwards it
    // in TCP. The worker fills in what only it can ask (the router's own
    // address, the lease).
    if (const auto block = heldMuxPort(RouterPortCore::kMuxBlock); block && block->tcp)
        now.blockPort = block->external;
    QMetaObject::invokeMethod(
        m_Worker, [w = m_Worker, now, ask]() { w->tcp443(now, ask); }, Qt::QueuedConnection);
}

void RouterPortAllocator::onLanMoved(const QString& lanIp)
{
    if (lanIp == m_LanIp) return;
    m_LanIp = lanIp;
    Logger::info(QStringLiteral("[UPNP] The router now sees this host at %1").arg(lanIp));
    // The address the remembered ports are obtained under, from now on
    m_Settings->setRouterLanIp(lanIp);
}

void RouterPortAllocator::onStale(bool refused)
{
    m_StaleRefused = refused;
}

void RouterPortAllocator::onTcp443(quint16 leadsTo, bool staleRemovalRefused, uint32_t look,
                                   bool busy)
{
    m_Tcp443Refused = staleRemovalRefused;
    // What the guard made of the ask, once it has looked since and is done:
    // held, or not (not asked again for a while, and what a run may have
    // left is taken off by the look that follows)
    if (!busy && look >= m_Opening443 && m_Demand443.settled(leadsTo != 0, monotonicMs())) {
        if (leadsTo == 0)
            Logger::info(QStringLiteral("[UPNP] TCP 443: not held, not asked for again for %1 s")
                             .arg(mw::tcp443::Demand::kRetryMs / 1000));
        m_Told443 = true;
        consider443();
    }
    armGrace443();
    if (leadsTo == m_Tcp443Port) return;
    m_Tcp443Port = leadsTo;
    emit tcp443Changed(leadsTo);
}

void RouterPortAllocator::scheduleRediscovery()
{
    if (!m_Rediscover) {
        m_Rediscover = new QTimer(this);
        m_Rediscover->setSingleShot(true);
        connect(m_Rediscover, &QTimer::timeout, this, [this]() {
            if (m_State != GatewayState::Missing) return;
            // Turned off since: the router is not to be touched, but the
            // switch may come back on, so keep the next look booked.
            if (!m_Settings->upnpEnabled()) {
                scheduleRediscovery();
                return;
            }
            discover();
        });
    }
    // 30 s, 1, 2, 4, 8 min, then every 10. A claim arriving while one runs
    // queues behind it on the worker, as behind the first discovery.
    const int shift = qMin(m_Misses - 1, 5);
    m_Rediscover->start(qMin(mw::routerports::kRediscoverFirstMs << qMax(shift, 0),
                             mw::routerports::kRediscoverMaxMs));
}

quint64 RouterPortAllocator::submit(RouterPortCore::Request request, QObject* context,
                                    Callback callback)
{
    const quint64 token = m_NextToken++;
    m_Pending.insert(token, Pending{context, std::move(callback), request.purpose, request.slot});
    QMetaObject::invokeMethod(
        m_Worker, [w = m_Worker, token, request]() { w->claim(token, request); },
        Qt::QueuedConnection);
    return token;
}

void RouterPortAllocator::answerLater(Purpose purpose, int slot, QObject* context,
                                      Callback callback, const Claim& claim, const QString& why)
{
    // Queued even when the answer is known now: every caller is written for a
    // callback that arrives after it returns, and one that fired inside the
    // call would run into state the caller has not finished setting up.
    const quint64 token = m_NextToken++;
    m_Pending.insert(token, Pending{context, std::move(callback), purpose, slot});
    QMetaObject::invokeMethod(
        this, [this, token, claim, why]() { deliver(token, claim, why); }, Qt::QueuedConnection);
}

QString RouterPortAllocator::refusal()
{
    if (m_Closing.load()) return QStringLiteral("quitting");
    if (!enabled()) return QStringLiteral("UPnP is off");
    ensureStarted();
    if (m_State == GatewayState::Missing) return QStringLiteral("no IGD");
    // The owner's list of the ports the router may forward was refused: no
    // hole is asked for until it is mended. What this host wrote before is
    // still taken off (the start's sweep, a release).
    if (mw::routerports::allowedPorts().state == mw::routerports::AllowedPorts::State::Invalid)
        return QStringLiteral("router_ports_allowed is refused");
    return {};
}

void RouterPortAllocator::deliver(quint64 token, const Claim& claim, const QString& why)
{
    const auto it = m_Pending.find(token);
    if (it == m_Pending.end()) return;
    const Pending pending = it.value();
    m_Pending.erase(it);
    // Only while whoever asked is still around: a browser that left, a stream
    // that was cancelled. The hole itself is kept either way — it is held for
    // this host, not for that one caller.
    if (pending.context && pending.callback) pending.callback(claim, why);
}

void RouterPortAllocator::claimTunnelPort(QObject* context, Callback callback)
{
    // A DEV identity walks its own block only (RouterPortPools.h), and forgets
    // what it remembers from before it had one. With the owner's list
    // (router_ports_allowed), what is not of it is forgotten the same way.
    const bool dev = mw::portidentity::devPorts();
    QList<uint16_t> remembered;
    for (const quint16 p : m_Settings->rememberedTunnelPorts()) {
        if (RouterPortCore::tunnelPortAsked(dev, p))
            remembered.append(p);
        else
            m_Settings->forgetTunnelPort(p);
    }
    RouterPortCore::Request request = RouterPortCore::tunnelRequest(dev, remembered);

    const QString why = refusal();
    if (!why.isEmpty()) {
        answerLater(Purpose::Tunnel, -1, context, std::move(callback), {}, why);
        return;
    }
    submit(std::move(request), context, std::move(callback));
}

void RouterPortAllocator::claimMediaPort(int slot, uint16_t internalPort, QObject* context,
                                         Callback callback)
{
    // The switches first, even for a hole already held: turning UPnP off must
    // stop the very next stream from advertising a public address. The hole
    // itself stays mapped and renewed until exit, which is harmless.
    const QString why = refusal();
    if (!why.isEmpty()) {
        answerLater(Purpose::Media, slot, context, std::move(callback), {}, why);
        return;
    }

    // A port the mux is bound to is the mux's: a hole made for this slot
    // would lead to it.
    const bool muxHoldsPort = m_MuxHolds && m_MuxHolds(internalPort);

    // Held from an earlier stream on this slot: no round trip, no wait. The
    // entry is written again behind the answer: the router may have lost it
    // meanwhile (rebooted, or a lease run out while this machine slept).
    const auto held = heldMediaPort(slot);
    if (held && !muxHoldsPort && held->internal == internalPort) {
        answerLater(Purpose::Media, slot, context, std::move(callback), *held, {});
        recheck(held->external);
        return;
    }
    // Held, but to a port the mux has come to since, or to another port than
    // the one this stream binds: it leads nowhere this stream listens.
    if (held) releaseMediaPort(slot);

    // Up to 0.3.0 the slot's own number was 48010 + slot, and that is what a
    // host upgraded from it remembers: asking for it again would keep the old
    // number on the router, pointed at the new block. Asked for from scratch.
    quint16 remembered = m_Settings->rememberedMediaPort(slot);
    if (remembered >= 48010 && remembered <= 48033) {
        m_Settings->forgetMediaPort(slot);
        remembered = 0;
    }
    RouterPortCore::Request request =
        RouterPortCore::mediaRequest(static_cast<bool>(m_MuxHolds), mw::portidentity::devPorts(),
                                     slot, internalPort, remembered, muxHoldsPort);
    if (!request.hasCandidate()) {
        answerLater(Purpose::Media, slot, context, std::move(callback), {},
                    QStringLiteral("its port is one every stream shares"));
        return;
    }
    submit(std::move(request), context, std::move(callback));
}

void RouterPortAllocator::claimMuxPort(int which, uint16_t current,
                                       std::function<RouterPortCore::Hold(uint16_t)> hold,
                                       std::function<void(uint16_t)> drop, QObject* context,
                                       Callback callback)
{
    // The switches first, as for a media port.
    const QString why = refusal();
    if (!why.isEmpty()) {
        answerLater(Purpose::Mux, which, context, std::move(callback), {}, why);
        return;
    }
    if (const auto held = heldMuxPort(which)) {
        answerLater(Purpose::Mux, which, context, std::move(callback), *held, {});
        recheck(held->external);
        return;
    }

    // The port the mux serves now, then the one the router gave last time. A
    // remembered port this kind of instance may not hold is forgotten: a
    // --dev that was the installed host's settings once.
    const bool dev = mw::portidentity::devPorts();
    QList<uint16_t> first;
    if (current != 0) first.append(current);
    if (const quint16 remembered = m_Settings->rememberedMuxPort(which)) {
        if (!RouterPortCore::muxPortAsked(dev, which, remembered))
            m_Settings->forgetMuxPort(which);
        else if (!first.contains(remembered))
            first.append(remembered);
    }
    RouterPortCore::Request request = RouterPortCore::muxRequest(dev, which, first);
    if (!request.hasCandidate()) {
        answerLater(Purpose::Mux, which, context, std::move(callback), {},
                    QStringLiteral("this kind of instance has no such port"));
        return;
    }
    request.hold = std::move(hold);
    request.drop = std::move(drop);
    // Where no stream listens in TCP there is no TCP hole: it would lead to
    // whichever program binds the number next
    request.tcp = request.tcp && m_Settings->iceTcpPassive();
    submit(std::move(request), context, std::move(callback));
}

void RouterPortAllocator::renewNow()
{
    if (m_State != GatewayState::Ready || !enabled() || m_Closing.load()) return;
    Logger::info(QStringLiteral("[UPNP] Renewing every held hole now"));
    QMetaObject::invokeMethod(m_Worker, [w = m_Worker]() { w->renew(); }, Qt::QueuedConnection);
}

void RouterPortAllocator::recheck(uint16_t externalPort)
{
    if (m_State != GatewayState::Ready || !enabled() || m_Closing.load()) return;
    QMetaObject::invokeMethod(
        m_Worker, [w = m_Worker, externalPort]() { w->renew(externalPort); }, Qt::QueuedConnection);
}

void RouterPortAllocator::releaseMediaPort(int slot)
{
    const auto held = heldMediaPort(slot);
    if (!held) return;
    const Claim claim = *held;
    m_Held.removeAll(claim);
    QMetaObject::invokeMethod(
        m_Worker, [w = m_Worker, claim]() { w->release(claim); }, Qt::QueuedConnection);
    Logger::info(QStringLiteral("[UPNP] %1: released %2")
                     .arg(purposeName(Purpose::Media, slot))
                     .arg(claim.external));
}

void RouterPortAllocator::onClaimed(quint64 token, const RouterPortCore::Result& result)
{
    const auto it = m_Pending.find(token);
    const Purpose purpose = it == m_Pending.end() ? Purpose::Tunnel : it->purpose;
    const int slot = it == m_Pending.end() ? -1 : it->slot;
    const QString name = purposeName(purpose, slot);

    // Discovery failed after this claim was queued behind it: the worker had no
    // router to walk. Not a pool exhausted by neighbours, and not worth a
    // warning — the missing gateway was already logged once.
    if (m_State == GatewayState::Missing) {
        deliver(token, {}, QStringLiteral("no IGD"));
        return;
    }

    // A remembered port that was passed over is a port this host no longer
    // has a claim on: forgotten, so the next start does not knock there first.
    QStringList skipped;
    for (const RouterPortCore::Skipped& s : result.skipped) {
        skipped << skipLine(s);
        if (s.reason == RouterPortCore::SkipReason::LocalBusy) continue;
        switch (purpose) {
        case Purpose::Tunnel: m_Settings->forgetTunnelPort(s.port); break;
        case Purpose::Media:
            if (m_Settings->rememberedMediaPort(slot) == s.port) m_Settings->forgetMediaPort(slot);
            break;
        case Purpose::Mux:
            if (m_Settings->rememberedMuxPort(slot) == s.port) m_Settings->forgetMuxPort(slot);
            break;
        }
    }

    if (!result.ok) {
        Logger::warning(QStringLiteral("[UPNP] %1: nothing left — every candidate is held by a "
                                       "neighbour or refused (%2)")
                            .arg(name, skipped.join(QStringLiteral(", "))));
        deliver(token, {}, QStringLiteral("no router port left"));
        return;
    }

    const Claim& claim = result.claim;
    m_Held.append(claim);
    switch (purpose) {
    case Purpose::Tunnel: m_Settings->rememberTunnelPort(claim.external); break;
    case Purpose::Media: m_Settings->rememberMediaPort(slot, claim.external); break;
    case Purpose::Mux: m_Settings->rememberMuxPort(slot, claim.external); break;
    }

    QString line = QStringLiteral("[UPNP] %1: claimed %2").arg(name).arg(claim.external);
    if (claim.internal != claim.external) line += QStringLiteral(" -> %1").arg(claim.internal);
    line += claim.tcp ? QStringLiteral(" (UDP+TCP") : QStringLiteral(" (UDP only");
    line += QStringLiteral(", public %1)").arg(m_PublicIp);
    if (!result.reclaimedFrom.isEmpty())
        line += QStringLiteral(", taken back from this host's old address %1")
                    .arg(result.reclaimedFrom);
    if (!skipped.isEmpty())
        line += QStringLiteral(", after skipping %1").arg(skipped.join(QStringLiteral(", ")));
    Logger::info(line);

    deliver(token, claim, {});
    // The port TCP 443 would lead to has its hole
    if (purpose == Purpose::Mux && slot == RouterPortCore::kMuxBlock) consider443();
}

void RouterPortAllocator::onRenewed(const QList<RouterPortCore::Lost>& lost)
{
    for (const RouterPortCore::Lost& l : lost) {
        // Another edition here: its address is this machine's, and says nothing
        const QString towards =
            l.here ? QStringLiteral("another installation's entry on this machine") : l.owner;
        Logger::warning(QStringLiteral("[UPNP] %1: port %2 now forwards to %3 — dropped and "
                                       "forgotten, this machine will stop offering it")
                            .arg(purposeName(l.claim.purpose, l.claim.slot))
                            .arg(l.claim.external)
                            .arg(towards));
        m_Held.removeAll(l.claim);
        switch (l.claim.purpose) {
        case Purpose::Tunnel: m_Settings->forgetTunnelPort(l.claim.external); break;
        case Purpose::Media: m_Settings->forgetMediaPort(l.claim.slot); break;
        case Purpose::Mux:
            if (m_Settings->rememberedMuxPort(l.claim.slot) == l.claim.external)
                m_Settings->forgetMuxPort(l.claim.slot);
            break;
        }
        emit portLost(static_cast<int>(l.claim.purpose), l.claim.slot, l.claim.external, towards);
    }
    // One of them may be the port TCP 443 leads to: an entry that leads to a
    // port the router no longer forwards here is taken off at once
    consider443();
}

void RouterPortAllocator::releaseTunnelPort(quint16 externalPort)
{
    for (const Claim& held : std::as_const(m_Held)) {
        if (held.purpose != Purpose::Tunnel || held.external != externalPort) continue;
        const Claim claim = held;
        m_Held.removeAll(claim);
        QMetaObject::invokeMethod(
            m_Worker, [w = m_Worker, claim]() { w->release(claim); }, Qt::QueuedConnection);
        Logger::info(QStringLiteral("[UPNP] %1: released %2")
                         .arg(purposeName(Purpose::Tunnel, -1))
                         .arg(claim.external));
        return;
    }
}

void RouterPortAllocator::releaseMuxPort(int which)
{
    const auto held = heldMuxPort(which);
    if (!held) return;
    const Claim claim = *held;
    m_Held.removeAll(claim);
    // TCP 443 before the port it leads to: asked on the same thread, ahead of
    // the release, with that port's hole already counted as gone
    consider443();
    QMetaObject::invokeMethod(
        m_Worker, [w = m_Worker, claim]() { w->release(claim); }, Qt::QueuedConnection);
    Logger::info(QStringLiteral("[UPNP] %1: released %2")
                     .arg(purposeName(Purpose::Mux, which))
                     .arg(claim.external));
}

bool RouterPortAllocator::tcp443Allowed() const
{
    // The shared ports as they run (setStreamMux), not as the file now asks:
    // the box of the shared ports takes effect at the next start, router
    // included; the key of 443 at once.
    // With the owner's list of the ports the router may forward
    // (router_ports_allowed), valid or not, 443 is never one of them.
    mw::tcp443::Switches s;
    s.guard = m_Probe443 != nullptr;
    s.router = enabled();
    s.devPorts = mw::portidentity::devPorts();
    s.sharedPorts = static_cast<bool>(m_MuxHolds);
    s.tcpPassive = m_Settings->iceTcpPassive();
    s.tcp443 = m_Settings->iceTcp443();
    s.portList = mw::routerports::allowedPorts().defined();
    return mw::tcp443::allowedBy(s);
}

void RouterPortAllocator::need443(mw::tcp443::Asker who)
{
    if (m_Closing.load()) return;
    QList<mw::tcp443::Demand::Line> lines;
    const bool asked = m_Demand443.ask(who, tcp443Allowed(), monotonicMs(), &lines);
    for (const mw::tcp443::Demand::Line& line : std::as_const(lines))
        Logger::warning(QStringLiteral("[UPNP] ") + line.text);
    if (!asked) return;
    Logger::info(QStringLiteral("[UPNP] TCP 443: a browser needs it (%1), asked for")
                     .arg(who == mw::tcp443::Asker::Rendezvous ? QStringLiteral("tunnel")
                                                               : QStringLiteral("stream")));
    // What the worker says of the looks sent before this one is not about it
    m_Opening443 = m_Look443 + 1;
    // Bounded: an ask the guard says nothing of is given up (Demand::tick)
    armGrace443();
    consider443();
}

void RouterPortAllocator::peer443(bool arrived)
{
    const uint64_t now = monotonicMs();
    if (arrived)
        m_Demand443.arrived(now);
    else
        m_Demand443.left(now);
    armGrace443();
}

void RouterPortAllocator::armGrace443()
{
    const uint64_t due = m_Demand443.dueAtMs();
    if (due == 0) {
        if (m_Grace443) m_Grace443->stop();
        return;
    }
    if (!m_Grace443) {
        m_Grace443 = new QTimer(this);
        m_Grace443->setSingleShot(true);
        connect(m_Grace443, &QTimer::timeout, this, [this]() {
            const bool opening = m_Demand443.state() == mw::tcp443::Demand::State::Opening;
            if (m_Demand443.tick(monotonicMs())) {
                if (opening)
                    Logger::info(QStringLiteral("[UPNP] TCP 443: nothing came of the ask within "
                                                "%1 min, given up; not asked for again for %2 s")
                                     .arg(mw::tcp443::Demand::kOpeningMaxMs / 60000)
                                     .arg(mw::tcp443::Demand::kRetryMs / 1000));
                else
                    Logger::info(QStringLiteral("[UPNP] TCP 443: no browser on it for %1 min, "
                                                "taken off")
                                     .arg(mw::tcp443::Demand::kGraceMs / 60000));
                m_Told443 = true;
                consider443();
            }
            armGrace443();
        });
    }
    const uint64_t now = monotonicMs();
    m_Grace443->start(static_cast<int>(due > now ? due - now : 0));
}

void RouterPortAllocator::switchChanged()
{
    // TCP 443 first: off, it is taken back before the port it leads to is
    if (!enabled()) consider443();
    if (enabled())
        emit switchedOn();
    else
        emit switchedOff();
    // On: asked for once the shared block port has its hole again (onClaimed)
}

QList<RouterPortAllocator::Claim> RouterPortAllocator::heldTunnelPorts() const
{
    QList<Claim> out;
    for (const Claim& c : m_Held)
        if (c.purpose == Purpose::Tunnel) out.append(c);
    return out;
}

std::optional<RouterPortAllocator::Claim> RouterPortAllocator::heldMediaPort(int slot) const
{
    for (const Claim& c : m_Held)
        if (c.purpose == Purpose::Media && c.slot == slot) return c;
    return std::nullopt;
}

std::optional<RouterPortAllocator::Claim> RouterPortAllocator::heldMuxPort(int which) const
{
    for (const Claim& c : m_Held)
        if (c.purpose == Purpose::Mux && c.slot == which) return c;
    return std::nullopt;
}

int RouterPortAllocator::inFlight(Purpose purpose) const
{
    int n = 0;
    for (const Pending& p : m_Pending)
        if (p.purpose == purpose) ++n;
    return n;
}
