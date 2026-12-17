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

// Must be defined before any miniupnpc header to prevent dllimport on Windows.
// May already be set on the command line (CMake), so guard against redefinition.
#ifndef MINIUPNP_STATICLIB
#define MINIUPNP_STATICLIB
#endif

#include "UPNPClient.h"

#ifdef MW_HAVE_MINIUPNPC
#include <miniupnpc/miniupnpc.h>
#include <miniupnpc/upnpcommands.h>
#include <miniupnpc/upnperrors.h>

#include <miniupnpc/upnpreplyparse.h>
#endif

#include <QDeadlineTimer>
#include <QDebug>
#include <QFile>
#include <QHostInfo>
#include <QRegularExpression>
#include <QSet>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QUrl>

#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

#ifdef Q_OS_WIN
#include <winsock2.h>
#include <iphlpapi.h>
#include <ws2tcpip.h>
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#else
#include <ifaddrs.h>
#include <net/if.h> // IFF_LOOPBACK (not transitively included on Linux)
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#endif

UPNPClient::UPNPClient(QObject* parent)
    : QObject(parent)
{
    qInfo() << "[UPNP] Client created";
}

UPNPClient::~UPNPClient()
{
    qInfo() << "[UPNP] Destructor";
    cleanup();
}

#ifdef MW_HAVE_MINIUPNPC
namespace {

// UPNP_GetValidIGD fetches every device's description over a blocking
// connect(). On Windows, SO_RCVTIMEO (the only timeout miniupnpc sets) does not
// bound connect(), so each device that answered the M-SEARCH but drops the TCP
// SYN costs the OS's full ~21 s retry budget: two of them held a user's streams
// 42 s, long enough for Sunshine to forget the launch before the RTSP arrived.
// Knock on every description URL at once and drop the ones that do not answer
// within the budget before miniupnpc goes near them.
UPNPDev* dropUnreachableDevices(UPNPDev* devlist, int budgetMs)
{
    struct Probe
    {
        UPNPDev* dev;
        std::unique_ptr<QTcpSocket> socket;
    };
    std::vector<Probe> probes;
    for (UPNPDev* dev = devlist; dev; dev = dev->pNext) {
        const QUrl url(QString::fromLatin1(dev->descURL));
        auto socket = std::make_unique<QTcpSocket>();
        if (url.isValid() && !url.host().isEmpty())
            socket->connectToHost(url.host(), static_cast<quint16>(url.port(80)));
        probes.push_back({dev, std::move(socket)});
    }

    // The connects run side by side; waiting on each in turn only spends
    // what is left of the one shared budget.
    QDeadlineTimer deadline(budgetMs);
    UPNPDev* kept = nullptr;
    UPNPDev** keptTail = &kept;
    UPNPDev* dropped = nullptr;
    for (Probe& p : probes) {
        const bool up = p.socket->state() == QAbstractSocket::ConnectedState ||
                        (p.socket->state() != QAbstractSocket::UnconnectedState &&
                         p.socket->waitForConnected(static_cast<int>(deadline.remainingTime())));
        p.socket->abort();
        p.dev->pNext = nullptr;
        if (up) {
            *keptTail = p.dev;
            keptTail = &p.dev->pNext;
        } else {
            qInfo() << "[UPNP] Skipping" << p.dev->descURL << "— no TCP answer within" << budgetMs
                    << "ms";
            p.dev->pNext = dropped;
            dropped = p.dev;
        }
    }
    freeUPNPDevlist(dropped);
    return kept;
}

} // namespace
#endif

