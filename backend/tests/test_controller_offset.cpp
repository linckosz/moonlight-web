/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * Where an invited player's gamepad lands on the host (streaming/
 * ControllerOffset.h, issue #68): one pad per guest, at its own number, up to
 * the sixteen the wire has; the owner's session keeps every pad it has.
 */
#include "test_framework.h"
#include "streaming/ControllerOffset.h"

void run_controller_offset_tests()
{
    SECTION("ControllerOffset: the owner's session keeps its pads");
    for (short n = 0; n < 4; ++n) {
        short number = n;
        short mask = 0x0F;
        CHECK(ControllerOffset::apply(0, number, mask));
        CHECK_EQ(number, n);
        CHECK_EQ(mask, short(0x0F));
        CHECK_EQ(ControllerOffset::clientNumber(0, n), int(n));
    }

    SECTION("ControllerOffset: one pad per guest, at its own number");
    for (int offset = 1; offset <= 7; ++offset) {
        short number = 0;
        short mask = 0x01;
        CHECK(ControllerOffset::apply(offset, number, mask));
        CHECK_EQ(int(number), offset);
        CHECK_EQ(int(static_cast<unsigned short>(mask)), 1 << offset);
        CHECK_EQ(ControllerOffset::clientNumber(offset, offset), 0);
        // Somebody else's number is not this guest's to buzz.
        CHECK_EQ(ControllerOffset::clientNumber(offset, 0), -1);
        CHECK_EQ(ControllerOffset::clientNumber(offset, offset + 1), -1);
        // A second pad has no place: nothing is changed.
        short second = 1;
        short secondMask = 0x03;
        CHECK(!ControllerOffset::apply(offset, second, secondMask));
        CHECK_EQ(second, short(1));
        CHECK_EQ(secondMask, short(0x03));
    }
    // Two guests never share a number.
    short a = 0, am = 1, b = 0, bm = 1;
    CHECK(ControllerOffset::apply(3, a, am));
    CHECK(ControllerOffset::apply(4, b, bm));
    CHECK(a != b);
    CHECK((am & bm) == 0);

    SECTION("ControllerOffset: the wire's sixteen pads, and no further");
    short last = 0, lastMask = 1;
    CHECK(ControllerOffset::apply(15, last, lastMask));
    CHECK_EQ(last, short(15));
    CHECK_EQ(int(static_cast<unsigned short>(lastMask)), 0x8000);
    short past = 0, pastMask = 1;
    CHECK(!ControllerOffset::apply(16, past, pastMask));
    CHECK_EQ(past, short(0));
}
