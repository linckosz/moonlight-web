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

bool known(const StreamOwner& owner)
{
    return owner.kind != StreamOwner::Kind::Unknown;
}

// A second between two lines of the same decision on a host.
constexpr qint64 kSameLineMs = 1000;

} // namespace

bool guestsCount(Action action)
{
    return action != Action::Quit;
}

QList<Stream> collectInReach(bool keyOn, Action action, const QList<Candidate>& candidates,
                             const std::function<bool(const Candidate&)>& reaches)
{
    QList<Stream> out;
    if (!keyOn) return out;
    for (const Candidate& c : candidates) {
        const bool guest = c.stream.reach == Reach::GuestSlot ||
                           (c.stream.reach == Reach::Pending && c.stream.slot >= 0);
        if (guest && !guestsCount(action)) continue;
        if (reaches && !reaches(c)) continue;
        out.append(c.stream);
    }
    return out;
}

bool sameScreen(int appA, const QString& screenA, int appB, const QString& screenB)
{
    if (appA > 0 && appA == appB) return true;
    const QString any = QString::fromLatin1(kAnyScreen);
    if (screenA == any || screenB == any) return true;
    return !screenA.isEmpty() && screenA == screenB;
}

bool joinOffered(const QString& sessionToken)
{
    // The join route's own test (JoinRoutes.cpp, session_required), so the
    // page never offers a Join that route turns down.
    return !sessionToken.isEmpty();
}

int joinableStream(const QList<Candidate>& streams, int appId, const QString& screen)
{
    for (const Reach wanted : {Reach::OwnerSlot, Reach::GuestSlot}) {
        for (int i = 0; i < streams.size(); ++i) {
            const Candidate& c = streams.at(i);
            if (c.stream.reach != wanted) continue;
            if (appId > 0 && !sameScreen(c.stream.appId, c.screen, appId, screen)) continue;
            return i;
        }
    }
    return -1;
}

StreamOwner streamOwnerOf(const StreamOwner& ownerStreaming, const StreamOwner& held,
                          const StreamOwner& seat)
{
    if (known(ownerStreaming)) return ownerStreaming;
    if (known(held)) return held;
    if (known(seat)) return seat;
    return StreamOwner{};
}

QString HeldStreams::keyOf(const QString& host, const QString& screen)
{
    return host + QLatin1Char('\n') + screen;
}

void HeldStreams::note(const QString& host, const QString& screen, const StreamOwner& owner)
{
    if (host.isEmpty() || !known(owner)) return;
    m_Owners.insert(keyOf(host, screen), owner);
}

StreamOwner HeldStreams::ownerOf(const QString& host, const QString& screen) const
{
    return m_Owners.value(keyOf(host, screen));
}

void HeldStreams::forget(const QString& host, const QString& screen)
{
    m_Owners.remove(keyOf(host, screen));
}

void HeldStreams::keepOnly(const QSet<QString>& watched)
{
    for (auto it = m_Owners.begin(); it != m_Owners.end();) {
        if (watched.contains(it.key()))
            ++it;
        else
            it = m_Owners.erase(it);
    }
}

bool othersStreamingShown(bool keyOn, bool lanHttp, bool signInOnly)
{
    return keyOn && !lanHttp && !signInOnly;
}

bool concernedBy(const StreamOwner& requester, bool administrator, const QList<Stream>& inReach)
{
    if (administrator) return true;
    for (const Stream& s : inReach) {
        if (s.reach == Reach::Pending) continue;
        if (requester.sameAs(s.owner)) return true;
    }
    return false;
}

int othersStreaming(const StreamOwner& requester, const QList<Stream>& inReach)
{
    int n = 0;
    for (const Stream& s : inReach) {
        switch (s.reach) {
        case Reach::GuestSlot: ++n; break;
        case Reach::OwnerSlot:
        case Reach::InProcess:
            if (!requester.sameAs(s.owner)) ++n;
            break;
        case Reach::Pending: break;
        }
    }
    return n;
}

QList<int> seatsEndingWithoutKey(bool keyOn, const QList<std::pair<int, bool>>& seats)
{
    QList<int> out;
    if (keyOn) return out;
    for (const auto& [slot, joined] : seats)
        if (joined) out.append(slot);
    return out;
}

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

Action startAction(const QJsonObject& body, bool standby)
{
    if (standby) return Action::Standby;
    if (!body.value(QStringLiteral("reconnect_of")).toString().isEmpty()) return Action::Reconnect;
    if (body.value(QStringLiteral("transport_index")).toInt(0) > 0) return Action::Fallback;
    return Action::Fresh;
}

const char* actionName(Action action)
{
    switch (action) {
    case Action::Fresh: return "fresh";
    case Action::Fallback: return "fallback";
    case Action::Standby: return "standby";
    case Action::Reconnect: return "reconnect";
    case Action::StopSession: return "stop-session";
    case Action::Quit: return "quit";
    }
    return "unknown";
}

const char* verdictName(Verdict verdict)
{
    switch (verdict) {
    case Verdict::Allow: return "allow";
    case Verdict::Join: return "join";
    case Verdict::Refuse: return "refuse";
    }
    return "unknown";
}

QString logLine(const QString& host, Action action, const Decision& decision,
                const QList<Stream>& inReach, int unwritten)
{
    int owners = 0;
    int guests = 0;
    int pending = 0;
    for (const Stream& s : inReach) {
        switch (s.reach) {
        case Reach::OwnerSlot:
        case Reach::InProcess: ++owners; break;
        case Reach::GuestSlot: ++guests; break;
        case Reach::Pending: ++pending; break;
        }
    }
    QString line = QStringLiteral("[Join] Gate on host %1: %2 -> %3 (%4), in reach: owner %5 "
                                  "guest %6 pending %7")
                       .arg(host, QString::fromLatin1(actionName(action)),
                            QString::fromLatin1(verdictName(decision.verdict)),
                            QString::fromLatin1(whyName(decision.why)))
                       .arg(owners)
                       .arg(guests)
                       .arg(pending);
    if (unwritten > 0) line += QStringLiteral(", +%1 more since the last line").arg(unwritten);
    return line;
}

bool GateLogThrottle::admit(const QString& host, Action action, Verdict verdict, Why why,
                            qint64 nowMs, int* unwritten)
{
    const QString key = host + QLatin1Char('\n') + QString::fromLatin1(actionName(action)) +
                        QLatin1Char('|') + QString::fromLatin1(verdictName(verdict)) +
                        QLatin1Char('|') + QString::fromLatin1(whyName(why));
    Last& last = m_Last[key];
    // A clock that went back writes, rather than keeping a line back for long.
    if (last.written && nowMs >= last.atMs && nowMs - last.atMs < kSameLineMs) {
        ++last.unwritten;
        return false;
    }
    if (unwritten) *unwritten = last.unwritten;
    last.unwritten = 0;
    last.atMs = nowMs;
    last.written = true;
    return true;
}

} // namespace MultiSessionGate
