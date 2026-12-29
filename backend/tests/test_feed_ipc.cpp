/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The guests' shared feed over its local pipe (plan « flux commun des
 * invités », S3): who gets in, what they are told first, the pictures in order
 * with their stamps, the way back for control messages, and a subscriber that
 * stops reading, which must never hold the feed back.
 */
#include "test_framework.h"

#include "streaming/FeedCodecNews.h"
#include "streaming/FeedCursor.h"
#include "streaming/FeedInfo.h"
#include "streaming/FeedPublisher.h"
#include "streaming/FeedSubscriber.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QLocalSocket>
#include <QThread>
#include <QtNumeric>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

namespace {

/// Pump this thread's events until @p done or @p ms pass.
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

struct Received
{
    std::mutex mutex;
    std::vector<uint32_t> numbers;
    std::vector<bool> keyframes;
    std::vector<int64_t> present;
    std::vector<size_t> sizes;
    bool payloadIntact = true;
};

} // namespace

void run_feed_ipc_tests()
{
    SECTION("Feed pipe — names differ per launch, tokens are 128 bits, compared whole");
    {
        const QString a = feedpipe::newName(QStringLiteral("MoonlightWeb-dev"));
        const QString b = feedpipe::newName(QStringLiteral("MoonlightWeb-dev"));
        CHECK(a != b);
        CHECK(a.startsWith(QStringLiteral("mw-feed-MoonlightWeb-dev-")));
        const QByteArray t = feedpipe::newToken();
        CHECK_EQ(t.size(), qsizetype(32));
        CHECK(feedpipe::sameToken(t, t));
        QByteArray other = t;
        other[31] = other[31] == 'a' ? 'b' : 'a';
        CHECK(!feedpipe::sameToken(t, other));
        CHECK(!feedpipe::sameToken(t, t.left(31)));
        CHECK(!feedpipe::sameToken(QByteArray(), QByteArray()));
    }

    SECTION("Feed info — a guest describes to its browser the feed's session, word for word");
    {
        mw::native::SessionInfo s;
        s.displayId = 2;
        s.width = 1920;
        s.height = 1080;
        s.fps = 60;
        s.codec = mw::native::Codec::Hevc;
        s.encoder = mw::native::EncoderApi::Vpl;
        s.gpuName = "Intel(R) Arc(TM) A380 Graphics";
        s.displayWidth = 2560;
        s.displayHeight = 1440;
        s.hdrCapable = true;
        s.desktopLeft = 2560;
        s.desktopRight = 5120;
        s.desktopBottom = 1440;
        s.intraRefresh = true;
        s.intraRefreshFrames = 240;
        s.referenceInvalidation = true; // the feed's own; never a guest's
        s.videoPipeline = mw::native::VideoPipeline::D3d11;
        s.videoPipelineRefused = true;
        const QJsonObject j = feedinfo::toJson(s, 0x0100, QStringLiteral("oneVPL (D3D11)"),
                                               QStringLiteral("Arc - oneVPL HEVC"));
        CHECK_EQ(j.value(QStringLiteral("type")).toString(), QStringLiteral("info"));
        mw::native::SessionInfo back;
        int format = 0;
        QString encoder;
        QString description;
        CHECK(feedinfo::fromJson(j, back, format, encoder, description));
        CHECK_EQ(back.displayId, 2);
        CHECK_EQ(back.width, 1920);
        CHECK_EQ(back.height, 1080);
        CHECK_EQ(back.fps, 60);
        CHECK(back.codec == mw::native::Codec::Hevc);
        CHECK(back.encoder == mw::native::EncoderApi::Vpl);
        CHECK_EQ(back.gpuName, std::string("Intel(R) Arc(TM) A380 Graphics"));
        CHECK_EQ(back.displayWidth, 2560);
        CHECK(back.hdrCapable);
        CHECK_EQ(back.desktopLeft, 2560);
        CHECK_EQ(back.desktopRight, 5120);
        CHECK_EQ(back.desktopBottom, 1440);
        CHECK(back.intraRefresh);
        CHECK_EQ(back.intraRefreshFrames, 240);
        CHECK(!back.referenceInvalidation);
        CHECK(back.videoPipeline == mw::native::VideoPipeline::D3d11);
        CHECK(back.videoPipelineRefused);
        CHECK(back.capture == mw::native::CaptureApi::None);
        CHECK_EQ(format, 0x0100);
        CHECK_EQ(encoder, QStringLiteral("oneVPL (D3D11)"));
        CHECK_EQ(description, QStringLiteral("Arc - oneVPL HEVC"));
        // Not an info, or one naming no frame: refused, nothing written.
        CHECK(!feedinfo::fromJson(QJsonObject{{QStringLiteral("type"), QStringLiteral("cursor")}},
                                  back, format, encoder, description));
        QJsonObject noFrame = j;
        noFrame[QStringLiteral("width")] = 0;
        CHECK(!feedinfo::fromJson(noFrame, back, format, encoder, description));
        CHECK_EQ(back.width, 1920);
    }

    SECTION("Feed pipe — a wrong token is refused, the right one is told `info` first");
    {
        const QString name = feedpipe::newName(QStringLiteral("test"));
        const QByteArray token = feedpipe::newToken();
        FeedPublisher pub(name);
        pub.grant(2, token);
        CHECK(pub.start());
        pub.setInfo(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")},
                                {QStringLiteral("codec"), QStringLiteral("HEVC")},
                                {QStringLiteral("width"), 1920},
                                {QStringLiteral("height"), 1080}});

        FeedSubscriber intruder(name, feedpipe::newToken(), 3);
        QString why;
        QJsonObject info;
        CHECK(!intruder.start(1500, &info, &why));
        CHECK(!why.isEmpty());
        CHECK_EQ(pub.subscribers(), 0);

        std::atomic<int> joined{0};
        QObject::connect(
            &pub, &FeedPublisher::subscriberJoined, &pub,
            [&joined](int, int slot) { joined = slot; }, Qt::DirectConnection);
        FeedSubscriber guest(name, token, 2);
        CHECK(guest.start(3000, &info, &why));
        CHECK_EQ(info.value(QStringLiteral("codec")).toString(), QStringLiteral("HEVC"));
        CHECK_EQ(info.value(QStringLiteral("height")).toInt(), 1080);
        CHECK(waitFor([&]() { return pub.subscribers() == 1; }));
        CHECK(waitFor([&]() { return joined.load() == 2; }));
        guest.stop();
        CHECK(waitFor([&]() { return pub.subscribers() == 0; }));
        pub.stop();
    }

    SECTION("Feed pipe — each slot its own token: it counts as that slot, and once withdrawn "
            "or replaced it lets nobody in and closes whoever came in with it");
    {
        const QString name = feedpipe::newName(QStringLiteral("test"));
        const QByteArray tokenA = feedpipe::newToken();
        const QByteArray tokenB = feedpipe::newToken();
        CHECK(!feedpipe::sameToken(tokenA, tokenB));
        FeedPublisher pub(name);
        pub.grant(2, tokenA);
        pub.grant(5, tokenB);
        CHECK(pub.start());
        pub.setInfo(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")}});

        std::atomic<int> joined{-1};
        std::atomic<int> left{-1};
        QObject::connect(
            &pub, &FeedPublisher::subscriberJoined, &pub,
            [&joined](int, int slot) { joined = slot; }, Qt::DirectConnection);
        QObject::connect(
            &pub, &FeedPublisher::subscriberLeft, &pub, [&left](int, int slot) { left = slot; },
            Qt::DirectConnection);

        QString why;
        QJsonObject info;
        // Slot 2's token, naming slot 7: it is slot 2, on its token's word.
        FeedSubscriber a(name, tokenA, 7);
        CHECK(a.start(3000, &info, &why));
        CHECK(waitFor([&]() { return joined.load() == 2; }));
        FeedSubscriber b(name, tokenB, 5);
        CHECK(b.start(3000, &info, &why));
        CHECK(waitFor([&]() { return joined.load() == 5; }));
        CHECK(waitFor([&]() { return pub.subscribers() == 2; }));

        // Slot 2 leaves: its subscriber is closed, the other one stays.
        pub.revoke(2);
        CHECK(waitFor([&]() { return left.load() == 2; }));
        CHECK(waitFor([&]() { return pub.subscribers() == 1; }));
        // Its token lets nobody in any more.
        FeedSubscriber again(name, tokenA, 2);
        CHECK(!again.start(1500, &info, &why));
        CHECK_EQ(pub.subscribers(), 1);

        // Slot 5 gets a new token: the old one's subscriber goes, the old
        // token is refused, the new one gets in.
        const QByteArray tokenC = feedpipe::newToken();
        pub.grant(5, tokenC);
        CHECK(waitFor([&]() { return left.load() == 5; }));
        CHECK(waitFor([&]() { return pub.subscribers() == 0; }));
        FeedSubscriber stale(name, tokenB, 5);
        CHECK(!stale.start(1500, &info, &why));
        FeedSubscriber c(name, tokenC, 5);
        CHECK(c.start(3000, &info, &why));
        CHECK(waitFor([&]() { return pub.subscribers() == 1; }));
        // The same token given again changes nothing: its subscriber stays.
        pub.grant(5, tokenC);
        QThread::msleep(200);
        CHECK_EQ(pub.subscribers(), 1);

        a.stop();
        b.stop();
        c.stop();
        pub.stop();
    }

    SECTION("Feed pipe — pictures arrive in order, whole, with the frame's own stamps");
    {
        const QString name = feedpipe::newName(QStringLiteral("test"));
        const QByteArray token = feedpipe::newToken();
        FeedPublisher pub(name);
        pub.grant(2, token);
        CHECK(pub.start());
        pub.setInfo(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")}});

        Received got;
        FeedSubscriber guest(name, token, 2);
        guest.setFrameCallback(
            [&got](const mw::native::feed::Header& h, const uint8_t* data, size_t size) {
                std::lock_guard<std::mutex> lock(got.mutex);
                got.numbers.push_back(h.frameNumber);
                got.keyframes.push_back(h.keyframe);
                got.present.push_back(h.presentUs);
                got.sizes.push_back(size);
                for (size_t i = 0; i < size; ++i)
                    if (data[i] != static_cast<uint8_t>(h.frameNumber + i))
                        got.payloadIntact = false;
            });
        QJsonObject info;
        CHECK(guest.start(3000, &info, nullptr));
        CHECK(waitFor([&]() { return pub.subscribers() == 1; }));

        for (uint32_t n = 0; n < 50; ++n) {
            std::vector<uint8_t> frame(1000 + n * 37);
            for (size_t i = 0; i < frame.size(); ++i)
                frame[i] = static_cast<uint8_t>(n + i);
            FeedPublisher::Stamps s;
            s.frameNumber = n;
            s.presentUs = 1000000 + n * 16667;
            s.capturedUs = s.presentUs + 100;
            s.submittedUs = s.capturedUs;
            s.convertedUs = s.submittedUs + 200;
            s.encodedUs = s.convertedUs + 3000;
            pub.publishFrame(frame.data(), frame.size(), n % 25 == 0, s);
            // The pace of a stream, so no picture has a reason to be dropped.
            QThread::msleep(2);
        }
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(got.mutex);
            return got.numbers.size() == 50;
        }));
        {
            std::lock_guard<std::mutex> lock(got.mutex);
            bool ordered = true;
            for (size_t i = 0; i < got.numbers.size(); ++i)
                if (got.numbers[i] != i) ordered = false;
            CHECK(ordered);
            CHECK(got.payloadIntact);
            CHECK(got.keyframes.size() == 50 && got.keyframes[0] && got.keyframes[25] &&
                  !got.keyframes[1]);
            CHECK(got.present.size() == 50 && got.present[3] == 1000000 + 3 * 16667);
            CHECK(got.sizes.size() == 50 && got.sizes[49] == 1000 + 49 * 37);
        }
        CHECK_EQ(guest.frames(), int64_t(50));
        CHECK_EQ(pub.dropped(), int64_t(0));
        guest.stop();
        pub.stop();
    }

    SECTION("Feed info — the sound's frame, and only that one passed on");
    {
        CHECK_EQ(feedinfo::audioFrameOf(QJsonObject{{QStringLiteral("audio_frame"), 480}}), 480);
        CHECK_EQ(feedinfo::audioFrameOf(QJsonObject{{QStringLiteral("audio_frame"), 960}}), 960);
        // Absent, of another size, or not a number: 240, the frame of a
        // native session left alone.
        CHECK_EQ(feedinfo::audioFrameOf(QJsonObject{}), 240);
        for (const QJsonValue& v : {QJsonValue(0), QJsonValue(241), QJsonValue(1920),
                                    QJsonValue(480.5), QJsonValue(QStringLiteral("480"))})
            CHECK_EQ(feedinfo::audioFrameOf(QJsonObject{{QStringLiteral("audio_frame"), v}}), 240);
        // A packet of the announced frame size goes on; any other is dropped,
        // so the browser's RTP clock never runs off.
        CHECK(feedinfo::audioPacketFits(480, 480));
        CHECK(!feedinfo::audioPacketFits(240, 480));
        CHECK(!feedinfo::audioPacketFits(960, 480));
        CHECK(!feedinfo::audioPacketFits(0, 0));
        CHECK(!feedinfo::audioPacketFits(480, -480));
    }

    SECTION("Feed pipe — the sound arrives in order and whole, between the pictures");
    {
        const QString name = feedpipe::newName(QStringLiteral("test"));
        const QByteArray token = feedpipe::newToken();
        FeedPublisher pub(name);
        pub.grant(2, token);
        CHECK(pub.start());
        pub.setInfo(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")}});

        std::mutex mutex;
        std::vector<uint8_t> marks;
        std::vector<uint32_t> frames;
        int pictures = 0;
        bool intact = true;
        FeedSubscriber guest(name, token, 2);
        guest.setFrameCallback([&](const mw::native::feed::Header&, const uint8_t*, size_t) {
            std::lock_guard<std::mutex> lock(mutex);
            ++pictures;
        });
        guest.setAudioCallback(
            [&](const mw::native::feed::Header& h, const uint8_t* data, size_t size) {
                std::lock_guard<std::mutex> lock(mutex);
                if (size != 60) intact = false;
                for (size_t i = 0; i < size; ++i)
                    if (data[i] != data[0]) intact = false;
                marks.push_back(data[0]);
                frames.push_back(h.frameNumber);
            });
        QJsonObject info;
        CHECK(guest.start(3000, &info, nullptr));
        CHECK(waitFor([&]() { return pub.subscribers() == 1; }));

        for (uint8_t n = 0; n < 30; ++n) {
            const std::vector<uint8_t> packet(60, n);
            pub.publishAudio(packet.data(), packet.size(), 480, 1000 + n);
            if (n % 3 == 0) {
                const std::vector<uint8_t> frame(500, n);
                FeedPublisher::Stamps st;
                st.frameNumber = n;
                pub.publishFrame(frame.data(), frame.size(), n == 0, st);
            }
            QThread::msleep(2);
        }
        // Never sent: no Opus size, or a frame size the feed does not encode.
        const std::vector<uint8_t> big(mw::native::feed::kMaxAudioPayload + 1, 99);
        pub.publishAudio(big.data(), big.size(), 480, 0);
        const std::vector<uint8_t> odd(60, 98);
        pub.publishAudio(odd.data(), odd.size(), 441, 0);
        pub.publishAudio(odd.data(), 0, 480, 0);
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(mutex);
            return marks.size() == 30 && pictures == 10;
        }));
        QThread::msleep(50);
        {
            std::lock_guard<std::mutex> lock(mutex);
            CHECK_EQ(marks.size(), size_t(30));
            bool ordered = true;
            for (size_t i = 0; i < marks.size(); ++i)
                if (marks[i] != i || frames[i] != 480) ordered = false;
            CHECK(ordered);
            CHECK(intact);
        }
        guest.stop();
        pub.stop();
    }

    SECTION("Feed pipe — control messages both ways: idr up, cursor down");
    {
        const QString name = feedpipe::newName(QStringLiteral("test"));
        const QByteArray token = feedpipe::newToken();
        FeedPublisher pub(name);
        pub.grant(4, token);
        CHECK(pub.start());
        pub.setInfo(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")}});

        std::mutex m;
        QString upType;
        int upFrom = -1;
        QObject::connect(
            &pub, &FeedPublisher::controlReceived, &pub,
            [&](int id, const QJsonObject& msg) {
                std::lock_guard<std::mutex> lock(m);
                upType = msg.value(QStringLiteral("type")).toString();
                upFrom = id;
            },
            Qt::DirectConnection);
        FeedSubscriber guest(name, token, 4);
        QString downType;
        QObject::connect(
            &guest, &FeedSubscriber::controlReceived, &guest,
            [&](const QJsonObject& msg) {
                std::lock_guard<std::mutex> lock(m);
                downType = msg.value(QStringLiteral("type")).toString();
            },
            Qt::DirectConnection);
        CHECK(guest.start(3000, nullptr, nullptr));
        CHECK(waitFor([&]() { return pub.subscribers() == 1; }));

        guest.sendControl(QJsonObject{{QStringLiteral("type"), QStringLiteral("idr")}});
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(m);
            return upType == QLatin1String("idr");
        }));
        CHECK(upFrom > 0);
        pub.publishControl(QJsonObject{{QStringLiteral("type"), QStringLiteral("cursor")}});
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(m);
            return downType == QLatin1String("cursor");
        }));
        guest.stop();
        pub.stop();
    }

    SECTION("Feed pipe — a subscriber that stops reading never holds the feed back");
    {
        const QString name = feedpipe::newName(QStringLiteral("test"));
        const QByteArray token = feedpipe::newToken();
        FeedPublisher pub(name);
        pub.grant(3, token);
        CHECK(pub.start());
        pub.setInfo(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")}});

        // A raw client on this thread: it says hello, then reads no more than
        // 64 KB — its buffer full, the pipe behind it fills up too.
        QLocalSocket stuck;
        stuck.setReadBufferSize(64 * 1024);
        stuck.connectToServer(name);
        CHECK(stuck.waitForConnected(2000));
        {
            const QByteArray json = QByteArrayLiteral("{\"type\":\"hello\",\"token\":\"") + token +
                                    QByteArrayLiteral("\",\"slot\":3}");
            mw::native::feed::Header h;
            h.kind = mw::native::feed::Kind::Control;
            const std::vector<uint8_t> hello =
                mw::native::feed::message(h, reinterpret_cast<const uint8_t*>(json.constData()),
                                          static_cast<size_t>(json.size()));
            stuck.write(reinterpret_cast<const char*>(hello.data()),
                        static_cast<qint64>(hello.size()));
            CHECK(stuck.waitForBytesWritten(2000));
        }
        CHECK(waitFor([&]() { return pub.subscribers() == 1; }));

        // 1 MB pictures, as fast as they come: far more than any pipe holds.
        std::vector<uint8_t> big(1024 * 1024, 0x42);
        QElapsedTimer t;
        t.start();
        for (uint32_t n = 0; n < 120; ++n) {
            FeedPublisher::Stamps s;
            s.frameNumber = n;
            pub.publishFrame(big.data(), big.size(), n == 0, s);
        }
        // Each call is a copy, never a wait on the pipe.
        CHECK(t.elapsed() < 2000);
        CHECK(waitFor([&]() { return pub.dropped() > 0; }, 5000));
        CHECK_EQ(pub.subscribers(), 1);
        stuck.abort();
        CHECK(waitFor([&]() { return pub.subscribers() == 0; }));
        pub.stop();
    }

    SECTION("Feed pipe — a guest that connects while the feed opens its pipe is let in");
    {
        // The cold join (21/10): the first guest's arrival launches the feed
        // and the guest's worker at once, and they meet within milliseconds.
        // A client that reached the pipe during listen() was announced before
        // anyone listened for it, and its hello was never read.
        const int kRounds = 200;
        int lost = 0;
        for (int round = 0; round < kRounds; ++round) {
            const QString name = feedpipe::newName(QStringLiteral("test"));
            const QByteArray token = feedpipe::newToken();
            FeedPublisher pub(name);
            pub.grant(2, token);
            std::atomic<bool> giveUp{false};
            // Knocking from before the pipe exists, so it gets in the moment
            // the pipe is made.
            std::thread knocker([&]() {
                QLocalSocket client;
                while (!giveUp.load()) {
                    client.connectToServer(name);
                    if (client.state() == QLocalSocket::ConnectedState ||
                        client.waitForConnected(0))
                        break;
                    client.abort();
                }
                if (client.state() != QLocalSocket::ConnectedState) return;
                const QByteArray json = QByteArrayLiteral("{\"type\":\"hello\",\"token\":\"") +
                                        token + QByteArrayLiteral("\",\"slot\":2}");
                mw::native::feed::Header h;
                h.kind = mw::native::feed::Kind::Control;
                const std::vector<uint8_t> hello =
                    mw::native::feed::message(h, reinterpret_cast<const uint8_t*>(json.constData()),
                                              static_cast<size_t>(json.size()));
                client.write(reinterpret_cast<const char*>(hello.data()),
                             static_cast<qint64>(hello.size()));
                client.waitForBytesWritten(2000);
                while (!giveUp.load())
                    QThread::msleep(1);
                client.abort();
            });
            QThread::msleep(1);
            CHECK(pub.start());
            const bool in = waitFor([&]() { return pub.subscribers() == 1; }, 500);
            if (!in) ++lost;
            giveUp = true;
            knocker.join();
            pub.stop();
        }
        std::fprintf(stderr, "  guests lost while the pipe opened: %d of %d\n", lost, kRounds);
        CHECK_EQ(lost, 0);
    }

    SECTION("Feed pointer shape: built by the feed, read back by a guest, image decoded");
    {
        const QByteArray png("\x89PNG\r\n\x1a\nshape", 13);
        QJsonObject msg;
        CHECK(feedcursor::build(png, 3, 300, true, QStringLiteral("pointer"), 1.5, &msg));
        CHECK_EQ(msg.value(QStringLiteral("type")).toString(), QStringLiteral("cursorShape"));
        feedcursor::Shape s;
        CHECK(feedcursor::read(msg, &s));
        CHECK(s.png == png);
        CHECK_EQ(s.hotspotX, 3);
        CHECK_EQ(s.hotspotY, 256); // clamped
        CHECK(s.visible);
        CHECK_EQ(s.kind, QStringLiteral("pointer"));
        CHECK(s.scale == 1.5);

        // The feed's side: bounds kept, an unknown name left out, no image,
        // a scale that is no number or an image too large for the pipe.
        CHECK(feedcursor::build(QByteArray(), -5, 0, false, QStringLiteral("bogus"), 100.0, &msg));
        CHECK(!msg.contains(QStringLiteral("kind")));
        CHECK(!msg.contains(QStringLiteral("png")));
        CHECK_EQ(msg.value(QStringLiteral("hotspotX")).toInt(), 0);
        CHECK(msg.value(QStringLiteral("scale")).toDouble() == 8.0);
        CHECK(feedcursor::read(msg, &s));
        CHECK(s.png.isEmpty());
        CHECK(!s.visible);
        QJsonObject untouched{{QStringLiteral("type"), QStringLiteral("x")}};
        QJsonObject out = untouched;
        CHECK(!feedcursor::build(png, 0, 0, true, QString(), qQNaN(), &out));
        CHECK(!feedcursor::build(QByteArray(60000, 'a'), 0, 0, true, QString(), 1.0, &out));
        CHECK(out == untouched);
    }

    SECTION("Feed pointer shape: a guest refuses a malformed one whole");
    {
        QJsonObject good;
        CHECK(feedcursor::build(QByteArray("img", 3), 4, 5, true, QStringLiteral("text"), 1.0,
                                &good));
        feedcursor::Shape s;
        CHECK(feedcursor::read(good, &s));
        const auto refused = [&](const QString& key, const QJsonValue& value) {
            QJsonObject bad = good;
            bad[key] = value;
            return !feedcursor::read(bad, &s);
        };
        CHECK(refused(QStringLiteral("extra"), 1));
        CHECK(refused(QStringLiteral("type"), QStringLiteral("cursor")));
        CHECK(refused(QStringLiteral("visible"), 1));
        CHECK(refused(QStringLiteral("hotspotX"), 1.5));
        CHECK(refused(QStringLiteral("hotspotY"), QStringLiteral("2")));
        CHECK(refused(QStringLiteral("hotspotX"), qQNaN()));
        CHECK(refused(QStringLiteral("scale"), QStringLiteral("1")));
        CHECK(refused(QStringLiteral("scale"), qInf()));
        CHECK(refused(QStringLiteral("kind"), 7));
        CHECK(refused(QStringLiteral("png"), 7));
        CHECK(refused(QStringLiteral("png"), QStringLiteral("@@not base64@@")));
        CHECK(refused(QStringLiteral("png"),
                      QString(feedcursor::kMaxPngBase64 + 4, QLatin1Char('A'))));
        for (const char* key : {"visible", "hotspotX", "hotspotY", "scale"}) {
            QJsonObject bad = good;
            bad.remove(QLatin1String(key));
            CHECK(!feedcursor::read(bad, &s));
        }
        // Kept, within bounds: a name no host gives is dropped, the image
        // stays; a hotspot below the image is its corner.
        QJsonObject odd = good;
        odd[QStringLiteral("kind")] = QStringLiteral("url(x)");
        odd[QStringLiteral("hotspotX")] = -3;
        CHECK(feedcursor::read(odd, &s));
        CHECK(s.kind.isEmpty());
        CHECK_EQ(s.hotspotX, 0);
        CHECK(s.png == QByteArray("img", 3));
    }

    SECTION("Feed pipe: the pointer shape reaches the guests in and each newcomer");
    {
        const QString name = feedpipe::newName(QStringLiteral("test"));
        const QByteArray token = feedpipe::newToken();
        FeedPublisher pub(name);
        pub.grant(2, token);
        CHECK(pub.start());
        pub.setInfo(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")}});
        QJsonObject first;
        CHECK(feedcursor::build(QByteArray("one", 3), 1, 1, true, QString(), 1.0, &first));
        pub.setCursorShape(first);

        std::mutex m;
        std::vector<int> hotspots;
        FeedSubscriber guest(name, token, 2);
        QObject::connect(
            &guest, &FeedSubscriber::controlReceived, &guest,
            [&](const QJsonObject& msg) {
                feedcursor::Shape s;
                if (!feedcursor::read(msg, &s)) return;
                std::lock_guard<std::mutex> lock(m);
                hotspots.push_back(s.hotspotX);
            },
            Qt::DirectConnection);
        CHECK(guest.start(3000, nullptr, nullptr));
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(m);
            return hotspots.size() == 1 && hotspots[0] == 1;
        }));
        QJsonObject second;
        CHECK(feedcursor::build(QByteArray("two", 3), 9, 9, true, QString(), 1.0, &second));
        pub.setCursorShape(second);
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(m);
            return hotspots.size() == 2 && hotspots[1] == 9;
        }));
        guest.stop();
        pub.stop();
    }

    SECTION("Feed pipe: the feed's next codec reaches the guests in and each newcomer");
    {
        const QString name = feedpipe::newName(QStringLiteral("test"));
        const QByteArray tokens[2] = {feedpipe::newToken(), feedpipe::newToken()};
        FeedPublisher pub(name);
        pub.grant(2, tokens[0]);
        pub.grant(3, tokens[1]);
        CHECK(pub.start());
        pub.setInfo(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")}});

        std::mutex m;
        QStringList heard[2];
        FeedSubscriber in(name, tokens[0], 2);
        FeedSubscriber late(name, tokens[1], 3);
        FeedSubscriber* guests[2] = {&in, &late};
        for (int i = 0; i < 2; ++i)
            QObject::connect(
                guests[i], &FeedSubscriber::controlReceived, guests[i],
                [&m, &heard, i](const QJsonObject& msg) {
                    if (msg.value(QStringLiteral("type")).toString() != QLatin1String("codec"))
                        return;
                    std::lock_guard<std::mutex> lock(m);
                    heard[i] << msg.value(QStringLiteral("codec")).toString();
                },
                Qt::DirectConnection);
        const auto told = [&](int i) {
            std::lock_guard<std::mutex> lock(m);
            return heard[i] == QStringList{QStringLiteral("h264")};
        };
        CHECK(in.start(3000, nullptr, nullptr));
        CHECK(waitFor([&]() { return pub.subscribers() == 1; }));
        pub.setCodec(QStringLiteral("h264"));
        CHECK(waitFor([&]() { return told(0); }));
        CHECK(late.start(3000, nullptr, nullptr));
        CHECK(waitFor([&]() { return told(1); }));
        CHECK(told(0));
        in.stop();
        late.stop();
        pub.stop();
    }

    SECTION("Feed codec: a page that connects after the feed changed codec is told");
    {
        FeedCodecNews news;
        CHECK(news.due().isEmpty());
        // No page on the channel yet: what is sent now reaches nobody.
        const QByteArray now = news.changed(QStringLiteral("h264"));
        CHECK_EQ(now, QByteArray(R"({"codec":"h264","type":"feedcodec"})"));
        CHECK_EQ(news.due(), now);
        // And so is one that takes its place on the same stream.
        CHECK_EQ(news.due(), now);
    }

    SECTION("Feed pointer position: built by the feed, read back by a guest, within bounds");
    {
        QJsonObject msg;
        CHECK(feedcursor::buildPosition(640.5, 360.0, true, &msg));
        feedcursor::Position p;
        CHECK(feedcursor::readPosition(msg, &p));
        CHECK(p.visible);
        CHECK(p.x == 640.5 && p.y == 360.0);
        // Past the bounds the feed clamps; a coordinate that is no number is
        // not built at all.
        CHECK(feedcursor::buildPosition(1.0e9, -1.0e9, true, &msg));
        CHECK(feedcursor::readPosition(msg, &p));
        CHECK(p.x == feedcursor::kMaxPosition && p.y == -feedcursor::kMaxPosition);
        // A hidden pointer says nothing of where it went: 0,0.
        CHECK(feedcursor::buildPosition(3000.0, 200.0, false, &msg));
        CHECK(feedcursor::readPosition(msg, &p));
        CHECK(!p.visible);
        CHECK(p.x == 0.0 && p.y == 0.0);
        QJsonObject untouched;
        CHECK(!feedcursor::buildPosition(qQNaN(), 0.0, true, &untouched));
        CHECK(!feedcursor::buildPosition(0.0, qInf(), true, &untouched));
        CHECK(untouched.isEmpty());

        // A guest reads only a well-formed position.
        QJsonObject good;
        CHECK(feedcursor::buildPosition(10.0, 20.0, true, &good));
        const auto refused = [&p](const QJsonObject& bad) {
            return !feedcursor::readPosition(bad, &p);
        };
        QJsonObject bad = good;
        bad[QStringLiteral("type")] = QStringLiteral("cursorShape");
        CHECK(refused(bad));
        bad = good;
        bad[QStringLiteral("extra")] = 1;
        CHECK(refused(bad));
        bad = good;
        bad[QStringLiteral("visible")] = 1;
        CHECK(refused(bad));
        bad = good;
        bad[QStringLiteral("x")] = QStringLiteral("10");
        CHECK(refused(bad));
        bad = good;
        bad[QStringLiteral("y")] = feedcursor::kMaxPosition * 2;
        CHECK(refused(bad));
        bad = good;
        bad.remove(QStringLiteral("x"));
        CHECK(refused(bad));
    }

    SECTION("Feed pipe: the pointer position reaches the guests in and each newcomer");
    {
        const QString name = feedpipe::newName(QStringLiteral("test"));
        const QByteArray token = feedpipe::newToken();
        FeedPublisher pub(name);
        pub.grant(4, token);
        CHECK(pub.start());
        pub.setInfo(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")}});
        QJsonObject first;
        CHECK(feedcursor::buildPosition(1.0, 2.0, true, &first));
        pub.setCursorPosition(first);

        std::mutex m;
        std::vector<double> xs;
        FeedSubscriber guest(name, token, 4);
        QObject::connect(
            &guest, &FeedSubscriber::controlReceived, &guest,
            [&](const QJsonObject& msg) {
                feedcursor::Position p;
                if (!feedcursor::readPosition(msg, &p)) return;
                std::lock_guard<std::mutex> lock(m);
                xs.push_back(p.x);
            },
            Qt::DirectConnection);
        CHECK(guest.start(3000, nullptr, nullptr));
        // The newcomer is told where the pointer already is.
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(m);
            return xs.size() == 1 && xs[0] == 1.0;
        }));
        QJsonObject second;
        CHECK(feedcursor::buildPosition(9.0, 9.0, true, &second));
        pub.setCursorPosition(second);
        CHECK(waitFor([&]() {
            std::lock_guard<std::mutex> lock(m);
            return !xs.empty() && xs.back() == 9.0;
        }));
        guest.stop();
        pub.stop();
    }

    SECTION("Feed pipe: a guest that sends a pointer message is cut");
    {
        for (const char* type : {"cursorShape", "cursor", "cursorPos"}) {
            const QString name = feedpipe::newName(QStringLiteral("test"));
            const QByteArray token = feedpipe::newToken();
            FeedPublisher pub(name);
            pub.grant(3, token);
            CHECK(pub.start());
            pub.setInfo(QJsonObject{{QStringLiteral("type"), QStringLiteral("info")}});
            std::atomic<int> received{0};
            std::atomic<int> left{0};
            QObject::connect(
                &pub, &FeedPublisher::controlReceived, &pub,
                [&](int, const QJsonObject&) { received.fetch_add(1); }, Qt::DirectConnection);
            QObject::connect(
                &pub, &FeedPublisher::subscriberLeft, &pub, [&](int, int) { left.fetch_add(1); },
                Qt::DirectConnection);
            FeedSubscriber guest(name, token, 3);
            CHECK(guest.start(3000, nullptr, nullptr));
            CHECK(waitFor([&]() { return pub.subscribers() == 1; }));
            QJsonObject msg;
            CHECK(feedcursor::build(QByteArray("x", 1), 0, 0, true, QString(), 1.0, &msg));
            msg[QStringLiteral("type")] = QLatin1String(type);
            guest.sendControl(msg);
            // Cut at once (it may knock again, as any guest whose pipe broke).
            CHECK(waitFor([&]() { return left.load() >= 1; }));
            CHECK_EQ(received.load(), 0);
            guest.stop();
            pub.stop();
        }
    }
}
