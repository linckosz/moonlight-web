/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A subscriber's input on the feed's pipe (mw/native/FeedInput.h,
 * FeedPublisher): each record read whole and within its ranges or refused;
 * what a subscriber may send is the rights the server gave its token, never
 * its own word; a subscriber that sends a picture, a sound, a command, a
 * malformed input or a flood is closed, alone; one subscriber per token.
 */
#include "test_framework.h"
#include "mw/native/FeedInput.h"
#include "mw/native/FeedWire.h"
#include "streaming/FeedPublisher.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QThread>

#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

namespace feed = mw::native::feed;

namespace {

template <class F> bool waitFor(F done, int ms = 3000)
{
    QElapsedTimer t;
    t.start();
    while (!done()) {
        if (t.elapsed() > ms) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(1);
    }
    return true;
}

/// Pump events for @p ms, whatever happens.
void settle(int ms)
{
    waitFor([]() { return false; }, ms);
}

bool decodes(const std::vector<uint8_t>& bytes, feed::InputRecord* out = nullptr)
{
    feed::InputRecord r;
    const bool ok = feed::decodeInput(bytes.data(), bytes.size(), r);
    if (ok && out) *out = r;
    return ok;
}

bool decodes(const feed::InputRecord& r, feed::InputRecord* out = nullptr)
{
    return decodes(feed::encodeInput(r), out);
}

feed::InputRecord of(feed::InputType type)
{
    feed::InputRecord r;
    r.type = type;
    return r;
}

/// A subscriber with no FeedSubscriber in front of it: whatever bytes a test
/// wants, sent as they are.
struct RawSub
{
    QLocalSocket socket;
    QByteArray inbox;

    bool open(const QString& name)
    {
        socket.connectToServer(name);
        return socket.waitForConnected(2000);
    }
    void sendBytes(const std::vector<uint8_t>& bytes)
    {
        socket.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<qint64>(bytes.size()));
        socket.flush();
    }
    void send(feed::Kind kind, const std::vector<uint8_t>& payload, uint32_t frameNumber = 0)
    {
        feed::Header h;
        h.kind = kind;
        h.frameNumber = frameNumber;
        sendBytes(feed::message(h, payload.data(), payload.size()));
    }
    void control(const QJsonObject& msg)
    {
        const QByteArray json = QJsonDocument(msg).toJson(QJsonDocument::Compact);
        send(feed::Kind::Control, std::vector<uint8_t>(json.begin(), json.end()));
    }
    void hello(const QByteArray& token)
    {
        control(QJsonObject{{QStringLiteral("type"), QStringLiteral("hello")},
                            {QStringLiteral("token"), QString::fromLatin1(token)}});
    }
    void input(const feed::InputRecord& r) { send(feed::Kind::Input, feed::encodeInput(r)); }
    bool closed()
    {
        QCoreApplication::processEvents();
        return socket.state() == QLocalSocket::UnconnectedState;
    }
    /// The control messages read so far, by type.
    std::vector<QString> controlTypes()
    {
        inbox.append(socket.readAll());
        std::vector<QString> types;
        size_t at = 0;
        for (;;) {
            feed::Header h;
            const auto* bytes = reinterpret_cast<const uint8_t*>(inbox.constData()) + at;
            const size_t left = static_cast<size_t>(inbox.size()) - at;
            if (feed::decodeHeader(bytes, left, h) != feed::Parse::Ok) break;
            if (left < feed::kHeaderSize + h.payloadSize) break;
            if (h.kind == feed::Kind::Control) {
                const QByteArray json(reinterpret_cast<const char*>(bytes + feed::kHeaderSize),
                                      static_cast<qsizetype>(h.payloadSize));
                types.push_back(QJsonDocument::fromJson(json)
                                    .object()
                                    .value(QStringLiteral("type"))
                                    .toString());
            }
            at += feed::kHeaderSize + h.payloadSize;
        }
        return types;
    }
};

/// A publisher on a fresh pipe, with what it emits counted.
struct Pub
{
    QString name = feedpipe::newName(QStringLiteral("test"));
    FeedPublisher pub{name};
    std::mutex mutex;
    std::vector<std::pair<int, feed::InputRecord>> inputs; ///< slot, input
    std::vector<int> joinedIds;
    std::vector<int> lowered; ///< ids
    std::vector<QString> controls;

