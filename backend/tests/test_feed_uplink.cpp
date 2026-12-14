/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A guest of a GameStream host's shared feed (FeedInputUplink): its input
 * goes up the feed's pipe as records the feed reads whole, never one it would
 * cut the guest for; its watchdog's releases go up too, the long one whole
 * (Release); `alive` at most once a second while its page beats; the feed's
 * `info` says which host it streams, and a guest of the other kind is told;
 * a GameStream host's feed is first waited for longer.
 */
#include "test_framework.h"

#include "streaming/FeedInfo.h"
#include "streaming/FeedInputUplink.h"
#include "streaming/FeedPublisher.h"
#include "streaming/FeedSubscriber.h"
#include "streaming/InputWatchdog.h"

#include "Limelight.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QThread>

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

/// What went up the pipe, in order.
struct Sent
{
    std::vector<feed::InputRecord> records;
    int alives = 0;

    FeedInputUplink make()
    {
        return FeedInputUplink([this](const feed::InputRecord& r) { records.push_back(r); },
                               [this]() { ++alives; });
    }
    int count(feed::InputType type) const
    {
        int n = 0;
        for (const auto& r : records)
            if (r.type == type) ++n;
        return n;
    }
    /// Every record sent is one the feed reads whole.
    bool allReadable() const
    {
        for (const auto& r : records) {
            const std::vector<uint8_t> bytes = feed::encodeInput(r);
            feed::InputRecord back;
            if (!feed::decodeInput(bytes.data(), bytes.size(), back)) return false;
        }
        return true;
    }
};

/// What the watchdog did on this machine, when this machine is the host.
struct Local
{
    std::vector<std::string> calls;
    InputWatchdog::Sink sink()
    {
        InputWatchdog::Sink s;
        s.releaseKey = [this](const InputWatchdog::HeldKey& k) {
            calls.push_back("key " + std::to_string(k.keyCode));
        };
        s.releaseButton = [this](int b) { calls.push_back("button " + std::to_string(b)); };
        s.liftPen = [this]() { calls.push_back("pen"); };
        s.cancelTouch = [this]() { calls.push_back("touch"); };
        return s;
    }
};

InputWatchdog::HeldKey held(short code, bool hold = false)
{
    InputWatchdog::HeldKey k;
    k.keyCode = code;
    k.hold = hold;
    return k;
}

} // namespace

