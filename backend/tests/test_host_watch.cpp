/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A host suspended or woken on purpose: polled often, and offline at its first
 * poll without an answer when it was expected to go down.
 */
#include "test_framework.h"

#include "../src/backend/HostWatch.h"

void run_host_watch_tests()
{
    qint64 now = 1000;
    const auto clock = [&now] { return now; };

    SECTION("HostWatch — a host going down is offline at its first failure");
    {
        HostWatch watch(clock);
        CHECK(!watch.active());
        CHECK_EQ(watch.failuresToOffline("a", 3), 3);
        watch.expectDown("a");
        CHECK(watch.active());
        CHECK_EQ(watch.failuresToOffline("a", 3), 1);
        CHECK_EQ(watch.failuresToOffline("b", 3), 3);
        // Still answering while it goes to sleep: the watch goes on.
        watch.seen("a", true);
        CHECK(watch.active());
        watch.seen("a", false);
        CHECK(!watch.active());
        CHECK_EQ(watch.failuresToOffline("a", 3), 3);
    }

    SECTION("HostWatch — a host waking up is polled until it answers");
    {
        HostWatch watch(clock);
        watch.expectUp("a");
        CHECK(watch.active());
        CHECK_EQ(watch.failuresToOffline("a", 3), 3);
        watch.seen("a", false);
        CHECK(watch.active());
        watch.seen("a", true);
        CHECK(!watch.active());
    }

    SECTION("HostWatch — the last request counts, and none lasts for ever");
    {
        HostWatch watch(clock);
        watch.expectDown("a");
        watch.expectUp("a");
        CHECK_EQ(watch.failuresToOffline("a", 3), 3);
        now += HostWatch::kUpMs;
        CHECK(!watch.active());

        // A host that never went to sleep goes back to the usual three.
        watch.expectDown("a");
        now += HostWatch::kDownMs;
        CHECK_EQ(watch.failuresToOffline("a", 3), 3);
        CHECK(!watch.active());
    }
}
