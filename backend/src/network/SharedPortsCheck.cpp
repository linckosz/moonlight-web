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
#include "SharedPortsCheck.h"
#include "IceMux.h"
#include "Tcp443Guard.h"

#include <QDebug>
#include <QHostAddress>
#include <QHostInfo>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QThread>
#include <QTimer>

#include <chrono>
#include <string>

using namespace mw::icemux;

namespace {

/// How long the STUN server's name may take to resolve
constexpr int kResolveMs = 5'000;

uint64_t steadyMs()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

/// A transaction ID nobody can guess: 96 bits of the system's generator
TransactionId newId()
{
    TransactionId id{};
    quint32 words[3];
    QRandomGenerator::system()->fillRange(words);
    for (size_t i = 0; i < id.size(); ++i)
        id[i] = static_cast<uint8_t>(words[i / 4] >> (8 * (i % 4)));
    return id;
}

std::array<uint8_t, 4> bytesOf(quint32 v4)
{
    return {static_cast<uint8_t>(v4 >> 24), static_cast<uint8_t>(v4 >> 16),
            static_cast<uint8_t>(v4 >> 8), static_cast<uint8_t>(v4)};
}

/// Whether the address STUN saw is one of this machine's own
bool isHere(const Peer& mapped)
{
    if (mapped.family != 4) return false;
    const quint32 seen = (quint32(mapped.address[0]) << 24) | (quint32(mapped.address[1]) << 16) |
                         (quint32(mapped.address[2]) << 8) | quint32(mapped.address[3]);
    for (const QHostAddress& mine : QNetworkInterface::allAddresses())
        if (mine.protocol() == QAbstractSocket::IPv4Protocol && mine.toIPv4Address() == seen)
            return true;
    return false;
}

} // namespace

SharedPortsCheck::SharedPortsCheck(IceMux& mux, Inputs inputs)
    : m_Mux(mux)
    , m_Inputs(std::move(inputs))
{}

SharedPortsCheck::~SharedPortsCheck()
{
    if (s_Shared == this) s_Shared = nullptr;
    if (m_Lookup >= 0) QHostInfo::abortHostLookup(m_Lookup);
    m_Mux.stopStun();
}

SharedPortsCheck::Asked SharedPortsCheck::ask(Why why)
{
    Q_ASSERT(QThread::currentThread() == m_Context.thread());
    // On the LAN only, nothing leaves: not the question, not even the name
    if (m_Inputs.lanOnly && m_Inputs.lanOnly()) return Asked::LanOnly;
    const uint64_t now = steadyMs();
    switch (m_Pace.may(now)) {
    case reach::Pace::May::Busy: return Asked::Busy;
    case reach::Pace::May::TooSoon: return Asked::TooSoon;
    case reach::Pace::May::Yes: break;
    }
    std::string host;
    const QString url = m_Inputs.stunServer ? m_Inputs.stunServer() : QString();
    if (!reach::stunServerOf(url.toStdString(), &host, &m_ServerPort)) {
        qInfo().noquote() << "[IceMux] how far the shared ports reach is not checked: the STUN "
                             "server of server.json is not one this check asks";
        return Asked::NoServer;
    }
    m_Pace.began(now);
    const uint32_t attempt = ++m_Attempt;
    qInfo().noquote() << QStringLiteral("[IceMux] checking how far the shared ports reach (%1)")
                             .arg(why == Why::Start ? QStringLiteral("start")
                                                    : QStringLiteral("the admin page"));
    m_Lookup =
        QHostInfo::lookupHost(QString::fromStdString(host), &m_Context,
                              [this, attempt](const QHostInfo& info) { resolved(attempt, info); });
    QTimer::singleShot(kResolveMs, &m_Context, [this, attempt] {
        if (attempt != m_Attempt || m_Lookup < 0) return;
        QHostInfo::abortHostLookup(m_Lookup);
        m_Lookup = -1;
        giveUp(QStringLiteral("the STUN server's name did not resolve in time"));
    });
    return Asked::Started;
}

