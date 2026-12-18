/*
 * MoonlightWeb — native capture & encoding engine.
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

#include "core/RestartBackoff.h"
#include "native_test_framework.h"

using mw::native::restartRetryDelayMs;

void run_restart_backoff_tests()
{
    SECTION("RestartBackoff — quick first, then doubling to a one-second ceiling");
    {
        CHECK_EQ(restartRetryDelayMs(1), int64_t(100));
        CHECK_EQ(restartRetryDelayMs(2), int64_t(200));
        CHECK_EQ(restartRetryDelayMs(3), int64_t(400));
        CHECK_EQ(restartRetryDelayMs(4), int64_t(800));
        CHECK_EQ(restartRetryDelayMs(5), int64_t(1000));
        CHECK_EQ(restartRetryDelayMs(6), int64_t(1000));
        // A screen locked for an hour: still one attempt a second, no overflow.
        CHECK_EQ(restartRetryDelayMs(3600), int64_t(1000));
    }

    SECTION("RestartBackoff — a count that makes no sense reads as the first attempt");
    {
        CHECK_EQ(restartRetryDelayMs(0), int64_t(100));
        CHECK_EQ(restartRetryDelayMs(-3), int64_t(100));
    }

    SECTION("RestartBackoff — a mode set is covered inside the first second and a half");
    {
        // 100 + 200 + 400 + 800 = 1.5 s of retries before the ceiling: a
        // "Keep these display settings?" mode set is over well before that.
        int64_t total = 0;
        for (int attempt = 1; attempt <= 4; ++attempt)
            total += restartRetryDelayMs(attempt);
        CHECK_EQ(total, int64_t(1500));
    }

    SECTION("CaptureLossPacer — a display lost again right after each restart");
    {
        mw::native::CaptureLossPacer pacer;
        // The first loss, and one long after a restart: straight back.
        CHECK_EQ(pacer.onLost(10000000), int64_t(0));
        pacer.restarted(10000000);
        CHECK_EQ(pacer.onLost(60000000), int64_t(0));
        pacer.restarted(60000000);
        // Lost again within 2 s of each restart: 50 ms doubling to 2 s.
        int64_t now = 60000000;
        const int64_t expected[] = {50, 100, 200, 400, 800, 1600, 2000, 2000};
        for (int64_t want : expected) {
            now += 30000;
            CHECK_EQ(pacer.onLost(now), want);
            now += want * 1000;
            pacer.restarted(now);
        }
        // Up to the limit: the 20th quick loss in a row gives up.
        for (int i = 9; i < mw::native::CaptureLossPacer::kLimit; ++i) {
            now += 30000;
            CHECK(pacer.onLost(now) > 0);
            pacer.restarted(now);
        }
        CHECK_EQ(pacer.onLost(now + 30000), int64_t(-1));
    }

    SECTION("CaptureLossPacer — a calm spell starts the count over");
    {
        mw::native::CaptureLossPacer pacer;
        pacer.restarted(1000000);
        CHECK_EQ(pacer.onLost(1100000), int64_t(50));
        pacer.restarted(1200000);
        CHECK_EQ(pacer.onLost(1300000), int64_t(100));
        pacer.restarted(1400000);
        // Two seconds of frames: the next loss is a new one.
        CHECK_EQ(pacer.onLost(3400000), int64_t(0));
        CHECK_EQ(pacer.quick, 0);
    }
}
