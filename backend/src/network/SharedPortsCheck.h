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

#include "IceMuxPorts.h"
#include "SharedPortsReach.h"

#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <vector>

class IceMux;
class QHostInfo;

/// How far the shared ports reach, as the admin page says it under "One
/// shared port for streams".
///
/// The server asks the STUN server of server.json what each shared port that
/// serves looks like from outside: once a little after the shared ports
/// start, and when the admin page asks again, once a minute at most whatever
/// asks (reach::Pace). The STUN server's name is resolved here, and only a
/// public IPv4 address of it is asked (tcp443::publicIpv4): never an address a
/// page or a request names. Nothing at all is asked, not even the name, when
/// this server runs on the LAN only.
///
/// The verdict (reach::judge) is made when it is read, from the answers and
/// from what the router forwards at that moment (IceMuxPorts::announced): a hole made
/// after the question counts. No address, outside or inside, and no outside
/// port is logged or told, nor the STUN server's name: a verdict and counts.
/// On the main thread, where the admin routes run too (HttpServer and the
/// local channel answer there): nothing here is shared with another thread.
/// docs/design/ice-mux.md, « How far the shared ports reach »
class SharedPortsCheck
{
public:
    struct Inputs
    {
        /// This server runs on the LAN only (mw::edition::lanOnly())
        std::function<bool()> lanOnly;
        /// server.json "stun_server", as the agents get it
        std::function<QString()> stunServer;
        /// What the router forwards to the shared ports at the moment
        std::function<IceMuxPorts::Announced()> announced;
    };
    SharedPortsCheck(IceMux& mux, Inputs inputs);
    ~SharedPortsCheck();
    SharedPortsCheck(const SharedPortsCheck&) = delete;
    SharedPortsCheck& operator=(const SharedPortsCheck&) = delete;

    /// The one the server runs while the shared ports are in use (main.cpp
    /// sets it, the admin routes read it; both on the main thread).
    static SharedPortsCheck* shared() { return s_Shared; }
    static void setShared(SharedPortsCheck* check) { s_Shared = check; }

    enum class Asked
    {
        Started,
        Busy,     ///< a question is under way: its verdict comes with it
        TooSoon,  ///< the last began less than a minute ago
        LanOnly,  ///< nothing is asked
        NoServer, ///< server.json names no STUN server this check can ask
    };
    /// Who asks, as the log says it: a fixed word, never a request's text.
    enum class Why
    {
        Start,
        AdminPage,
    };
    Asked ask(Why why);

    mw::icemux::reach::Verdict verdict() const;
    /// A question is under way.
    bool checking() const;
    /// How long until ask() may start one, in whole seconds; 0 when it may.
    int secondsBeforeNext() const;

private:
    void resolved(uint32_t attempt, const QHostInfo& info);
    void collect(uint32_t attempt);
    void giveUp(const QString& why);

    IceMux& m_Mux;
    Inputs m_Inputs;
    /// What the lookups and timers are tied to: gone with this object, they
    /// call nothing after it
    QObject m_Context;
    mw::icemux::reach::Pace m_Pace;
    uint32_t m_Attempt = 0;
    int m_Lookup = -1;
    uint16_t m_ServerPort = 0;
    bool m_Checked = false;
    /// What the last question found, port by port (holeHeld is decided when
    /// the verdict is read)
    std::vector<mw::icemux::reach::PortSeen> m_Seen;

    static inline SharedPortsCheck* s_Shared = nullptr;
};