bool UPNPClient::discover(int timeoutMs)
{
#ifndef MW_HAVE_MINIUPNPC
    qWarning() << "[UPNP] miniupnpc not available — UPnP disabled";
    emit error("miniupnpc not compiled in");
    return false;
#else
    m_NoRouter = false;
    if (m_Available) {
        qInfo() << "[UPNP] Already discovered, cleaning up first";
        cleanup();
    }

    qInfo() << "[UPNP] Discovering UPnP devices on LAN (timeout=" << timeoutMs << "ms)";

    struct UPNPDev* devlist = nullptr;
    int discoverError = 0;

    devlist = upnpDiscover(timeoutMs, nullptr, nullptr, 0, 0, 2, &discoverError);
    if (!devlist) {
        // A home whose router has UPnP off, or none: common, and nothing this
        // host can fix. INFO, so it does not read as a fault in the reports.
        qInfo() << "[UPNP] No UPnP devices found, error=" << discoverError
                << "(the router's UPnP is off or absent: no port is forwarded)";
        emit error(
            QString("UPnP discovery failed: no devices found (error=%1)").arg(discoverError));
        m_NoRouter = true;
        return false;
    }

    devlist = dropUnreachableDevices(devlist, 1500);
    if (!devlist) {
        qInfo() << "[UPNP] No UPnP device answers over TCP (no port is forwarded)";
        emit error(QStringLiteral("UPnP discovery failed: no device answers over TCP"));
        m_NoRouter = true;
        return false;
    }

    // Try to find a valid IGD (Internet Gateway Device)
    m_Urls = new UPNPUrls();
    m_Data = new IGDdatas();
    memset(m_LanAddr, 0, sizeof(m_LanAddr));

    char wanAddr[64] = {};
    int igdStatus = UPNP_GetValidIGD(devlist, m_Urls, m_Data, m_LanAddr, sizeof(m_LanAddr), wanAddr,
                                     sizeof(wanAddr));

    // Free the device list — we have extracted what we need
    freeUPNPDevlist(devlist);

    qInfo() << "[UPNP] IGD discovery status:" << igdStatus;

    if (igdStatus < 1) {
        // 0 = no IGD found
        // Negative = error during discovery
        qWarning() << "[UPNP] No valid IGD found, status=" << igdStatus;
        emit error(QString("No valid IGD gateway found (status=%1)").arg(igdStatus));
        cleanup();
        m_NoRouter = true;
        return false;
    }

    // What the statuses mean since miniupnpc API 18 (the submodule is API 21):
    //   UPNP_CONNECTED_IGD    (1) a router that says it is connected, with a
    //                             public WAN address;
    //   UPNP_PRIVATEIP_IGD    (2) a router that says it is connected, but its WAN
    //                             address is a reserved one (CGNAT, or another
    //                             router in front): its mappings are made but the
    //                             internet does not reach them;
    //   UPNP_DISCONNECTED_IGD (3) a router whose WAN connection says it is down,
    //                             which is also what one set as a bridge or put
    //                             behind another router can answer;
    //   UPNP_UNKNOWN_DEVICE   (4) a UPnP device that is not a router at all.
    // 2 is kept: the mappings cost nothing, and checkDoubleNat() tells the user
    // what it means. 3 and 4 have no WAN to map on.
    if (igdStatus == UPNP_CONNECTED_IGD) {
        qInfo() << "[UPNP] Router found, connected, with a public WAN address";
    } else if (igdStatus == UPNP_PRIVATEIP_IGD) {
        qWarning() << "[UPNP] Router found, connected, but its WAN address is a reserved one "
                      "(CGNAT or another router in front): its mappings will not be reachable "
                      "from the internet";
    } else if (igdStatus == UPNP_DISCONNECTED_IGD) {
        qWarning() << "[UPNP] Router found, but it reports its WAN connection down (bridge "
                      "mode or another router in front can answer this): not used, status="
                   << igdStatus;
        cleanup();
        return false;
    } else {
        // A TV, a NAS or a repeater answered; the router did not, its UPnP
        // being off: as common as no device at all, and said the same way.
        qInfo() << "[UPNP] UPnP device found, but it is not a router: not used, status="
                << igdStatus << "(the router's UPnP is off or absent: no port is forwarded)";
        cleanup();
        m_NoRouter = true;
        return false;
    }

    m_Available = true;
    // m_LanAddr is this host's address; the router is the control URL's host.
    m_GatewayAddr = QHostAddress(QUrl(QString::fromLatin1(m_Urls->controlURL)).host());

    qInfo() << "[UPNP] IGD found: LAN addr=" << m_LanAddr << "controlURL=" << m_Urls->controlURL
            << "serviceType=" << m_Data->first.servicetype;
    return true;
#endif
}

