/*
 * MoonlightWeb — native capture & encoding engine, test suite.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>. GPLv3.
 */
#include "native_test_framework.h"

#if defined(_WIN32)
#include "input/windows/WinTouch.h"

#include <chrono>
#include <initializer_list>
#include <vector>
#endif

// The host's touch screen on Windows (issue #70): what each frame of fingers
// becomes as a synthetic pointer frame, and what keeps a finger held still
// alive. Read without making a device, so this runs on any Windows, one with
// no synthetic pointer included. The flags are InjectTouchInput's table; a
// wrong one is a touch that never starts, or one that never ends.

void run_win_touch_tests()
{
#if defined(_WIN32)
    using namespace mw::native;
    using namespace mw::native::input;
    using Edge = TouchContact::Edge;
    using std::chrono::milliseconds;

    const auto frameOf = [](std::initializer_list<TouchContact> contacts) {
        TouchFrame f;
        for (const TouchContact& c : contacts)
            f.contacts[f.count++] = c;
        return f;
    };
    const auto contactAt = [](Edge edge, uint8_t id, float x, float y, float pressure = 0.0f) {
        TouchContact c;
        c.edge = edge;
        c.id = id;
        c.x = x;
        c.y = y;
        c.pressure = pressure;
        return c;
    };
    const POINTER_FLAGS kDown = POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_DOWN;
    const POINTER_FLAGS kUpdate =
        POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_UPDATE;
    const POINTER_FLAGS kCancel = POINTER_FLAG_UP | POINTER_FLAG_CANCELED;

    SECTION("Windows touch — one frame, every contact with its own flags");
    {
        const WinTouchFrame w = winTouchFrame(
            frameOf({contactAt(Edge::Down, 0, 0.5f, 0.5f, 0.5f),
                     contactAt(Edge::Move, 3, 0.0f, 1.0f), contactAt(Edge::Up, 5, 1.0f, 0.0f),
                     contactAt(Edge::Cancel, 9, 0.25f, 0.25f)}),
            0, 0, 1920, 1080);
        CHECK_EQ(w.count, UINT32(4));
        CHECK_EQ(syntheticCount(w), UINT32(4));
        CHECK(syntheticFrames(w) == w.contacts.data());
        for (UINT32 i = 0; i < w.count; ++i) {
            CHECK_EQ(w.contacts[i].type, DWORD(PT_TOUCH));
            CHECK_EQ(w.contacts[i].touch.pointerInfo.pointerType, POINTER_INPUT_TYPE(PT_TOUCH));
        }
        const POINTER_INFO& down = w.contacts[0].touch.pointerInfo;
        CHECK_EQ(down.pointerId, UINT32(0));
        CHECK_EQ(down.pointerFlags, kDown);
        CHECK_EQ(down.ptPixelLocation.x, LONG(960));
        CHECK_EQ(down.ptPixelLocation.y, LONG(540));
        CHECK_EQ(down.ptPixelLocationRaw.x, LONG(960));
        const POINTER_INFO& move = w.contacts[1].touch.pointerInfo;
        CHECK_EQ(move.pointerId, UINT32(3));
        CHECK_EQ(move.pointerFlags, kUpdate);
        // The far edge is the display's last pixel, never the next screen's.
        CHECK_EQ(move.ptPixelLocation.x, LONG(0));
        CHECK_EQ(move.ptPixelLocation.y, LONG(1079));
        CHECK_EQ(w.contacts[2].touch.pointerInfo.pointerFlags, POINTER_FLAGS(POINTER_FLAG_UP));
        CHECK_EQ(w.contacts[2].touch.pointerInfo.ptPixelLocation.x, LONG(1919));
        CHECK_EQ(w.contacts[3].touch.pointerInfo.pointerFlags, kCancel);
        CHECK_EQ(w.contacts[3].touch.pointerInfo.pointerId, UINT32(9));
    }

    SECTION("Windows touch — a display left of the primary one");
    {
        const WinTouchFrame w =
            winTouchFrame(frameOf({contactAt(Edge::Down, 1, 0.5f, 0.5f)}), -1920, -200, 0, 880);
        CHECK_EQ(w.contacts[0].touch.pointerInfo.ptPixelLocation.x, LONG(-960));
        CHECK_EQ(w.contacts[0].touch.pointerInfo.ptPixelLocation.y, LONG(340));
        const WinTouchFrame edge =
            winTouchFrame(frameOf({contactAt(Edge::Move, 1, 1.0f, 1.0f)}), -1920, -200, 0, 880);
        CHECK_EQ(edge.contacts[0].touch.pointerInfo.ptPixelLocation.x, LONG(-1));
        CHECK_EQ(edge.contacts[0].touch.pointerInfo.ptPixelLocation.y, LONG(879));
    }

    SECTION("Windows touch — pressure only when the browser knew one");
    {
        const WinTouchFrame w = winTouchFrame(frameOf({contactAt(Edge::Down, 0, 0.5f, 0.5f, 0.5f),
                                                       contactAt(Edge::Move, 1, 0.5f, 0.5f, 1.0f),
                                                       contactAt(Edge::Move, 2, 0.5f, 0.5f, 0.0f),
                                                       contactAt(Edge::Up, 3, 0.5f, 0.5f, 0.7f)}),
                                              0, 0, 100, 100);
        CHECK_EQ(w.contacts[0].touch.pressure, UINT32(512));
        CHECK((w.contacts[0].touch.touchMask & TOUCH_MASK_PRESSURE) != 0);
        CHECK_EQ(w.contacts[1].touch.pressure, UINT32(1024));
        CHECK_EQ(w.contacts[2].touch.touchMask, TOUCH_MASK(TOUCH_MASK_NONE));
        CHECK_EQ(w.contacts[2].touch.pressure, UINT32(0));
        // An up carries none, whatever the browser said.
        CHECK_EQ(w.contacts[3].touch.touchMask, TOUCH_MASK(TOUCH_MASK_NONE));
        // No contact area and no orientation: the browser's are not a screen's.
        for (UINT32 i = 0; i < w.count; ++i) {
            CHECK((w.contacts[i].touch.touchMask & TOUCH_MASK_CONTACTAREA) == 0);
            CHECK((w.contacts[i].touch.touchMask & TOUCH_MASK_ORIENTATION) == 0);
            CHECK_EQ(w.contacts[i].touch.touchFlags, TOUCH_FLAGS(TOUCH_FLAG_NONE));
        }
    }

    SECTION("Windows touch — the cancel of every contact still down");
    {
        const WinTouchFrame w = winTouchFrame(
            frameOf({contactAt(Edge::Down, 0, 0.1f, 0.1f, 0.5f),
                     contactAt(Edge::Move, 4, 0.4f, 0.4f), contactAt(Edge::Up, 6, 0.6f, 0.6f)}),
            0, 0, 1000, 1000);
        const WinTouchFrame c = winTouchCancelFrame(w);
        CHECK_EQ(c.count, UINT32(2));
        CHECK_EQ(c.contacts[0].touch.pointerInfo.pointerId, UINT32(0));
        CHECK_EQ(c.contacts[0].touch.pointerInfo.pointerFlags, kCancel);
        CHECK_EQ(c.contacts[0].touch.pressure, UINT32(0));
        CHECK((c.contacts[0].touch.touchMask & TOUCH_MASK_PRESSURE) == 0);
        CHECK_EQ(c.contacts[0].touch.pointerInfo.ptPixelLocation.x, LONG(100));
        CHECK_EQ(c.contacts[1].touch.pointerInfo.pointerId, UINT32(4));
        CHECK_EQ(c.contacts[1].touch.pointerInfo.pointerFlags, kCancel);
        CHECK_EQ(winTouchCancelFrame(c).count, UINT32(0));
    }

    SECTION("Windows touch — a finger held still is sent again, the gate read for each");
    {
        using Clock = WinTouchRepeat::Clock;
        const Clock::time_point t0 = Clock::now();
        WinTouchRepeat r;
        bool lifted = false;
        int refuseX = -1;
        int asked = 0;
        const WinTouchRepeat::GateCheck gate = [&](int x, int) {
            ++asked;
            return x != refuseX;
        };

        // Nothing down: nothing to repeat.
        CHECK(!r.repeating());
        CHECK(r.wait(t0) == (milliseconds::max)());
        CHECK(r.tick(t0 + milliseconds(100), gate, lifted).empty());

        // Two down, one lifting in the same frame: only the two on the screen
        // are kept, as updates.
        r.sent(winTouchFrame(frameOf({contactAt(Edge::Down, 0, 0.1f, 0.5f, 0.5f),
                                      contactAt(Edge::Move, 1, 0.5f, 0.5f),
                                      contactAt(Edge::Up, 2, 0.9f, 0.5f)}),
                             0, 0, 1000, 1000),
               t0);
        CHECK(r.repeating());
        CHECK_EQ(r.held(), UINT32(2));
        CHECK(r.tick(t0 + milliseconds(20), gate, lifted).empty());
        CHECK(r.wait(t0 + milliseconds(20)) == milliseconds(30));

        std::vector<WinTouchFrame> out = r.tick(t0 + milliseconds(60), gate, lifted);
        CHECK(!lifted);
        CHECK_EQ(asked, 0); // not yet 250 ms
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].count, UINT32(2));
        CHECK_EQ(out[0].contacts[0].touch.pointerInfo.pointerFlags, kUpdate);
        CHECK_EQ(out[0].contacts[1].touch.pointerInfo.pointerFlags, kUpdate);
        CHECK_EQ(out[0].contacts[0].touch.pressure, UINT32(512));

        // At 250 ms the gate is read for each contact: both open.
        out = r.tick(t0 + milliseconds(260), gate, lifted);
        CHECK_EQ(asked, 2);
        CHECK(!lifted);
        CHECK_EQ(out.size(), size_t(1));

        // A window the viewer may not reach opens under contact 1 only:
        // every contact is cancelled, and nothing follows.
        refuseX = 500;
        out = r.tick(t0 + milliseconds(520), gate, lifted);
        CHECK(lifted);
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].count, UINT32(2));
        CHECK_EQ(out[0].contacts[0].touch.pointerInfo.pointerFlags, kCancel);
        CHECK_EQ(out[0].contacts[1].touch.pointerInfo.pointerFlags, kCancel);
        CHECK(!r.repeating());
        CHECK(r.tick(t0 + milliseconds(1000), gate, lifted).empty());
        CHECK(!lifted);
        CHECK(r.wait(t0 + milliseconds(1000)) == (milliseconds::max)());

        // A frame with nothing left on the screen repeats nothing.
        r.sent(winTouchFrame(frameOf({contactAt(Edge::Up, 0, 0.1f, 0.5f)}), 0, 0, 1000, 1000),
               t0 + milliseconds(1100));
        CHECK(!r.repeating());
        CHECK_EQ(r.held(), UINT32(0));
        r.sent(winTouchFrame(frameOf({contactAt(Edge::Cancel, 0, 0.1f, 0.5f)}), 0, 0, 1000, 1000),
               t0 + milliseconds(1200));
        CHECK(!r.repeating());
    }

    SECTION("Windows touch — ten contacts, fast: the repeat keeps one frame");
    {
        using Clock = WinTouchRepeat::Clock;
        const Clock::time_point t0 = Clock::now();
        WinTouchRepeat r;
        bool lifted = false;
        const WinTouchRepeat::GateCheck gate = [](int, int) { return true; };
        bool bounded = true;
        for (int round = 0; round < 10000; ++round) {
            TouchFrame f;
            for (uint8_t id = 0; id < InputEvent::kTouchContacts; ++id)
                f.contacts[f.count++] =
                    contactAt(round == 0 ? Edge::Down : Edge::Move, id, id / 10.0f, 0.5f);
            const WinTouchFrame w = winTouchFrame(f, 0, 0, 1920, 1080);
            bounded = bounded && w.count == InputEvent::kTouchContacts;
            r.sent(w, t0 + milliseconds(round));
            bounded = bounded && r.held() == InputEvent::kTouchContacts;
            // Every frame the page makes is sent at once: the repeat has
            // nothing waiting behind it.
            bounded = bounded && r.tick(t0 + milliseconds(round), gate, lifted).empty();
        }
        CHECK(bounded);
        const std::vector<WinTouchFrame> out = r.tick(t0 + milliseconds(10000 + 60), gate, lifted);
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].count, UINT32(10));
        CHECK(sizeof(WinTouchFrame) < 2048);
    }
#endif
}
