/*
 * MoonlightWeb — native capture & encoding engine, test suite.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>. GPLv3.
 */
#include "native_test_framework.h"

#include "input/linux/UinputTouch.h"

#include <initializer_list>
#include <vector>

using namespace mw::native;
using namespace mw::native::input;
using namespace mw::native::input::uinputtouch;

// The host's touch screen on Linux (issue #70): what each touch frame becomes
// on the "MoonlightWeb Touch" uinput device, and when the host takes touch at
// all. Pure arithmetic over evdev's codes, tested on every platform. A slot
// never freed is a finger stuck on the host; a cancel that frees a slot
// without turning it into a palm first is a tap nobody made.

namespace {

using Phase = InputEvent::TouchPhase;

InputEvent::TouchPoint point(Phase phase, uint8_t id, float x = 0.5f, float y = 0.5f,
                             float pressure = 0.0f)
{
    InputEvent::TouchPoint p;
    p.phase = phase;
    p.id = id;
    p.x = x;
    p.y = y;
    p.pressure = pressure;
    return p;
}

InputEvent touch(std::initializer_list<InputEvent::TouchPoint> points)
{
    InputEvent e;
    e.type = InputEvent::Type::Touch;
    for (const InputEvent::TouchPoint& p : points)
        if (e.touchCount < InputEvent::kTouchContacts) e.touches[e.touchCount++] = p;
    return e;
}

/// How many times the events give @p code the value @p value.
int countOf(const std::vector<Event>& events, uint16_t type, uint16_t code, int32_t value)
{
    int n = 0;
    for (const Event& e : events)
        if (e.type == type && e.code == code && e.value == value) ++n;
    return n;
}

/// The value the events last give @p code, or @p none when they do not name it.
int32_t valueOf(const std::vector<Event>& events, uint16_t type, uint16_t code, int32_t none = -999)
{
    int32_t v = none;
    for (const Event& e : events)
        if (e.type == type && e.code == code) v = e.value;
    return v;
}

int reports(const std::vector<Event>& events)
{
    return countOf(events, kEvSyn, kSynReport, 0);
}

bool endsWithSyn(const std::vector<Event>& events)
{
    return !events.empty() && events.back().type == kEvSyn && events.back().code == kSynReport;
}

/// The index of the first event that frees a slot (tracking id -1), or -1.
int firstFree(const std::vector<Event>& events)
{
    for (size_t i = 0; i < events.size(); ++i)
        if (events[i].type == kEvAbs && events[i].code == kAbsMtTrackingId && events[i].value == -1)
            return static_cast<int>(i);
    return -1;
}

/// The index of the first SYN_REPORT, or -1.
int firstSyn(const std::vector<Event>& events)
{
    for (size_t i = 0; i < events.size(); ++i)
        if (events[i].type == kEvSyn && events[i].code == kSynReport) return static_cast<int>(i);
    return -1;
}

} // namespace

