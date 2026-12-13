/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A shared feed on a GameStream host (streaming/FeedInputReplay.h,
 * streaming/FeedSunshine.h): each subscriber's input checked once more
 * against the rights the server gave it, then played; what a subscriber holds
 * let go of when it goes or its rights go down, a key another still holds
 * staying down; everything let go of when the feed ends; nothing pressed
 * again in a session that follows a dropped one; the app started or joined,
 * never ended.
 */
#include "test_framework.h"
#include "mw/native/FeedInput.h"
#include "streaming/FeedInputReplay.h"
#include "streaming/FeedSunshine.h"

#include <string>
#include <type_traits>
#include <vector>

namespace feed = mw::native::feed;

namespace {

/// What reached the host, one line per call.
class FakeSink : public FeedInputReplay::Sink
{
public:
    std::vector<std::string> calls;

    void key(short keyCode, bool down, char, char, bool) override
    {
        calls.push_back((down ? "keydown " : "keyup ") + std::to_string(keyCode));
    }
    void mouseMove(short, short) override { calls.push_back("move"); }
    void mousePosition(short, short, short, short) override { calls.push_back("position"); }
    void mouseButton(bool down, int button, bool) override
    {
        calls.push_back((down ? "buttondown " : "buttonup ") + std::to_string(button));
    }
    void scroll(short) override { calls.push_back("scroll"); }
    void hscroll(short) override { calls.push_back("hscroll"); }
    void text(const QString& text) override { calls.push_back("text " + text.toStdString()); }
    void pen(const PenEvent& e) override { calls.push_back("pen " + std::to_string(e.eventType)); }
    void lockKeys(bool, bool, bool) override { calls.push_back("locks"); }
    void padArrival(int number, uint16_t mask, uint8_t, bool) override
    {
        calls.push_back("padon " + std::to_string(number) + " mask " + std::to_string(mask));
    }
    void padState(int number, uint16_t mask, uint32_t buttons, uint8_t, uint8_t, int16_t leftX,
                  int16_t, int16_t, int16_t) override
    {
        const bool rest = buttons == 0 && leftX == 0;
        calls.push_back((rest ? "padrest " : "padstate ") + std::to_string(number) + " mask " +
                        std::to_string(mask));
    }
    void padRemoval(int number, uint16_t mask) override
    {
        calls.push_back("padoff " + std::to_string(number) + " mask " + std::to_string(mask));
    }

    int count(const std::string& call) const
    {
        int n = 0;
        for (const auto& c : calls)
            if (c == call) ++n;
        return n;
    }
};

feed::InputRecord key(short code, bool down, bool hold = false)
{
    feed::InputRecord r;
    r.type = feed::InputType::Key;
    r.keyCode = code;
    r.down = down;
    r.hold = hold;
    return r;
}

feed::InputRecord button(int b, bool down)
{
    feed::InputRecord r;
    r.type = feed::InputType::MouseButton;
    r.button = static_cast<uint8_t>(b);
    r.down = down;
    return r;
}

feed::InputRecord pen(uint8_t event)
{
    feed::InputRecord r;
    r.type = feed::InputType::Pen;
    r.penEvent = event;
    r.penX = 0.5f;
    r.penY = 0.5f;
    return r;
}

feed::InputRecord ofType(feed::InputType type)
{
    feed::InputRecord r;
    r.type = type;
    if (type == feed::InputType::Text) r.text = "a";
    if (type == feed::InputType::MouseButton) r.button = 1;
    if (type == feed::InputType::MousePos) r.refW = r.refH = 100;
    return r;
}

feed::InputRecord pad(feed::InputType type, uint8_t index, uint32_t buttons = 0)
{
    feed::InputRecord r;
    r.type = type;
    r.pad = index;
    r.padButtons = buttons;
    r.padType = 1;
    r.padRumble = true;
    return r;
}

int countPrefix(const std::vector<std::string>& calls, const std::string& prefix)
{
    int n = 0;
    for (const auto& c : calls)
        if (c.rfind(prefix, 0) == 0) ++n;
    return n;
}

/// Whether a launcher could end an app: it must not.
template <class T, class = void> struct HasQuit : std::false_type
{};
template <class T> struct HasQuit<T, std::void_t<decltype(&T::quit)>> : std::true_type
{};
template <class T, class = void> struct HasCancel : std::false_type
{};
template <class T> struct HasCancel<T, std::void_t<decltype(&T::cancel)>> : std::true_type
{};

constexpr auto Full = feed::Rights::Full;
constexpr auto Pad = feed::Rights::Pad;
constexpr auto Watch = feed::Rights::Watch;
constexpr auto Desk = feed::Rights::Desk;
constexpr auto Arrival = feed::InputType::PadArrival;
constexpr auto State = feed::InputType::PadState;
constexpr auto Removal = feed::InputType::PadRemoval;

} // namespace

