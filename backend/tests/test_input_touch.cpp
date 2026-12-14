/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Native touch (issue #70): the page's 'touch' message as the relay reads it,
 * whose rights it rides on, and the contacts as the host was told about them
 * when the watchdog cancels them under the fingers.
 */
#include "test_framework.h"
#include "streaming/InputMessageCodec.h"
#include "streaming/InputPolicyConfig.h"
#include "streaming/NativeTouch.h"
#include "streaming/TouchInput.h"

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <regex>
#include <string>
#include <vector>

namespace {

TouchMessage read(const QJsonObject& msg, bool* ok = nullptr)
{
    TouchMessage m;
    const bool good = InputMsg::readTouch(msg, m);
    if (ok) *ok = good;
    return m;
}

bool reads(const QJsonObject& msg)
{
    bool ok = false;
    read(msg, &ok);
    return ok;
}

QJsonObject point(const QJsonValue& id, double x = 0.5, double y = 0.5)
{
    return QJsonObject{{"id", id}, {"x", x}, {"y", y}};
}

QJsonObject message(const char* event, const QJsonArray& points)
{
    return QJsonObject{{"type", "touch"}, {"event", event}, {"points", points}};
}

TouchEvent contact(uint8_t type, uint8_t id, float x = 0.5f, float y = 0.5f)
{
    TouchEvent e;
    e.eventType = type;
    e.pointerId = id;
    e.x = x;
    e.y = y;
    return e;
}

bool approx(float a, float b)
{
    return std::fabs(a - b) < 1e-6f;
}

} // namespace

void run_input_touch_tests()
{
    SECTION("Touch input");

    // ── The page's message, read ────────────────────────────────────────────
    {
        bool ok = false;
        QJsonObject p = point(3, 0.25, 0.75);
        p.insert("p", 0.4);
        const TouchMessage m = read(message("down", {p, point(0, 0.1, 0.2)}), &ok);
        CHECK(ok);
        CHECK_EQ(m.eventType, Touch::kDown);
        CHECK_EQ(m.count, 2);
        CHECK_EQ(m.points[0].eventType, Touch::kDown);
        CHECK_EQ(m.points[0].pointerId, uint8_t(3));
        CHECK(approx(m.points[0].x, 0.25f));
        CHECK(approx(m.points[0].y, 0.75f));
        CHECK(approx(m.points[0].pressure, 0.4f));
        CHECK_EQ(m.points[1].pointerId, uint8_t(0));
        // No pressure from the page: unknown, which the packet says as 0.
        CHECK_EQ(m.points[1].pressure, 0.0f);
    }

    // Each event the page sends, and nothing else.
    {
        const QJsonArray one{point(0)};
        CHECK_EQ(read(message("move", one)).eventType, Touch::kMove);
        CHECK_EQ(read(message("up", one)).eventType, Touch::kUp);
        CHECK_EQ(read(message("cancel", one)).eventType, Touch::kCancel);
        for (const char* bad : {"hover", "leave", "cancelall", "DOWN", "", "down "})
            CHECK(!reads(message(bad, one)));
        CHECK(!reads(QJsonObject{{"type", "touch"}, {"event", 1}, {"points", one}}));
        CHECK(!reads(QJsonObject{{"type", "touch"}, {"points", one}}));
        CHECK(!reads(QJsonObject{}));
    }

    // Points: one to ten, each an object.
    {
        CHECK(!reads(message("down", {})));
        CHECK(!reads(QJsonObject{{"event", "down"}}));
        CHECK(!reads(QJsonObject{{"event", "down"}, {"points", point(0)}}));
        CHECK(!reads(QJsonObject{{"event", "down"}, {"points", "0"}}));
        CHECK(!reads(message("down", {1})));
        CHECK(!reads(message("down", {point(0), QJsonValue::Null})));

        QJsonArray ten;
        for (int i = 0; i < Touch::kMaxContacts; ++i)
            ten.append(point(i));
        bool ok = false;
        CHECK_EQ(read(message("move", ten), &ok).count, Touch::kMaxContacts);
        CHECK(ok);
        QJsonArray eleven = ten;
        eleven.append(point(0));
        CHECK(!reads(message("move", eleven)));
        QJsonArray many;
        for (int i = 0; i < 1000; ++i)
            many.append(point(i % 10));
        CHECK(!reads(message("move", many)));
    }

    // An id is a whole number 0..9, once per message (SR, condition 1): 2 and
    // 2.0 are the same finger; 2.5 and 2.0000001 are refused, never rounded
    // into a finger that is down.
    {
        bool ok = false;
        CHECK_EQ(read(message("down", {point(2)}), &ok).points[0].pointerId, uint8_t(2));
        CHECK(ok);
        CHECK_EQ(read(message("down", {point(2.0)}), &ok).points[0].pointerId, uint8_t(2));
        CHECK(ok);
        CHECK_EQ(read(message("down", {point(9)}), &ok).points[0].pointerId, uint8_t(9));
        CHECK(ok);
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        for (const QJsonValue bad :
             {QJsonValue(2.5), QJsonValue(2.0000001), QJsonValue(10), QJsonValue(-1),
              QJsonValue(255), QJsonValue(1e300), QJsonValue(-1e300), QJsonValue(nan),
              QJsonValue(inf), QJsonValue("2"), QJsonValue(true), QJsonValue(QJsonValue::Null)})
            CHECK(!reads(message("down", {point(bad)})));
        CHECK(!reads(message("down", {QJsonObject{{"x", 0.5}, {"y", 0.5}}})));
        // The same finger twice in one message, even written two ways.
        CHECK(!reads(message("move", {point(4), point(4)})));
        CHECK(!reads(message("move", {point(4), point(4.0)})));
        CHECK(!reads(message("cancel", {point(1), point(2), point(1)})));
    }

    // A position: present and finite, or the message is refused; finite values
    // out of 0..1 are brought to its edge.
    {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        bool ok = false;
        const TouchMessage edge =
            read(message("move", {point(0, -3.0, 7.0), point(1, 1e300, -1e300)}), &ok);
        CHECK(ok);
        CHECK_EQ(edge.points[0].x, 0.0f);
        CHECK_EQ(edge.points[0].y, 1.0f);
        CHECK_EQ(edge.points[1].x, 1.0f);
        CHECK_EQ(edge.points[1].y, 0.0f);

        for (const double bad : {nan, inf, -inf}) {
            CHECK(!reads(message("down", {point(0, bad, 0.5)})));
            CHECK(!reads(message("move", {point(0, 0.5, bad)})));
        }
        CHECK(!reads(message("down", {QJsonObject{{"id", 0}, {"y", 0.5}}})));
        CHECK(!reads(message("up", {QJsonObject{{"id", 0}, {"x", 0.5}}})));
        CHECK(!reads(message("move", {QJsonObject{{"id", 0}, {"x", "left"}, {"y", 0.5}}})));
        CHECK(!reads(message("move", {QJsonObject{{"id", 0}, {"x", true}, {"y", 0.5}}})));
        // One bad point refuses the whole message, the good ones with it.
        CHECK(!reads(message("move", {point(0), point(1, nan)})));
    }

    // A pressure (SR, condition 1): optional, held to 0..1, refused when
    // present and not a finite number.
    {
        const auto withP = [](const QJsonValue& p) {
            QJsonObject pt = point(0);
            pt.insert("p", p);
            return message("move", {pt});
        };
        bool ok = false;
        CHECK_EQ(read(withP(2.0), &ok).points[0].pressure, 1.0f);
        CHECK(ok);
        CHECK_EQ(read(withP(-0.5), &ok).points[0].pressure, 0.0f);
        CHECK(ok);
        CHECK(approx(read(withP(0.3), &ok).points[0].pressure, 0.3f));
        CHECK(ok);
        for (const QJsonValue bad :
             {QJsonValue(std::numeric_limits<double>::quiet_NaN()),
              QJsonValue(std::numeric_limits<double>::infinity()),
              QJsonValue(-std::numeric_limits<double>::infinity()), QJsonValue("0.5"),
              QJsonValue(true), QJsonValue(QJsonValue::Null)})
            CHECK(!reads(withP(bad)));
    }

    // A cancel needs only the ids: the host cancels a contact where it last was.
    {
        bool ok = false;
        const TouchMessage m =
            read(message("cancel", {QJsonObject{{"id", 1}}, QJsonObject{{"id", 7}, {"x", "junk"}}}),
                 &ok);
        CHECK(ok);
        CHECK_EQ(m.count, 2);
        CHECK_EQ(m.points[1].pointerId, uint8_t(7));
        CHECK_EQ(m.points[1].x, 0.0f);
        CHECK(!reads(message("cancel", {QJsonObject{{"id", 1.5}}})));
    }

    // ── Under the mouse's rights ────────────────────────────────────────────
    {
        InputMsg::Policy viewer;
        viewer.keyboardMouse = false;
        CHECK(!InputMsg::allowed(QStringLiteral("touch"), viewer));
        CHECK(InputMsg::allowed(QStringLiteral("touch"), InputMsg::Policy{}));
        // Never on the plain-HTTP path (a TV), whatever else it may do.
        InputMsg::Policy tv;
        tv.plainHttp = true;
        CHECK(!InputMsg::allowed(QStringLiteral("touch"), tv));
    }

    // And the page is told so: inputcaps says touch=false to a viewer without
    // the mouse even on a host that takes touch, and to anyone on a host that
    // takes none.
    {
        InputMsg::Policy viewer;
        viewer.keyboardMouse = false;
        CHECK(!InputMsg::touchCaps(viewer, true));
        CHECK(InputMsg::touchCaps(InputMsg::Policy{}, true));
        CHECK(!InputMsg::touchCaps(InputMsg::Policy{}, false));
        CHECK(!InputMsg::touchCaps(viewer, false));
        InputMsg::Policy tv;
        tv.plainHttp = true;
        CHECK(!InputMsg::touchCaps(tv, true));
    }

    // The policy a worker on the plain-HTTP path starts with, from its config:
    // no touch and no pen even with everything granted, the mouse as granted.
    {
        const QJsonObject all{{"inputPolicy", QJsonObject{{"gamepad", true},
                                                          {"keyboardMouse", true},
                                                          {"hid", true}}}};
        const InputMsg::Policy tv = InputMsg::plainHttpPolicyFromConfig(all);
        CHECK(tv.plainHttp);
        CHECK(!tv.hid);
        CHECK(tv.gamepad);
        CHECK(tv.keyboardMouse);
        CHECK(!tv.unrestricted());
        CHECK(!InputMsg::allowed(QStringLiteral("touch"), tv));
        CHECK(!InputMsg::allowed(QStringLiteral("pen"), tv));
        CHECK(!InputMsg::touchCaps(tv, true));
        CHECK(!InputMsg::penCaps(tv, true));
        CHECK(InputMsg::allowed(QStringLiteral("mousemove"), tv));
        CHECK(InputMsg::allowed(QStringLiteral("gamepad"), tv));
        CHECK(!InputMsg::allowed(QStringLiteral("secureattention"), tv));
        CHECK(!InputMsg::allowed(QStringLiteral("unblockinput"), tv));
        CHECK(!InputMsg::allowed(QStringLiteral("clipboardpaste"), tv));
        CHECK(!InputMsg::allowed(QStringLiteral("hidattach"), tv));

        // What is not granted stays refused.
        const QJsonObject none{{"inputPolicy", QJsonObject{{"gamepad", false},
                                                           {"keyboardMouse", false}}}};
        const InputMsg::Policy off = InputMsg::plainHttpPolicyFromConfig(none);
        CHECK(off.plainHttp);
        CHECK(!InputMsg::allowed(QStringLiteral("keydown"), off));
        CHECK(!InputMsg::allowed(QStringLiteral("mousemove"), off));
        CHECK(!InputMsg::allowed(QStringLiteral("gamepad"), off));
        CHECK(!InputMsg::allowed(QStringLiteral("touch"), off));

        // Only a JSON true grants: a string, a number, or no policy at all
        // grant nothing.
        for (const QJsonObject& cfg :
             {QJsonObject{},
              QJsonObject{{"inputPolicy", true}},
              QJsonObject{{"inputPolicy", QJsonObject{{"gamepad", "true"},
                                                      {"keyboardMouse", "true"}}}},
              QJsonObject{{"inputPolicy", QJsonObject{{"gamepad", 1},
                                                      {"keyboardMouse", 1}}}}}) {
            const InputMsg::Policy p = InputMsg::plainHttpPolicyFromConfig(cfg);
            CHECK(p.plainHttp);
            CHECK(!p.hid);
            CHECK(!p.gamepad);
            CHECK(!p.keyboardMouse);
            CHECK(!InputMsg::touchCaps(p, true));
        }
    }

    // ── The contacts as the host was told about them ────────────────────────
    {
        TouchHostState host;
        CHECK(!host.anyDown());
        auto out = host.apply(contact(Touch::kDown, 0, 0.1f, 0.2f));
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].eventType, Touch::kDown);
        CHECK_EQ(out[0].pointerId, uint8_t(0));
        CHECK(host.anyDown());

        out = host.apply(contact(Touch::kDown, 1, 0.8f, 0.2f));
        CHECK_EQ(out[0].eventType, Touch::kDown);

        out = host.apply(contact(Touch::kMove, 0, 0.3f, 0.2f));
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].eventType, Touch::kMove);

        out = host.apply(contact(Touch::kUp, 0, 0.3f, 0.2f));
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].eventType, Touch::kUp);
        CHECK(host.anyDown()); // finger 1 still down

        // A page's cancel goes out where the contact last was.
        out = host.apply(contact(Touch::kCancel, 1, 0.0f, 0.0f));
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].eventType, Touch::kCancel);
        CHECK(approx(out[0].x, 0.8f));
        CHECK(!host.anyDown());

        // Nothing for a contact the host does not hold.
        CHECK(host.apply(contact(Touch::kMove, 0)).empty());
        CHECK(host.apply(contact(Touch::kUp, 0)).empty());
        CHECK(host.apply(contact(Touch::kCancel, 5)).empty());
        // Nor for an event no page sends, nor a number past the last contact.
        CHECK(host.apply(contact(0x00, 0)).empty());
        CHECK(host.apply(contact(0x07, 0)).empty());
        CHECK(host.apply(contact(Touch::kDown, Touch::kMaxContacts)).empty());
        CHECK(host.apply(contact(Touch::kDown, 255)).empty());
        CHECK(!host.anyDown());
    }

    // Never two downs in a row: a second down is the same contact moving.
    {
        TouchHostState host;
        host.apply(contact(Touch::kDown, 2));
        auto out = host.apply(contact(Touch::kDown, 2, 0.7f));
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].eventType, Touch::kMove);
    }

    // Cancelled by the watchdog under the fingers: each down contact is
    // cancelled where it last was, and none comes back — no move puts it down
    // again (a new touch, maybe a tap, the viewer never made), and the page's
    // late up sends nothing. Its next down for that finger is a new contact.
    {
        TouchHostState host;
        host.apply(contact(Touch::kDown, 0, 0.1f, 0.1f));
        host.apply(contact(Touch::kDown, 4, 0.9f, 0.9f));
        host.apply(contact(Touch::kMove, 4, 0.6f, 0.5f));
        host.apply(contact(Touch::kDown, 6));
        host.apply(contact(Touch::kUp, 6));

        auto cancelled = host.cancelAll();
        CHECK_EQ(cancelled.size(), size_t(2));
        CHECK_EQ(cancelled[0].eventType, Touch::kCancel);
        CHECK_EQ(cancelled[0].pointerId, uint8_t(0));
        CHECK_EQ(cancelled[1].pointerId, uint8_t(4));
        CHECK(approx(cancelled[1].x, 0.6f));
        CHECK(approx(cancelled[1].y, 0.5f));
        CHECK(!host.anyDown());
        CHECK(host.cancelAll().empty());

        CHECK(host.apply(contact(Touch::kMove, 4, 0.7f, 0.5f)).empty());
        CHECK(!host.anyDown());
        CHECK(host.apply(contact(Touch::kUp, 4)).empty());
        CHECK(host.apply(contact(Touch::kCancel, 0)).empty());

        // Lifted by the page: the finger's next down is a new contact.
        auto again = host.apply(contact(Touch::kDown, 4, 0.2f, 0.2f));
        CHECK_EQ(again.size(), size_t(1));
        CHECK_EQ(again[0].eventType, Touch::kDown);
        CHECK(host.anyDown());
    }

    // A down straight onto a cancelled contact (its up never came) is a new
    // contact too, never a move from where it was cut.
    {
        TouchHostState host;
        host.apply(contact(Touch::kDown, 3));
        host.cancelAll();
        auto out = host.apply(contact(Touch::kDown, 3, 0.4f, 0.4f));
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].eventType, Touch::kDown);
    }

    // Bounded (SR, condition 2): ten fingers moving as fast as a page can send
    // ask for one packet per finger per message, never more, and the state
    // holds ten contacts whatever came before — nothing grows with the rate.
    {
        TouchHostState host;
        for (uint8_t id = 0; id < Touch::kMaxContacts; ++id)
            host.apply(contact(Touch::kDown, id));
        size_t most = 0;
        for (int round = 0; round < 10000; ++round) {
            for (uint8_t id = 0; id < Touch::kMaxContacts; ++id) {
                const auto out = host.apply(
                    contact(Touch::kMove, id, float(round % 100) / 100.0f, float(id) / 10.0f));
                most = std::max(most, out.size());
            }
        }
        CHECK_EQ(most, size_t(1));
        const auto cancelled = host.cancelAll();
        CHECK_EQ(cancelled.size(), size_t(Touch::kMaxContacts));
        // Each of the ten, once (SR): a cancel per contact held, then nothing
        // more — neither a second cancel nor a move putting one back.
        unsigned ids = 0;
        for (const TouchEvent& e : cancelled) {
            CHECK_EQ(e.eventType, Touch::kCancel);
            ids |= 1u << e.pointerId;
        }
        CHECK_EQ(ids, (1u << Touch::kMaxContacts) - 1u);
        CHECK(host.cancelAll().empty());
        for (uint8_t id = 0; id < Touch::kMaxContacts; ++id)
            CHECK(host.apply(contact(Touch::kMove, id)).empty());
        CHECK(!host.anyDown());
        CHECK(sizeof(TouchHostState) < 512);
        CHECK(sizeof(TouchMessage) < 512);
    }

    // ── The native host (NativeTouch.h) ─────────────────────────────────────
    using NativeEvent = mw::native::InputEvent;
    using NativePhase = mw::native::InputEvent::TouchPhase;
    const auto messageOf = [](uint8_t type, std::initializer_list<TouchEvent> points) {
        TouchMessage m;
        m.eventType = type;
        for (TouchEvent p : points) {
            p.eventType = type;
            m.points[static_cast<size_t>(m.count++)] = p;
        }
        return m;
    };

    // One event per page message, the contacts whole; the watchdog's cancel
    // once per contact; and nothing at all once the session stops (SR, c2).
    {
        std::vector<NativeEvent> sent;
        std::vector<bool> noted;
        NativeTouchForward forward([&](const NativeEvent& e) { sent.push_back(e); },
                                   [&](bool down) { noted.push_back(down); });

        // Closed until the session takes input.
        forward.message(messageOf(Touch::kDown, {contact(Touch::kDown, 0)}));
        forward.cancelAll();
        CHECK(sent.empty());

        forward.open();
        forward.message(messageOf(
            Touch::kDown, {contact(Touch::kDown, 0, 0.2f, 0.3f), contact(Touch::kDown, 1)}));
        CHECK_EQ(sent.size(), size_t(1));
        CHECK(sent[0].type == NativeEvent::Type::Touch);
        CHECK_EQ(sent[0].touchCount, uint8_t(2));
        CHECK(sent[0].touches[0].phase == NativePhase::Down);
        CHECK_EQ(sent[0].touches[0].id, uint8_t(0));
        CHECK(approx(sent[0].touches[0].x, 0.2f));
        CHECK(approx(sent[0].touches[0].y, 0.3f));
        CHECK_EQ(sent[0].touches[1].id, uint8_t(1));
        CHECK(!noted.empty() && noted.back());

        // A second down on contact 0 moves it, beside a new contact: both in
        // one event, each with its own phase.
        forward.message(
            messageOf(Touch::kDown, {contact(Touch::kDown, 0), contact(Touch::kDown, 2)}));
        CHECK_EQ(sent.size(), size_t(2));
        CHECK_EQ(sent[1].touchCount, uint8_t(2));
        CHECK(sent[1].touches[0].phase == NativePhase::Move);
        CHECK(sent[1].touches[1].phase == NativePhase::Down);

        // The watchdog's cancel: the three contacts, once, then nothing.
        forward.cancelAll();
        CHECK_EQ(sent.size(), size_t(3));
        CHECK_EQ(sent[2].touchCount, uint8_t(3));
        for (uint8_t i = 0; i < sent[2].touchCount; ++i)
            CHECK(sent[2].touches[i].phase == NativePhase::Cancel);
        forward.cancelAll();
        forward.message(
            messageOf(Touch::kMove, {contact(Touch::kMove, 0), contact(Touch::kMove, 1)}));
        CHECK_EQ(sent.size(), size_t(3));
        CHECK(!noted.back());

        // Lifted by the page, then down again: a new contact.
        forward.message(messageOf(Touch::kUp, {contact(Touch::kUp, 0)}));
        CHECK_EQ(sent.size(), size_t(3));
        forward.message(messageOf(Touch::kDown, {contact(Touch::kDown, 0)}));
        CHECK_EQ(sent.size(), size_t(4));
        CHECK(sent[3].touches[0].phase == NativePhase::Down);

        // stopConnection: every contact down cancelled while the session still
        // takes them, the watchdog told, and then nothing more goes.
        forward.close();
        CHECK_EQ(sent.size(), size_t(5));
        CHECK_EQ(sent[4].touchCount, uint8_t(1));
        CHECK(sent[4].touches[0].phase == NativePhase::Cancel);
        CHECK_EQ(sent[4].touches[0].id, uint8_t(0));
        CHECK(!noted.back());
        const size_t atStop = sent.size();
        forward.message(messageOf(Touch::kMove, {contact(Touch::kMove, 0)}));
        forward.message(messageOf(Touch::kDown, {contact(Touch::kDown, 5)}));
        forward.message(messageOf(Touch::kUp, {contact(Touch::kUp, 0)}));
        forward.cancelAll();
        forward.close();
        CHECK_EQ(sent.size(), atStop);

        // A new session: the page's next down is a new contact, never a move
        // from where the last one was cut.
        forward.open();
        forward.message(messageOf(Touch::kDown, {contact(Touch::kDown, 0)}));
        CHECK_EQ(sent.size(), atStop + 1);
        CHECK(sent.back().touches[0].phase == NativePhase::Down);
    }

    // The event never holds more than ten points, and a message that claims
    // more than ten (a caller that skipped readTouch) is read as ten.
    {
        const std::vector<TouchEvent> many(12, contact(Touch::kMove, 1));
        CHECK_EQ(nativeTouchEvent(many).touchCount, uint8_t(10));
        const NativeEvent mapped =
            nativeTouchEvent({contact(Touch::kDown, 0), contact(Touch::kUp, 1),
                              contact(Touch::kCancel, 2), contact(Touch::kMove, 3)});
        CHECK(mapped.touches[0].phase == NativePhase::Down);
        CHECK(mapped.touches[1].phase == NativePhase::Up);
        CHECK(mapped.touches[2].phase == NativePhase::Cancel);
        CHECK(mapped.touches[3].phase == NativePhase::Move);

        size_t events = 0;
        uint8_t most = 0;
        NativeTouchForward forward(
            [&](const NativeEvent& e) {
                ++events;
                most = std::max(most, e.touchCount);
            },
            {});
        forward.open();
        TouchMessage claims;
        claims.eventType = Touch::kDown;
        for (uint8_t id = 0; id < Touch::kMaxContacts; ++id)
            claims.points[id] = contact(Touch::kDown, id);
        claims.count = 1000;
        forward.message(claims);
        CHECK_EQ(events, size_t(1));
        CHECK_EQ(most, uint8_t(10));
        claims.count = -5;
        forward.message(claims);
        CHECK_EQ(events, size_t(1));
    }

    // Bounded (SR, condition 2) on the native host's way: ten fingers moving
    // as fast as a page can send make one event per message, ten points each,
    // and nothing is held back between messages.
    {
        size_t events = 0;
        bool whole = true;
        NativeTouchForward forward(
            [&](const NativeEvent& e) {
                ++events;
                whole = whole && e.touchCount == Touch::kMaxContacts;
            },
            {});
        forward.open();
        TouchMessage down;
        down.eventType = Touch::kDown;
        for (uint8_t id = 0; id < Touch::kMaxContacts; ++id)
            down.points[static_cast<size_t>(down.count++)] = contact(Touch::kDown, id);
        forward.message(down);
        for (int round = 0; round < 10000; ++round) {
            TouchMessage move;
            move.eventType = Touch::kMove;
            for (uint8_t id = 0; id < Touch::kMaxContacts; ++id)
                move.points[static_cast<size_t>(move.count++)] =
                    contact(Touch::kMove, id, float(round % 100) / 100.0f, float(id) / 10.0f);
            forward.message(move);
        }
        CHECK_EQ(events, size_t(10001));
        CHECK(whole);
        CHECK(sizeof(NativeEvent) < 1024);
    }

    // The end-of-stream tally: counts only, each on its own path, and a line
    // of integers and fixed words that could never carry a point.
    {
        NativeTouchTally tally;
        CHECK(!tally.involved(false));
        CHECK(tally.involved(true));
        tally.caps(false);
        CHECK(!tally.involved(false)); // told no touch, sent none: not a touch stream
        tally.caps(true);
        CHECK(tally.involved(false));
        tally.reset();
        tally.dropped(false);
        CHECK(tally.involved(false)); // a page that sent touch all the same
        tally.dropped(true);
        tally.dropped(true);
        tally.passed();
        tally.passed();
        tally.passed();
        tally.caps(true);
        tally.caps(false);
        tally.caps(false);
        const std::string line = tally.line(3);
        CHECK_EQ(line, std::string("touch: inputcaps with touch 1; inputcaps without touch 2; "
                                   "page touch messages 6; dropped as the host takes no touch 1; "
                                   "unreadable 2; events to the host 3"));
        CHECK(std::regex_match(line, std::regex("[a-z: ;0-9]+")));
        CHECK(!std::regex_search(line, std::regex("[0-9]\\s*[,x]\\s*[0-9]|-[0-9]")));
        tally.reset();
        CHECK(!tally.involved(false));
        CHECK_EQ(tally.line(0),
                 std::string("touch: inputcaps with touch 0; inputcaps without touch 0; "
                             "page touch messages 0; dropped as the host takes no touch 0; "
                             "unreadable 0; events to the host 0"));
    }

    // What went to the session: every event, cancels included, counted once.
    {
        NativeTouchForward forward([](const NativeEvent&) {}, {});
        CHECK_EQ(forward.takeSent(), uint64_t(0));
        TouchMessage down;
        down.eventType = Touch::kDown;
        down.points[static_cast<size_t>(down.count++)] = contact(Touch::kDown, 1);
        forward.message(down); // closed: nothing goes, nothing counted
        CHECK_EQ(forward.takeSent(), uint64_t(0));
        forward.open();
        forward.message(down);
        forward.close(); // cancels the contact still down
        CHECK_EQ(forward.takeSent(), uint64_t(2));
        CHECK_EQ(forward.takeSent(), uint64_t(0));
    }
}