std::string UPNPClient::addressTowardsGateway() const
{
    if (!m_Available || m_GatewayAddr.protocol() != QAbstractSocket::IPv4Protocol) return {};
    // Connecting a UDP socket makes the system pick the source address by its
    // routing table, without a packet sent: the address a request to the IGD
    // leaves from, which is the one discover() read (UPNP_GetValidIGD).
    QUdpSocket probe;
    probe.connectToHost(m_GatewayAddr, 1900);
    const QHostAddress local = probe.localAddress();
    probe.close();
    if (local.isNull() || local.protocol() != QAbstractSocket::IPv4Protocol) return {};
    return local.toString().toStdString();
}

// A description as the logs show it. An entry MoonlightWeb wrote ends with a
// tag of its installation (RouterHoles.h): the log says there is one, not
// which, so that no log carries a mark an installation keeps for life.
[[maybe_unused]] static std::string shownDescription(const std::string& desc)
{
    static const std::string product = "MoonlightWeb ";
    if (desc.size() < product.size() + 7 || desc.compare(0, product.size(), product) != 0)
        return desc;
    const size_t tagAt = desc.size() - 6;
    if (desc[tagAt - 1] != ' ') return desc;
    for (size_t i = tagAt; i < desc.size(); ++i) {
        const char c = desc[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return desc;
    }
    return desc.substr(0, tagAt) + "(tag)";
}

UPNPClient::Mapping UPNPClient::portMapping(uint16_t externalPort, const std::string& protocol,
                                            MappingEntry& out)
{
#ifndef MW_HAVE_MINIUPNPC
    Q_UNUSED(externalPort);
    Q_UNUSED(protocol);
    Q_UNUSED(out);
    return Mapping::Unknown;
#else
    if (!m_Available || !m_Urls || !m_Data) {
        return Mapping::Unknown;
    }

    char portStr[8];
    snprintf(portStr, sizeof(portStr), "%u", externalPort);

    char intClient[64] = {};
    char intPort[8] = {};
    char desc[128] = {};
    char enabled[4] = {};
    char leaseDur[16] = {};

    int ret = UPNP_GetSpecificPortMappingEntry(m_Urls->controlURL, m_Data->first.servicetype,
                                               portStr, protocol.c_str(),
                                               nullptr, // remoteHost
                                               intClient, intPort, desc, enabled, leaseDur);

    if (ret != 0) {
        // 714 = NoSuchEntryInArray: not an error, the port is free, and it is
        // the one answer that says so. Anything else says nothing of the port.
        if (ret == 714) return Mapping::None;
        const char* errStr = strupnperror(ret);
        qInfo() << "[UPNP] GetSpecificPortMappingEntry for port" << externalPort << protocol.c_str()
                << ":" << errStr << "(error=" << ret << ")";
        return Mapping::Unknown;
    }

    out.internalClient = std::string(intClient);
    out.internalPort = std::string(intPort);
    out.description = std::string(desc);
    out.leaseDuration = std::string(leaseDur);

    qInfo() << "[UPNP] Existing port mapping found:" << externalPort << protocol.c_str() << "->"
            << intClient << ":" << intPort << "desc='" << shownDescription(out.description).c_str()
            << "' enabled='" << enabled << "' lease='" << leaseDur << "'";

    return Mapping::Found;
#endif
}

bool UPNPClient::addPortMapping(uint16_t externalPort, uint16_t internalPort,
                                uint32_t leaseDurationSec, const std::string& desc,
                                const std::string& protocol)
{
#ifndef MW_HAVE_MINIUPNPC
    Q_UNUSED(externalPort);
    Q_UNUSED(internalPort);
    Q_UNUSED(leaseDurationSec);
    Q_UNUSED(desc);
    qWarning() << "[UPNP] miniupnpc not available — cannot add port mapping";
    return false;
#else
    if (!m_Available || !m_Urls || !m_Data) {
        qWarning() << "[UPNP] Cannot add mapping: IGD not available";
        emit error("Cannot add port mapping: IGD not available");
        return false;
    }

    char portStr[8];
    snprintf(portStr, sizeof(portStr), "%u", externalPort);

    char internalPortStr[8];
    snprintf(internalPortStr, sizeof(internalPortStr), "%u", internalPort);

    // Use m_LanAddr directly (the interface that discovered the IGD).
    // Do NOT use getLocalIP() — it may return a VirtualBox/tunnel adapter
    // on multi-interface machines, causing the router to forward UDP to
    // the wrong host and breaking ICE.
    char intAddr[64] = {};
    snprintf(intAddr, sizeof(intAddr), "%s", m_LanAddr);

    qInfo() << "[UPNP] Adding port mapping:" << externalPort << protocol.c_str() << "->" << intAddr
            << ":" << internalPort << "(lease=" << leaseDurationSec
            << "s, desc=" << shownDescription(desc).c_str() << ")";

    int ret = UPNP_AddPortMapping(m_Urls->controlURL, m_Data->first.servicetype,
                                  portStr,          // external port (string)
                                  internalPortStr,  // internal port (string)
                                  intAddr,          // internal client address
                                  desc.c_str(),     // description
                                  protocol.c_str(), // protocol
                                  nullptr,          // remote host (null = any)
                                  leaseDurationSec > 0 ? std::to_string(leaseDurationSec).c_str()
                                                       : nullptr);

    if (ret != 0) {
        const char* errStr = strupnperror(ret);
        qWarning() << "[UPNP] AddPortMapping failed:" << errStr << "(error=" << ret << ")";
        emit error(QString("AddPortMapping failed (port=%1): %2").arg(externalPort).arg(errStr));
        return false;
    }

    qInfo() << "[UPNP] Port mapping added successfully:" << externalPort << protocol.c_str();
    emit mappingAdded(externalPort);
    return true;
#endif
}

bool UPNPClient::removePortMapping(uint16_t externalPort, const std::string& protocol)
{
#ifndef MW_HAVE_MINIUPNPC
    Q_UNUSED(externalPort);
    Q_UNUSED(protocol);
    return false;
#else
    if (!m_Available || !m_Urls || !m_Data) {
        qWarning() << "[UPNP] Cannot remove mapping: IGD not available";
        return false;
    }

    char portStr[8];
    snprintf(portStr, sizeof(portStr), "%u", externalPort);

    qInfo() << "[UPNP] Removing port mapping:" << externalPort << protocol.c_str();

    int ret = UPNP_DeletePortMapping(m_Urls->controlURL, m_Data->first.servicetype,
                                     portStr,          // external port
                                     protocol.c_str(), // protocol
                                     nullptr);         // remote host (null = any)

    if (ret != 0) {
        const char* errStr = strupnperror(ret);
        // Non-fatal: the mapping may have already expired (lease timeout)
        qInfo() << "[UPNP] RemovePortMapping returned" << ret << ":" << errStr
                << "(may have already expired)";
        return false;
    }

    qInfo() << "[UPNP] Port mapping removed:" << externalPort << protocol.c_str();
    emit mappingRemoved(externalPort);
    return true;
#endif
}

std::string UPNPClient::getExternalIPAddress()
{
#ifndef MW_HAVE_MINIUPNPC
    return {};
#else
    if (!m_Available || !m_Urls || !m_Data) {
        qWarning() << "[UPNP] Cannot get external IP: IGD not available";
        return {};
    }

    char extAddr[64] = {};
    int ret = UPNP_GetExternalIPAddress(m_Urls->controlURL, m_Data->first.servicetype, extAddr);

    if (ret != 0) {
        const char* errStr = strupnperror(ret);
        qWarning() << "[UPNP] GetExternalIPAddress failed:" << errStr << "(error=" << ret << ")";
        return {};
    }

    qInfo() << "[UPNP] External IP address:" << extAddr;
    return std::string(extAddr);
#endif
}

void UPNPClient::cleanup()
{
#ifdef MW_HAVE_MINIUPNPC
    if (m_Urls) {
        FreeUPNPUrls(m_Urls);
        delete m_Urls;
        m_Urls = nullptr;
    }
    delete m_Data;
    m_Data = nullptr;
#endif
    m_Available = false;
    m_GatewayAddr.clear();
    memset(m_LanAddr, 0, sizeof(m_LanAddr));
}

namespace {

// One reachable IPv4 address of this host, with what we know about how routable
// it is. Ranking (see rankCandidates) puts the address other LAN machines can
// actually reach first, instead of whichever adapter the OS happens to list.
struct LanCandidate
{
    QString ip;
    bool isDefaultRoute = false; ///< Source address the kernel picks for the internet
    bool hasGateway = false;     ///< Adapter carries a default gateway
    quint32 metric = 0;          ///< Windows interface metric (lower = preferred)
};

// Loopback and link-local (169.254.x, APIPA) addresses are never usable as an
// access URL for another machine.
bool isUsableIPv4(const QString& ip)
{
    const QHostAddress addr(ip);
    if (addr.isNull() || addr.protocol() != QAbstractSocket::IPv4Protocol) return false;
    if (addr.isLoopback() || addr.isLinkLocal()) return false;
    const quint32 v4 = addr.toIPv4Address();
    return v4 != 0;
}

// Source address the OS would use to reach the internet: connecting a UDP socket
// makes the kernel run its routing table without sending a packet. This is the
// one address guaranteed to sit on the real LAN.
QString defaultRouteAddress()
{
    QUdpSocket probe;
    probe.connectToHost(QHostAddress(QStringLiteral("8.8.8.8")), 53);
    const QHostAddress local = probe.localAddress();
    probe.close();
    return local.isNull() ? QString() : local.toString();
}

QStringList rankCandidates(QList<LanCandidate>& candidates)
{
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const LanCandidate& a, const LanCandidate& b) {
                         if (a.isDefaultRoute != b.isDefaultRoute) return a.isDefaultRoute;
                         if (a.hasGateway != b.hasGateway) return a.hasGateway;
                         return a.metric < b.metric;
                     });

    QStringList result;
    for (const LanCandidate& c : candidates)
        if (!result.contains(c.ip)) result.append(c.ip);
    return result;
}

} // namespace