    Pub()
    {
        QObject::connect(
            &pub, &FeedPublisher::inputReceived, &pub,
            [this](int, int slot, feed::Rights, const feed::InputRecord& input) {
                std::lock_guard<std::mutex> lock(mutex);
                inputs.emplace_back(slot, input);
            },
            Qt::DirectConnection);
        QObject::connect(
            &pub, &FeedPublisher::subscriberJoined, &pub,
            [this](int id, int) {
                std::lock_guard<std::mutex> lock(mutex);
                joinedIds.push_back(id);
            },
            Qt::DirectConnection);
        QObject::connect(
            &pub, &FeedPublisher::rightsLowered, &pub,
            [this](int id, int) {
                std::lock_guard<std::mutex> lock(mutex);
                lowered.push_back(id);
            },
            Qt::DirectConnection);
        QObject::connect(
            &pub, &FeedPublisher::controlReceived, &pub,
            [this](int, const QJsonObject& msg) {
                std::lock_guard<std::mutex> lock(mutex);
                controls.push_back(msg.value(QStringLiteral("type")).toString());
            },
            Qt::DirectConnection);
    }
    size_t inputCount()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return inputs.size();
    }
    int lastJoined()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return joinedIds.empty() ? -1 : joinedIds.back();
    }
};

feed::InputRecord aKey()
{
    feed::InputRecord r = of(feed::InputType::Key);
    r.keyCode = 0x41;
    r.down = true;
    return r;
}

feed::InputRecord aPad()
{
    feed::InputRecord r = of(feed::InputType::PadState);
    r.pad = 1;
    r.padButtons = 0x1000;
    return r;
}

} // namespace

