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

#include "server/MultiSessionGate.h"

namespace MultiSessionGate {

namespace {

Decision make(Verdict verdict, Why why)
{
    Decision d;
    d.verdict = verdict;
    d.why = why;
    return d;
}

} // namespace

bool quitReaches(bool endsTheApp, const QString& quitUniqueId, const QString& slotUniqueId)
{
    // The page's id is the page's word: it never keeps a host-wide cancel off
    // somebody's stream.
    if (endsTheApp) return true;
    return slotUniqueId.isEmpty() || quitUniqueId.isEmpty() || quitUniqueId == slotUniqueId;
}

Decision decide(const Input& in)
{
    if (!in.keyOn) return make(Verdict::Allow, Why::KeyOff);

    // The first stream in reach that is not the caller's own. A stream nobody
    // can be told apart from (an Unknown owner) is nobody's own.
    int first = -1;
    for (int i = 0; i < in.inReach.size(); ++i) {
        if (!in.inReach.at(i).owner.sameAs(in.requester)) {
            first = i;
            break;
        }
    }
    if (first < 0)
        return make(Verdict::Allow, in.inReach.isEmpty() ? Why::NothingInReach : Why::SameOwner);

    // The administrator ends every stream on purpose, with stop-session. A
    // Stop is the administrator's device leaving, like anyone's (issue #68).
    if (in.action == Action::StopSession && in.administrator)
        return make(Verdict::Allow, Why::Administrator);

    Decision d;
    switch (in.action) {
    case Action::Fresh:
    case Action::Fallback:
        d = make(Verdict::Join, Why::InUse);
        d.appId = in.inReach.at(first).appId;
        d.firstOther = first;
        return d;
    case Action::Standby: return make(Verdict::Refuse, Why::OwnerOnly);
    case Action::Reconnect: return make(Verdict::Refuse, Why::ReconnectRefused);
    case Action::StopSession:
    case Action::Quit: break;
    }
    return make(Verdict::Refuse, Why::OwnerOnly);
}

QString Decision::code() const
{
    switch (why) {
    case Why::KeyOff:
    case Why::NothingInReach:
    case Why::SameOwner:
    case Why::Administrator: return QString();
    case Why::InUse: return QStringLiteral("stream_in_use");
    case Why::ReconnectRefused: return QStringLiteral("reconnect_refused");
    case Why::OwnerOnly: break;
    }
    return QStringLiteral("not_your_stream");
}

int Decision::status() const
{
    if (allowed()) return 200;
    // Someone else's stream in the way of a start: a 409, with the page's way
    // on (join). Reaching it otherwise is a request this caller may not make.
    if (why == Why::InUse || why == Why::ReconnectRefused) return 409;
    return 403;
}

const char* whyName(Why why)
{
    switch (why) {
    case Why::KeyOff: return "key-off";
    case Why::NothingInReach: return "nothing-in-reach";
    case Why::SameOwner: return "same-owner";
    case Why::Administrator: return "administrator";
    case Why::InUse: return "in-use";
    case Why::OwnerOnly: return "owner-only";
    case Why::ReconnectRefused: return "reconnect-refused";
    }
    return "unknown";
}

} // namespace MultiSessionGate