QStringList UPNPClient::getLocalIPs()
{
    QList<LanCandidate> candidates;
    const QString defaultRoute = defaultRouteAddress();

#ifdef Q_OS_WIN
    // GAA_FLAG_INCLUDE_GATEWAYS fills FirstGatewayAddress: a gateway is what
    // tells a real NIC apart from a host-only virtual switch (Hyper-V "Default
    // Switch" 192.168.32.1, VirtualBox 192.168.56.1), which is reachable from
    // its VMs but from no other machine on the LAN.
    const DWORD flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER |
                        GAA_FLAG_INCLUDE_GATEWAYS;

    DWORD buflen = 0;
    GetAdaptersAddresses(AF_INET, flags, nullptr, nullptr, &buflen);
    if (buflen == 0) return {};

    std::vector<unsigned char> bufVec(buflen);
    PIP_ADAPTER_ADDRESSES addresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(bufVec.data());
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &buflen) != ERROR_SUCCESS)
        return {};

    for (PIP_ADAPTER_ADDRESSES aa = addresses; aa; aa = aa->Next) {
        if (aa->IfType == IF_TYPE_SOFTWARE_LOOPBACK || aa->IfType == IF_TYPE_TUNNEL) continue;
        if (aa->OperStatus != IfOperStatusUp) continue;

        const bool hasGateway = aa->FirstGatewayAddress != nullptr;

        for (PIP_ADAPTER_UNICAST_ADDRESS ua = aa->FirstUnicastAddress; ua; ua = ua->Next) {
            if (ua->Address.lpSockaddr->sa_family != AF_INET) continue;

            char ipBuf[INET_ADDRSTRLEN] = {};
            sockaddr_in* sa = reinterpret_cast<sockaddr_in*>(ua->Address.lpSockaddr);
            if (!inet_ntop(AF_INET, &sa->sin_addr, ipBuf, sizeof(ipBuf))) continue;

            LanCandidate c;
            c.ip = QString::fromLatin1(ipBuf);
            if (!isUsableIPv4(c.ip)) continue;
            c.isDefaultRoute = (c.ip == defaultRoute);
            c.hasGateway = hasGateway;
            c.metric = static_cast<quint32>(aa->Ipv4Metric);
            candidates.append(c);
        }
    }