void SharedPortsCheck::resolved(uint32_t attempt, const QHostInfo& info)
{
    // A lookup answers once, and only the attempt that asked is listening
    if (attempt != m_Attempt || m_Lookup < 0) return;
    m_Lookup = -1;
    if (info.error() != QHostInfo::NoError) {
        giveUp(QStringLiteral("the STUN server's name did not resolve"));
        return;
    }
    // Its first public IPv4 address, and only such an address
    std::array<uint8_t, 4> server{};
    bool found = false;
    for (const QHostAddress& address : info.addresses()) {
        if (address.protocol() != QAbstractSocket::IPv4Protocol) continue;
        if (!mw::tcp443::publicIpv4(address.toString())) continue;
        server = bytesOf(address.toIPv4Address());
        found = true;
        break;
    }
    if (!found) {
        giveUp(QStringLiteral("the STUN server has no public IPv4 address"));
        return;
    }
    const std::vector<uint16_t> asked = m_Mux.askStun(server, m_ServerPort, newId);
    if (asked.empty()) {
        giveUp(QStringLiteral("no shared port serves"));
        return;
    }
    QTimer::singleShot(static_cast<int>(Router::kAwaitMs), &m_Context,
                       [this, attempt] { collect(attempt); });
}

void SharedPortsCheck::collect(uint32_t attempt)
{
    if (attempt != m_Attempt) return;
    m_Mux.stopStun();
    std::vector<reach::PortSeen> seen;
    size_t answered = 0;
    for (const IceMux::StunAnswer& a : m_Mux.stunAnswers()) {
        reach::PortSeen p;
        p.port = a.port;
        p.answered = a.answered;
        p.mapped = a.mapped;
        // No NAT: STUN saw this machine's own address, at this very port
        p.mappedIsHere = a.answered && a.mapped.port == a.port && isHere(a.mapped);
        answered += a.answered ? 1 : 0;
        seen.push_back(p);
    }
    m_Seen = std::move(seen);
    m_Checked = true;
    m_Pace.ended();
    qInfo().noquote() << QStringLiteral(
                             "[IceMux] how far the shared ports reach: %1 (%2 port(s) asked, %3 "
                             "answered)")
                             .arg(QLatin1String(reach::name(verdict())))
                             .arg(m_Seen.size())
                             .arg(answered);
}

void SharedPortsCheck::giveUp(const QString& why)
{
    m_Pace.ended();
    // What an earlier question found stays: this one told nothing
    qInfo().noquote() << "[IceMux] how far the shared ports reach is not checked:" << why;
}

reach::Verdict SharedPortsCheck::verdict() const
{
    Q_ASSERT(QThread::currentThread() == m_Context.thread());
    if (m_Inputs.lanOnly && m_Inputs.lanOnly()) return reach::Verdict::LanOnly;
    if (!m_Checked) return reach::Verdict::Unknown;
    const IceMuxPorts::Announced forwarded =
        m_Inputs.announced ? m_Inputs.announced() : IceMuxPorts::Announced{};
    // announced() gives an outside address only when it is a public one
    std::array<uint8_t, 4> router{};
    bool routerPublic = false;
    QHostAddress address;
    if (!forwarded.publicIp.isEmpty() && address.setAddress(forwarded.publicIp) &&
        address.protocol() == QAbstractSocket::IPv4Protocol) {
        router = bytesOf(address.toIPv4Address());
        routerPublic = true;
    }
    std::vector<reach::PortSeen> ports = m_Seen;
    for (reach::PortSeen& p : ports)
        p.holeHeld = forwarded.ports.contains(p.port);
    return reach::judge(false, routerPublic, router, ports);
}

bool SharedPortsCheck::checking() const
{
    return m_Pace.may(steadyMs()) == reach::Pace::May::Busy;
}

int SharedPortsCheck::secondsBeforeNext() const
{
    return static_cast<int>((m_Pace.waitMs(steadyMs()) + 999) / 1000);
}
