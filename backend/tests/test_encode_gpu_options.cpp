/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The GPUs a display's card offers to encode it on, which each viewer picks
 * from in its own browser, and the routes that used to keep one pick for
 * everybody: gone, answered as any path the server does not know.
 */
#include "test_framework.h"
#include "backend/streambackend/NativeCapabilitiesJson.h"
#include "server/RestRouter.h"

#include <QJsonArray>
#include <QJsonObject>

using namespace mw::native;

namespace {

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

void testTheCardOffersTheGpusThatEncode()
{
    SECTION("encode GPU: the card offers the GPUs that can encode it");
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

void testTheOldRoutesAreUnknown()
{
    SECTION("encode GPU: the routes that kept one pick for all are unknown paths");
    // A router holding a host route of the same shape: the two old paths
    // match nothing and get the router's own 404, as any /api path it does
    // not know (the server never sends /api/ to the static files).
    RestRouter router;
    router.get("/api/hosts/:id/apps", [](const HttpRequest&) {
        return HttpResponse::json(QJsonObject{{"apps", QJsonArray{}}});
    });
    for (const char* path : {"/api/hosts/moonlightweb-native-host/display-gpu",
                             "/api/hosts/moonlightweb-native-host/virtual-display-gpu"}) {
        HttpRequest req;
        req.method = QStringLiteral("POST");
        req.path = QString::fromLatin1(path);
        req.isLocal = true;
        req.body = QByteArrayLiteral("{\"appId\":3,\"gpu\":null}");
        HttpResponse reply;
        reply.statusCode = 0;
        router.dispatchAsync(req, [&reply](HttpResponse resp) { reply = std::move(resp); });
        CHECK_EQ(reply.statusCode, 404);
        CHECK(reply.body.startsWith("{"));
    }
}

} // namespace

void run_encode_gpu_options_tests()
{
    testTheCardOffersTheGpusThatEncode();
    testTheOldRoutesAreUnknown();
}
