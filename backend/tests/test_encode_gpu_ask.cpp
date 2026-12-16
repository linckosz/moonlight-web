/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The GPU a viewer asks for on a display's card, sent with the start of its
 * stream (server/EncodeGpuAsk.h): taken only when it is one the server's own
 * probe offers, in exactly the shape the card sends, and only where no other
 * stream encodes that screen — a quality switch of the same owner aside, by
 * the server's own record of who started each stream.
 */
#include "test_framework.h"
#include "server/EncodeGpuAsk.h"
#include "server/SessionPool.h"
#include "server/StreamOwner.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>

namespace {

const QString kHost = QStringLiteral("moonlightweb-native-host");
const QString kScreen = QStringLiteral("monitor\\abc1234\\0001");
const QString kOtherScreen = QStringLiteral("monitor\\def5678\\0002");
const StreamOwner kSam = StreamOwner::of(false, QStringLiteral("session-sam"));
const StreamOwner kAlex = StreamOwner::of(false, QStringLiteral("session-alex"));

QJsonObject ref(const QString& name, int number)
{
    return QJsonObject{{"name", name}, {"number", number}};
}

const QString kRtx = QStringLiteral("NVIDIA GeForce RTX 5060 Ti");
const QString kIgpu = QStringLiteral("AMD Radeon 780M Graphics");

QJsonArray options()
{
    return QJsonArray{ref(kRtx, 1), ref(kRtx, 2), ref(kIgpu, 1)};
}

void testOnlyAnOfferedGpuInTheCardsShape()
{
    SECTION("encode GPU: only a GPU the server offers, in the card's shape");
    using EncodeGpuAsk::physical;
    // Auto: absent or null.
    CHECK(physical(QJsonValue(QJsonValue::Undefined), options()).isEmpty());
    CHECK(physical(QJsonValue(), options()).isEmpty());
    CHECK(!EncodeGpuAsk::isAsked(QJsonValue(QJsonValue::Undefined)));
    CHECK(!EncodeGpuAsk::isAsked(QJsonValue()));
    CHECK(EncodeGpuAsk::isAsked(QJsonValue(QStringLiteral("x"))));

    // Offered: the server's own entry.
    CHECK(physical(ref(kRtx, 2), options()) == ref(kRtx, 2));
    CHECK(physical(ref(kIgpu, 1), options()) == ref(kIgpu, 1));

    // Keys the card never sends are ignored, and never copied.
    QJsonObject extra = ref(kRtx, 1);
    extra["luid"] = QStringLiteral("0000-1111");
    extra["path"] = QStringLiteral("C:\\x");
    CHECK(physical(extra, options()) == ref(kRtx, 1));

    // Not offered here: another rank, another name, the right name in
    // another case.
    CHECK(physical(ref(kRtx, 3), options()).isEmpty());
    CHECK(physical(ref(kIgpu, 2), options()).isEmpty());
    CHECK(physical(ref(QStringLiteral("Microsoft Basic Render Driver"), 1), options()).isEmpty());
    CHECK(physical(ref(kRtx.toLower(), 1), options()).isEmpty());
    // Nothing is offered on a machine that offers no choice.
    CHECK(physical(ref(kRtx, 1), QJsonArray{}).isEmpty());

    // Not the card's shape.
    CHECK(physical(QJsonValue(kRtx), options()).isEmpty());
    CHECK(physical(QJsonArray{ref(kRtx, 1)}, options()).isEmpty());
    CHECK(physical(QJsonObject{{"name", kRtx}}, options()).isEmpty());
    CHECK(physical(QJsonObject{{"number", 1}}, options()).isEmpty());
    CHECK(physical(QJsonObject{{"name", kRtx}, {"number", QStringLiteral("1")}}, options())
              .isEmpty());
    CHECK(physical(QJsonObject{{"name", kRtx}, {"number", 1.5}}, options()).isEmpty());
    CHECK(physical(QJsonObject{{"name", kRtx}, {"number", 0}}, options()).isEmpty());
    CHECK(physical(QJsonObject{{"name", kRtx}, {"number", -1}}, options()).isEmpty());
    CHECK(physical(QJsonObject{{"name", kRtx}, {"number", 17}}, options()).isEmpty());
    CHECK(physical(QJsonObject{{"name", kRtx}, {"number", 1e300}}, options()).isEmpty());
    CHECK(physical(QJsonObject{{"name", 5}, {"number", 1}}, options()).isEmpty());
    CHECK(physical(QJsonObject{{"name", QString()}, {"number", 1}}, options()).isEmpty());

    // A name longer than any GPU's, even one the list would hold.
    const QString longName(EncodeGpuAsk::kMaxNameLength + 1, QLatin1Char('A'));
    CHECK(physical(ref(longName, 1), QJsonArray{ref(longName, 1)}).isEmpty());
    const QString longest(EncodeGpuAsk::kMaxNameLength, QLatin1Char('A'));
    CHECK(physical(ref(longest, 1), QJsonArray{ref(longest, 1)}) == ref(longest, 1));
}

void testTheVirtualDisplaysGpuByName()
{
    SECTION("encode GPU: the virtual display's, by a name the server offers");
    using EncodeGpuAsk::virtualDisplay;
    const QJsonArray names{kRtx, kIgpu};
    CHECK(virtualDisplay(QJsonValue(), names).isEmpty());
    CHECK(virtualDisplay(QJsonObject{{"name", kIgpu}}, names) == kIgpu);
    // A number rides along with a physical display's pick; ignored here.
    CHECK(virtualDisplay(ref(kRtx, 2), names) == kRtx);
    CHECK(virtualDisplay(QJsonObject{{"name", QStringLiteral("Other GPU")}}, names).isEmpty());
    CHECK(virtualDisplay(QJsonValue(kRtx), names).isEmpty());
    CHECK(virtualDisplay(QJsonObject{{"name", 1}}, names).isEmpty());
    CHECK(virtualDisplay(QJsonObject{{"name", kRtx}}, QJsonArray{}).isEmpty());
    const QString longName(EncodeGpuAsk::kMaxNameLength + 1, QLatin1Char('A'));
    CHECK(virtualDisplay(QJsonObject{{"name", longName}}, QJsonArray{longName}).isEmpty());
}

void testARunningEncoderIsNeverMoved()
{
    SECTION("encode GPU: a running encoder is never moved by another start");
    SessionPool pool(48001, 48024, 2, 5);
    QObject w0;
    // Nobody streams: the start chooses.
    CHECK(EncodeGpuAsk::mayAsk(pool, 0, kHost, 3, kScreen, false, kAlex));

    // Sam streams that screen on slot 0.
    pool.at(0).worker = &w0;
    pool.at(0).hostUuid = kHost;
    pool.at(0).appId = 3;
    pool.at(0).screenKey = kScreen;
    pool.at(0).owner = kSam;

    // Another device's start of that screen: no choice, standby or not.
    CHECK(!EncodeGpuAsk::mayAsk(pool, 1, kHost, 3, kScreen, false, kAlex));
    CHECK(!EncodeGpuAsk::mayAsk(pool, 1, kHost, 3, kScreen, true, kAlex));
    // Sam's own start that is not a standby leg: no choice either.
    CHECK(!EncodeGpuAsk::mayAsk(pool, 1, kHost, 3, kScreen, false, kSam));
    // Sam's quality switch (its standby leg): its choice stands.
    CHECK(EncodeGpuAsk::mayAsk(pool, 1, kHost, 3, kScreen, true, kSam));
    // The same screen reached by another card counts as that screen.
    CHECK(!EncodeGpuAsk::mayAsk(pool, 1, kHost, 9, kScreen, false, kAlex));
    // A screen known to nobody stands for every screen.
    CHECK(!EncodeGpuAsk::mayAsk(pool, 1, kHost, 9, QStringLiteral("*"), false, kAlex));
    // Another screen, or another host: the start chooses.
    CHECK(EncodeGpuAsk::mayAsk(pool, 1, kHost, 4, kOtherScreen, false, kAlex));
    CHECK(EncodeGpuAsk::mayAsk(pool, 1, QStringLiteral("other-host"), 3, kScreen, false, kAlex));
    // The start's own slot is not another stream.
    CHECK(EncodeGpuAsk::mayAsk(pool, 0, kHost, 3, kScreen, false, kAlex));

    // An owner the server cannot name is nobody's: never "the same owner".
    pool.at(0).owner = StreamOwner{};
    CHECK(!EncodeGpuAsk::mayAsk(pool, 1, kHost, 3, kScreen, true, StreamOwner{}));

    // The stream ended: the next start chooses again.
    pool.at(0).worker = nullptr;
    CHECK(EncodeGpuAsk::mayAsk(pool, 1, kHost, 3, kScreen, false, kAlex));
}

void testTheWorkersConfigHoldsTheServersEntryAlone()
{
    SECTION("encode GPU: a worker is told the server's entry alone");
    QJsonObject cfg{{"encodeGpuName", QStringLiteral("smuggled")}, {"encodeGpuNumber", 9}};
    EncodeGpuAsk::addTo(cfg, {});
    CHECK(!cfg.contains("encodeGpuName"));
    CHECK(!cfg.contains("encodeGpuNumber"));
    EncodeGpuAsk::addTo(cfg, ref(kRtx, 2));
    CHECK_EQ(cfg.value("encodeGpuName").toString(), kRtx);
    CHECK_EQ(cfg.value("encodeGpuNumber").toInt(), 2);
}

void testWhatAWorkerReports()
{
    SECTION("encode GPU: what a worker reports is a name, or nothing");
    CHECK_EQ(EncodeGpuAsk::reported(QJsonObject{{"event", "encodeGpu"}, {"name", kRtx}}), kRtx);
    CHECK(EncodeGpuAsk::reported(QJsonObject{{"event", "encodeGpu"}}).isEmpty());
    CHECK(EncodeGpuAsk::reported(QJsonObject{{"name", 7}}).isEmpty());
    CHECK(EncodeGpuAsk::reported(QJsonObject{{"name", QString()}}).isEmpty());
    const QString longName(EncodeGpuAsk::kMaxNameLength + 1, QLatin1Char('A'));
    CHECK(EncodeGpuAsk::reported(QJsonObject{{"name", longName}}).isEmpty());
}

} // namespace

void run_encode_gpu_ask_tests()
{
    testOnlyAnOfferedGpuInTheCardsShape();
    testTheVirtualDisplaysGpuByName();
    testARunningEncoderIsNeverMoved();
    testTheWorkersConfigHoldsTheServersEntryAlone();
    testWhatAWorkerReports();
}