void run_uinput_touch_tests()
{
    SECTION("uinput touch — one finger: down, move, up");
    {
        TouchTrack track;
        State st;
        auto down = events(st, track.apply(touch({point(Phase::Down, 3, 0.25f, 0.75f)}), {}));
        CHECK(endsWithSyn(down));
        CHECK_EQ(reports(down), 1);
        CHECK_EQ(valueOf(down, kEvAbs, kAbsMtSlot), 3);
        CHECK_EQ(valueOf(down, kEvAbs, kAbsMtTrackingId), 0);
        CHECK_EQ(valueOf(down, kEvAbs, kAbsMtToolType), kMtToolFinger);
        CHECK_EQ(valueOf(down, kEvAbs, kAbsMtPositionX), 8192);
        CHECK_EQ(valueOf(down, kEvAbs, kAbsMtPositionY), 24575);
        // Pointer emulation follows the contact, and BTN_TOUCH goes down.
        CHECK_EQ(valueOf(down, kEvAbs, kAbsX), 8192);
        CHECK_EQ(valueOf(down, kEvAbs, kAbsY), 24575);
        CHECK_EQ(valueOf(down, kEvKey, kBtnTouch), 1);
        // The browser knew no pressure: a full press, as a screen without one.
        CHECK_EQ(valueOf(down, kEvAbs, kAbsMtPressure), kPressureMax);
        CHECK(st.touch);

        auto move = events(st, track.apply(touch({point(Phase::Move, 3, 1.0f, 0.0f, 0.5f)}), {}));
        CHECK_EQ(reports(move), 1);
        CHECK_EQ(valueOf(move, kEvAbs, kAbsMtTrackingId), -999); // the same contact
        CHECK_EQ(valueOf(move, kEvAbs, kAbsMtPositionX), kPosMax);
        CHECK_EQ(valueOf(move, kEvAbs, kAbsMtPositionY), 0);
        CHECK_EQ(valueOf(move, kEvAbs, kAbsMtPressure), 128);
        CHECK_EQ(valueOf(move, kEvKey, kBtnTouch), -999); // unchanged

        auto up = events(st, track.apply(touch({point(Phase::Up, 3, 0.9f, 0.9f)}), {}));
        CHECK_EQ(reports(up), 1);
        CHECK_EQ(countOf(up, kEvAbs, kAbsMtTrackingId, -1), 1);
        CHECK_EQ(countOf(up, kEvAbs, kAbsMtToolType, kMtToolPalm), 0); // a lift, not a cancel
        CHECK_EQ(valueOf(up, kEvKey, kBtnTouch), 0);
        CHECK(!st.touch);
        CHECK(!st.anyDown());
    }

    SECTION("uinput touch — two fingers, each on its slot, BTN_TOUCH held until the last lifts");
    {
        TouchTrack track;
        State st;
        auto both = events(st, track.apply(touch({point(Phase::Down, 0, 0.1f, 0.1f),
                                                  point(Phase::Down, 1, 0.9f, 0.9f)}),
                                           {}));
        CHECK_EQ(reports(both), 1);
        CHECK_EQ(countOf(both, kEvAbs, kAbsMtTrackingId, 0), 1);
        CHECK_EQ(countOf(both, kEvAbs, kAbsMtTrackingId, 1), 1);
        CHECK_EQ(countOf(both, kEvKey, kBtnTouch, 1), 1);
        // The lowest slot is the emulated pointer.
        CHECK_EQ(valueOf(both, kEvAbs, kAbsX), position(0.1f));

        auto first = events(st, track.apply(touch({point(Phase::Up, 0, 0.1f, 0.1f)}), {}));
        CHECK_EQ(countOf(first, kEvAbs, kAbsMtTrackingId, -1), 1);
        CHECK_EQ(valueOf(first, kEvKey, kBtnTouch), -999); // one is still down
        CHECK_EQ(valueOf(first, kEvAbs, kAbsX), position(0.9f));
        CHECK(st.touch);

        auto last = events(st, track.apply(touch({point(Phase::Up, 1, 0.9f, 0.9f)}), {}));
        CHECK_EQ(valueOf(last, kEvKey, kBtnTouch), 0);
        CHECK(!st.anyDown());

        // Each new touch takes a new tracking id, never one still in use.
        auto again = events(st, track.apply(touch({point(Phase::Down, 0)}), {}));
        CHECK_EQ(valueOf(again, kEvAbs, kAbsMtTrackingId), 2);
    }

    SECTION("uinput touch — a cancel turns the contact into a palm, then frees it");
    {
        TouchTrack track;
        State st;
        events(st, track.apply(touch({point(Phase::Down, 2), point(Phase::Down, 5)}), {}));
        auto cancel = events(st, track.cancelAll());
        CHECK_EQ(reports(cancel), 2);
        CHECK_EQ(countOf(cancel, kEvAbs, kAbsMtToolType, kMtToolPalm), 2);
        CHECK_EQ(countOf(cancel, kEvAbs, kAbsMtTrackingId, -1), 2);
        // Palm first, in a report of its own; freed only in the next.
        const int syn = firstSyn(cancel);
        const int freed = firstFree(cancel);
        CHECK(syn >= 0);
        CHECK(freed > syn);
        CHECK(endsWithSyn(cancel));
        CHECK_EQ(valueOf(cancel, kEvKey, kBtnTouch), 0);
        CHECK(!st.anyDown());
        CHECK(!st.touch);

        // A second cancel finds nothing down and says nothing.
        CHECK(events(st, track.cancelAll()).empty());
        // The page's fingers are dead until lifted: their moves send nothing.
        CHECK(events(st, track.apply(touch({point(Phase::Move, 2, 0.3f)}), {})).empty());
        CHECK(events(st, track.apply(touch({point(Phase::Up, 2)}), {})).empty());
    }

    SECTION("uinput touch — the page's cancel is a cancel too, not a lift");
    {
        TouchTrack track;
        State st;
        events(st, track.apply(touch({point(Phase::Down, 4)}), {}));
        auto cancel = events(st, track.apply(touch({point(Phase::Cancel, 4)}), {}));
        CHECK_EQ(countOf(cancel, kEvAbs, kAbsMtToolType, kMtToolPalm), 1);
        CHECK(firstFree(cancel) > firstSyn(cancel));
        CHECK(!st.anyDown());
    }

    SECTION("uinput touch — a refused layout cancels every contact, none goes down");
    {
        TouchTrack track;
        State st;
        events(st, track.apply(touch({point(Phase::Down, 0)}), {}));
        const TouchTrack::Gate closed = [](const InputEvent::TouchPoint&) { return false; };
        auto out = events(
            st,
            track.apply(touch({point(Phase::Move, 0, 0.2f), point(Phase::Down, 1, 0.4f)}), closed));
        CHECK_EQ(countOf(out, kEvAbs, kAbsMtToolType, kMtToolPalm), 1);
        CHECK_EQ(countOf(out, kEvAbs, kAbsMtTrackingId, -1), 1);
        CHECK_EQ(countOf(out, kEvAbs, kAbsMtToolType, kMtToolFinger), 0); // no new contact
        CHECK(!st.anyDown());
    }

    SECTION("uinput touch — ten contacts at once, then all released: every slot freed");
    {
        TouchTrack track;
        State st;
        InputEvent all;
        all.type = InputEvent::Type::Touch;
        for (uint8_t id = 0; id < InputEvent::kTouchContacts; ++id)
            all.touches[all.touchCount++] = point(Phase::Down, id, id / 10.0f, 0.5f);
        auto down = events(st, track.apply(all, {}));
        CHECK_EQ(countOf(down, kEvAbs, kAbsMtToolType, kMtToolFinger), 10);
        for (uint8_t id = 0; id < InputEvent::kTouchContacts; ++id)
            CHECK(st.tracking[id] >= 0);
        // Fast moves for all ten: one report each, no slot left behind.
        for (int round = 0; round < 1000; ++round) {
            InputEvent mv;
            mv.type = InputEvent::Type::Touch;
            for (uint8_t id = 0; id < InputEvent::kTouchContacts; ++id)
                mv.touches[mv.touchCount++] = point(Phase::Move, id, (round % 100) / 100.0f, 0.5f);
            auto out = events(st, track.apply(mv, {}));
            CHECK_EQ(reports(out), 1);
        }
        auto cancel = events(st, track.cancelAll());
        CHECK_EQ(countOf(cancel, kEvAbs, kAbsMtTrackingId, -1), 10);
        CHECK(!st.anyDown());
        CHECK_EQ(valueOf(cancel, kEvKey, kBtnTouch), 0);
    }

    SECTION("uinput touch — tracking ids wrap below the kernel's 16 bits");
    {
        State st;
        st.nextId = kTrackingIdMax;
        TouchTrack track;
        auto a = events(st, track.apply(touch({point(Phase::Down, 0)}), {}));
        CHECK_EQ(valueOf(a, kEvAbs, kAbsMtTrackingId), kTrackingIdMax);
        events(st, track.apply(touch({point(Phase::Up, 0)}), {}));
        auto b = events(st, track.apply(touch({point(Phase::Down, 0)}), {}));
        CHECK_EQ(valueOf(b, kEvAbs, kAbsMtTrackingId), 0);
    }

    SECTION("uinput touch — position and pressure stay in the device's ranges");
    {
        CHECK_EQ(position(0.0f), 0);
        CHECK_EQ(position(1.0f), kPosMax);
        CHECK_EQ(position(-1.0f), 0);
        CHECK_EQ(position(2.0f), kPosMax);
        CHECK_EQ(pressure(0.0f), kPressureMax);
        CHECK_EQ(pressure(1.0f), kPressureMax);
        CHECK_EQ(pressure(0.001f), 1);
        CHECK_EQ(pressure(-0.5f), kPressureMax);
        State st;
        CHECK(events(st, TouchFrame{}).empty());
    }

    SECTION("uinput touch — taken only when the display is the whole desktop");
    {
        // One screen, counted by the display server: the display is the desktop.
        CHECK(oneScreen(1, 0, 0, 2560, 1440, 0, 0, 2560, 1440));
        // Two screens of the same size: KMS alone lays both at 0,0, so the
        // rectangles agree; the count does not, or is unknown. Refused.
        CHECK(!oneScreen(2, 0, 0, 2560, 1440, 0, 0, 2560, 1440));
        CHECK(!oneScreen(0, 0, 0, 2560, 1440, 0, 0, 2560, 1440));
        // Two screens side by side, either one captured.
        CHECK(!oneScreen(2, 0, 0, 2560, 1440, 0, 0, 5120, 1440));
        CHECK(!oneScreen(2, 2560, 0, 2560, 1440, 0, 0, 5120, 1440));
        // A screen left of the origin.
        CHECK(!oneScreen(2, 0, 0, 1920, 1080, -1920, 0, 3840, 1080));
        // A count of 1 that disagrees with the rectangles: refused too.
        CHECK(!oneScreen(1, 0, 0, 2560, 1440, 0, 0, 5120, 1440));
        // Nothing known yet: the desktop, the display, or both.
        CHECK(!oneScreen(1, 0, 0, 2560, 1440, 0, 0, 0, 0));
        CHECK(!oneScreen(1, 0, 0, 0, 0, 0, 0, 2560, 1440));
        CHECK(!oneScreen(0, 0, 0, 0, 0, 0, 0, 0, 0));
        // A negative count is no count.
        CHECK(!oneScreen(-1, 0, 0, 2560, 1440, 0, 0, 2560, 1440));
    }
}
