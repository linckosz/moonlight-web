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

// Which device a seat of its own belongs to (server/SeatClaims.h): who lists,
// starts on, reads and quits it, and what the administrator may still do.

#include "test_framework.h"
#include "server/ClientUniqueId.h"
#include "server/SeatClaims.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace {

using Use = SeatClaims::Use;
using Outcome = SeatClaims::Outcome;

const StreamOwner kSam = StreamOwner::of(false, QStringLiteral("session-sam"));
const StreamOwner kAlex = StreamOwner::of(false, QStringLiteral("session-alex"));
const StreamOwner kHere = StreamOwner::of(true, QString());
const StreamOwner kNobody = StreamOwner::of(false, QString());

const QString kHost = QStringLiteral("host-A");
const QString kOther = QStringLiteral("host-B");
const QString kSamsId = QStringLiteral("3D57AC4C9497130E");
const QString kAlexsId = QStringLiteral("0123456789ABCDEF");

Outcome admit(SeatClaims& c, const QString& raw, const StreamOwner& who, Use use,
              bool admin = false, const QString& host = kHost)
{
    return c.admit(host, sanitizeClientUniqueId(raw), raw, who, use, admin);
}

QString idOf(int n)
{
    return QStringLiteral("%1").arg(n, 16, 16, QLatin1Char('0')).toUpper();
}

void testFormat()
{
    SECTION("SeatClaims: the id a browser and the TV app make");
    CHECK(SeatClaims::wellFormed(kSamsId));
    // Lower case is the same device, as everywhere else.
    CHECK(SeatClaims::wellFormed(kSamsId.toLower()));
    CHECK(!SeatClaims::wellFormed(kSamsId.left(15)));
    CHECK(!SeatClaims::wellFormed(kSamsId + QLatin1Char('0')));
    CHECK(!SeatClaims::wellFormed(QStringLiteral("3D57AC4C9497130G")));
    CHECK(!SeatClaims::wellFormed(QString()));

    // Anything shorter is refused where a seat is claimed: it could be guessed.
    SeatClaims c;
    CHECK(admit(c, QStringLiteral("ABCD"), kSam, Use::Start) == Outcome::BadFormat);
    CHECK(admit(c, QStringLiteral("ABCD"), kSam, Use::Apps) == Outcome::BadFormat);
    CHECK(admit(c, QStringLiteral("msbench0000000001"), kSam, Use::Start) == Outcome::BadFormat);
    CHECK(c.size() == 0);
}

void testAdminEscape()
{
    SECTION("SeatClaims: the administrator's way out");
    HttpRequest local;
    local.isLocal = true;
    CHECK(SeatClaims::adminEscape(local));

    HttpRequest tv = local;
    tv.lanHttp = true;
    CHECK(!SeatClaims::adminEscape(tv));

    HttpRequest tunnel = local;
    tunnel.viaTunnel = true;
    CHECK(!SeatClaims::adminEscape(tunnel));

    HttpRequest booth = local;
    booth.adminLocked = true;
    CHECK(!SeatClaims::adminEscape(booth));

    HttpRequest signedIn;
    CHECK(!SeatClaims::adminEscape(signedIn));
}

void testOwnSeat()
{
    SECTION("SeatClaims: a device's own seat");
    SeatClaims c;
    // Listing the apps claims the seat (MultiSeat allocates it there).
    CHECK(admit(c, kSamsId, kSam, Use::Apps) == Outcome::Allow);
    CHECK(c.recorded(kHost, kSamsId));
    CHECK(admit(c, kSamsId, kSam, Use::Start) == Outcome::Allow);
    CHECK(admit(c, kSamsId, kSam, Use::RunningApp) == Outcome::Allow);
    CHECK(admit(c, kSamsId, kSam, Use::Quit) == Outcome::Allow);
    // The page's lower-case spelling is the same seat.
    CHECK(admit(c, kSamsId.toLower(), kSam, Use::Quit) == Outcome::Allow);
    CHECK(c.size() == 1);

    // This machine holds a seat like anyone, and finds it again.
    CHECK(admit(c, kAlexsId, kHere, Use::Start) == Outcome::Allow);
    CHECK(admit(c, kAlexsId, kHere, Use::Quit) == Outcome::Allow);
}