void run_feed_replay_tests()
{
    SECTION("Feed replay — a key held, let go of, reaches the host once each way");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, key(0x41, true));
        replay.input(1, Full, false, key(0x41, false));
        CHECK_EQ(sink.count("keydown 65"), 1);
        CHECK_EQ(sink.count("keyup 65"), 1);
        CHECK(!replay.holds(1));
        CHECK_EQ(replay.heldOnHost(), 0);
    }

    SECTION("Feed replay — a key two subscribers hold stays down until both let go");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, key(0x10, true));
        replay.input(2, Full, false, key(0x10, true));
        replay.input(1, Full, false, key(0x10, false));
        CHECK_EQ(sink.count("keyup 16"), 0);
        replay.leave(1);
        CHECK_EQ(sink.count("keyup 16"), 0);
        replay.input(2, Full, false, key(0x10, false));
        CHECK_EQ(sink.count("keyup 16"), 1);
    }

    SECTION("Feed replay — a release of what the subscriber did not hold presses nothing");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(2, Full, false, key(0x20, true));
        replay.input(1, Full, false, key(0x20, false));
        replay.input(1, Full, false, button(1, false));
        CHECK_EQ(sink.count("keyup 32"), 0);
        CHECK_EQ(sink.count("buttonup 1"), 0);
        CHECK_EQ(int(replay.stray()), 2);
        CHECK(replay.holds(2));
    }

    SECTION("Feed replay — a subscriber that goes lets go of what it alone held");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, key(0x41, true));
        replay.input(1, Full, false, button(1, true));
        replay.input(2, Full, false, button(1, true));
        replay.input(2, Full, false, key(0x42, true));
        replay.leave(1);
        CHECK_EQ(sink.count("keyup 65"), 1);
        CHECK_EQ(sink.count("buttonup 1"), 0); // still held by 2
        CHECK_EQ(sink.count("keyup 66"), 0);
        CHECK(!replay.holds(1));
        CHECK(replay.holds(2));
    }

    SECTION("Feed replay — a release without hold keeps what is held on purpose");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, key(0x57, true, true)); // W, held in gaming mode
        replay.input(1, Full, false, key(0x41, true));
        feed::InputRecord release = ofType(feed::InputType::Release);
        release.includeHold = false;
        replay.input(1, Full, false, release);
        CHECK_EQ(sink.count("keyup 65"), 1);
        CHECK_EQ(sink.count("keyup 87"), 0);
        release.includeHold = true;
        replay.input(1, Full, false, release);
        CHECK_EQ(sink.count("keyup 87"), 1);
        CHECK(!replay.holds(1));
    }

    SECTION("Feed replay — rights lowered: what the subscriber held is let go of");
    {
        // What the feed does on FeedPublisher::rightsLowered.
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, key(0x41, true, true));
        replay.input(1, Full, false, button(2, true));
        replay.release(1, true);
        CHECK_EQ(sink.count("keyup 65"), 1);
        CHECK_EQ(sink.count("buttonup 2"), 1);
        // Its page's late release, under its new rights: nothing more.
        replay.input(1, Pad, false, key(0x41, false));
        CHECK_EQ(sink.count("keyup 65"), 1);
    }

    SECTION("Feed replay — the policy is checked once more: an input out of class is dropped");
    {
        const feed::InputType kinds[] = {
            feed::InputType::Key,         feed::InputType::MouseMove, feed::InputType::MousePos,
            feed::InputType::MouseButton, feed::InputType::Scroll,    feed::InputType::HScroll,
            feed::InputType::Text,        feed::InputType::Pen,       feed::InputType::LockKeys,
            feed::InputType::PadArrival,  feed::InputType::PadState,  feed::InputType::PadRemoval};
        for (feed::InputType kind : kinds) {
            FakeSink sink;
            FeedInputReplay replay(sink);
            replay.input(1, Watch, false, ofType(kind));
            CHECK(sink.calls.empty());
            CHECK_EQ(int(replay.refused()), 1);
        }
        // A pad-only subscriber: keyboard, mouse, text and pen sent straight
        // to the pipe are dropped here as well.
        for (feed::InputType kind : kinds) {
            const bool pad = kind == feed::InputType::PadArrival ||
                             kind == feed::InputType::PadState ||
                             kind == feed::InputType::PadRemoval;
            FakeSink sink;
            FeedInputReplay replay(sink);
            replay.input(1, Pad, false, ofType(kind));
            if (!pad) CHECK(sink.calls.empty());
            CHECK_EQ(int(replay.refused()), pad ? 0 : 1);
        }
        // A keyboard-and-mouse subscriber without pads: its pads sent straight
        // to the pipe are dropped here as well, the rest passes.
        for (feed::InputType kind : kinds) {
            const bool isPad = feed::isPad(kind);
            FakeSink sink;
            FeedInputReplay replay(sink);
            replay.input(1, Desk, false, ofType(kind));
            CHECK_EQ(int(replay.refused()), isPad ? 1 : 0);
            if (isPad) CHECK(sink.calls.empty());
        }
        CHECK(!FeedInputReplay::policyFor(Desk, false).gamepad);
        CHECK(FeedInputReplay::policyFor(Desk, false).keyboardMouse);
        // The policy a class stands for.
        CHECK(!FeedInputReplay::policyFor(Watch, false).gamepad);
        CHECK(!FeedInputReplay::policyFor(Watch, false).keyboardMouse);
        CHECK(FeedInputReplay::policyFor(Pad, false).gamepad);
        CHECK(!FeedInputReplay::policyFor(Pad, false).keyboardMouse);
        CHECK(FeedInputReplay::policyFor(Full, false).gamepad);
        CHECK(FeedInputReplay::policyFor(Full, false).keyboardMouse);
        CHECK(!FeedInputReplay::policyFor(Full, false).hid);
        CHECK(!FeedInputReplay::policyFor(Full, false).plainHttp);
    }

    SECTION("Feed replay — a full subscriber's input reaches the host");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, ofType(feed::InputType::MouseMove));
        replay.input(1, Full, false, ofType(feed::InputType::MousePos));
        replay.input(1, Full, false, ofType(feed::InputType::Scroll));
        replay.input(1, Full, false, ofType(feed::InputType::HScroll));
        replay.input(1, Full, false, ofType(feed::InputType::Text));
        replay.input(1, Full, false, ofType(feed::InputType::LockKeys));
        CHECK_EQ(sink.count("move"), 1);
        CHECK_EQ(sink.count("position"), 1);
        CHECK_EQ(sink.count("scroll"), 1);
        CHECK_EQ(sink.count("hscroll"), 1);
        CHECK_EQ(sink.count("text a"), 1);
        CHECK_EQ(sink.count("locks"), 1);
        CHECK_EQ(int(replay.refused()), 0);
    }

    SECTION("Feed replay — pads: the feed numbers them, a page's index is only its own key");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        // Two subscribers each say their pad 0: two host numbers, one mask.
        replay.input(1, Full, false, pad(Arrival, 0));
        replay.input(2, Pad, false, pad(Arrival, 0));
        CHECK_EQ(sink.count("padon 0 mask 1"), 1);
        CHECK_EQ(sink.count("padon 1 mask 3"), 1);
        CHECK_EQ(replay.padsOnHost(), 2);
        // Each moves its own pad only.
        replay.input(2, Pad, false, pad(State, 0, 0x1000));
        CHECK_EQ(sink.count("padstate 1 mask 3"), 1);
        CHECK_EQ(sink.count("padstate 0 mask 3"), 0);
        // An index the subscriber never announced: dropped, counted.
        replay.input(2, Pad, false, pad(State, 1, 0x1000));
        replay.input(2, Pad, false, pad(Removal, 3));
        CHECK_EQ(int(replay.padsRefused()), 2);
        // Its pad goes: back at rest, then off, its number free again.
        replay.input(2, Pad, false, pad(Removal, 0));
        CHECK_EQ(sink.count("padrest 1 mask 3"), 1);
        CHECK_EQ(sink.count("padoff 1 mask 1"), 1);
        replay.input(3, Full, false, pad(Arrival, 2));
        CHECK_EQ(sink.count("padon 1 mask 3"), 2);
        int id = -1;
        uint8_t index = 9;
        CHECK(replay.padOwner(1, &id, &index));
        CHECK_EQ(id, 3);
        CHECK_EQ(int(index), 2);
        CHECK(!replay.padOwner(5, &id, &index));
        CHECK(!replay.padOwner(16, &id, &index));
        CHECK(!replay.padOwner(-1, &id, &index));
    }

    SECTION("Feed replay — pads: an index past 3 is dropped; the same pad said again is one");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        // Past the pipe's reading, read again here: 4 and 255 are no index.
        replay.input(1, Full, false, pad(Arrival, 4));
        replay.input(1, Full, false, pad(Arrival, 255));
        replay.input(1, Full, false, pad(State, 255, 1));
        CHECK_EQ(int(replay.padsRefused()), 3);
        CHECK_EQ(replay.padsOnHost(), 0);
        CHECK(sink.calls.empty());
        // Five arrivals of one index: one number, announced again each time.
        for (int i = 0; i < 5; ++i)
            replay.input(1, Full, false, pad(Arrival, 0));
        CHECK_EQ(replay.padsOnHost(), 1);
        CHECK_EQ(sink.count("padon 0 mask 1"), 5);
        CHECK_EQ(countPrefix(sink.calls, "padon 1 "), 0);
    }

    SECTION("Feed replay — pads: four a subscriber, sixteen on the host");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        for (uint8_t i = 0; i < 4; ++i)
            replay.input(1, Full, false, pad(Arrival, i));
        CHECK_EQ(replay.padsOnHost(), 4);
        // A fifth of the same subscriber: there is no fifth index to say.
        CHECK_EQ(int(feed::kMaxPadsPerSubscriber), 4);
        // Four subscribers more: twelve pads more, then the host is full.
        for (int sub = 2; sub <= 4; ++sub)
            for (uint8_t i = 0; i < 4; ++i)
                replay.input(sub, Full, false, pad(Arrival, i));
        CHECK_EQ(replay.padsOnHost(), 16);
        replay.input(5, Full, false, pad(Arrival, 0));
        CHECK_EQ(replay.padsOnHost(), 16);
        CHECK_EQ(int(replay.padsRefused()), 1);
        // One gone: its four numbers free for the one refused.
        replay.leave(2);
        CHECK_EQ(replay.padsOnHost(), 12);
        replay.input(5, Full, false, pad(Arrival, 0));
        CHECK_EQ(replay.padsOnHost(), 13);
    }

    SECTION("Feed replay — Full to Desk: the pad is taken off, its next state reaches nothing");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, pad(Arrival, 0));
        replay.input(1, Full, false, pad(State, 0, 0x1000));
        CHECK(replay.holds(1));
        // What the feed does on FeedPublisher::rightsLowered, to Desk.
        replay.lowered(1, Desk);
        CHECK_EQ(sink.count("padrest 0 mask 1"), 1);
        CHECK_EQ(sink.count("padoff 0 mask 0"), 1);
        CHECK_EQ(replay.padsOnHost(), 0);
        CHECK(!replay.holds(1));
        // Its page goes on sending, under its new rights: 0 at the sink.
        const size_t before = sink.calls.size();
        replay.input(1, Desk, false, pad(State, 0, 0x1000));
        replay.input(1, Desk, false, pad(Arrival, 0));
        CHECK_EQ(sink.calls.size(), before);
        CHECK_EQ(int(replay.refused()), 2);
        // To Watch the same.
        replay.input(2, Full, false, pad(Arrival, 0));
        replay.lowered(2, Watch);
        CHECK_EQ(replay.padsOnHost(), 0);
        // Full to Pad keeps the pad, at rest; the keys go.
        replay.input(3, Full, false, pad(Arrival, 1));
        replay.input(3, Full, false, pad(State, 1, 0x1000));
        replay.input(3, Full, false, key(0x41, true));
        replay.lowered(3, Pad);
        CHECK_EQ(replay.padsOnHost(), 1);
        CHECK_EQ(sink.count("keyup 65"), 1);
        CHECK(!replay.holds(3));
        replay.input(3, Pad, false, pad(State, 1, 0x1000));
        // Subscriber 1's state on number 0 earlier, then 3's twice.
        CHECK_EQ(countPrefix(sink.calls, "padstate 0 "), 3);
    }

    SECTION("Feed replay — a feed come back: a pad's state waits for its arrival said again");
    {
        // The feed's new session: none of the subscriber's pads known.
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, pad(State, 2, 0x1000));
        CHECK(sink.calls.empty());
        CHECK_EQ(int(replay.padsRefused()), 1);
        // Its guest says the pad again (FeedInputUplink::replayPads): the
        // state that follows reaches the host.
        replay.input(1, Full, false, pad(Arrival, 2));
        replay.input(1, Full, false, pad(State, 2, 0x1000));
        CHECK_EQ(sink.count("padon 0 mask 1"), 1);
        CHECK_EQ(countPrefix(sink.calls, "padstate 0 "), 1);
        // Said again on a feed that still had it (the same session): the
        // same one number, no second pad; its removal frees it.
        replay.input(1, Full, false, pad(Arrival, 2));
        CHECK_EQ(replay.padsOnHost(), 1);
        CHECK_EQ(countPrefix(sink.calls, "padon 1 "), 0);
        replay.input(1, Full, false, pad(Removal, 2));
        CHECK_EQ(replay.padsOnHost(), 0);
        CHECK_EQ(sink.count("padoff 0 mask 0"), 1);
        // Rights read as they are now: a Desk or Watch guest's arrival said
        // again is refused, and so is its state.
        const size_t before = sink.calls.size();
        replay.input(2, Desk, false, pad(Arrival, 0));
        replay.input(2, Desk, false, pad(State, 0, 0x1000));
        replay.input(3, Watch, false, pad(Arrival, 0));
        CHECK_EQ(sink.calls.size(), before);
        CHECK_EQ(int(replay.refused()), 3);
        CHECK_EQ(replay.padsOnHost(), 0);
        // A Pad guest's is taken.
        replay.input(4, Pad, false, pad(Arrival, 0));
        CHECK_EQ(replay.padsOnHost(), 1);
    }

    SECTION("Feed replay — pads: a silent subscriber's stick back at rest; the feed's end");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        int64_t now = 0;
        replay.setClock([&now]() { return now; });
        replay.input(1, Full, false, pad(Arrival, 0));
        replay.input(1, Full, false, pad(State, 0, 0x1000));
        now += FeedInputReplay::kStaleHoldMs;
        CHECK_EQ(replay.sweep(), 1);
        CHECK_EQ(sink.count("padrest 0 mask 1"), 1);
        CHECK_EQ(replay.padsOnHost(), 1); // still plugged in, at rest
        CHECK(!replay.holds(1));
        replay.input(2, Full, false, pad(Arrival, 0));
        replay.releaseAll();
        CHECK_EQ(replay.padsOnHost(), 0);
        CHECK_EQ(countPrefix(sink.calls, "padoff "), 2);
    }

    SECTION("Feed replay — pads: a dropped session's pads are announced to the next, at rest");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, pad(Arrival, 0));
        replay.input(2, Full, false, pad(Arrival, 3));
        replay.input(2, Full, false, pad(State, 3, 0x1000));
        const size_t before = sink.calls.size();
        replay.reset();
        CHECK_EQ(sink.calls.size(), before); // nothing said to a session that is gone
        CHECK(!replay.holds(2));
        replay.announcePads();
        CHECK_EQ(sink.count("padon 0 mask 3"), 1);
        CHECK_EQ(sink.count("padon 1 mask 3"), 2); // its first arrival, then this
        // Nothing pressed again: no state until the page sends one.
        CHECK_EQ(countPrefix(sink.calls, "padstate "), 1);
    }

    SECTION("Feed replay — rumble: to the pad's subscriber alone, under its own index");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, pad(Arrival, 0));
        replay.input(2, Full, false, pad(Arrival, 2));
        int id = -1;
        QJsonObject msg;
        CHECK(feedsun::rumbleFor(replay, 1, 1000, 65535, &id, &msg));
        CHECK_EQ(id, 2);
        int p = -1, low = -1, high = -1;
        CHECK(feedrumble::read(msg, &p, &low, &high));
        CHECK_EQ(p, 2);
        CHECK_EQ(low, 1000);
        CHECK_EQ(high, 65535);
        // A number no pad has, or a motor out of range: nobody.
        CHECK(!feedsun::rumbleFor(replay, 7, 1, 1, &id, &msg));
        CHECK(!feedsun::rumbleFor(replay, 0, 65536, 0, &id, &msg));
        CHECK(!feedsun::rumbleFor(replay, 0, 0, -1, &id, &msg));
        // The subscriber's reading: malformed is nothing.
        QJsonObject bad = msg;
        bad[QStringLiteral("pad")] = 4;
        CHECK(!feedrumble::read(bad, &p, &low, &high));
        bad = msg;
        bad[QStringLiteral("low")] = 1.5;
        CHECK(!feedrumble::read(bad, &p, &low, &high));
        bad = msg;
        bad[QStringLiteral("high")] = QStringLiteral("9");
        CHECK(!feedrumble::read(bad, &p, &low, &high));
        bad = msg;
        bad.remove(QStringLiteral("pad"));
        CHECK(!feedrumble::read(bad, &p, &low, &high));
        bad = msg;
        bad[QStringLiteral("type")] = QStringLiteral("info");
        CHECK(!feedrumble::read(bad, &p, &low, &high));
        bad = msg;
        bad[QStringLiteral("low")] = 1e300;
        CHECK(!feedrumble::read(bad, &p, &low, &high));
    }

    SECTION("Feed replay — one pen on the host: another's is dropped while it is down");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, pen(feed::kPenDown));
        replay.input(2, Full, false, pen(feed::kPenMove));
        replay.input(2, Full, false, pen(feed::kPenDown));
        CHECK_EQ(sink.count("pen 3"), 0);
        CHECK_EQ(sink.count("pen 1"), 1);
        CHECK_EQ(int(replay.stray()), 2);
        CHECK(replay.holds(1));
        // A release without hold keeps the line being drawn.
        replay.release(1, false);
        CHECK_EQ(sink.count("pen 2"), 0);
        // Its subscriber goes: the pen is lifted, and the other's may come down.
        replay.leave(1);
        CHECK_EQ(sink.count("pen 2"), 1);
        replay.input(2, Full, false, pen(feed::kPenDown));
        CHECK_EQ(sink.count("pen 1"), 2);
    }

    SECTION("Feed replay — the feed ends: everything anyone holds is let go of");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, key(0x41, true, true));
        replay.input(2, Full, false, key(0x41, true));
        replay.input(2, Full, false, button(3, true));
        replay.input(3, Full, false, pen(feed::kPenDown));
        replay.releaseAll();
        CHECK_EQ(sink.count("keyup 65"), 1);
        CHECK_EQ(sink.count("buttonup 3"), 1);
        CHECK_EQ(sink.count("pen 2"), 1);
        CHECK_EQ(replay.heldOnHost(), 0);
        CHECK(!replay.holds(1));
        CHECK(!replay.holds(2));
        CHECK(!replay.holds(3));
    }

    SECTION("Feed replay — a dropped session: nothing is pressed again in the next one");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, false, key(0x41, true, true));
        replay.input(1, Full, false, button(1, true));
        replay.input(2, Full, false, pen(feed::kPenDown));
        const size_t before = sink.calls.size();
        replay.reset();
        CHECK_EQ(sink.calls.size(), before); // nothing said to a session that is gone
        CHECK_EQ(replay.heldOnHost(), 0);
        CHECK(!replay.holds(1));
        CHECK(!replay.holds(2));
        // In the next session, the subscribers start from nothing.
        replay.leave(1);
        replay.releaseAll();
        CHECK_EQ(sink.calls.size(), before);
        replay.input(1, Full, false, key(0x41, false));
        CHECK_EQ(sink.count("keyup 65"), 0);
        CHECK_EQ(int(replay.stray()), 1);
        // Another subscriber's pen may come down at once.
        replay.input(3, Full, false, pen(feed::kPenDown));
        CHECK_EQ(sink.count("pen 1"), 2);
    }

    SECTION("Feed replay — a TV on plain HTTP: only its short list, whatever its rights");
    {
        CHECK(FeedInputReplay::policyFor(Full, true).plainHttp);
        CHECK(!FeedInputReplay::policyFor(Full, true).unrestricted());
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, true, pen(feed::kPenDown));
        CHECK_EQ(sink.count("pen 1"), 0);
        CHECK_EQ(int(replay.refused()), 1);
        CHECK(!replay.holds(1));
        // What the list names still passes.
        replay.input(1, Full, true, key(0x41, true));
        replay.input(1, Full, true, ofType(feed::InputType::Text));
        replay.input(1, Full, true, ofType(feed::InputType::MouseMove));
        CHECK_EQ(sink.count("keydown 65"), 1);
        CHECK_EQ(sink.count("text a"), 1);
        CHECK_EQ(sink.count("move"), 1);
        // Plain HTTP never widens: a watcher on it sends nothing.
        replay.input(2, Watch, true, key(0x42, true));
        CHECK_EQ(sink.count("keydown 66"), 0);
        // Another subscriber, not on plain HTTP: its pen passes. The
        // narrowing is the flag's alone.
        replay.input(3, Full, false, pen(feed::kPenDown));
        CHECK_EQ(sink.count("pen 1"), 1);
    }

    SECTION("Feed replay — a silent subscriber that holds something is let go of at 3 s");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        int64_t now = 1000;
        replay.setClock([&now]() { return now; });
        replay.input(1, Full, false, key(0x57, true, true)); // held on purpose
        replay.input(1, Full, false, button(1, true));
        // Alive every 900 ms for 10 s: nothing let go of.
        for (int i = 0; i < 12; ++i) {
            now += 900;
            replay.alive(1);
            CHECK_EQ(replay.sweep(), 0);
        }
        CHECK(replay.holds(1));
        CHECK_EQ(sink.count("keyup 87"), 0);
        // Then silence: not before 3000 ms, at 3000 ms everything.
        now += FeedInputReplay::kStaleHoldMs - 1;
        CHECK_EQ(replay.sweep(), 0);
        CHECK(replay.holds(1));
        now += 1;
        CHECK_EQ(replay.sweep(), 1);
        CHECK(!replay.holds(1));
        CHECK_EQ(sink.count("keyup 87"), 1);
        CHECK_EQ(sink.count("buttonup 1"), 1);
        CHECK_EQ(int(replay.staleReleased()), 1);
        // Nothing held: a later sweep says nothing more to the host.
        const size_t before = sink.calls.size();
        now += 10000;
        CHECK_EQ(replay.sweep(), 0);
        CHECK_EQ(sink.calls.size(), before);
    }

    SECTION("Feed replay — alive alone sends nothing to the host and lets nothing be held");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        int64_t now = 0;
        replay.setClock([&now]() { return now; });
        for (int i = 0; i < 50; ++i) {
            now += 100;
            replay.alive(7);
            replay.sweep();
        }
        CHECK(sink.calls.empty());
        CHECK(!replay.holds(7));
        CHECK_EQ(int(replay.staleReleased()), 0);
        // An input is a sign of life too: a key pressed and kept fresh by
        // the subscriber's other inputs stays down.
        replay.input(7, Full, false, key(0x41, true));
        for (int i = 0; i < 10; ++i) {
            now += 1000;
            replay.input(7, Full, false, ofType(feed::InputType::MouseMove));
            CHECK_EQ(replay.sweep(), 0);
        }
        CHECK(replay.holds(7));
        // One subscriber's silence is its own: another, still alive, keeps
        // what it holds.
        replay.input(8, Full, false, key(0x42, true));
        now += FeedInputReplay::kStaleHoldMs;
        replay.alive(8);
        CHECK_EQ(replay.sweep(), 1);
        CHECK(!replay.holds(7));
        CHECK(replay.holds(8));
        // A subscriber that has gone is forgotten: nothing to sweep later.
        replay.leave(8);
        now += 2 * FeedInputReplay::kStaleHoldMs;
        CHECK_EQ(replay.sweep(), 0);
    }

    SECTION("Feed on a GameStream host — the app is started or joined, never another");
    {
        using feedsun::Verb;
        CHECK(feedsun::choose(true, true, 0, 7) == Verb::Launch);
        CHECK(feedsun::choose(true, true, 7, 7) == Verb::Resume);
        CHECK(feedsun::choose(true, true, 9, 7) == Verb::Refuse);
        // A host that cannot say, or did not: the owner's app is joined.
        CHECK(feedsun::choose(false, false, 0, 7) == Verb::Resume);
        CHECK(feedsun::choose(true, false, 9, 7) == Verb::Resume);
        Verb next = Verb::Refuse;
        CHECK(feedsun::otherVerb(Verb::Launch, next) && next == Verb::Resume);
        CHECK(feedsun::otherVerb(Verb::Resume, next) && next == Verb::Launch);
        CHECK(!feedsun::otherVerb(Verb::Refuse, next));
        CHECK_EQ(feedsun::kMaxSessions, 2);
    }

    SECTION("Feed on a GameStream host — the feed cannot end the owner's app");
    {
        // What the feed reaches the host through has no way to end an app.
        CHECK(!HasQuit<FeedHostLauncher>::value);
        CHECK(!HasCancel<FeedHostLauncher>::value);
        CHECK(!HasQuit<BackendFeedLauncher>::value);
        CHECK(!HasCancel<BackendFeedLauncher>::value);
        // The detector itself sees a quit where there is one.
        CHECK(HasQuit<IStreamBackend>::value);
    }
}
