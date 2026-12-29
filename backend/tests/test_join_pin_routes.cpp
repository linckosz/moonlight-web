/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The stream join PIN's routes (server/routes/JoinPinRoutes.h, issue #68),
 * driven with requests built by hand: who reads it and who changes it, under
 * --noadmin too, what each answer holds, and what the log says.
 */
#include "test_framework.h"
#include "common/Logger.h"
#include "common/Types.h"
#include "server/RestRouter.h"
#include "server/StartPin.h"
#include "server/StreamOwner.h"
#include "server/routes/JoinPinRoutes.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

namespace {

/// A server around the routes, the settings in plain sight.
struct Server
{
    RestRouter router;
    bool shown = true;
    bool on = true;
    QString code = QStringLiteral("0427");
    bool storeFails = false;
    int drawn = 0;
    int codeReads = 0; ///< the times the stored code was asked for
    int resets = 0;

    explicit Server(bool perStream = false)
    {
        JoinPinRoutesDeps deps;
        deps.perStream = perStream;
        deps.shown = [this]() { return shown; };
        deps.enabled = [this]() { return on; };
        deps.setEnabled = [this](bool v) {
            if (!storeFails) on = v;
        };
        deps.code = [this]() {
            ++codeReads;
            return storeFails ? QString() : code;
        };
        deps.regenerate = [this]() {
            if (storeFails) return QString();
            ++drawn;
            code = QStringLiteral("%1").arg(1000 + drawn);
            return code;
        };
        deps.resetEveryone = [this]() { ++resets; };
        registerJoinPinRoutes(router, deps);
    }

    enum class Caller
    {
        Admin,        ///< the administrator of this machine (isLocal)
        Stranger,     ///< anyone else
        BoothBrowser, ///< --noadmin, a browser on this machine
        BoothCommand, ///< --noadmin, the command line (local channel)
        AdminCommand, ///< the command line, outside a booth
    };

    HttpResponse ask(Caller who, const QString& method, const QString& path,
                     const QByteArray& body = QByteArray())
    {
        HttpRequest req;
        req.method = method;
        req.path = path;
        req.body = body;
        req.clientAddress = QStringLiteral("127.0.0.1");
        switch (who) {
        case Caller::Admin: req.isLocal = true; break;
        case Caller::Stranger: break;
        case Caller::BoothBrowser:
            req.adminLocked = true;
            req.isThisMachine = true;
            break;
        case Caller::BoothCommand:
            req.adminLocked = true;
            req.localChannel = true;
            req.isThisMachine = true;
            break;
        case Caller::AdminCommand:
            req.isLocal = true;
            req.localChannel = true;
            req.isThisMachine = true;
            break;
        }
        HttpResponse reply;
        reply.statusCode = 0;
        router.dispatchAsync(req, [&reply](HttpResponse resp) { reply = std::move(resp); });
        return reply;
    }

    HttpResponse get(Caller who) { return ask(who, QStringLiteral("GET"), kPath); }
    /// GET of the PIN by @p req as it stands, on this route.
    HttpResponse read(HttpRequest req)
    {
        req.method = QStringLiteral("GET");
        req.path = kPath;
        HttpResponse reply;
        reply.statusCode = 0;
        router.dispatchAsync(req, [&reply](HttpResponse resp) { reply = std::move(resp); });
        return reply;
    }
    HttpResponse set(Caller who, const QByteArray& body)
    {
        return ask(who, QStringLiteral("POST"), kPath, body);
    }
    HttpResponse regenerate(Caller who)
    {
        return ask(who, QStringLiteral("POST"), kPath + QStringLiteral("/regenerate"), "{}");
    }

