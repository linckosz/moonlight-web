/*
 * MoonlightWeb — native capture & encoding engine, test suite.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>. GPLv3.
 */
#include "native_test_framework.h"

#if defined(_WIN32)
#include "input/windows/WinTouch.h"

#include <chrono>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <regex>
#include <string>
#include <vector>

namespace {

// A touch injection that refuses every frame with the error it is given, as
// Windows would: the device keeps the first refusal's step and error.
class RefusingApi
{
public:
    static inline DWORD s_Error = 0;
    bool open(HMODULE, DWORD, ULONG, const char*, std::string&)
    {
        m_Open = true;
        return true;
    }
    bool inject(const mw::native::input::WinTouchFrame&)
    {
        ::SetLastError(s_Error);
        return false;
    }
    void close() { m_Open = false; }
    bool isOpen() const { return m_Open; }

private:
    bool m_Open = false;
};

class RefusingTouch
    : public mw::native::input::WinSyntheticDevice<mw::native::input::WinTouchRepeat, RefusingApi>
{
public:
    bool open()
    {
        std::string why;
        return openDevice(PT_TOUCH, 10, "touch screen", false, nullptr, why);
    }
};

} // namespace
#endif

// The host's touch screen on Windows (issue #70): the pixel each finger is
// put at, what each frame of fingers becomes as an InjectTouchInput frame,
// and what keeps a finger held still alive. Read without injecting, so this
// runs on any Windows. The flags are InjectTouchInput's table; a wrong one is
// a touch that never starts, or one that never ends.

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
    // A frame every contact of which has its pixel.
    const auto placeOn = [](const TouchFrame& f, int left, int top, int right, int bottom) {
        WinTouchFrame w;
        CHECK(winTouchFrame(f, left, top, right, bottom, w));
        return w;
    };

    SECTION("Windows touch — the gate's pixel is the pixel injected, on any display");
    {
        // Rectangles in physical pixels of the virtual desktop, as the capture
        // reports a display: one left of and above the primary, the origin
        // negative; the primary at 125 %, 2560x1440 physical; a second one at
        // 150 % right of it, 2562x1440 physical at 2560,0. The scale is in the
        // rectangle already, and nothing scales it again.
        struct Rect
        {
            int left, top, right, bottom;
        };
        const Rect displays[] = {{-1920, -1080, 0, 0}, {0, 0, 2560, 1440}, {2560, 0, 5122, 1440}};
        const float steps[] = {0.0f, 0.001f, 0.25f, 0.5f, 0.75f, 0.999f, 1.0f};
        bool same = true;
        bool inside = true;
        for (const Rect& d : displays) {
            for (float fx : steps) {
                for (float fy : steps) {
                    POINT gate{};
                    const bool placed =
                        touchPixelOnDisplay(d.left, d.top, d.right, d.bottom, fx, fy, gate);
                    WinTouchFrame w;
                    const bool framed = winTouchFrame(frameOf({contactAt(Edge::Down, 0, fx, fy)}),
                                                      d.left, d.top, d.right, d.bottom, w);
                    same = same && placed && framed && w.count == 1 &&
                           w.contacts[0].pointerInfo.ptPixelLocation.x == gate.x &&
                           w.contacts[0].pointerInfo.ptPixelLocation.y == gate.y;
                    inside = inside && gate.x >= d.left && gate.x < d.right && gate.y >= d.top &&
                             gate.y < d.bottom;
                }
            }
        }
        CHECK(same);
        CHECK(inside);
        // The 150 % display: its middle and its corners are its own pixels,
        // never the primary's.
        POINT p{};
        CHECK(touchPixelOnDisplay(2560, 0, 5122, 1440, 0.5f, 0.5f, p));
        CHECK_EQ(p.x, LONG(3841));
        CHECK_EQ(p.y, LONG(720));
        CHECK(touchPixelOnDisplay(2560, 0, 5122, 1440, 0.0f, 0.0f, p));
        CHECK_EQ(p.x, LONG(2560));
        CHECK_EQ(p.y, LONG(0));
        CHECK(touchPixelOnDisplay(2560, 0, 5122, 1440, 1.0f, 1.0f, p));
        CHECK_EQ(p.x, LONG(5121));
        CHECK_EQ(p.y, LONG(1439));
        // The display left of and above the primary.
        CHECK(touchPixelOnDisplay(-1920, -1080, 0, 0, 0.0f, 0.0f, p));
        CHECK_EQ(p.x, LONG(-1920));
        CHECK_EQ(p.y, LONG(-1080));
        CHECK(touchPixelOnDisplay(-1920, -1080, 0, 0, 1.0f, 1.0f, p));
        CHECK_EQ(p.x, LONG(-1));
        CHECK_EQ(p.y, LONG(-1));
    }

    SECTION("Windows touch — no pixel, no contact: dropped, never moved to an edge");
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        const float bad[] = {-0.001f, 1.001f, -1.0f, 2.0f, nan, inf, -inf};
        POINT p{77, 88};
        bool refused = true;
        for (float v : bad) {
            refused = refused && !touchPixelOnDisplay(0, 0, 1920, 1080, v, 0.5f, p);
            refused = refused && !touchPixelOnDisplay(0, 0, 1920, 1080, 0.5f, v, p);
        }
        CHECK(refused);
        // Nothing written for a refused finger.
        CHECK_EQ(p.x, LONG(77));
        CHECK_EQ(p.y, LONG(88));
        // No display yet, or an inverted one.
        CHECK(!touchPixelOnDisplay(0, 0, 0, 0, 0.5f, 0.5f, p));
        CHECK(!touchPixelOnDisplay(100, 0, 50, 10, 0.5f, 0.5f, p));
        CHECK(!touchPixelOnDisplay(0, 100, 10, 50, 0.5f, 0.5f, p));
        // One contact with no pixel drops the whole frame, the others with
        // it, and nothing stale is left in it.
        WinTouchFrame w;
        w.count = 3;
        CHECK(!winTouchFrame(
            frameOf({contactAt(Edge::Move, 0, 0.5f, 0.5f), contactAt(Edge::Down, 1, 1.5f, 0.5f)}),
            0, 0, 1920, 1080, w));
        CHECK_EQ(w.count, UINT32(0));
        CHECK(!winTouchFrame(frameOf({contactAt(Edge::Down, 0, 0.5f, 0.5f)}), 0, 0, 0, 0, w));
        CHECK_EQ(w.count, UINT32(0));
    }

    SECTION("Windows touch — one frame, every contact with its own flags");
    {
        const WinTouchFrame w = placeOn(
            frameOf({contactAt(Edge::Down, 0, 0.5f, 0.5f, 0.5f),
                     contactAt(Edge::Move, 3, 0.0f, 1.0f), contactAt(Edge::Up, 5, 1.0f, 0.0f),
                     contactAt(Edge::Cancel, 9, 0.25f, 0.25f)}),
            0, 0, 1920, 1080);
        CHECK_EQ(w.count, UINT32(4));
        CHECK_EQ(syntheticCount(w), UINT32(4));
        for (UINT32 i = 0; i < w.count; ++i) {
            CHECK_EQ(w.contacts[i].pointerInfo.pointerType, POINTER_INPUT_TYPE(PT_TOUCH));
        }
        const POINTER_INFO& down = w.contacts[0].pointerInfo;
        CHECK_EQ(down.pointerId, UINT32(0));
        CHECK_EQ(down.pointerFlags, kDown);
        CHECK_EQ(down.ptPixelLocation.x, LONG(960));
        CHECK_EQ(down.ptPixelLocation.y, LONG(540));
        CHECK_EQ(down.ptPixelLocationRaw.x, LONG(0));
        CHECK_EQ(down.ptPixelLocationRaw.y, LONG(0));
        const POINTER_INFO& move = w.contacts[1].pointerInfo;
        CHECK_EQ(move.pointerId, UINT32(3));
        CHECK_EQ(move.ptPixelLocationRaw.x, LONG(0));
        CHECK_EQ(move.pointerFlags, kUpdate);
        // The far edge is the display's last pixel, never the next screen's.
        CHECK_EQ(move.ptPixelLocation.x, LONG(0));
        CHECK_EQ(move.ptPixelLocation.y, LONG(1079));
        CHECK_EQ(w.contacts[2].pointerInfo.pointerFlags, POINTER_FLAGS(POINTER_FLAG_UP));
        CHECK_EQ(w.contacts[2].pointerInfo.ptPixelLocation.x, LONG(1919));
        CHECK_EQ(w.contacts[3].pointerInfo.pointerFlags, kCancel);
        CHECK_EQ(w.contacts[3].pointerInfo.pointerId, UINT32(9));
    }

    SECTION("Windows touch — a display left of the primary one");
    {
        const WinTouchFrame w =
            placeOn(frameOf({contactAt(Edge::Down, 1, 0.5f, 0.5f)}), -1920, -200, 0, 880);
        CHECK_EQ(w.contacts[0].pointerInfo.ptPixelLocation.x, LONG(-960));
        CHECK_EQ(w.contacts[0].pointerInfo.ptPixelLocation.y, LONG(340));
        const WinTouchFrame edge =
            placeOn(frameOf({contactAt(Edge::Move, 1, 1.0f, 1.0f)}), -1920, -200, 0, 880);
        CHECK_EQ(edge.contacts[0].pointerInfo.ptPixelLocation.x, LONG(-1));
        CHECK_EQ(edge.contacts[0].pointerInfo.ptPixelLocation.y, LONG(879));
    }

    SECTION("Windows touch — pressure only when the browser knew one");
    {
        const WinTouchFrame w = placeOn(frameOf({contactAt(Edge::Down, 0, 0.5f, 0.5f, 0.5f),
                                                 contactAt(Edge::Move, 1, 0.5f, 0.5f, 1.0f),
                                                 contactAt(Edge::Move, 2, 0.5f, 0.5f, 0.0f),
                                                 contactAt(Edge::Up, 3, 0.5f, 0.5f, 0.7f)}),
                                        0, 0, 100, 100);
        CHECK_EQ(w.contacts[0].pressure, UINT32(512));
        CHECK((w.contacts[0].touchMask & TOUCH_MASK_PRESSURE) != 0);
        CHECK_EQ(w.contacts[1].pressure, UINT32(1024));
        CHECK_EQ(w.contacts[2].touchMask, TOUCH_MASK(TOUCH_MASK_NONE));
        CHECK_EQ(w.contacts[2].pressure, UINT32(0));
        // An up carries none, whatever the browser said.
        CHECK_EQ(w.contacts[3].touchMask, TOUCH_MASK(TOUCH_MASK_NONE));
        // No contact area and no orientation: the browser's are not a screen's.
        for (UINT32 i = 0; i < w.count; ++i) {
            CHECK((w.contacts[i].touchMask & TOUCH_MASK_CONTACTAREA) == 0);
            CHECK((w.contacts[i].touchMask & TOUCH_MASK_ORIENTATION) == 0);
            CHECK_EQ(w.contacts[i].touchFlags, TOUCH_FLAGS(TOUCH_FLAG_NONE));
        }
    }

    SECTION("Windows touch — the cancel of every contact still down");
    {
        const WinTouchFrame w = placeOn(
            frameOf({contactAt(Edge::Down, 0, 0.1f, 0.1f, 0.5f),
                     contactAt(Edge::Move, 4, 0.4f, 0.4f), contactAt(Edge::Up, 6, 0.6f, 0.6f)}),
            0, 0, 1000, 1000);
        const WinTouchFrame c = winTouchCancelFrame(w);
        CHECK_EQ(c.count, UINT32(2));
        CHECK_EQ(c.contacts[0].pointerInfo.pointerId, UINT32(0));
        CHECK_EQ(c.contacts[0].pointerInfo.pointerFlags, kCancel);
        CHECK_EQ(c.contacts[0].pressure, UINT32(0));
        CHECK((c.contacts[0].touchMask & TOUCH_MASK_PRESSURE) == 0);
        CHECK_EQ(c.contacts[0].pointerInfo.ptPixelLocation.x, LONG(100));
        CHECK_EQ(c.contacts[1].pointerInfo.pointerId, UINT32(4));
        CHECK_EQ(c.contacts[1].pointerInfo.pointerFlags, kCancel);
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
        r.sent(placeOn(frameOf({contactAt(Edge::Down, 0, 0.1f, 0.5f, 0.5f),
                                contactAt(Edge::Move, 1, 0.5f, 0.5f),
                                contactAt(Edge::Up, 2, 0.9f, 0.5f)}),
                       0, 0, 1000, 1000),
               t0);
        CHECK(r.repeating());
        CHECK_EQ(r.held(), UINT32(2));
        // What cancelHeld() sends for a frame that cannot be placed: the two
        // on the screen, where Windows last had them.
        const WinTouchFrame held = r.cancelFrame();
        CHECK_EQ(held.count, UINT32(2));
        CHECK_EQ(held.contacts[0].pointerInfo.pointerFlags, kCancel);
        CHECK_EQ(held.contacts[0].pointerInfo.ptPixelLocation.x, LONG(100));
        CHECK_EQ(held.contacts[1].pointerInfo.pointerFlags, kCancel);
        CHECK_EQ(held.contacts[1].pointerInfo.ptPixelLocation.x, LONG(500));
        CHECK(r.tick(t0 + milliseconds(20), gate, lifted).empty());
        CHECK(r.wait(t0 + milliseconds(20)) == milliseconds(30));

        std::vector<WinTouchFrame> out = r.tick(t0 + milliseconds(60), gate, lifted);
        CHECK(!lifted);
        CHECK_EQ(asked, 0); // not yet 250 ms
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].count, UINT32(2));
        CHECK_EQ(out[0].contacts[0].pointerInfo.pointerFlags, kUpdate);
        CHECK_EQ(out[0].contacts[1].pointerInfo.pointerFlags, kUpdate);
        CHECK_EQ(out[0].contacts[0].pressure, UINT32(512));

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
        CHECK_EQ(out[0].contacts[0].pointerInfo.pointerFlags, kCancel);
        CHECK_EQ(out[0].contacts[1].pointerInfo.pointerFlags, kCancel);
        CHECK(!r.repeating());
        CHECK(r.tick(t0 + milliseconds(1000), gate, lifted).empty());
        CHECK(!lifted);
        CHECK(r.wait(t0 + milliseconds(1000)) == (milliseconds::max)());

        // A frame with nothing left on the screen repeats nothing.
        r.sent(placeOn(frameOf({contactAt(Edge::Up, 0, 0.1f, 0.5f)}), 0, 0, 1000, 1000),
               t0 + milliseconds(1100));
        CHECK(!r.repeating());
        CHECK_EQ(r.held(), UINT32(0));
        r.sent(placeOn(frameOf({contactAt(Edge::Cancel, 0, 0.1f, 0.5f)}), 0, 0, 1000, 1000),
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
            const WinTouchFrame w = placeOn(f, 0, 0, 1920, 1080);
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

    SECTION("Windows touch — the step of a frame: DOWN, UPDATE, UP");
    {
        CHECK(std::strcmp(syntheticStep(placeOn(frameOf({contactAt(Edge::Down, 0, 0.5f, 0.5f)}),
                                                0, 0, 1000, 1000)),
                          "DOWN") == 0);
        CHECK(std::strcmp(syntheticStep(placeOn(frameOf({contactAt(Edge::Move, 0, 0.5f, 0.5f)}),
                                                0, 0, 1000, 1000)),
                          "UPDATE") == 0);
        CHECK(std::strcmp(syntheticStep(placeOn(frameOf({contactAt(Edge::Up, 0, 0.5f, 0.5f)}),
                                                0, 0, 1000, 1000)),
                          "UP") == 0);
        CHECK(std::strcmp(syntheticStep(placeOn(
                              frameOf({contactAt(Edge::Cancel, 0, 0.5f, 0.5f)}), 0, 0, 1000, 1000)),
                          "UP") == 0);
        // One finger comes down while another moves: the frame is a down.
        CHECK(std::strcmp(syntheticStep(placeOn(frameOf({contactAt(Edge::Move, 0, 0.2f, 0.5f),
                                                         contactAt(Edge::Down, 1, 0.8f, 0.5f)}),
                                                0, 0, 1000, 1000)),
                          "DOWN") == 0);
    }

    SECTION("Windows touch — a refused frame: the first one's step and error, kept once");
    {
        RefusingTouch touch;
        CHECK(touch.open());
        CHECK(touch.refusedNote().empty());
        CHECK(touch.firstRefusedStep() == nullptr);

        RefusingApi::s_Error = 87;
        CHECK(!touch.send(
            placeOn(frameOf({contactAt(Edge::Down, 0, 0.5f, 0.5f)}), 0, 0, 1000, 1000)));
        // A later refusal, with another error, leaves the first one as it was.
        RefusingApi::s_Error = 5;
        CHECK(!touch.send(
            placeOn(frameOf({contactAt(Edge::Move, 0, 0.6f, 0.5f)}), 0, 0, 1000, 1000)));
        CHECK_EQ(touch.refused(), uint64_t(2));
        CHECK(touch.firstRefusedStep() != nullptr &&
              std::strcmp(touch.firstRefusedStep(), "DOWN") == 0);
        CHECK_EQ(touch.firstRefusedError(), DWORD(87));
        // The count, the step and one number: nothing of where the finger was.
        CHECK_EQ(touch.refusedNote(),
                 std::string(", 2 frame(s) refused by Windows (the first at DOWN, error 87)"));
        touch.close();
        CHECK(touch.refusedNote() ==
              std::string(", 2 frame(s) refused by Windows (the first at DOWN, error 87)"));
    }

    // The contacts that come down in a frame: the down edge only.
    {
        WinTouchFrame f;
        CHECK_EQ(winTouchDowns(f), uint64_t(0));
        CHECK(winTouchFrame(
            frameOf({contactAt(Edge::Down, 0, 0.1f, 0.1f), contactAt(Edge::Move, 1, 0.2f, 0.2f),
                     contactAt(Edge::Down, 2, 0.3f, 0.3f), contactAt(Edge::Up, 3, 0.4f, 0.4f)}),
            0, 0, 1000, 1000, f));
        CHECK_EQ(winTouchDowns(f), uint64_t(2));
        CHECK_EQ(winTouchDowns(winTouchCancelFrame(f)), uint64_t(0));
    }

    // The let-go tally: zero at start, each counter on its own, and a note of
    // integers and fixed words that could never carry a point.
    {
        WinTouchTally tally;
        const std::string zero = tally.note();
        CHECK_EQ(zero, std::string("; touch events received 0; frames built 0; "
                                   "gate refusals off the user's desktop 0; "
                                   "gate refusals for an unknown contact 0; "
                                   "page frames accepted by Windows 0; contacts down 0; "
                                   "down on the captured display 0; "
                                   "down off the captured display 0; window under the finger 0; "
                                   "no window under the finger 0"));
        std::atomic<uint64_t>* counters[] = {
            &tally.events,      &tally.frames,    &tally.gateDesktop, &tally.gateId,
            &tally.accepted,    &tally.downs,     &tally.onDisplay,   &tally.offDisplay,
            &tally.windowFound, &tally.windowNone};
        // Each counter moves its own number only: a distinct count for each.
        uint64_t n = 1;
        for (std::atomic<uint64_t>* c : counters)
            WinTouchTally::add(*c, n++);
        const std::string note = tally.note();
        CHECK_EQ(note, std::string("; touch events received 1; frames built 2; "
                                   "gate refusals off the user's desktop 3; "
                                   "gate refusals for an unknown contact 4; "
                                   "page frames accepted by Windows 5; contacts down 6; "
                                   "down on the captured display 7; "
                                   "down off the captured display 8; window under the finger 9; "
                                   "no window under the finger 10"));
        for (const std::string& s : {zero, note}) {
            CHECK(std::regex_match(s, std::regex("[a-zA-Z' ;0-9]+")));
            CHECK(!std::regex_search(s, std::regex("[0-9]\\s*[,x]\\s*[0-9]|-[0-9]")));
        }
        WinTouchTally::add(tally.events, (std::numeric_limits<uint64_t>::max)() - 1);
        CHECK(tally.note().find("received 18446744073709551615;") != std::string::npos);
        tally.reset();
        CHECK_EQ(tally.note(), zero);
    }
#endif
}