void testSomeoneElsesSeat()
{
    SECTION("SeatClaims: another device's seat");
    SeatClaims c;
    CHECK(admit(c, kSamsId, kSam, Use::Start) == Outcome::Allow);

    CHECK(admit(c, kSamsId, kAlex, Use::Start) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, kAlex, Use::Apps) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, kAlex, Use::RunningApp) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, kAlex, Use::Quit) == Outcome::NotYours);
    // Nobody nameable is nobody's equal.
    CHECK(admit(c, kSamsId, kNobody, Use::Quit) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, kHere, Use::Quit) == Outcome::NotYours);

    // The administrator ends or reads it, but never streams on it.
    CHECK(admit(c, kSamsId, kAlex, Use::Quit, true) == Outcome::Allow);
    CHECK(admit(c, kSamsId, kAlex, Use::RunningApp, true) == Outcome::Allow);
    CHECK(admit(c, kSamsId, kAlex, Use::Start, true) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, kAlex, Use::Apps, true) == Outcome::NotYours);

    // Still Sam's, and only on that host.
    CHECK(admit(c, kSamsId, kSam, Use::Quit) == Outcome::Allow);
    CHECK(!c.recorded(kOther, kSamsId));
}

void testNobodyNameable()
{
    SECTION("SeatClaims: a caller nobody can name holds no seat");
    SeatClaims c;
    CHECK(admit(c, kSamsId, kNobody, Use::Start) == Outcome::NoOwner);
    CHECK(admit(c, kSamsId, kNobody, Use::Apps) == Outcome::NoOwner);
    CHECK(c.size() == 0);
}

void testAfterARestart()
{
    SECTION("SeatClaims: a seat nobody is recorded for (after a restart)");
    // A fresh server: the seat's app may still run, nobody is recorded.
    SeatClaims c;
    CHECK(admit(c, kSamsId, kAlex, Use::Quit) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, kAlex, Use::RunningApp) == Outcome::NotYours);
    CHECK(admit(c, QString(), kAlex, Use::Quit) == Outcome::NotYours);
    CHECK(c.size() == 0);
    // The administrator still ends it.
    CHECK(admit(c, kSamsId, kAlex, Use::Quit, true) == Outcome::Allow);
    CHECK(c.size() == 0);
    // The device gets it back by starting (or listing) on it, as before...
    CHECK(admit(c, kSamsId, kSam, Use::Start) == Outcome::Allow);
    // ...and from then on nobody else quits it.
    CHECK(admit(c, kSamsId, kAlex, Use::Quit) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, kSam, Use::Quit) == Outcome::Allow);
}

void testRelease()
{
    SECTION("SeatClaims: a released seat is anyone's again");
    SeatClaims c;
    CHECK(admit(c, kSamsId, kSam, Use::Start) == Outcome::Allow);
    c.release(kHost, kSamsId);
    CHECK(!c.recorded(kHost, kSamsId));
    CHECK(admit(c, kSamsId, kAlex, Use::Start) == Outcome::Allow);
    CHECK(admit(c, kSamsId, kSam, Use::Quit) == Outcome::NotYours);
}

void testListedThenStarted()
{
    SECTION("SeatClaims: listing the apps already makes the seat the device's");
    SeatClaims c;
    CHECK(admit(c, kSamsId, kSam, Use::Apps) == Outcome::Allow);
    CHECK(admit(c, kSamsId, kAlex, Use::Start) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, kSam, Use::Start) == Outcome::Allow);
}

void testExpired()
{
    SECTION("SeatClaims: an expired session's device gets its seat back");
    SeatClaims c;
    CHECK(admit(c, kSamsId, kSam, Use::Start) == Outcome::Allow);
    CHECK(admit(c, kAlexsId, kAlex, Use::Start) == Outcome::Allow);
    c.forget([](const StreamOwner& o) { return o.sameAs(kSam); }, SeatClaims::Gone::Expired);
    CHECK(!c.recorded(kHost, kSamsId));
    // Signed in again: a new token, the same browser id.
    const StreamOwner samAgain = StreamOwner::of(false, QStringLiteral("session-sam-2"));
    CHECK(admit(c, kSamsId, samAgain, Use::Quit) == Outcome::NotYours); // not before it claims
    CHECK(admit(c, kSamsId, samAgain, Use::Apps) == Outcome::Allow);
    CHECK(admit(c, kSamsId, samAgain, Use::Quit) == Outcome::Allow);
    CHECK(admit(c, kSamsId, kAlex, Use::Quit) == Outcome::NotYours);
    // Alex's seat is untouched.
    CHECK(admit(c, kAlexsId, kAlex, Use::Quit) == Outcome::Allow);
}