void run_feed_uplink_tests()
{
    SECTION("Feed info — a GameStream host's feed: read as any feed's, and says so");
    {
        const QJsonObject j = feedinfo::gameStream(1920, 1080, 60, VIDEO_FORMAT_H264, true);
        mw::native::SessionInfo s;
        int format = 0;
        QString encoder;
        QString description;
        CHECK(feedinfo::fromJson(j, s, format, encoder, description));
        CHECK_EQ(s.width, 1920);
        CHECK_EQ(s.height, 1080);
        CHECK_EQ(s.fps, 60);
        CHECK(s.codec == mw::native::Codec::H264);
        CHECK_EQ(s.displayId, -1);
        CHECK_EQ(format, VIDEO_FORMAT_H264);
        CHECK_EQ(feedinfo::audioFrameOf(j), 240);
        CHECK(feedinfo::isGameStream(j));
        CHECK(feedinfo::penOf(j));
        CHECK(!feedinfo::penOf(feedinfo::gameStream(1280, 720, 30, VIDEO_FORMAT_H264, false)));
        // A native feed's info says neither.
        mw::native::SessionInfo n;
        n.width = 1280;
        n.height = 720;
        const QJsonObject native = feedinfo::toJson(n, VIDEO_FORMAT_H264, QString(), QString());
        CHECK(!feedinfo::isGameStream(native));
        CHECK(!feedinfo::penOf(native));
    }

    SECTION("Feed subscriber — a GameStream host's feed is first waited for longer (the owner's "
            "cut, then its session), both under the page's 25 s");
    {
        CHECK_EQ(FeedSubscriber::firstInfoMs(false), 8000);
        CHECK_EQ(FeedSubscriber::firstInfoMs(true), 20000);
        CHECK(FeedSubscriber::firstInfoMs(true) < 25000);
    }

    SECTION("Feed uplink — each input goes up as the record GameStream's wire would carry");
    {
        Sent sent;
        FeedInputUplink up = sent.make();
        up.key(0x41, true, static_cast<char>(0xF3), static_cast<char>(0x03), true);
        CHECK_EQ(sent.records.size(), size_t(1));
        CHECK(sent.records[0].type == feed::InputType::Key);
        CHECK_EQ(int(sent.records[0].keyCode), 0x41);
        CHECK(sent.records[0].down);
        CHECK(sent.records[0].hold);
        CHECK_EQ(int(sent.records[0].modifiers), 0x03); // only the four LI names
        CHECK_EQ(int(sent.records[0].keyFlags), 0x01);
        up.mouseMove(-5, 7);
        up.mousePosition(10, 20, 1920, 1080);
        up.mouseButton(true, 3, false);
        up.scroll(120);
        up.hscroll(-120);
        up.lockKeys(true, false, true);
        up.release(true);
        CHECK_EQ(sent.count(feed::InputType::MouseMove), 1);
        CHECK_EQ(sent.count(feed::InputType::MousePos), 1);
        CHECK_EQ(sent.count(feed::InputType::MouseButton), 1);
        CHECK_EQ(sent.count(feed::InputType::Scroll), 1);
        CHECK_EQ(sent.count(feed::InputType::HScroll), 1);
        CHECK_EQ(sent.count(feed::InputType::LockKeys), 1);
        CHECK_EQ(int(sent.records[6].locks), 0x05);
        CHECK(sent.records.back().type == feed::InputType::Release);
        CHECK(sent.records.back().includeHold);
        CHECK(sent.allReadable());
        CHECK_EQ(int(up.invalid()), 0);
    }

    SECTION("Feed uplink — what the feed would cut the guest for is never sent");
    {
        Sent sent;
        FeedInputUplink up = sent.make();
        up.mouseButton(true, 0, false);
        up.mouseButton(true, 6, false);
        up.mousePosition(10, 10, 0, 1080);      // no picture to place it in
        up.mousePosition(2000, 10, 1920, 1080); // outside it
        CHECK(sent.records.empty());
        CHECK_EQ(int(up.invalid()), 4);
    }

    SECTION("Feed uplink — text cut at 64 bytes, never inside a character");
    {
        Sent sent;
        FeedInputUplink up = sent.make();
        up.text(QString(70, QLatin1Char('a')));
        CHECK_EQ(sent.records.size(), size_t(2));
        CHECK_EQ(sent.records[0].text.size(), size_t(64));
        CHECK_EQ(sent.records[1].text.size(), size_t(6));
        sent.records.clear();
        // 3 bytes each: 21 fit in 63, the 22nd starts the next record.
        up.text(QString(30, QChar(0x20AC)));
        CHECK_EQ(sent.records.size(), size_t(2));
        CHECK_EQ(sent.records[0].text.size(), size_t(63));
        CHECK_EQ(sent.records[1].text.size(), size_t(27));
        sent.records.clear();
        // 4 bytes each, two UTF-16 units: 16 in the first record, whole.
        QString faces;
        for (int i = 0; i < 20; ++i)
            faces += QString::fromUtf8("\xF0\x9F\x98\x80");
        up.text(faces);
        CHECK_EQ(sent.records.size(), size_t(2));
        CHECK_EQ(sent.records[0].text.size(), size_t(64));
        CHECK_EQ(sent.records[1].text.size(), size_t(16));
        CHECK(sent.allReadable());
        sent.records.clear();
        up.text(QString());
        CHECK(sent.records.empty());
        // A character typed as a key: its text on the press alone.
        up.keyChar(QStringLiteral("é"), true);
        up.keyChar(QStringLiteral("é"), false);
        CHECK_EQ(sent.records.size(), size_t(1));
        CHECK(sent.records[0].type == feed::InputType::Text);
    }

    SECTION("Feed uplink — Ctrl+Alt+Del as its three keys; pads and a pen the host lacks, kept");
    {
        Sent sent;
        FeedInputUplink up = sent.make();
        up.secureAttention();
        CHECK_EQ(sent.count(feed::InputType::Key), 6);
        CHECK(sent.records[0].down && sent.records[0].keyCode == 0x11);
        CHECK(!sent.records[5].down && sent.records[5].keyCode == 0x11);
        sent.records.clear();
        // A page's fifth pad, or a number no page has: not sent.
        up.padArrival(4, 1, true);
        up.padState(-1, 1, 0, 0, 0, 0, 0, 0);
        CHECK(sent.records.empty());
        CHECK_EQ(int(up.padsDropped()), 2);
        PenEvent e;
        e.eventType = Pen::kDown;
        e.x = 0.5f;
        e.y = 0.5f;
        up.pen(e);
        CHECK(sent.records.empty()); // the host takes no pen
        up.setPen(true);
        up.pen(e);
        CHECK_EQ(sent.count(feed::InputType::Pen), 1);
        CHECK(sent.allReadable());
    }

    SECTION("Feed uplink — a pad goes up under the page's number, as the feed reads it");
    {
        Sent sent;
        FeedInputUplink up = sent.make();
        up.padArrival(2, 7, true); // a type the wire does not name: an unknown pad
        up.padState(2, 0xFFFFFFFFu, 255, 10, -32768, 32767, 5, -5);
        up.padRemoval(2);
        CHECK_EQ(sent.records.size(), size_t(3));
        CHECK(sent.allReadable());
        CHECK(sent.records[0].type == feed::InputType::PadArrival);
        CHECK_EQ(int(sent.records[0].pad), 2);
        CHECK_EQ(int(sent.records[0].padType), 0);
        CHECK(sent.records[0].padRumble);
        CHECK(sent.records[1].type == feed::InputType::PadState);
        CHECK_EQ(sent.records[1].padButtons, feed::kPadButtonsMask);
        CHECK_EQ(int(sent.records[1].leftStickX), -32768);
        CHECK(sent.records[2].type == feed::InputType::PadRemoval);
        CHECK_EQ(int(up.padsDropped()), 0);
        // The watchdog's pad back at rest: its state at rest, up the pipe.
        sent.records.clear();
        FeedInputUplink* raw = &up;
        Local local;
        InputWatchdog::Sink sink = FeedInputUplink::routed(local.sink(), [raw]() { return raw; });
        sink.neutralizePad(1, 0x2);
        CHECK_EQ(sent.records.size(), size_t(1));
        CHECK(sent.records[0].type == feed::InputType::PadState);
        CHECK_EQ(int(sent.records[0].pad), 1);
        CHECK_EQ(sent.records[0].padButtons, 0u);
        CHECK(local.calls.empty());
    }

    SECTION("Feed uplink — the feed back: the pads still plugged in arrive again, nothing more");
    {
        Sent sent;
        FeedInputUplink up = sent.make();
        up.padArrival(0, 1, false);
        up.padArrival(2, 3, true);
        up.padState(2, 0x1000, 0, 0, 0, 0, 0, 0);
        up.padRemoval(0);
        up.padArrival(4, 1, true); // a page's fifth pad: never sent, never said again
        sent.records.clear();
        up.replayPads();
        CHECK_EQ(sent.records.size(), size_t(1));
        CHECK(sent.allReadable());
        CHECK(sent.records[0].type == feed::InputType::PadArrival);
        CHECK_EQ(int(sent.records[0].pad), 2);
        CHECK_EQ(int(sent.records[0].padType), 3);
        CHECK(sent.records[0].padRumble);
        // Said again as often as the feed comes back; gone once removed.
        sent.records.clear();
        up.replayPads();
        CHECK_EQ(sent.count(feed::InputType::PadArrival), 1);
        up.padRemoval(2);
        sent.records.clear();
        up.replayPads();
        CHECK(sent.records.empty());
        // Detached: nothing, whatever was plugged in.
        up.padArrival(1, 1, false);
        up.detach();
        up.replayPads();
        CHECK_EQ(sent.count(feed::InputType::PadArrival), 1); // the arrival itself
    }

    SECTION("Feed uplink — alive at most once a second, and nothing once detached");
    {
        Sent sent;
        FeedInputUplink up = sent.make();
        for (int64_t ms = 0; ms < 3000; ms += 100)
            up.heartbeat(ms);
        CHECK_EQ(sent.alives, 3);
        up.detach();
        up.heartbeat(10000);
        up.key(0x41, true, 0, 0, false);
        CHECK_EQ(sent.alives, 3);
        CHECK(sent.records.empty());
    }

    SECTION("Feed uplink — the watchdog's long release goes up whole, the short one key by key");
    {
        Sent sent;
        FeedInputUplink up = sent.make();
        Local local;
        FeedInputUplink* current = &up;
        InputWatchdog dog(FeedInputUplink::routed(local.sink(), [&current]() { return current; }));
        qint64 now = 1000;
        dog.setClock([&now]() { return now; });
        dog.sync({}, 0, false); // the page heartbeats: armed
        dog.noteClientAlive();
        dog.noteKey(held(0x11), true);       // Ctrl
        dog.noteKey(held(0x57), true);       // W
        dog.noteKey(held(0x20, true), true); // Space, held on purpose
        dog.noteButton(1, true, false);
        // A short stall: W and the button go up one by one, Ctrl and Space
        // stay, and no Release (it would let go of Ctrl on the feed).
        now += InputWatchdog::kStaleMs;
        dog.tick();
        CHECK_EQ(sent.count(feed::InputType::Release), 0);
        CHECK_EQ(sent.count(feed::InputType::Key), 1);
        CHECK_EQ(int(sent.records[0].keyCode), 0x57);
        CHECK(!sent.records[0].down);
        CHECK_EQ(sent.count(feed::InputType::MouseButton), 1);
        // The long one: what is left up one by one, then Release(true).
        now += InputWatchdog::kStaleHoldMs;
        dog.tick();
        CHECK_EQ(sent.count(feed::InputType::Release), 1);
        CHECK(sent.records.back().type == feed::InputType::Release);
        CHECK(sent.records.back().includeHold);
        CHECK(local.calls.empty()); // nothing pressed on this machine
        CHECK(sent.allReadable());
        // releaseHeldInputs(false), modifiers not kept: Release(false).
        sent.records.clear();
        dog.release(false);
        CHECK_EQ(sent.count(feed::InputType::Release), 1);
        CHECK(!sent.records.back().includeHold);
    }

    SECTION("Feed uplink — on this machine's own host, the watchdog's sink is the local one");
    {
        Sent sent;
        FeedInputUplink up = sent.make();
        Local local;
        InputWatchdog dog(
            FeedInputUplink::routed(local.sink(), []() -> FeedInputUplink* { return nullptr; }));
        dog.noteKey(held(0x57), true);
        dog.noteButton(2, true, false);
        dog.release(true);
        CHECK(sent.records.empty());
        CHECK_EQ(local.calls.size(), size_t(4));
        CHECK(local.calls[0] == "key 87");
        CHECK(local.calls[1] == "button 2");
        CHECK(local.calls[2] == "pen");
        CHECK(local.calls[3] == "touch");
    }

    SECTION("Feed uplink — through a real pipe: the feed hears the guest's input and its alive");
    {
        const QString name = feedpipe::newName(QStringLiteral("test"));
        FeedPublisher pub(name);
        std::mutex mutex;
        std::vector<feed::InputRecord> got;
        int alives = 0;
        QObject::connect(
            &pub, &FeedPublisher::inputReceived, &pub,
            [&](int, int, feed::Rights, bool, const feed::InputRecord& r) {
                std::lock_guard<std::mutex> lock(mutex);
                got.push_back(r);
            },
            Qt::DirectConnection);
        QObject::connect(
            &pub, &FeedPublisher::subscriberAlive, &pub,
            [&](int) {
                std::lock_guard<std::mutex> lock(mutex);
                ++alives;
            },
            Qt::DirectConnection);
        const QByteArray token = feedpipe::newToken();
        pub.grant(1, token, feed::Rights::Full, false);
        CHECK(pub.start());
        pub.setInfo(feedinfo::gameStream(1280, 720, 60, VIDEO_FORMAT_H264, false));
        FeedSubscriber sub(name, token, 1);
        QJsonObject info;
        QString why;
        CHECK(sub.start(3000, &info, &why));
        CHECK(feedinfo::isGameStream(info));
        FeedSubscriber* s = &sub;
        FeedInputUplink up([s](const feed::InputRecord& r) { s->sendInput(r); },
                           [s]() {
                               s->sendControl(
                                   QJsonObject{{QStringLiteral("type"), QStringLiteral("alive")}});
                           });
        up.key(0x41, true, 0, 0, false);
        up.key(0x41, false, 0, 0, false);
        up.text(QStringLiteral("hi"));
        up.heartbeat(0);
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(mutex);
            return got.size() == 3 && alives == 1;
        }));
        {
            std::lock_guard<std::mutex> lock(mutex);
            CHECK(got[0].type == feed::InputType::Key && got[0].down);
            CHECK(got[1].type == feed::InputType::Key && !got[1].down);
            CHECK(got[2].type == feed::InputType::Text && got[2].text == "hi");
        }
        CHECK(sub.isConnected());
        up.detach();
        sub.stop();
        pub.stop();
    }
}