#else
    // Linux: /proc/net/route lists a 0.0.0.0 destination for every interface
    // carrying a default route. Elsewhere (macOS/BSD) only the UDP probe tells
    // us which interface is routable, so gateway-less docker/bridge adapters
    // simply rank after it instead of being demoted explicitly.
    QSet<QString> gatewayIfaces;
    QFile routes(QStringLiteral("/proc/net/route"));
    if (routes.open(QIODevice::ReadOnly | QIODevice::Text)) {
        while (!routes.atEnd()) {
            const QStringList fields = QString::fromLatin1(routes.readLine())
                                           .split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
            // iface | destination | gateway | ... — destination 00000000 = default route
            if (fields.size() >= 3 && fields[1] == QLatin1String("00000000"))
                gatewayIfaces.insert(fields[0]);
        }
    }

    struct ifaddrs* ifaddr = nullptr;
    if (getifaddrs(&ifaddr) == -1) return {};

    for (struct ifaddrs* ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (ifa->ifa_flags & IFF_LOOPBACK) continue;
        if (!(ifa->ifa_flags & IFF_UP) || !(ifa->ifa_flags & IFF_RUNNING)) continue;

        char ipBuf[INET_ADDRSTRLEN] = {};
        struct sockaddr_in* sa = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr);
        if (!inet_ntop(AF_INET, &sa->sin_addr, ipBuf, sizeof(ipBuf))) continue;

        LanCandidate c;
        c.ip = QString::fromLatin1(ipBuf);
        if (!isUsableIPv4(c.ip)) continue;
        c.isDefaultRoute = (c.ip == defaultRoute);
        c.hasGateway = gatewayIfaces.contains(QString::fromLatin1(ifa->ifa_name));
        candidates.append(c);
    }

    freeifaddrs(ifaddr);
#endif

    return rankCandidates(candidates);
}

bool UPNPClient::getLocalIP(char* buf, size_t bufsize)
{
    const QStringList addresses = getLocalIPs();
    if (!addresses.isEmpty()) {
        const QByteArray ip = addresses.first().toLatin1();
        if (static_cast<size_t>(ip.size()) + 1 > bufsize) return false;
        memcpy(buf, ip.constData(), ip.size() + 1);
        return true;
    }

    // Fallback: gethostname + getaddrinfo (gethostbyname is deprecated)
    char hostname[256];
    if (gethostname(hostname, sizeof(hostname)) == 0) {
        struct addrinfo hints = {};
        hints.ai_family = AF_INET;
        struct addrinfo* res = nullptr;
        if (getaddrinfo(hostname, nullptr, &hints, &res) == 0 && res) {
            sockaddr_in* sa = reinterpret_cast<sockaddr_in*>(res->ai_addr);
#ifdef Q_OS_WIN
            inet_ntop(AF_INET, &sa->sin_addr, buf, bufsize);
#else
            inet_ntop(AF_INET, &sa->sin_addr, buf, static_cast<socklen_t>(bufsize));
#endif
            freeaddrinfo(res);
            return true;
        }
    }

    return false;
}
