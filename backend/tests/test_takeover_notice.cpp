/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * What a stream's end notice says beyond "the stream ended" (issue #68): that
 * nobody used it for the idle time, and how long that was, and nothing else
 * whatever the command line carried — never a machine, an account, a
 * session or a count of devices.
 */

#include "test_framework.h"
#include "../src/streaming/TakeoverNotice.h"

#include <QStringList>

void run_takeover_notice_tests()
{
    SECTION("End notice — a stream nobody used for the idle time");

    QJsonObject n = TakeoverNotice::idleEnd(30);
    CHECK(n.value("reason").toString() == QStringLiteral("idle"));
    CHECK_EQ(n.value("idle_minutes").toInt(), 30);
    CHECK_EQ(n.size(), 2);

    SECTION("End notice: the device was sent away");
    n = TakeoverNotice::sentAway();
    CHECK(n == QJsonObject({{"reason", "sent_away"}}));
    CHECK(TakeoverNotice::clean({{"cmd", "sessionEnded"},
                                 {"reason", "sent_away"},
                                 {"idle_minutes", 15},
                                 {"by", "LAPTOP-SAM"}}) == n);

    SECTION("End notice — only what a notice may carry");

    // Whatever else rode along on the command is dropped: the command name, a
    // machine, a token, a field nobody named.
    const QJsonObject raw{{"cmd", "sessionEnded"}, {"reason", "idle"},       {"by", "LAPTOP-SAM"},
                          {"pin", "482913"},       {"token", "session-sam"}, {"idle_minutes", 15},
                          {"devices", 3},          {"extra", true}};
    n = TakeoverNotice::clean(raw);
    CHECK(n.keys() == QStringList({"idle_minutes", "reason"}));

    // No reason it knows: nothing, and the page shows the plain notice. The
    // 0.5.0 take-over with a stream's PIN is no reason any more.
    for (const char* reason : {"", "pin", "takeover", "IDLE", "admin", "idle "})
        CHECK(TakeoverNotice::clean({{"reason", reason}, {"idle_minutes", 15}}).isEmpty());
    CHECK(TakeoverNotice::clean({{"idle_minutes", 15}}).isEmpty());
    CHECK(TakeoverNotice::clean({{"reason", 1}}).isEmpty());

    // Idle minutes only as session_idle_timeout_minutes allows them: a whole
    // number from 1 to 1440.
    CHECK(!TakeoverNotice::idleEnd(0).contains("idle_minutes"));
    CHECK(!TakeoverNotice::idleEnd(-5).contains("idle_minutes"));
    CHECK(!TakeoverNotice::idleEnd(1441).contains("idle_minutes"));
    CHECK_EQ(TakeoverNotice::idleEnd(1440).value("idle_minutes").toInt(), 1440);
    CHECK_EQ(TakeoverNotice::idleEnd(1).value("idle_minutes").toInt(), 1);
    CHECK(!TakeoverNotice::clean({{"reason", "idle"}, {"idle_minutes", "15"}})
               .contains("idle_minutes"));
    CHECK(!TakeoverNotice::clean({{"reason", "idle"}, {"idle_minutes", 2.5}})
               .contains("idle_minutes"));
    // Without its minutes, the reason alone.
    CHECK(TakeoverNotice::clean({{"reason", "idle"}}).keys() == QStringList({"reason"}));
}
