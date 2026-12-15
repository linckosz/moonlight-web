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

#include <QHash>
#include <QList>
#include <QString>

#include <functional>

/// The seat a TV on plain HTTP holds on somebody else's stream, by its
/// session (issue #68 with #42). A seat's player cookie is Secure: a page on
/// plain HTTP can neither be given one nor send one back. The server keeps it
/// here instead, in memory only, under the TV's session id, and adds it to that
/// session's own requests to the player routes (HttpServer::serveLanHttp). The
/// TV never holds it, and no other session ever reaches it.
class LanSeats
{
public:
    struct Seat
    {
        int slot = -1;
        QString cookie;
        bool held() const { return slot >= 0 && !cookie.isEmpty(); }
    };

    /// @p sessionId holds @p slot from now on, with that seat's @p cookie.
    /// One seat per session, one session per seat: what either held before
    /// is forgotten.
    void hold(const QString& sessionId, int slot, const QString& cookie)
    {
        if (sessionId.isEmpty() || slot < 0 || cookie.isEmpty()) return;
        releaseSlot(slot);
        m_bySession.insert(sessionId, Seat{slot, cookie});
    }

    /// The seat @p sessionId holds; none (slot -1) when it holds none.
    Seat seatOf(const QString& sessionId) const
    {
        if (sessionId.isEmpty()) return {};
        return m_bySession.value(sessionId);
    }

    void release(const QString& sessionId) { m_bySession.remove(sessionId); }

    void releaseSlot(int slot)
    {
        for (auto it = m_bySession.begin(); it != m_bySession.end();) {
            if (it->slot == slot)
                it = m_bySession.erase(it);
            else
                ++it;
        }
    }

    /// The seats whose session or seat no longer holds by @p stillHeld: they
    /// are forgotten, and returned for the caller to close, each with its
    /// cookie, so that a slot somebody else took since is never closed.
    QList<Seat>
    takeLapsed(const std::function<bool(const QString& sessionId, const Seat&)>& stillHeld)
    {
        QList<Seat> lapsed;
        for (auto it = m_bySession.begin(); it != m_bySession.end();) {
            if (stillHeld && stillHeld(it.key(), it.value())) {
                ++it;
                continue;
            }
            lapsed.append(it.value());
            it = m_bySession.erase(it);
        }
        return lapsed;
    }

    /// What sweep() asks of the server around it.
    struct Sweep
    {
        /// The address a TV's session is bound to while it holds, else empty
        /// (AuthManager::liveLanHttpAddress).
        std::function<QString(const QString& sessionId)> liveAddress;
        /// Whether an address is on lan_http_clients now (HttpServer::lanHttpListed).
        std::function<bool(const QString& address)> listed;
        /// Whether the seat is still the one its cookie names: a joined seat,
        /// live, that cookie good (ShareManager).
        std::function<bool(const Seat&)> seatLive;
        /// Ends a seat that is still the TV's: its stream, then its cookie.
        std::function<void(int slot)> close;
    };

    /// Every seat whose TV may no longer be here (@p goneId's, a session no
    /// longer live, an address off the list) or that is no longer its own
    /// (left, sent away, ended, taken since) is forgotten at once; those still
    /// the TV's are closed. Fails closed: a question it cannot ask, it takes
    /// for a no. How many it closed.
    int sweep(const QString& goneId, const Sweep& s)
    {
        const QList<Seat> lapsed = takeLapsed([&](const QString& id, const Seat& seat) {
            if (id == goneId || !s.liveAddress || !s.listed || !s.seatLive) return false;
            const QString address = s.liveAddress(id);
            return !address.isEmpty() && s.listed(address) && s.seatLive(seat);
        });
        int closed = 0;
        for (const Seat& seat : lapsed) {
            // Left or taken since: somebody else's now, never closed from here.
            if (!s.seatLive || !s.seatLive(seat)) continue;
            if (s.close) s.close(seat.slot);
            ++closed;
        }
        return closed;
    }

    int size() const { return int(m_bySession.size()); }

private:
    QHash<QString, Seat> m_bySession;
};
