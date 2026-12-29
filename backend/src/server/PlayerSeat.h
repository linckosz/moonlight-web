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

#include "ShareManager.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <functional>

/**
 * A guest's page and its seat, when its stream ends (POST
 * /api/share/player/leave) and when it asks for one (.../join). ShareRoutes
 * proves who asks, by the seat's cookie, and hands the seat here.
 */
namespace PlayerSeat {

/// Why the page leaves. Read as exact booleans: anything else is a Leave.
enum class Leaving
{
    Left,       ///< Leave was pressed, or the page has done with the stream
    Closed,     ///< the page closed, a reload perhaps ("page_closed")
    ComingBack, ///< the page asks for the stream again at once ("coming_back")
};

inline Leaving leavingOf(const QJsonObject& body)
{
    if (body.value(QStringLiteral("coming_back")).toBool(false)) return Leaving::ComingBack;
    if (body.value(QStringLiteral("page_closed")).toBool(false)) return Leaving::Closed;
    return Leaving::Left;
}

/**
 * End the stream of @p slot, whose page leaves as @p why says, and settle its
 * seat. An invitation outlives its guest's stream. A seat a device joined
 * with is its own only while it holds it: leaving gives it up.
 *
 * @p seatWaits is set where each stream has a PIN of its own
 * (StreamDesk::waitsFor): the seat of a page that closed, or that comes back,
 * waits there while the stream it joined is on. Elsewhere only the seat of a
 * page that comes back is kept, until the seats without a stream are swept.
 */
inline void leave(ShareManager& share, int slot, Leaving why,
                  const std::function<void(int slot)>& stopStream,
                  const std::function<bool(int slot)>& seatWaits)
{
    if (stopStream) stopStream(slot);
    if (!share.isBooth(slot)) return;
    const bool kept =
        why != Leaving::Left && (seatWaits ? seatWaits(slot) : why == Leaving::ComingBack);
    if (!kept) share.deactivate(slot, ShareManager::EndReason::GuestLeft);
}

/**
 * Whether a join of @p slot is refused for the stream running there: another
 * device of the invitation has to leave first. A page that replaces its own
 * stream (@p replaces: a rung of its transport chain, a step of its ladder, a
 * stream taken back after a cut) is let through.
 */
inline bool streamInTheWay(ShareManager& share, int slot, bool replaces)
{
    return share.isStreaming(slot) && !replaces;
}

} // namespace PlayerSeat
