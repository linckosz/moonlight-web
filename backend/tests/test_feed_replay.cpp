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

} // namespace

void run_feed_replay_tests()
{
    SECTION("Feed replay — a key held, let go of, reaches the host once each way");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, key(0x41, true));
        replay.input(1, Full, key(0x41, false));
        CHECK_EQ(sink.count("keydown 65"), 1);
        CHECK_EQ(sink.count("keyup 65"), 1);
        CHECK(!replay.holds(1));
        CHECK_EQ(replay.heldOnHost(), 0);
    }

    SECTION("Feed replay — a key two subscribers hold stays down until both let go");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, key(0x10, true));
        replay.input(2, Full, key(0x10, true));
        replay.input(1, Full, key(0x10, false));
        CHECK_EQ(sink.count("keyup 16"), 0);
        replay.leave(1);
        CHECK_EQ(sink.count("keyup 16"), 0);
        replay.input(2, Full, key(0x10, false));
        CHECK_EQ(sink.count("keyup 16"), 1);
    }

    SECTION("Feed replay — a release of what the subscriber did not hold presses nothing");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(2, Full, key(0x20, true));
        replay.input(1, Full, key(0x20, false));
        replay.input(1, Full, button(1, false));
        CHECK_EQ(sink.count("keyup 32"), 0);
        CHECK_EQ(sink.count("buttonup 1"), 0);
        CHECK_EQ(int(replay.stray()), 2);
        CHECK(replay.holds(2));
    }

    SECTION("Feed replay — a subscriber that goes lets go of what it alone held");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, key(0x41, true));
        replay.input(1, Full, button(1, true));
        replay.input(2, Full, button(1, true));
        replay.input(2, Full, key(0x42, true));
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
        replay.input(1, Full, key(0x57, true, true)); // W, held in gaming mode
        replay.input(1, Full, key(0x41, true));
        feed::InputRecord release = ofType(feed::InputType::Release);
        release.includeHold = false;
        replay.input(1, Full, release);
        CHECK_EQ(sink.count("keyup 65"), 1);
        CHECK_EQ(sink.count("keyup 87"), 0);
        release.includeHold = true;
        replay.input(1, Full, release);
        CHECK_EQ(sink.count("keyup 87"), 1);
        CHECK(!replay.holds(1));
    }

    SECTION("Feed replay — rights lowered: what the subscriber held is let go of");
    {
        // What the feed does on FeedPublisher::rightsLowered.
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, key(0x41, true, true));
        replay.input(1, Full, button(2, true));
        replay.release(1, true);
        CHECK_EQ(sink.count("keyup 65"), 1);
        CHECK_EQ(sink.count("buttonup 2"), 1);
        // Its page's late release, under its new rights: nothing more.
        replay.input(1, Pad, key(0x41, false));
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
            replay.input(1, Watch, ofType(kind));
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
            replay.input(1, Pad, ofType(kind));
            CHECK(sink.calls.empty());
            CHECK_EQ(int(replay.refused()), pad ? 0 : 1);
        }
        // The policy a class stands for.
        CHECK(!FeedInputReplay::policyFor(Watch).gamepad);
        CHECK(!FeedInputReplay::policyFor(Watch).keyboardMouse);
        CHECK(FeedInputReplay::policyFor(Pad).gamepad);
        CHECK(!FeedInputReplay::policyFor(Pad).keyboardMouse);
        CHECK(FeedInputReplay::policyFor(Full).gamepad);
        CHECK(FeedInputReplay::policyFor(Full).keyboardMouse);
        CHECK(!FeedInputReplay::policyFor(Full).hid);
        CHECK(!FeedInputReplay::policyFor(Full).plainHttp);
    }

    SECTION("Feed replay — a full subscriber's input reaches the host");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, ofType(feed::InputType::MouseMove));
        replay.input(1, Full, ofType(feed::InputType::MousePos));
        replay.input(1, Full, ofType(feed::InputType::Scroll));
        replay.input(1, Full, ofType(feed::InputType::HScroll));
        replay.input(1, Full, ofType(feed::InputType::Text));
        replay.input(1, Full, ofType(feed::InputType::LockKeys));
        CHECK_EQ(sink.count("move"), 1);
        CHECK_EQ(sink.count("position"), 1);
        CHECK_EQ(sink.count("scroll"), 1);
        CHECK_EQ(sink.count("hscroll"), 1);
        CHECK_EQ(sink.count("text a"), 1);
        CHECK_EQ(sink.count("locks"), 1);
        CHECK_EQ(int(replay.refused()), 0);
    }

    SECTION("Feed replay — gamepads are dropped and counted (not played yet)");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, ofType(feed::InputType::PadArrival));
        replay.input(1, Full, ofType(feed::InputType::PadState));
        replay.input(1, Full, ofType(feed::InputType::PadRemoval));
        CHECK(sink.calls.empty());
        CHECK_EQ(int(replay.padsDropped()), 3);
    }

    SECTION("Feed replay — one pen on the host: another's is dropped while it is down");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, pen(feed::kPenDown));
        replay.input(2, Full, pen(feed::kPenMove));
        replay.input(2, Full, pen(feed::kPenDown));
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
        replay.input(2, Full, pen(feed::kPenDown));
        CHECK_EQ(sink.count("pen 1"), 2);
    }

    SECTION("Feed replay — the feed ends: everything anyone holds is let go of");
    {
        FakeSink sink;
        FeedInputReplay replay(sink);
        replay.input(1, Full, key(0x41, true, true));
        replay.input(2, Full, key(0x41, true));
        replay.input(2, Full, button(3, true));
        replay.input(3, Full, pen(feed::kPenDown));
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
        replay.input(1, Full, key(0x41, true, true));
        replay.input(1, Full, button(1, true));
        replay.input(2, Full, pen(feed::kPenDown));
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
        replay.input(1, Full, key(0x41, false));
        CHECK_EQ(sink.count("keyup 65"), 0);
        CHECK_EQ(int(replay.stray()), 1);
        // Another subscriber's pen may come down at once.
        replay.input(3, Full, pen(feed::kPenDown));
        CHECK_EQ(sink.count("pen 1"), 2);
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