void run_feed_input_tests()
{
    SECTION("Feed input — every kind of input comes back as it went");
    {
        feed::InputRecord out;
        feed::InputRecord k = aKey();
        k.modifiers = 0x02;
        k.keyFlags = 0x01;
        k.hold = true;
        CHECK(decodes(k, &out));
        CHECK(out.type == feed::InputType::Key);
        CHECK_EQ(int(out.keyCode), 0x41);
        CHECK(out.down);
        CHECK(out.hold);
        CHECK_EQ(int(out.modifiers), 0x02);
        CHECK_EQ(int(out.keyFlags), 0x01);

        feed::InputRecord m = of(feed::InputType::MouseMove);
        m.x = -300;
        m.y = 7;
        CHECK(decodes(m, &out));
        CHECK_EQ(int(out.x), -300);
        CHECK_EQ(int(out.y), 7);

        feed::InputRecord p = of(feed::InputType::MousePos);
        p.x = 1920;
        p.y = 0;
        p.refW = 1920;
        p.refH = 1080;
        CHECK(decodes(p, &out));
        CHECK_EQ(int(out.x), 1920);
        CHECK_EQ(int(out.refH), 1080);

        feed::InputRecord b = of(feed::InputType::MouseButton);
        b.button = 5;
        b.down = true;
        CHECK(decodes(b, &out));
        CHECK_EQ(int(out.button), 5);

        feed::InputRecord s = of(feed::InputType::HScroll);
        s.amount = -120;
        CHECK(decodes(s, &out));
        CHECK(out.type == feed::InputType::HScroll);
        CHECK_EQ(int(out.amount), -120);

        feed::InputRecord t = of(feed::InputType::Text);
        t.text = "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"; // e acute, the euro, an emoji
        CHECK(decodes(t, &out));
        CHECK_EQ(out.text, t.text);

        feed::InputRecord pen = of(feed::InputType::Pen);
        pen.penEvent = feed::kPenMove;
        pen.penTool = 2;
        pen.penButtons = 0x05;
        pen.penX = 0.25f;
        pen.penY = 1.0f;
        pen.penPressure = 0.5f;
        pen.penRotation = 359;
        pen.penTilt = 90;
        CHECK(decodes(pen, &out));
        CHECK(out.penX == 0.25f);
        CHECK(out.penPressure == 0.5f);
        CHECK_EQ(int(out.penRotation), 359);
        CHECK_EQ(int(out.penTilt), 90);

        feed::InputRecord a = of(feed::InputType::PadArrival);
        a.pad = 3;
        a.padType = 2;
        a.padRumble = true;
        CHECK(decodes(a, &out));
        CHECK_EQ(int(out.pad), 3);
        CHECK(out.padRumble);

        feed::InputRecord st = aPad();
        st.leftStickX = -32768;
        st.rightTrigger = 255;
        CHECK(decodes(st, &out));
        CHECK_EQ(int(out.leftStickX), -32768);
        CHECK_EQ(int(out.padButtons), 0x1000);
        CHECK_EQ(int(out.rightTrigger), 255);

        feed::InputRecord l = of(feed::InputType::LockKeys);
        l.locks = 0x07;
        CHECK(decodes(l, &out));
        CHECK_EQ(int(out.locks), 7);

        feed::InputRecord r = of(feed::InputType::Release);
        r.includeHold = true;
        CHECK(decodes(r, &out));
        CHECK(out.includeHold);
    }

    SECTION("Feed input — an unknown kind, or a size not its kind's, is malformed");
    {
        CHECK(!decodes(std::vector<uint8_t>{}));
        CHECK(!decodes(std::vector<uint8_t>{0}));
        CHECK(!decodes(std::vector<uint8_t>{14, 0}));
        CHECK(!decodes(std::vector<uint8_t>{0xFF, 0}));
        const feed::InputType fixed[] = {
            feed::InputType::Key,         feed::InputType::MouseMove,  feed::InputType::MousePos,
            feed::InputType::MouseButton, feed::InputType::Scroll,     feed::InputType::HScroll,
            feed::InputType::Pen,         feed::InputType::PadArrival, feed::InputType::PadState,
            feed::InputType::PadRemoval,  feed::InputType::LockKeys,   feed::InputType::Release};
        for (const feed::InputType type : fixed) {
            feed::InputRecord r = of(type);
            r.button = 1;
            r.refW = 10;
            r.refH = 10;
            std::vector<uint8_t> bytes = feed::encodeInput(r);
            CHECK(decodes(bytes));
            bytes.push_back(0);
            CHECK(!decodes(bytes));
            bytes.resize(bytes.size() - 2);
            CHECK(!decodes(bytes));
        }
        // A flag is 0 or 1, never another byte read as true.
        std::vector<uint8_t> key = feed::encodeInput(aKey());
        key[3] = 2;
        CHECK(!decodes(key));
    }

    SECTION("Feed input — key modifiers, key flags and pad buttons are only those LI names");
    {
        feed::InputRecord k = aKey();
        k.modifiers = 0x0F;
        k.keyFlags = 0x01;
        CHECK(decodes(k));
        k.modifiers = 0x1F; // one bit past the four modifiers
        CHECK(!decodes(k));
        k.modifiers = 0x0F;
        k.keyFlags = 0x03; // one bit past the one flag
        CHECK(!decodes(k));

        feed::InputRecord pad = aPad();
        pad.padButtons = feed::kPadButtonsMask;
        CHECK(decodes(pad));
        pad.padButtons = feed::kPadButtonsMask | 0x0800; // the unnamed bit
        CHECK(!decodes(pad));
        pad.padButtons = feed::kPadButtonsMask | 0x400000; // one past misc
        CHECK(!decodes(pad));
    }

    SECTION("Feed input — text: valid UTF-8 of 1 to 64 bytes, nothing else");
    {
        auto text = [](const std::vector<uint8_t>& body) {
            std::vector<uint8_t> v{static_cast<uint8_t>(feed::InputType::Text)};
            v.insert(v.end(), body.begin(), body.end());
            return v;
        };
        CHECK(!decodes(text({})));
        CHECK(decodes(text(std::vector<uint8_t>(64, 'a'))));
        CHECK(!decodes(text(std::vector<uint8_t>(65, 'a'))));
        CHECK(!decodes(text({0xC0, 0x80})));             // overlong NUL
        CHECK(!decodes(text({0xE0, 0x80, 0x80})));       // overlong
        CHECK(!decodes(text({0xED, 0xA0, 0x80})));       // a surrogate
        CHECK(!decodes(text({0xF4, 0x90, 0x80, 0x80}))); // past U+10FFFF
        CHECK(!decodes(text({0xF5, 0x80, 0x80, 0x80})));
        CHECK(!decodes(text({0xE2, 0x82})));     // cut short
        CHECK(!decodes(text({0x80})));           // a lone continuation
        CHECK(!decodes(text({'a', 0x00, 'b'}))); // NUL
        CHECK(decodes(text({'\n', '\t'})));
    }

    SECTION("Feed input — a position lies within a picture of at least one pixel");
    {
        feed::InputRecord p = of(feed::InputType::MousePos);
        p.refW = 0;
        p.refH = 1080;
        CHECK(!decodes(p));
        p.refW = 1920;
        p.refH = 0;
        CHECK(!decodes(p));
        p.refH = -1;
        CHECK(!decodes(p));
        p.refH = 1080;
        p.x = -1;
        CHECK(!decodes(p));
        p.x = 1921;
        CHECK(!decodes(p));
        p.x = 0;
        p.y = 1081;
        CHECK(!decodes(p));
        p.y = 1080;
        CHECK(decodes(p));
        feed::InputRecord one = of(feed::InputType::MousePos);
        one.refW = 1;
        one.refH = 1;
        CHECK(decodes(one));
    }

    SECTION("Feed input — mouse buttons 1 to 5, locks of the three keys, nothing past");
    {
        feed::InputRecord b = of(feed::InputType::MouseButton);
        b.button = 0;
        CHECK(!decodes(b));
        b.button = 6;
        CHECK(!decodes(b));
        b.button = 1;
        CHECK(decodes(b));
        feed::InputRecord l = of(feed::InputType::LockKeys);
        l.locks = 0x08;
        CHECK(!decodes(l));
    }

    SECTION("Feed input — the pen within its ranges: no NaN, no infinity, nothing past");
    {
        feed::InputRecord pen = of(feed::InputType::Pen);
        pen.penEvent = feed::kPenDown;
        CHECK(decodes(pen));
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        for (const float bad : {nan, inf, -inf, -0.01f, 1.01f}) {
            feed::InputRecord r = pen;
            r.penX = bad;
            CHECK(!decodes(r));
            r = pen;
            r.penY = bad;
            CHECK(!decodes(r));
            r = pen;
            r.penPressure = bad;
            CHECK(!decodes(r));
        }
        feed::InputRecord r = pen;
        r.penRotation = 360;
        CHECK(!decodes(r));
        r.penRotation = feed::kPenRotationUnknown;
        CHECK(decodes(r));
        r.penTilt = 91;
        CHECK(!decodes(r));
        r.penTilt = feed::kPenTiltUnknown;
        CHECK(decodes(r));
        r.penButtons = 0x08;
        CHECK(!decodes(r));
        r.penButtons = 0;
        r.penTool = 3;
        CHECK(!decodes(r));
        r.penTool = 0;
        r.penEvent = 0x04;
        CHECK(!decodes(r));
        r.penEvent = feed::kPenHoverLeave;
        CHECK(decodes(r));
    }

    SECTION("Feed input — a pad is one of the subscriber's own four, of a known type");
    {
        for (const feed::InputType type : {feed::InputType::PadArrival, feed::InputType::PadState,
                                           feed::InputType::PadRemoval}) {
            feed::InputRecord r = of(type);
            r.pad = 3;
            CHECK(decodes(r));
            r.pad = 4;
            CHECK(!decodes(r));
            r.pad = 255;
            CHECK(!decodes(r));
        }
        feed::InputRecord a = of(feed::InputType::PadArrival);
        a.padType = 4;
        CHECK(!decodes(a));
    }

    SECTION("Feed input — rights: a watcher sends nothing, a pad player its pads alone");
    {
        const feed::InputType all[] = {
            feed::InputType::Key,         feed::InputType::MouseMove,  feed::InputType::MousePos,
            feed::InputType::MouseButton, feed::InputType::Scroll,     feed::InputType::HScroll,
            feed::InputType::Text,        feed::InputType::Pen,        feed::InputType::PadArrival,
            feed::InputType::PadState,    feed::InputType::PadRemoval, feed::InputType::LockKeys,
            feed::InputType::Release};
        for (const feed::InputType type : all) {
            CHECK(!feed::allowed(feed::Rights::Watch, type));
            CHECK(feed::allowed(feed::Rights::Full, type));
            const bool pad =
                type == feed::InputType::PadArrival || type == feed::InputType::PadState ||
                type == feed::InputType::PadRemoval || type == feed::InputType::Release;
            CHECK_EQ(feed::allowed(feed::Rights::Pad, type), pad);
        }
    }

    SECTION("Feed input — the bucket: 4000 at once, then 2000 a second, never more held");
    {
        feed::InputBucket bucket;
        int64_t now = 1'000'000;
        int taken = 0;
        while (taken < 5000 && bucket.take(now))
            ++taken;
        CHECK_EQ(taken, 4000);
        CHECK(!bucket.take(now));
        now += 500'000; // half a second: 1000 more
        taken = 0;
        while (taken < 5000 && bucket.take(now))
            ++taken;
        CHECK_EQ(taken, 1000);
        now += 60'000'000; // a minute of silence fills it, no further
        taken = 0;
        while (taken < 10000 && bucket.take(now))
            ++taken;
        CHECK_EQ(taken, 4000);
        // A clock that goes back gives nothing.
        CHECK(!bucket.take(now - 1'000'000));
    }

    SECTION("Feed wire — an input is 1 to 65 bytes, never a keyframe; another version is "
            "refused");
    {
        feed::Header h;
        h.kind = feed::Kind::Input;
        uint8_t raw[feed::kHeaderSize];
        feed::Header out;
        for (const uint32_t size : {0u, 66u, 4096u}) {
            h.payloadSize = size;
            feed::encodeHeader(h, raw);
            CHECK(feed::decodeHeader(raw, sizeof(raw), out) == feed::Parse::Bad);
        }
        h.payloadSize = 65;
        feed::encodeHeader(h, raw);
        CHECK(feed::decodeHeader(raw, sizeof(raw), out) == feed::Parse::Ok);
        h.keyframe = true;
        feed::encodeHeader(h, raw);
        CHECK(feed::decodeHeader(raw, sizeof(raw), out) == feed::Parse::Bad);
        h.keyframe = false;
        feed::encodeHeader(h, raw);
        raw[4] = 2; // the version before inputs
        CHECK(feed::decodeHeader(raw, sizeof(raw), out) == feed::Parse::Bad);
    }

    SECTION("Feed pipe — an input before the hello closes the connection");
    {
        Pub p;
        const QByteArray token = feedpipe::newToken();
        p.pub.grant(2, token, feed::Rights::Full);
        CHECK(p.pub.start());
        RawSub s;
        CHECK(s.open(p.name));
        s.input(aKey());
        CHECK(waitFor([&]() { return s.closed(); }));
        CHECK_EQ(p.inputCount(), size_t(0));
        p.pub.stop();
    }

    SECTION("Feed pipe — a subscriber's picture, sound or command closes it alone");
    {
        Pub p;
        const QByteArray tokenA = feedpipe::newToken();
        const QByteArray tokenB = feedpipe::newToken();
        p.pub.grant(1, tokenA, feed::Rights::Full);
        p.pub.grant(2, tokenB, feed::Rights::Full);
        CHECK(p.pub.start());
        RawSub stays;
        CHECK(stays.open(p.name));
        stays.hello(tokenB);
        CHECK(waitFor([&]() { return p.pub.subscribers() == 1; }));

        auto closesIt = [&](auto sendBad) {
            RawSub s;
            if (!s.open(p.name)) return false;
            s.hello(tokenA);
            if (!waitFor([&]() { return p.pub.subscribers() == 2; })) return false;
            sendBad(s);
            const bool closed = waitFor([&]() { return s.closed(); });
            return closed && waitFor([&]() { return p.pub.subscribers() == 1; });
        };
        CHECK(closesIt([](RawSub& s) { s.send(feed::Kind::Frame, {0, 0, 0, 1, 0x65}); }));
        CHECK(closesIt(
            [](RawSub& s) { s.send(feed::Kind::Audio, std::vector<uint8_t>(40, 1), 480); }));
        CHECK(closesIt([](RawSub& s) {
            s.control(QJsonObject{{QStringLiteral("type"), QStringLiteral("quit")}});
        }));
        CHECK(closesIt([](RawSub& s) {
            s.control(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")}});
        }));
        // A control announced past what one may be: closed on its header,
        // before any of its payload.
        CHECK(closesIt([](RawSub& s) {
            feed::Header h;
            h.kind = feed::Kind::Control;
            h.payloadSize = FeedPublisher::kMaxControlFromSubscriber + 1;
            std::vector<uint8_t> raw(feed::kHeaderSize);
            feed::encodeHeader(h, raw.data());
            s.sendBytes(raw);
        }));
        CHECK(closesIt([](RawSub& s) {
            s.send(feed::Kind::Input,
                   {static_cast<uint8_t>(feed::InputType::MouseButton), 1, 9, 0});
        }));

        // The allowed controls still pass, and the other subscriber is in.
        stays.control(QJsonObject{{QStringLiteral("type"), QStringLiteral("idr")}});
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(p.mutex);
            return !p.controls.empty() && p.controls.back() == QStringLiteral("idr");
        }));
        CHECK(!stays.closed());
        CHECK_EQ(p.pub.subscribers(), 1);
        p.pub.stop();
    }

    SECTION("Feed pipe — rights come with the token: watch drops, pad lets pads, full all");
    {
        Pub p;
        const QByteArray watch = feedpipe::newToken();
        const QByteArray pad = feedpipe::newToken();
        const QByteArray full = feedpipe::newToken();
        p.pub.grant(1, watch); // no rights named: a watcher
        p.pub.grant(2, pad, feed::Rights::Pad);
        p.pub.grant(3, full, feed::Rights::Full);
        CHECK(p.pub.start());
        RawSub w, g, f;
        CHECK(w.open(p.name));
        CHECK(g.open(p.name));
        CHECK(f.open(p.name));
        w.hello(watch);
        g.hello(pad);
        f.hello(full);
        CHECK(waitFor([&]() { return p.pub.subscribers() == 3; }));

        w.input(aKey());
        w.input(aPad());
        g.input(aKey());
        g.input(aPad());
        f.input(aKey());
        CHECK(waitFor([&]() { return p.inputCount() == 2; }));
        CHECK(waitFor([&]() { return p.pub.inputsRefused() == 3; }));
        settle(100);
        {
            std::lock_guard<std::mutex> lock(p.mutex);
            CHECK_EQ(p.inputs.size(), size_t(2));
            bool padFrom2 = false, keyFrom3 = false;
            for (const auto& [slot, in] : p.inputs) {
                padFrom2 |= slot == 2 && in.type == feed::InputType::PadState;
                keyFrom3 |= slot == 3 && in.type == feed::InputType::Key;
            }
            CHECK(padFrom2);
            CHECK(keyFrom3);
        }
        // Refused, not cut: all three are still in.
        CHECK_EQ(p.pub.subscribers(), 3);
        p.pub.stop();
    }

    SECTION("Feed pipe — rights that go down are told, and apply at once");
    {
        Pub p;
        const QByteArray token = feedpipe::newToken();
        p.pub.grant(4, token, feed::Rights::Full);
        CHECK(p.pub.start());
        RawSub s;
        CHECK(s.open(p.name));
        s.hello(token);
        CHECK(waitFor([&]() { return p.pub.subscribers() == 1; }));
        s.input(aKey());
        CHECK(waitFor([&]() { return p.inputCount() == 1; }));

        p.pub.setRights(4, feed::Rights::Pad);
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(p.mutex);
            return p.lowered.size() == 1 && p.lowered[0] == p.joinedIds.back();
        }));
        s.input(aKey());
        s.input(aPad());
        CHECK(waitFor([&]() { return p.inputCount() == 2; }));
        CHECK(waitFor([&]() { return p.pub.inputsRefused() == 1; }));

        // Up again, by a grant of the same token: no "lowered", the key passes.
        p.pub.grant(4, token, feed::Rights::Full);
        settle(100);
        s.input(aKey());
        CHECK(waitFor([&]() { return p.inputCount() == 3; }));
        {
            std::lock_guard<std::mutex> lock(p.mutex);
            CHECK_EQ(p.lowered.size(), size_t(1));
        }
        // Rights for a slot with no token are nobody's.
        p.pub.setRights(9, feed::Rights::Full);
        CHECK(!s.closed());
        p.pub.stop();
    }

    SECTION("Feed pipe — a flood of input closes its sender alone");
    {
        Pub p;
        const QByteArray tokenA = feedpipe::newToken();
        const QByteArray tokenB = feedpipe::newToken();
        p.pub.grant(1, tokenA, feed::Rights::Full);
        p.pub.grant(2, tokenB, feed::Rights::Full);
        CHECK(p.pub.start());
        RawSub flood, calm;
        CHECK(flood.open(p.name));
        CHECK(calm.open(p.name));
        flood.hello(tokenA);
        calm.hello(tokenB);
        CHECK(waitFor([&]() { return p.pub.subscribers() == 2; }));
        // Past what the bucket holds, in one go: far faster than it fills.
        feed::InputRecord move = of(feed::InputType::MouseMove);
        move.x = 1;
        std::vector<uint8_t> burst;
        feed::Header h;
        h.kind = feed::Kind::Input;
        const std::vector<uint8_t> one = feed::encodeInput(move);
        const std::vector<uint8_t> msg = feed::message(h, one.data(), one.size());
        for (int i = 0; i < 4500; ++i)
            burst.insert(burst.end(), msg.begin(), msg.end());
        flood.sendBytes(burst);
        CHECK(waitFor([&]() { return flood.closed(); }));
        CHECK(waitFor([&]() { return p.pub.subscribers() == 1; }));
        const size_t before = p.inputCount();
        CHECK(before < size_t(4500)); // cut before the burst was through
        calm.input(aKey());
        CHECK(waitFor([&]() { return p.inputCount() == before + 1; }));
        p.pub.stop();
    }

    SECTION("Feed pipe — one subscriber per token at a time");
    {
        Pub p;
        const QByteArray token = feedpipe::newToken();
        p.pub.grant(3, token, feed::Rights::Full);
        CHECK(p.pub.start());
        RawSub first;
        CHECK(first.open(p.name));
        first.hello(token);
        CHECK(waitFor([&]() { return p.pub.subscribers() == 1; }));
        RawSub second;
        CHECK(second.open(p.name));
        second.hello(token);
        CHECK(waitFor([&]() { return second.closed(); }));
        CHECK_EQ(p.pub.subscribers(), 1);
        CHECK(!first.closed());
        // Once the first has gone, the token lets one in again.
        first.socket.abort();
        CHECK(waitFor([&]() { return p.pub.subscribers() == 0; }));
        RawSub third;
        CHECK(third.open(p.name));
        third.hello(token);
        CHECK(waitFor([&]() { return p.pub.subscribers() == 1; }));
        p.pub.stop();
    }

    SECTION("Feed pipe — a message for one subscriber reaches it alone");
    {
        Pub p;
        const QByteArray tokenA = feedpipe::newToken();
        const QByteArray tokenB = feedpipe::newToken();
        p.pub.grant(1, tokenA, feed::Rights::Pad);
        p.pub.grant(2, tokenB, feed::Rights::Pad);
        CHECK(p.pub.start());
        RawSub a, b;
        CHECK(a.open(p.name));
        a.hello(tokenA);
        CHECK(waitFor([&]() { return p.pub.subscribers() == 1; }));
        const int idA = p.lastJoined();
        CHECK(b.open(p.name));
        b.hello(tokenB);
        CHECK(waitFor([&]() { return p.pub.subscribers() == 2; }));
        p.pub.publishTo(idA, QJsonObject{{QStringLiteral("type"), QStringLiteral("rumble")},
                                         {QStringLiteral("pad"), 0}});
        auto has = [](RawSub& s) {
            for (const QString& t : s.controlTypes())
                if (t == QStringLiteral("rumble")) return true;
            return false;
        };
        CHECK(waitFor([&]() { return has(a); }));
        settle(150);
        CHECK(!has(b));
        // A subscriber that has gone: nothing, and nothing breaks.
        p.pub.publishTo(9999, QJsonObject{{QStringLiteral("type"), QStringLiteral("rumble")}});
        p.pub.stop();
    }
}