    static inline const QString kPath = QStringLiteral("/api/admin/join-pin");
};

QJsonObject bodyOf(const HttpResponse& r)
{
    return QJsonDocument::fromJson(r.body).object();
}

QString errorOf(const HttpResponse& r)
{
    return bodyOf(r).value(QStringLiteral("error")).toString();
}

bool noStore(const HttpResponse& r)
{
    return r.headers.value(QStringLiteral("Cache-Control")) == QStringLiteral("no-store");
}

using Caller = Server::Caller;

void testTheAdministrator()
{
    SECTION("join PIN routes: the administrator reads it, turns it off and on, draws anew");
    Server s;

    HttpResponse r = s.get(Caller::Admin);
    CHECK_EQ(r.statusCode, 200);
    CHECK(noStore(r));
    CHECK(bodyOf(r).value(QStringLiteral("enabled")).toBool(false));
    CHECK(bodyOf(r).value(QStringLiteral("pin")).toString() == QStringLiteral("0427"));

    // Off: no code in the answer, none drawn.
    r = s.set(Caller::Admin, R"({"enabled":false})");
    CHECK_EQ(r.statusCode, 200);
    CHECK(noStore(r));
    CHECK(!s.on);
    CHECK(!bodyOf(r).value(QStringLiteral("enabled")).toBool(true));
    CHECK(!bodyOf(r).contains(QStringLiteral("pin")));
    r = s.get(Caller::Admin);
    CHECK(!bodyOf(r).contains(QStringLiteral("pin")));
    CHECK(!r.body.contains("0427"));

    // On again: the same code.
    r = s.set(Caller::Admin, R"({"enabled":true})");
    CHECK_EQ(r.statusCode, 200);
    CHECK(s.on);
    CHECK(bodyOf(r).value(QStringLiteral("pin")).toString() == QStringLiteral("0427"));

    // Only a real boolean.
    for (const QByteArray& bad :
         {QByteArray(R"({"enabled":"false"})"), QByteArray(R"({"enabled":0})"), QByteArray("{}"),
          QByteArray("not json")}) {
        r = s.set(Caller::Admin, bad);
        CHECK_EQ(r.statusCode, 400);
        CHECK(errorOf(r) == QStringLiteral("enabled_required"));
        CHECK(noStore(r));
        CHECK(s.on);
    }

    // A new code: stored, answered, everybody's bucket opened.
    r = s.regenerate(Caller::Admin);
    CHECK_EQ(r.statusCode, 200);
    CHECK(noStore(r));
    CHECK_EQ(s.drawn, 1);
    CHECK_EQ(s.resets, 1);
    CHECK(bodyOf(r).value(QStringLiteral("pin")).toString() == s.code);
    CHECK(s.code != QStringLiteral("0427"));

    // Drawn while off: kept, not shown.
    s.set(Caller::Admin, R"({"enabled":false})");
    r = s.regenerate(Caller::Admin);
    CHECK_EQ(r.statusCode, 200);
    CHECK_EQ(s.drawn, 2);
    CHECK(!bodyOf(r).contains(QStringLiteral("pin")));
}

void testWhoMayNot()
{
    SECTION("join PIN routes: nobody else, and under --noadmin a read by the command line only");
    Server s;
    const auto untouched = [&s]() {
        return s.on && s.drawn == 0 && s.resets == 0 && s.code == QStringLiteral("0427");
    };

    // Not the administrator: refused, before anything is looked at.
    for (const HttpResponse& r :
         {s.get(Caller::Stranger), s.set(Caller::Stranger, R"({"enabled":false})"),
          s.regenerate(Caller::Stranger)}) {
        CHECK_EQ(r.statusCode, 403);
        CHECK(errorOf(r) == QStringLiteral("forbidden"));
        CHECK(noStore(r));
        CHECK(!r.body.contains("0427"));
    }
    CHECK(untouched());

    // Under --noadmin, a browser: refused, the host machine's included.
    for (const HttpResponse& r :
         {s.get(Caller::BoothBrowser), s.set(Caller::BoothBrowser, R"({"enabled":false})"),
          s.regenerate(Caller::BoothBrowser)}) {
        CHECK_EQ(r.statusCode, 403);
        CHECK(errorOf(r) == QStringLiteral("admin_locked"));
        CHECK(noStore(r));
        CHECK(!r.body.contains("0427"));
    }
    CHECK(untouched());

    // Under --noadmin, the command line reads it...
    HttpResponse r = s.get(Caller::BoothCommand);
    CHECK_EQ(r.statusCode, 200);
    CHECK(bodyOf(r).value(QStringLiteral("pin")).toString() == QStringLiteral("0427"));
    // ...and changes nothing.
    for (const HttpResponse& w : {s.set(Caller::BoothCommand, R"({"enabled":false})"),
                                  s.regenerate(Caller::BoothCommand)}) {
        CHECK_EQ(w.statusCode, 403);
        CHECK(errorOf(w) == QStringLiteral("admin_locked"));
        CHECK(noStore(w));
    }
    CHECK(untouched());

    // Outside a booth, the command line is the administrator's.
    r = s.regenerate(Caller::AdminCommand);
    CHECK_EQ(r.statusCode, 200);
    CHECK_EQ(s.drawn, 1);
}

void testHiddenAndUnsaved()
{
    SECTION("join PIN routes: not there while hidden, and never a code that was not stored");
    Server s;
    s.shown = false;
    for (const HttpResponse& r :
         {s.get(Caller::Admin), s.set(Caller::Admin, R"({"enabled":false})"),
          s.regenerate(Caller::Admin), s.get(Caller::BoothCommand)}) {
        CHECK_EQ(r.statusCode, 404);
        CHECK(errorOf(r) == QStringLiteral("not_found"));
        CHECK(noStore(r));
    }
    CHECK(s.on);
    CHECK_EQ(s.drawn, 0);
    // Hidden or not, a stranger learns nothing more than a refusal.
    CHECK_EQ(s.get(Caller::Stranger).statusCode, 403);

    Server broken;
    broken.storeFails = true;
    HttpResponse r = broken.get(Caller::Admin);
    CHECK_EQ(r.statusCode, 500);
    CHECK(errorOf(r) == QStringLiteral("not_saved"));
    r = broken.regenerate(Caller::Admin);
    CHECK_EQ(r.statusCode, 500);
    CHECK_EQ(broken.resets, 0); // nothing new: nobody's bucket is opened
    r = broken.set(Caller::Admin, R"({"enabled":false})");
    CHECK_EQ(r.statusCode, 500);
    CHECK(broken.on);
}

void testTheLog()
{
    SECTION("join PIN routes: the log says what and from where, never the code");
    Server s;
    QStringList lines;
    Logger::instance()->setTap(
        [&lines](Logger::Level, const QString& line) { lines.append(line); });
    s.get(Caller::Admin);
    const qsizetype afterRead = lines.size();
    s.set(Caller::Admin, R"({"enabled":false})");
    s.set(Caller::Admin, R"({"enabled":false})"); // no change, no line
    s.set(Caller::AdminCommand, R"({"enabled":true})");
    s.regenerate(Caller::Admin);
    const QString first = s.code;
    s.regenerate(Caller::AdminCommand);
    s.get(Caller::BoothCommand);
    s.regenerate(Caller::BoothCommand); // refused: no line
    Logger::instance()->setTap({});

    const auto count = [&lines](const QString& part) {
        int n = 0;
        for (const QString& line : lines)
            if (line.contains(part)) ++n;
        return n;
    };
    CHECK_EQ(afterRead, 0); // a read says nothing
    CHECK_EQ(count(QStringLiteral("[JoinPin] off (admin page)")), 1);
    CHECK_EQ(count(QStringLiteral("[JoinPin] on (command line)")), 1);
    CHECK_EQ(count(QStringLiteral("[JoinPin] regenerated (admin page)")), 1);
    CHECK_EQ(count(QStringLiteral("[JoinPin] regenerated (command line)")), 1);
    CHECK_EQ(count(QStringLiteral("[JoinPin]")), 4);
    for (const QString& line : lines) {
        CHECK(!line.contains(QStringLiteral("0427")));
        CHECK(!line.contains(first));
        CHECK(!line.contains(s.code));
        CHECK(!line.contains(QStringLiteral("127.0.0.1")));
    }
}

void testWhoTypesNoPinMayReadIt()
{
    SECTION("join PIN: whoever goes without typing the PIN may read it here");
    Server s;
    const QList<StreamOwner> callers{StreamOwner::of(false, QStringLiteral("tok-a")),
                                     StreamOwner::of(true, QStringLiteral("tok-b")),
                                     StreamOwner::of(true, QString()),
                                     StreamOwner::of(false, QString())};
    int waived = 0;
    for (int bits = 0; bits < 64; ++bits) {
        HttpRequest req;
        req.clientAddress = QStringLiteral("192.168.1.34");
        req.isLocal = (bits & 1) != 0;
        req.adminLocked = (bits & 2) != 0;
        req.boothShare = (bits & 4) != 0;
        req.localChannel = (bits & 8) != 0;
        req.lanHttp = (bits & 16) != 0;
        req.isThisMachine = (bits & 32) != 0;
        for (const StreamOwner& caller : callers) {
            for (const bool ephemeral : {false, true}) {
                if (!StartPin::waivedFor(req, caller, ephemeral)) continue;
                ++waived;
                const HttpResponse r = s.read(req);
                CHECK_EQ(r.statusCode, 200);
                CHECK_EQ(bodyOf(r).value(QStringLiteral("pin")).toString(), s.code);
            }
        }
    }
    // Some are: the administrator's sessions.
    CHECK(waived > 0);
}

void testAPinForEachStream()
{
    SECTION("join PIN routes: each stream has its own, and the switch alone is here");
    Server s(true);
    const auto switchOnly = [](const HttpResponse& r, bool on) {
        CHECK_EQ(r.statusCode, 200);
        CHECK(noStore(r));
        CHECK(bodyOf(r) ==
              QJsonObject({{QStringLiteral("enabled"), on}, {QStringLiteral("per_stream"), true}}));
    };
    switchOnly(s.get(Caller::Admin), true);
    switchOnly(s.get(Caller::AdminCommand), true);
    switchOnly(s.get(Caller::BoothCommand), true);
    switchOnly(s.set(Caller::Admin, R"({"enabled":false})"), false);
    CHECK(!s.on);
    switchOnly(s.set(Caller::AdminCommand, R"({"enabled":true})"), true);
    CHECK(s.on);

    for (const bool on : {true, false}) {
        s.on = on;
        for (const Caller who : {Caller::Admin, Caller::AdminCommand}) {
            const HttpResponse r = s.regenerate(who);
            CHECK_EQ(r.statusCode, 409);
            CHECK(errorOf(r) == QStringLiteral("per_stream"));
            CHECK(noStore(r));
        }
    }
    CHECK_EQ(s.codeReads, 0);
    CHECK_EQ(s.drawn, 0);
    CHECK_EQ(s.resets, 0);

    // Who may ask is what it is with one PIN.
    CHECK_EQ(s.get(Caller::Stranger).statusCode, 403);
    CHECK_EQ(s.get(Caller::BoothBrowser).statusCode, 403);
    CHECK(errorOf(s.regenerate(Caller::Stranger)) == QStringLiteral("forbidden"));
    CHECK(errorOf(s.regenerate(Caller::BoothCommand)) == QStringLiteral("admin_locked"));
    CHECK(errorOf(s.set(Caller::BoothCommand, R"({"enabled":true})")) ==
          QStringLiteral("admin_locked"));
    s.shown = false;
    CHECK_EQ(s.regenerate(Caller::Admin).statusCode, 404);
}

} // namespace

void run_join_pin_routes_tests()
{
    testAPinForEachStream();
    testWhoTypesNoPinMayReadIt();
    testTheAdministrator();
    testWhoMayNot();
    testHiddenAndUnsaved();
    testTheLog();
}
