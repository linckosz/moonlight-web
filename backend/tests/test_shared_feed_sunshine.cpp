/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The guests' shared feed on a GameStream host (streaming/SharedFeedRules.h):
 * open only with the bench's switch, MW_SHARED_FEED_SUNSHINE=1 exactly, and
 * never for Wolf or MultiSeat; what each guest may send always said with its
 * token; a worker's arguments carry nothing of its config; a guest of such a
 * feed never ends a session on the host.
 */
#include "test_framework.h"
#include "streaming/FeedPublisher.h"
#include "streaming/SharedFeedRules.h"

#include <QJsonObject>
#include <QStringList>

namespace feed = mw::native::feed;

namespace {

/// The environment variable as it was, put back after each case.
struct SwitchEnv
{
    QByteArray was = qgetenv("MW_SHARED_FEED_SUNSHINE");
    bool had = qEnvironmentVariableIsSet("MW_SHARED_FEED_SUNSHINE");
    ~SwitchEnv()
    {
        if (had)
            qputenv("MW_SHARED_FEED_SUNSHINE", was);
        else
            qunsetenv("MW_SHARED_FEED_SUNSHINE");
    }
};

} // namespace

void run_shared_feed_sunshine_tests()
{
    SECTION("Shared feed on GameStream hosts — off without the bench's switch");
    {
        using sharedfeedrules::opensFor;
        // The native host: as before, by its setting alone.
        CHECK(opensFor(QStringLiteral("native"), true, false));
        CHECK(opensFor(QStringLiteral("native"), true, true));
        CHECK(!opensFor(QStringLiteral("native"), false, true));
        // A plain GameStream host: the setting and the switch.
        CHECK(!opensFor(QStringLiteral("gamestream"), true, false));
        CHECK(!opensFor(QStringLiteral("gamestream"), false, true));
        CHECK(opensFor(QStringLiteral("gamestream"), true, true));
        // Wolf, MultiSeat, anything else: never, switch or not.
        CHECK(!opensFor(QStringLiteral("wolf"), true, true));
        CHECK(!opensFor(QStringLiteral("multiseat"), true, true));
        CHECK(!opensFor(QString(), true, true));
        CHECK(!opensFor(QStringLiteral("Gamestream"), true, true));
    }

    SECTION("Shared feed on GameStream hosts — a host with no backend type is a plain GameStream "
            "host");
    {
        using sharedfeedrules::opensFor;
        using sharedfeedrules::providerOf;
        // Sunshine and Apollo have no backend type of their own (NvComputer).
        CHECK_EQ(providerOf(QString()), QStringLiteral("gamestream"));
        CHECK_EQ(providerOf(QStringLiteral("native")), QStringLiteral("native"));
        CHECK_EQ(providerOf(QStringLiteral("wolf")), QStringLiteral("wolf"));
        CHECK_EQ(providerOf(QStringLiteral("multiseat")), QStringLiteral("multiseat"));
        // So such a host's guests share one feed with the switch, as any
        // plain GameStream host's, and only with it.
        CHECK(opensFor(providerOf(QString()), true, true));
        CHECK(!opensFor(providerOf(QString()), true, false));
        CHECK(!opensFor(providerOf(QString()), false, true));
        CHECK(!opensFor(providerOf(QStringLiteral("wolf")), true, true));
        // A guest of its feed ends nothing on the host.
        CHECK(!sharedfeedrules::guestCancelsHost(true, providerOf(QString())));
    }

    SECTION("Shared feed on GameStream hosts — the switch is \"1\" exactly");
    {
        using sharedfeedrules::switchOn;
        CHECK(switchOn(QStringLiteral("1")));
        CHECK(!switchOn(QString()));
        CHECK(!switchOn(QStringLiteral("0")));
        CHECK(!switchOn(QStringLiteral("true")));
        CHECK(!switchOn(QStringLiteral(" 1")));
        CHECK(!switchOn(QStringLiteral("1 ")));
        CHECK(!switchOn(QStringLiteral("01")));
        CHECK(!switchOn(QStringLiteral("yes")));

        SwitchEnv keep;
        qunsetenv("MW_SHARED_FEED_SUNSHINE");
        CHECK(!sharedfeedrules::sunshineSwitch());
        qputenv("MW_SHARED_FEED_SUNSHINE", "0");
        CHECK(!sharedfeedrules::sunshineSwitch());
        qputenv("MW_SHARED_FEED_SUNSHINE", "true");
        CHECK(!sharedfeedrules::sunshineSwitch());
        qputenv("MW_SHARED_FEED_SUNSHINE", "");
        CHECK(!sharedfeedrules::sunshineSwitch());
        qputenv("MW_SHARED_FEED_SUNSHINE", "1");
        CHECK(sharedfeedrules::sunshineSwitch());
    }

    SECTION("Shared feed on GameStream hosts — what a guest may send, always said");
    {
        using sharedfeedrules::rightsFor;
        CHECK(rightsFor(true, true) == QStringLiteral("full"));
        // Keyboard and mouse without a pad: never a pad on the feed.
        CHECK(rightsFor(false, true) == QStringLiteral("desk"));
        CHECK(rightsFor(true, false) == QStringLiteral("pad"));
        CHECK(rightsFor(false, false) == QStringLiteral("watch"));
        CHECK(FeedPublisher::rightsOf(rightsFor(true, true)) == feed::Rights::Full);
        CHECK(FeedPublisher::rightsOf(rightsFor(false, true)) == feed::Rights::Desk);
        CHECK(!feed::allowed(FeedPublisher::rightsOf(rightsFor(false, true)),
                             feed::InputType::PadState));
        CHECK(FeedPublisher::rightsOf(rightsFor(true, false)) == feed::Rights::Pad);
        CHECK(FeedPublisher::rightsOf(rightsFor(false, false)) == feed::Rights::Watch);

        const QByteArray token("0123456789abcdef0123456789abcdef");
        // A GameStream host's feed: rights and plain HTTP named, as the feed
        // reads them.
        for (const bool plain : {false, true}) {
            const QJsonValue entry =
                sharedfeedrules::grantFor(token, true, QStringLiteral("pad"), plain);
            CHECK(entry.isObject());
            QByteArray read;
            feed::Rights rights = feed::Rights::Watch;
            bool plainHttp = !plain;
            bool known = false;
            CHECK(FeedPublisher::readGrant(entry, &read, &rights, &plainHttp, &known));
            CHECK(known);
            CHECK(read == token);
            CHECK(rights == feed::Rights::Pad);
            CHECK(plainHttp == plain);
        }
        // A native feed: the bare token, as before (nothing goes up its pipe).
        const QJsonValue bare =
            sharedfeedrules::grantFor(token, false, QStringLiteral("full"), false);
        CHECK(bare.isString());
        QByteArray read;
        feed::Rights rights = feed::Rights::Full;
        bool plainHttp = true;
        bool known = true;
        CHECK(FeedPublisher::readGrant(bare, &read, &rights, &plainHttp, &known));
        CHECK(!known);
        CHECK(rights == feed::Rights::Watch);
        CHECK(read == token);
    }

    SECTION("Shared feed on GameStream hosts — the host's fields, and nothing of them in argv");
    {
        // Marks that must never reach a worker's arguments.
        const QString cert = QStringLiteral("MARK-CERT-PEM-7f3a");
        const QString apiToken = QStringLiteral("MARK-API-TOKEN-91c2");
        const QString pairPassword = QStringLiteral("MARK-PAIR-PASSWORD-55d0");
        const QString feedToken = QStringLiteral("MARK-FEED-TOKEN-e4b8");
        QJsonObject guest{{QStringLiteral("hostAddress"), QStringLiteral("MARK-ADDRESS")},
                          {QStringLiteral("hostPort"), 47989},
                          {QStringLiteral("hostHttpsPort"), 47984},
                          {QStringLiteral("hostName"), QStringLiteral("MARK-NAME")},
                          {QStringLiteral("hostUuid"), QStringLiteral("MARK-UUID")},
                          {QStringLiteral("backendType"), QStringLiteral("gamestream")},
                          {QStringLiteral("backendApiToken"), apiToken},
                          {QStringLiteral("backendPairPassword"), pairPassword},
                          {QStringLiteral("hostPairState"), QStringLiteral("paired")},
                          {QStringLiteral("hostServerCert"), cert},
                          // A guest's own, which the feed is not given.
                          {QStringLiteral("loopbackKey"), QStringLiteral("MARK-LOOPBACK")},
                          {QStringLiteral("inputPolicy"), QJsonObject()},
                          {QStringLiteral("wsPath"), QStringLiteral("/slot")}};
        const QJsonObject fields = sharedfeedrules::hostFieldsOf(guest);
        CHECK(fields.value(QStringLiteral("hostServerCert")).toString() == cert);
        CHECK(fields.value(QStringLiteral("backendApiToken")).toString() == apiToken);
        CHECK(fields.value(QStringLiteral("hostAddress")).toString() ==
              QStringLiteral("MARK-ADDRESS"));
        CHECK(fields.value(QStringLiteral("hostPort")).toInt() == 47989);
        CHECK(!fields.contains(QStringLiteral("loopbackKey")));
        CHECK(!fields.contains(QStringLiteral("inputPolicy")));
        CHECK(!fields.contains(QStringLiteral("wsPath")));

        QJsonObject cfg = fields;
        cfg[QStringLiteral("role")] = QStringLiteral("feed");
        cfg[QStringLiteral("feedUniqueId")] = QStringLiteral("MARK-FEED-ID");
        cfg[QStringLiteral("feedTokens")] = QJsonObject{
            {QStringLiteral("4"),
             sharedfeedrules::grantFor(feedToken.toLatin1(), true, QStringLiteral("full"), false)}};
        for (const bool dev : {false, true}) {
            const QStringList args = sharedfeedrules::workerArguments(cfg, dev);
            CHECK(args.value(0) == QStringLiteral("--stream-worker"));
            CHECK_EQ(static_cast<int>(args.size()), dev ? 2 : 1);
            if (dev) CHECK(args.value(1) == QStringLiteral("--dev"));
            const QString joined = args.join(QLatin1Char(' '));
            CHECK(!joined.contains(QStringLiteral("MARK")));
        }
    }

    SECTION("Shared feed on GameStream hosts — a guest of the feed never ends the host's session");
    {
        using sharedfeedrules::guestCancelsHost;
        CHECK(!guestCancelsHost(true, QStringLiteral("gamestream")));
        // Its own session on a GameStream host: as before.
        CHECK(guestCancelsHost(false, QStringLiteral("gamestream")));
        // The native host: as before (it has no /cancel anyway).
        CHECK(guestCancelsHost(true, QStringLiteral("native")));
        CHECK(guestCancelsHost(false, QStringLiteral("native")));
    }
}
