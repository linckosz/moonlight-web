/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 */
#include "test_framework.h"
#include "backend/streambackend/NativeCapabilitiesJson.h"
#include "server/AppSettings.h"
#include "server/RestRouter.h"
#include "server/routes/DisplayGpuRoute.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>

#include <optional>
#include <utility>

// The GPU that encodes a physical display, chosen on its card: what the card
// offers, what the settings file keeps, the route that writes it — driven
// with requests built by hand, the native host and its probe stood in for —
// and what a stream of that display is told.

using namespace mw::native;

namespace {

const QString kHost = QStringLiteral("moonlightweb-native-host");
const QString kDisplay = QStringLiteral("MONITOR\\ABC1234\\{4d36e96e}\\0001");
const int kCard = 3; // the card of kDisplay

QJsonObject ref(const char* name, int number)
{
    return QJsonObject{{"name", QString::fromLatin1(name)}, {"number", number}};
}

GpuInfo gpu(int id, const char* name, bool encodes)
{
    GpuInfo g;
    g.id = id;
    g.name = name;
    if (encodes) {
        g.encoders = {EncoderApi::Nvenc};
        g.codecs = {Codec::Hevc, Codec::H264};
    }
    return g;
}

/// The server around the route: a settings file of its own, the rest by hand.
struct Server
{
    QTemporaryDir tmp;
    AppSettings settings;
    RestRouter router;
    bool offered = true;
    // The physical displays' cards here now, by app id: the display each
    // stands for and the GPUs its card offers. Any other id — our virtual
    // display's (1000), an app of the owner's, one nobody has — is none.
    QHash<int, DisplayGpuDeps::Card> cards;

    Server()
    {
        settings.m_FilePath = tmp.path() + "/server.json";
        cards.insert(kCard, {kDisplay, QJsonArray{ref("NVIDIA GeForce RTX 5060 Ti", 1),
                                                  ref("NVIDIA GeForce RTX 5060 Ti", 2)}});
        registerDisplayGpuRoute(router, settings,
                                {kHost, [this]() { return offered; },
                                 [this](int appId) -> std::optional<DisplayGpuDeps::Card> {
                                     const auto it = cards.constFind(appId);
                                     if (it == cards.constEnd()) return std::nullopt;
                                     return *it;
                                 }});
    }

    HttpResponse send(const QJsonObject& body, bool local = true, const QString& host = kHost)
    {
        return sendRaw(QJsonDocument(body).toJson(), local, host);
    }

