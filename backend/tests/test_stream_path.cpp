/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * What a stream went over and which rungs failed before it are read from a
 * worker and a page: only closed values get through (StreamPath.h).
 */

#include "test_framework.h"
#include "streaming/StreamPath.h"

#include <QJsonArray>
#include <QJsonDocument>

namespace {

QJsonValue parse(const char* json)
{
    return QJsonDocument::fromJson(QByteArray(json)).object().value(QStringLiteral("f"));
}

} // namespace

void run_stream_path_tests()
{
    using namespace streampath;

    // The worker's line is read back as it was written, and only that line.
    CHECK_EQ(readPair(pairLine(false)).value_or(QString()), QString("udp"));
    CHECK_EQ(readPair(pairLine(true)).value_or(QString()), QString("tcp"));
    {
        QJsonObject extra = pairLine(true);
        extra.insert(QStringLiteral("addr"), QStringLiteral("x"));
        CHECK(!readPair(extra).has_value());
        QJsonObject upper{{QStringLiteral("event"), QStringLiteral("pair")},
                          {QStringLiteral("via"), QStringLiteral("TCP")}};
        CHECK(!readPair(upper).has_value());
        QJsonObject other{{QStringLiteral("event"), QStringLiteral("pairs")},
                          {QStringLiteral("via"), QStringLiteral("tcp")}};
        CHECK(!readPair(other).has_value());
        QJsonObject number{{QStringLiteral("event"), QStringLiteral("pair")},
                           {QStringLiteral("via"), 1}};
        CHECK(!readPair(number).has_value());
        CHECK(!readPair(QJsonObject()).has_value());
    }

    const QStringList chain{QStringLiteral("webrtc-dc-udp"), QStringLiteral("webrtc-media-udp"),
                            QStringLiteral("webrtc-dc-tcp"), QStringLiteral("wss")};

    // Good entries: names of the chain, whole seconds, held to a minute.
    {
        const QList<Failed> f = readFailed(
            parse(R"({"f":[{"rung":"webrtc-dc-udp","ms":8000},{"rung":"webrtc-media-udp","ms":1499},
                          {"rung":"webrtc-dc-tcp","ms":999999999}]})"),
            chain);
        CHECK_EQ(f.size(), 3);
        CHECK_EQ(f.at(0).rung, QString("webrtc-dc-udp"));
        CHECK_EQ(f.at(0).seconds, 8);
        CHECK_EQ(f.at(1).seconds, 1);
        CHECK_EQ(f.at(2).seconds, kMaxSeconds);
        CHECK_EQ(
            describe(f),
            QString(
                "webrtc-dc-udp after 8 s, webrtc-media-udp after 1 s, webrtc-dc-tcp after 60 s"));
    }
    // Each bad entry is left out on its own; the rest stays.
    {
        const QList<Failed> f = readFailed(
            parse(R"({"f":[{"rung":"webrtc-dc-udp\nINFO fake","ms":1000},{"rung":"nope","ms":1000},
                          {"rung":"wss","ms":-5},{"rung":"wss","ms":1.5},
                          {"rung":"webrtc-dc-tcp","ms":"2000"}]})"),
            chain);
        CHECK(f.isEmpty()); // five entries: more than kMaxFailed
        const QList<Failed> g = readFailed(
            parse(R"({"f":[{"rung":"webrtc-dc-udp\nINFO fake","ms":1000},{"rung":"nope","ms":1000},
                          {"rung":"wss","ms":-5},{"rung":"webrtc-dc-tcp","ms":2000}]})"),
            chain);
        CHECK_EQ(g.size(), 1);
        CHECK_EQ(g.at(0).rung, QString("webrtc-dc-tcp"));
        CHECK_EQ(g.at(0).seconds, 2);
    }
    // Anything that is not such an array gives nothing.
    CHECK(readFailed(parse(R"({"f":"webrtc-dc-udp"})"), chain).isEmpty());
    CHECK(readFailed(parse(R"({"f":{"rung":"wss","ms":1}})"), chain).isEmpty());
    CHECK(readFailed(parse(R"({})"), chain).isEmpty());
    CHECK(readFailed(parse(R"({"f":[1,2,"x",null]})"), chain).isEmpty());
    {
        QJsonArray fifty;
        for (int i = 0; i < 50; ++i)
            fifty.append(QJsonObject{{QStringLiteral("rung"), QStringLiteral("wss")},
                                     {QStringLiteral("ms"), 1000}});
        CHECK(readFailed(fifty, chain).isEmpty());
    }
    CHECK(describe({}).isEmpty());

    // Before the worker says: only the WebSocket rung has a path already.
    CHECK_EQ(viaOfMode(QStringLiteral("wss")), QString("ws"));
    CHECK(viaOfMode(QStringLiteral("webrtc-dc-udp")).isEmpty());
}