void testSignedOut()
{
    SECTION("SeatClaims: a revoked or signed-out device's seats are nobody's");
    SeatClaims c;
    CHECK(admit(c, kSamsId, kSam, Use::Start) == Outcome::Allow);
    CHECK(admit(c, kAlexsId, kAlex, Use::Start) == Outcome::Allow);
    c.forget([](const StreamOwner& o) { return o.sameAs(kSam); }, SeatClaims::Gone::Ended);

    CHECK(c.recorded(kHost, kSamsId));
    CHECK(admit(c, kSamsId, kSam, Use::Quit) == Outcome::NotYours);
    // Signed in again with a new token: the same browser id is refused.
    const StreamOwner samAgain = StreamOwner::of(false, QStringLiteral("session-sam-2"));
    CHECK(admit(c, kSamsId, samAgain, Use::Start) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, samAgain, Use::Apps) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, samAgain, Use::Quit) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, kAlex, Use::Start) == Outcome::NotYours);
    CHECK(admit(c, kSamsId, kAlex, Use::Quit, true) == Outcome::Allow);
    // Alex's seat is untouched.
    CHECK(admit(c, kAlexsId, kAlex, Use::Quit) == Outcome::Allow);
    // Released, it is anyone's again.
    c.release(kHost, kSamsId);
    CHECK(admit(c, kSamsId, kSam, Use::Start) == Outcome::Allow);
}

void testBounds()
{
    SECTION("SeatClaims: bounded per owner and in all");
    SeatClaims c;
    for (int i = 0; i < SeatClaims::kMaxPerOwner; ++i)
        CHECK(admit(c, idOf(i), kSam, Use::Start) == Outcome::Allow);
    CHECK(admit(c, idOf(SeatClaims::kMaxPerOwner), kSam, Use::Start) == Outcome::Full);
    // Its own seats still answer, and someone else still claims one.
    CHECK(admit(c, idOf(0), kSam, Use::Start) == Outcome::Allow);
    CHECK(admit(c, kAlexsId, kAlex, Use::Start) == Outcome::Allow);

    SeatClaims all;
    int n = 0;
    for (int owner = 0; n < SeatClaims::kMaxEntries; ++owner) {
        const StreamOwner o = StreamOwner::of(false, QStringLiteral("session-%1").arg(owner));
        for (int i = 0; i < SeatClaims::kMaxPerOwner && n < SeatClaims::kMaxEntries; ++i, ++n)
            CHECK(admit(all, idOf(n), o, Use::Apps) == Outcome::Allow);
    }
    CHECK(all.size() == SeatClaims::kMaxEntries);
    CHECK(admit(all, idOf(n), kSam, Use::Start) == Outcome::Full);
    CHECK(all.size() == SeatClaims::kMaxEntries);
}

void testRefusals()
{
    SECTION("SeatClaims: what the routes answer");
    CHECK(!SeatClaims::refusal(Outcome::Allow).has_value());
    const auto bad = SeatClaims::refusal(Outcome::BadFormat);
    CHECK(bad && bad->statusCode == 400);
    CHECK(bad && QJsonDocument::fromJson(bad->body).object()["code"].toString() ==
                     QStringLiteral("bad_device_id"));
    const auto notYours = SeatClaims::refusal(Outcome::NotYours);
    CHECK(notYours && notYours->statusCode == 403);
    CHECK(notYours && QJsonDocument::fromJson(notYours->body).object()["code"].toString() ==
                          QStringLiteral("not_your_seat"));
    const auto noOwner = SeatClaims::refusal(Outcome::NoOwner);
    CHECK(noOwner && noOwner->statusCode == 403);
    const auto full = SeatClaims::refusal(Outcome::Full);
    CHECK(full && full->statusCode == 503);
    // The refusal never names the seat.
    CHECK(notYours && !notYours->body.contains(kSamsId.toUtf8()));
}

} // namespace

void run_seat_claims_tests()
{
    testFormat();
    testAdminEscape();
    testOwnSeat();
    testSomeoneElsesSeat();
    testNobodyNameable();
    testAfterARestart();
    testRelease();
    testListedThenStarted();
    testExpired();
    testSignedOut();
    testBounds();
    testRefusals();
}