    HttpResponse sendRaw(const QByteArray& body, bool local = true, const QString& host = kHost)
    {
        HttpRequest req;
        req.method = QStringLiteral("POST");
        req.path = QStringLiteral("/api/hosts/") + host + QStringLiteral("/display-gpu");
        req.isLocal = local;
        req.body = body;
        HttpResponse reply;
        reply.statusCode = 0;
        router.dispatchAsync(req, [&reply](HttpResponse resp) { reply = std::move(resp); });
        return reply;
    }
};

void testTheCardOffersTheGpusThatEncode()
{
    SECTION("display GPU: the card offers the GPUs that can encode it");
    Capabilities caps;
    // One GPU: nothing to choose.
    caps.gpus = {gpu(0, "NVIDIA GeForce RTX 5060 Ti", true)};
    CHECK(NativeCapabilitiesJson::encodeGpuOptions(caps, 0).isEmpty());

    // Two, but only the display's own encodes: nothing to choose either.
    caps.gpus.push_back(gpu(1, "Microsoft Basic Render Driver", false));
    CHECK(NativeCapabilitiesJson::encodeGpuOptions(caps, 0).isEmpty());

    // An iGPU that encodes too: both, in the OS's order, for a display of
    // either one.
    caps.gpus.push_back(gpu(2, "AMD Radeon 780M Graphics", true));
    QJsonArray options = NativeCapabilitiesJson::encodeGpuOptions(caps, 0);
    CHECK_EQ(options.size(), 2);
    CHECK(options.at(0).toObject() == ref("NVIDIA GeForce RTX 5060 Ti", 1));
    CHECK(options.at(1).toObject() == ref("AMD Radeon 780M Graphics", 1));
    CHECK(NativeCapabilitiesJson::encodeGpuOptions(caps, 2) == options);
    // A display on the GPU that cannot encode: the two that can.
    CHECK(NativeCapabilitiesJson::encodeGpuOptions(caps, 1) == options);

    // An encoder with no codec is no option.
    caps.gpus[2].codecs.clear();
    CHECK(NativeCapabilitiesJson::encodeGpuOptions(caps, 0).isEmpty());

    // DualRTX: two of one name, numbered among the namesakes, a namesake that
    // cannot encode counted all the same — as the worker counts them.
    caps.gpus = {gpu(0, "NVIDIA GeForce RTX 5060 Ti", false),
                 gpu(1, "NVIDIA GeForce RTX 5060 Ti", true),
                 gpu(2, "NVIDIA GeForce RTX 5060 Ti", true)};
    options = NativeCapabilitiesJson::encodeGpuOptions(caps, 1);
    CHECK_EQ(options.size(), 2);
    CHECK(options.at(0).toObject() == ref("NVIDIA GeForce RTX 5060 Ti", 2));
    CHECK(options.at(1).toObject() == ref("NVIDIA GeForce RTX 5060 Ti", 3));
}

void testTheSettingsFileKeepsAChoicePerDisplay()
{
    SECTION("display GPU: the settings file keeps one choice per display");
    QTemporaryDir tmp;
    AppSettings s;
    s.m_FilePath = tmp.path() + "/server.json";

    // Nothing stored: Auto.
    CHECK(s.displayEncodeGpu(kDisplay).isEmpty());
    s.setDisplayEncodeGpu(kDisplay, ref("NVIDIA GeForce RTX 5060 Ti", 2));
    CHECK(s.displayEncodeGpu(kDisplay) == ref("NVIDIA GeForce RTX 5060 Ti", 2));
    // The key in any case names the same display.
    CHECK(s.displayEncodeGpu(kDisplay.toUpper()) == ref("NVIDIA GeForce RTX 5060 Ti", 2));
    // Another display keeps its own.
    s.setDisplayEncodeGpu(QStringLiteral("other"), ref("AMD Radeon 780M Graphics", 1));
    CHECK(s.displayEncodeGpu(kDisplay) == ref("NVIDIA GeForce RTX 5060 Ti", 2));
    CHECK(s.displayEncodeGpu(QStringLiteral("other")) == ref("AMD Radeon 780M Graphics", 1));

    // Auto takes the display out; the last one out takes the key.
    s.setDisplayEncodeGpu(kDisplay, {});
    CHECK(s.displayEncodeGpu(kDisplay).isEmpty());
    s.setDisplayEncodeGpu(QStringLiteral("other"), {});
    CHECK(!s.readAll().contains("display_encode_gpu"));

    // Never a ref of another shape, written or read.
    const QList<QJsonValue> wrong{
        QJsonValue(QStringLiteral("NVIDIA GeForce RTX 5060 Ti")),
        QJsonValue(QJsonObject{{"name", "NVIDIA GeForce RTX 5060 Ti"}}),
        QJsonValue(QJsonObject{{"name", "X"}, {"number", 1}, {"id", 0}}),
        QJsonValue(ref("", 1)),
        QJsonValue(ref("X", 0)),
        QJsonValue(ref("X", 65)),
        QJsonValue(QJsonObject{{"name", "X"}, {"number", 1.5}}),
        QJsonValue(QJsonObject{{"name", "X"}, {"number", "1"}}),
        QJsonValue(QJsonObject{{"name", QString(129, QLatin1Char('x'))}, {"number", 1}}),
    };
    for (const QJsonValue& value : wrong) {
        CHECK(!AppSettings::isEncodeGpuRef(value));
        s.setDisplayEncodeGpu(kDisplay, value.toObject());
        CHECK(s.displayEncodeGpu(kDisplay).isEmpty());
        QJsonObject file = s.readAll();
        file["display_encode_gpu"] = QJsonObject{{kDisplay.toLower(), value}};
        s.writeAll(file);
        CHECK(s.displayEncodeGpu(kDisplay).isEmpty());
    }
    CHECK(AppSettings::isEncodeGpuRef(ref("X", 1)));
    CHECK(AppSettings::isEncodeGpuRef(ref("X", 64)));
}

void testTheRouteIsTheAdministratorsAlone()
{
    SECTION("display GPU: the route is the host administrator's, on Windows");
    Server s;
    const QJsonObject body{{"appId", kCard}, {"gpu", ref("NVIDIA GeForce RTX 5060 Ti", 2)}};

    // Not the host machine's administrator: refused, nothing stored.
    CHECK_EQ(s.send(body, /*local=*/false).statusCode, 403);
    // Another host's displays: none of ours.
    CHECK_EQ(s.send(body, true, QStringLiteral("some-sunshine-host")).statusCode, 404);
    // Where the cards do not offer it (Linux, macOS).
    s.offered = false;
    CHECK_EQ(s.send(body).statusCode, 400);
    s.offered = true;
    CHECK(s.settings.displayEncodeGpu(kDisplay).isEmpty());

    // The administrator's: stored under the display the server resolved, and
    // said back by the card's id — the display's key never in the answer.
    HttpResponse reply = s.send(body);
    CHECK_EQ(reply.statusCode, 200);
    QJsonObject answer = QJsonDocument::fromJson(reply.body).object();
    CHECK_EQ(answer.value("appId").toInt(), kCard);
    CHECK(answer.value("gpu").toObject() == ref("NVIDIA GeForce RTX 5060 Ti", 2));
    CHECK(!answer.contains("key") && !reply.body.contains("MONITOR"));
    CHECK(s.settings.displayEncodeGpu(kDisplay) == ref("NVIDIA GeForce RTX 5060 Ti", 2));

    // null: back to Auto.
    reply = s.send(QJsonObject{{"appId", kCard}, {"gpu", QJsonValue()}});
    CHECK_EQ(reply.statusCode, 200);
    answer = QJsonDocument::fromJson(reply.body).object();
    CHECK(answer.contains("gpu") && answer.value("gpu").isNull());
    CHECK(s.settings.displayEncodeGpu(kDisplay).isEmpty());
}

void testTheRouteTakesOnlyWhatTheCardOffers()
{
    SECTION("display GPU: the route takes only what the card offers");
    Server s;
    s.settings.setDisplayEncodeGpu(kDisplay, ref("NVIDIA GeForce RTX 5060 Ti", 1));
    const auto keptAsItWas = [&s]() {
        return s.settings.displayEncodeGpu(kDisplay) == ref("NVIDIA GeForce RTX 5060 Ti", 1);
    };

    // A body that is not one: no card id, an id that is no whole number from
    // 1 or a display's key instead, no gpu at all, a gpu of another shape.
    for (const QByteArray& raw :
         {QByteArray("not json"), QByteArray("[]"), QByteArray(R"({"gpu":null})"),
          QByteArray(R"({"appId":"3","gpu":null})"), QByteArray(R"({"appId":0,"gpu":null})"),
          QByteArray(R"({"appId":-3,"gpu":null})"), QByteArray(R"({"appId":3.5,"gpu":null})"),
          QByteArray(R"({"appId":1e12,"gpu":null})"),
          QByteArray(R"({"key":"MONITOR\\ABC1234\\{4d36e96e}\\0001","gpu":null})"),
          QByteArray(R"({"appId":3})"),
          QByteArray(R"({"appId":3,"gpu":"NVIDIA GeForce RTX 5060 Ti"})"),
          QByteArray(R"({"appId":3,"gpu":{"name":"X","number":1,"id":3}})")}) {
        CHECK_EQ(s.sendRaw(raw).statusCode, 400);
        CHECK(keptAsItWas());
    }

    // No physical display's card: an id nobody has, our virtual display's,
    // an app of the owner's — nothing stored, nothing changed.
    for (const int appId : {77, 1000, 2001}) {
        CHECK_EQ(
            s.send({{"appId", appId}, {"gpu", ref("NVIDIA GeForce RTX 5060 Ti", 2)}}).statusCode,
            404);
        CHECK_EQ(s.send({{"appId", appId}, {"gpu", QJsonValue()}}).statusCode, 404);
    }
    CHECK_EQ(s.settings.readAll().value("display_encode_gpu").toObject().size(), 1);
    CHECK(keptAsItWas());

    // A GPU the card does not offer: of another name, past the namesakes.
    CHECK_EQ(s.send({{"appId", kCard}, {"gpu", ref("AMD Radeon 780M Graphics", 1)}}).statusCode,
             409);
    CHECK_EQ(s.send({{"appId", kCard}, {"gpu", ref("NVIDIA GeForce RTX 5060 Ti", 3)}}).statusCode,
             409);
    CHECK(keptAsItWas());

    // A card that offers none: no GPU taken, Auto still is.
    s.cards.insert(4, {QStringLiteral("laptop-panel"), QJsonArray{}});
    CHECK_EQ(s.send({{"appId", 4}, {"gpu", ref("NVIDIA GeForce RTX 5060 Ti", 1)}}).statusCode, 409);
    CHECK_EQ(s.send({{"appId", 4}, {"gpu", QJsonValue()}}).statusCode, 200);
    CHECK(keptAsItWas());
}

void testAStreamIsToldTheSettingsChoiceAlone()
{
    SECTION("display GPU: a stream is told the settings file's choice, never a request's");
    QTemporaryDir tmp;
    AppSettings s;
    s.m_FilePath = tmp.path() + "/server.json";
    s.setDisplayEncodeGpu(kDisplay, ref("NVIDIA GeForce RTX 5060 Ti", 2));

    // A worker config that already carries a GPU — as if a start request had
    // put one there: the settings file's choice replaces it.
    QJsonObject cfg{{"encodeGpuName", "Microsoft Basic Render Driver"}, {"encodeGpuNumber", 9}};
    addEncodeGpu(cfg, s, kDisplay, /*offered=*/true);
    CHECK_EQ(cfg.value("encodeGpuName").toString(), QStringLiteral("NVIDIA GeForce RTX 5060 Ti"));
    CHECK_EQ(cfg.value("encodeGpuNumber").toInt(), 2);

    // Auto in the file: nothing said, whatever the config carried.
    cfg = QJsonObject{{"encodeGpuName", "Microsoft Basic Render Driver"}, {"encodeGpuNumber", 9}};
    addEncodeGpu(cfg, s, QStringLiteral("another display"), true);
    CHECK(!cfg.contains("encodeGpuName") && !cfg.contains("encodeGpuNumber"));

    // Where the cards do not offer it, a choice left in the file says nothing.
    cfg = QJsonObject{{"encodeGpuName", "Microsoft Basic Render Driver"}};
    addEncodeGpu(cfg, s, kDisplay, false);
    CHECK(!cfg.contains("encodeGpuName") && !cfg.contains("encodeGpuNumber"));

    // No display (an app's card): nothing either.
    cfg = QJsonObject{};
    addEncodeGpu(cfg, s, QString(), true);
    CHECK(cfg.isEmpty());
}

} // namespace

void run_display_gpu_route_tests()
{
    testTheCardOffersTheGpusThatEncode();
    testTheSettingsFileKeepsAChoicePerDisplay();
    testTheRouteIsTheAdministratorsAlone();
    testTheRouteTakesOnlyWhatTheCardOffers();
    testAStreamIsToldTheSettingsChoiceAlone();
}
