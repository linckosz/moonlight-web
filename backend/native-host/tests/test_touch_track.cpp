/*
 * MoonlightWeb — native capture & encoding engine, test suite.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>. GPLv3.
 */
#include "native_test_framework.h"

#include "input/TouchTrack.h"

#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>

using namespace mw::native;
using namespace mw::native::input;

// The fingers as a sink holds them (issue #70, on the native host): what is
// refused before they reach the OS, what cancels them, and the whole-screen
// frame each message becomes. Pure, tested on every platform: a finger left
// down on a host, or one that comes back after a cancel as a tap nobody made,
// is a quiet failure nobody at the host would see coming.

namespace {

using Phase = InputEvent::TouchPhase;
using Edge = TouchContact::Edge;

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

const TouchContact* contact(const TouchFrame& f, uint8_t id)
{
    for (uint8_t i = 0; i < f.count; ++i)
        if (f.contacts[i].id == id) return &f.contacts[i];
    return nullptr;
}

} // namespace

void run_touch_track_tests()
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const TouchTrack::Gate open = [](const InputEvent::TouchPoint&) { return true; };

    SECTION("Touch track — anything out of range is refused whole, before the gate");
    {
        TouchTrack t;
        int asked = 0;
        const TouchTrack::Gate counting = [&](const InputEvent::TouchPoint&) {
            ++asked;
            return true;
        };
        std::size_t refused = 0;
        const auto refuse = [&](const InputEvent& e) {
            CHECK(!touchEventValid(e));
            CHECK(t.apply(e, counting).empty());
            ++refused;
        };

        InputEvent wrongType = touch({point(Phase::Down, 0)});
        wrongType.type = InputEvent::Type::Pen;
        refuse(wrongType);
        refuse(touch({}));
        InputEvent eleven = touch({point(Phase::Down, 0)});
        eleven.touchCount = 11;
        refuse(eleven);
        refuse(touch({point(Phase::Down, 10)}));
        refuse(touch({point(Phase::Down, 255)}));
        refuse(touch({point(Phase::Down, 3), point(Phase::Move, 3)}));
        InputEvent oddPhase = touch({point(Phase::Down, 0)});
        oddPhase.touches[0].phase = static_cast<Phase>(9);
        refuse(oddPhase);
        refuse(touch({point(Phase::Down, 0, nan, 0.5f)}));
        refuse(touch({point(Phase::Down, 0, 0.5f, inf)}));
        refuse(touch({point(Phase::Down, 0, -0.01f, 0.5f)}));
        refuse(touch({point(Phase::Down, 0, 0.5f, 1.01f)}));
        refuse(touch({point(Phase::Down, 0, 0.5f, 0.5f, nan)}));
        refuse(touch({point(Phase::Down, 0, 0.5f, 0.5f, 1.5f)}));
        // One bad point refuses the valid ones beside it: nothing goes down.
        refuse(touch({point(Phase::Down, 0), point(Phase::Down, 1, 2.0f, 0.5f)}));
        CHECK_EQ(t.rejected(), uint64_t(refused));
        CHECK_EQ(asked, 0);
        CHECK(!t.anyDown());

        // The edges are in range.
        CHECK(touchEventValid(touch({point(Phase::Down, 0, 0.0f, 1.0f, 1.0f)})));
        CHECK(touchEventValid(touch({point(Phase::Down, 9, 1.0f, 0.0f, 0.0f)})));
    }

    SECTION("Touch track — one finger: down, move, up where it last was");
    {
        TouchTrack t;
        TouchFrame f = t.apply(touch({point(Phase::Down, 2, 0.25f, 0.75f, 0.5f)}), open);
        CHECK_EQ(f.count, uint8_t(1));
        CHECK(f.contacts[0].edge == Edge::Down);
        CHECK_EQ(f.contacts[0].id, uint8_t(2));
        CHECK_EQ(f.contacts[0].x, 0.25f);
        CHECK_EQ(f.contacts[0].y, 0.75f);
        CHECK_EQ(f.contacts[0].pressure, 0.5f);
        CHECK(t.anyDown());

        f = t.apply(touch({point(Phase::Move, 2, 0.3f, 0.7f, 0.6f)}), open);
        CHECK_EQ(f.count, uint8_t(1));
        CHECK(f.contacts[0].edge == Edge::Move);
        CHECK_EQ(f.contacts[0].x, 0.3f);

        // The up at a position the gate never saw: the contact ends where it
        // last was, at no pressure.
        f = t.apply(touch({point(Phase::Up, 2, 0.9f, 0.1f, 0.0f)}), open);
        CHECK_EQ(f.count, uint8_t(1));
        CHECK(f.contacts[0].edge == Edge::Up);
        CHECK_EQ(f.contacts[0].x, 0.3f);
        CHECK_EQ(f.contacts[0].y, 0.7f);
        CHECK_EQ(f.contacts[0].pressure, 0.0f);
        CHECK(!t.anyDown());

        // Nothing is left to say about it.
        CHECK(t.apply(touch({point(Phase::Move, 2)}), open).empty());
        CHECK(t.apply(touch({point(Phase::Up, 2)}), open).empty());
        CHECK(t.cancelAll().empty());
    }

    SECTION("Touch track — every frame is the whole screen");
    {
        TouchTrack t;
        t.apply(touch({point(Phase::Down, 0, 0.1f, 0.1f)}), open);
        TouchFrame f = t.apply(touch({point(Phase::Down, 1, 0.9f, 0.9f)}), open);
        CHECK_EQ(f.count, uint8_t(2));
        CHECK(contact(f, 0) && contact(f, 0)->edge == Edge::Move && contact(f, 0)->x == 0.1f);
        CHECK(contact(f, 1) && contact(f, 1)->edge == Edge::Down);
        // In the order of their ids.
        CHECK_EQ(f.contacts[0].id, uint8_t(0));
        CHECK_EQ(f.contacts[1].id, uint8_t(1));

        // One finger moves: the other is in the frame still, where it was.
        f = t.apply(touch({point(Phase::Move, 1, 0.8f, 0.8f)}), open);
        CHECK_EQ(f.count, uint8_t(2));
        CHECK(contact(f, 0) && contact(f, 0)->edge == Edge::Move && contact(f, 0)->x == 0.1f);
        CHECK(contact(f, 1) && contact(f, 1)->edge == Edge::Move && contact(f, 1)->x == 0.8f);

        // One lifts: in this frame once, as an up, then gone.
        f = t.apply(touch({point(Phase::Up, 0)}), open);
        CHECK_EQ(f.count, uint8_t(2));
        CHECK(contact(f, 0) && contact(f, 0)->edge == Edge::Up);
        CHECK(contact(f, 1) && contact(f, 1)->edge == Edge::Move);
        f = t.apply(touch({point(Phase::Move, 1, 0.7f, 0.7f)}), open);
        CHECK_EQ(f.count, uint8_t(1));
        CHECK(contact(f, 0) == nullptr);

        // The page cancels one: a cancel where it was, then gone.
        f = t.apply(touch({point(Phase::Cancel, 1, 0.2f, 0.2f)}), open);
        CHECK_EQ(f.count, uint8_t(1));
        CHECK(f.contacts[0].edge == Edge::Cancel);
        CHECK_EQ(f.contacts[0].x, 0.7f);
        CHECK(!t.anyDown());
    }

    SECTION("Touch track — no second down where the first never left");
    {
        TouchTrack t;
        t.apply(touch({point(Phase::Down, 4, 0.1f, 0.1f)}), open);
        const TouchFrame f = t.apply(touch({point(Phase::Down, 4, 0.2f, 0.2f)}), open);
        CHECK_EQ(f.count, uint8_t(1));
        CHECK(f.contacts[0].edge == Edge::Move);
        CHECK_EQ(f.contacts[0].x, 0.2f);
        // A move for a finger that never went down sends nothing.
        CHECK(t.apply(touch({point(Phase::Move, 5)}), open).empty());
        CHECK(t.apply(touch({point(Phase::Up, 5)}), open).empty());
    }

    SECTION("Touch track — one finger refused cancels them all, until each lifts");
    {
        TouchTrack t;
        // Finger 1 is over a window this viewer may not reach; finger 0 over
        // one it may.
        bool refuseOne = true;
        int asked = 0;
        const TouchTrack::Gate gate = [&](const InputEvent::TouchPoint& p) {
            ++asked;
            return !(refuseOne && p.id == 1);
        };
        TouchFrame f = t.apply(touch({point(Phase::Down, 0, 0.2f, 0.2f)}), gate);
        CHECK(f.contacts[0].edge == Edge::Down);
        CHECK(t.anyDown());

        // Finger 0 moves, finger 1 goes down where it may not: every contact
        // is cancelled, where it was, and finger 1 never goes down.
        f = t.apply(touch({point(Phase::Move, 0, 0.3f, 0.3f), point(Phase::Down, 1, 0.8f, 0.8f)}),
                    gate);
        CHECK_EQ(f.count, uint8_t(1));
        CHECK(f.contacts[0].edge == Edge::Cancel);
        CHECK_EQ(f.contacts[0].id, uint8_t(0));
        CHECK_EQ(f.contacts[0].x, 0.2f);
        CHECK(!t.anyDown());

        // Both stay dead, the window gone or not, and the gate is not even
        // asked for them: nothing more goes.
        refuseOne = false;
        asked = 0;
        CHECK(t.apply(touch({point(Phase::Move, 0, 0.4f, 0.4f)}), gate).empty());
        CHECK(t.apply(touch({point(Phase::Move, 1, 0.5f, 0.5f)}), gate).empty());
        CHECK(t.apply(touch({point(Phase::Move, 0), point(Phase::Move, 1)}), gate).empty());
        CHECK_EQ(asked, 0);
        CHECK(t.cancelAll().empty());

        // Lifted, finger 0 comes back as a new touch; finger 1 is still dead.
        CHECK(t.apply(touch({point(Phase::Up, 0)}), gate).empty());
        f = t.apply(touch({point(Phase::Down, 0, 0.6f, 0.6f)}), gate);
        CHECK_EQ(f.count, uint8_t(1));
        CHECK(f.contacts[0].edge == Edge::Down);
        f = t.apply(touch({point(Phase::Move, 0, 0.61f, 0.6f), point(Phase::Move, 1, 0.5f, 0.5f)}),
                    gate);
        CHECK_EQ(f.count, uint8_t(1));
        CHECK_EQ(f.contacts[0].id, uint8_t(0));
        CHECK(t.apply(touch({point(Phase::Up, 1)}), gate).count == 0);
    }

    SECTION("Touch track — two fingers down at once, one refused: neither goes down");
    {
        TouchTrack t;
        const TouchTrack::Gate gate = [](const InputEvent::TouchPoint& p) { return p.id != 1; };
        CHECK(t.apply(touch({point(Phase::Down, 0), point(Phase::Down, 1)}), gate).empty());
        CHECK(!t.anyDown());
        CHECK(t.apply(touch({point(Phase::Move, 0), point(Phase::Move, 1)}), open).empty());
        CHECK(t.apply(touch({point(Phase::Up, 0), point(Phase::Up, 1)}), open).empty());
        CHECK(t.apply(touch({point(Phase::Down, 0)}), open).count == 1);
    }

    SECTION("Touch track — a lift is never gated");
    {
        TouchTrack t;
        t.apply(touch({point(Phase::Down, 0)}), open);
        t.apply(touch({point(Phase::Down, 1)}), open);
        int asked = 0;
        const TouchTrack::Gate closed = [&](const InputEvent::TouchPoint&) {
            ++asked;
            return false;
        };
        const TouchFrame f = t.apply(touch({point(Phase::Up, 0), point(Phase::Cancel, 1)}), closed);
        CHECK_EQ(asked, 0);
        CHECK_EQ(f.count, uint8_t(2));
        CHECK(contact(f, 0) && contact(f, 0)->edge == Edge::Up);
        CHECK(contact(f, 1) && contact(f, 1)->edge == Edge::Cancel);
    }

    SECTION("Touch track — cancel all (stop, desktop switch, display change), then nothing");
    {
        TouchTrack t;
        t.apply(touch({point(Phase::Down, 0, 0.1f, 0.1f), point(Phase::Down, 3, 0.3f, 0.3f),
                       point(Phase::Down, 9, 0.9f, 0.9f)}),
                open);
        TouchFrame f = t.cancelAll();
        CHECK_EQ(f.count, uint8_t(3));
        for (uint8_t i = 0; i < f.count; ++i)
            CHECK(f.contacts[i].edge == Edge::Cancel);
        CHECK(contact(f, 3) && contact(f, 3)->x == 0.3f);
        CHECK(!t.anyDown());
        // Nothing more goes for those fingers: their moves and a second
        // cancel are empty, and their lift is only noted.
        CHECK(t.cancelAll().empty());
        CHECK(t.apply(touch({point(Phase::Move, 0), point(Phase::Move, 3), point(Phase::Move, 9)}),
                      open)
                  .empty());
        CHECK(t.apply(touch({point(Phase::Up, 0), point(Phase::Cancel, 3)}), open).empty());
        // A finger the page puts down afterwards is a new touch.
        f = t.apply(touch({point(Phase::Down, 0)}), open);
        CHECK_EQ(f.count, uint8_t(1));
        CHECK(f.contacts[0].edge == Edge::Down);
        // Finger 9 never lifted on the page: still dead.
        f = t.apply(touch({point(Phase::Move, 9, 0.5f, 0.5f)}), open);
        CHECK(f.empty());
    }

    SECTION("Touch track — cancelled by the device: the same state, no frame");
    {
        TouchTrack t;
        t.apply(touch({point(Phase::Down, 0), point(Phase::Down, 1)}), open);
        t.cancelledByDevice();
        CHECK(!t.anyDown());
        CHECK(t.cancelAll().empty());
        CHECK(t.apply(touch({point(Phase::Move, 0), point(Phase::Move, 1)}), open).empty());
        CHECK(t.apply(touch({point(Phase::Down, 2)}), open).count == 1);
    }

    SECTION("Touch track — ten fingers moving fast: bounded, nothing grows");
    {
        TouchTrack t;
        InputEvent down;
        down.type = InputEvent::Type::Touch;
        for (uint8_t id = 0; id < InputEvent::kTouchContacts; ++id)
            down.touches[down.touchCount++] = point(Phase::Down, id, id / 10.0f, 0.5f);
        TouchFrame f = t.apply(down, open);
        CHECK_EQ(f.count, uint8_t(10));
        bool bounded = true;
        bool whole = true;
        for (int round = 0; round < 10000; ++round) {
            InputEvent move;
            move.type = InputEvent::Type::Touch;
            for (uint8_t id = 0; id < InputEvent::kTouchContacts; ++id)
                move.touches[move.touchCount++] =
                    point(Phase::Move, id, id / 10.0f, (round % 100) / 100.0f);
            f = t.apply(move, open);
            bounded = bounded && f.count <= InputEvent::kTouchContacts;
            whole = whole && f.count == InputEvent::kTouchContacts;
        }
        CHECK(bounded);
        CHECK(whole);
        // One frame per message, of a fixed size: nothing in the track or the
        // frame is sized by what the page sends.
        CHECK(sizeof(TouchFrame) < 256);
        f = t.cancelAll();
        CHECK_EQ(f.count, uint8_t(10));
        CHECK(t.cancelAll().empty());
    }
}
