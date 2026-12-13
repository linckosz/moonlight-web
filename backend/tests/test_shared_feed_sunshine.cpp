/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The guests' shared feed on a GameStream host (streaming/SharedFeedRules.h):
 * open only with the bench's switch, MW_SHARED_FEED_SUNSHINE=1 exactly, and
 * never for Wolf or MultiSeat; what each guest may send always said with its
 * token; a worker's arguments carry nothing of its config; a guest of such a
 * feed never ends a session on the host; a feed held for the owner's cut is
 * joined only on a ticket, and opens with exactly the tokens drawn. A feed
 * stops when no device has been on its pipe for a while
 * (streaming/FeedSubscriberCount.h).
 */
#include "test_framework.h"
#include "streaming/FeedPublisher.h"
#include "streaming/FeedSubscriberCount.h"
#include "streaming/SharedFeedRules.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>
#include <QStringList>

#include <optional>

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

    SECTION("Shared feed on GameStream hosts — a feed held for the owner's cut is joined only "
            "by the start its ticket let through");
    {
        using sharedfeedrules::joinable;
        using sharedfeedrules::JoinBy;
        sharedfeedrules::JoinState held;
        held.held = true;
        held.shared = true;
        held.hostFeed = true;
        held.sameApp = true;
        // The switch's ordinary join: never onto a held feed.
        CHECK(!joinable(held, JoinBy::Switch));
        CHECK(joinable(held, JoinBy::Cut));
        // Running: both; on its way back under the same pipe: the cut only.
        sharedfeedrules::JoinState running = held;
        running.held = false;
        running.running = true;
        CHECK(joinable(running, JoinBy::Switch));
        CHECK(joinable(running, JoinBy::Cut));
        sharedfeedrules::JoinState back = running;
        back.running = false;
        back.relaunching = true;
        CHECK(!joinable(back, JoinBy::Switch));
        CHECK(joinable(back, JoinBy::Cut));
        // Idle: neither.
        sharedfeedrules::JoinState idle = running;
        idle.running = false;
        CHECK(!joinable(idle, JoinBy::Switch));
        CHECK(!joinable(idle, JoinBy::Cut));
        // Given up on, another app, not shared, or a guest's slot: neither.
        for (int i = 0; i < 4; ++i) {
            sharedfeedrules::JoinState s = held;
            if (i == 0) s.failed = true;
            if (i == 1) s.sameApp = false;
            if (i == 2) s.shared = false;
            if (i == 3) s.guestSlot = true;
            CHECK(!joinable(s, JoinBy::Cut));
            s.held = false;
            s.running = true;
            CHECK(!joinable(s, JoinBy::Switch));
        }
        // A native feed is never joined on a ticket.
        sharedfeedrules::JoinState native = held;
        native.hostFeed = false;
        CHECK(!joinable(native, JoinBy::Cut));
    }

    SECTION("Shared feed on GameStream hosts — the feed opens with exactly the tokens drawn: its "
            "guests with their rights, the owner only once it joined");
    {
        QHash<int, QByteArray> tokens{{2, QByteArrayLiteral("tok-2")},
                                      {3, QByteArrayLiteral("tok-3")}};
        QHash<int, sharedfeedrules::Grant> grants{{2, {QStringLiteral("desk"), false}},
                                                  {3, {QStringLiteral("watch"), true}}};
        const QJsonObject held = sharedfeedrules::tokensLine(tokens, grants, true);
        CHECK(held.size() == 2);
        CHECK(!held.contains(QStringLiteral("0")));
        CHECK(!held.contains(QStringLiteral("1")));
        CHECK_EQ(
            held.value(QStringLiteral("2")).toObject().value(QStringLiteral("rights")).toString(),
            QStringLiteral("desk"));
        CHECK(
            held.value(QStringLiteral("3")).toObject().value(QStringLiteral("plainHttp")).toBool());
        // The owner's start, accepted on its ticket: "full", on its own slot.
        tokens.insert(0, QByteArrayLiteral("tok-0"));
        grants.insert(0, {QStringLiteral("full"), false});
        const QJsonObject withOwner = sharedfeedrules::tokensLine(tokens, grants, true);
        CHECK(withOwner.size() == 3);
        CHECK_EQ(withOwner.value(QStringLiteral("0"))
                     .toObject()
                     .value(QStringLiteral("rights"))
                     .toString(),
                 QStringLiteral("full"));
        // A slot with no grant said is "watch".
        tokens.insert(4, QByteArrayLiteral("tok-4"));
        const QJsonObject unsaid = sharedfeedrules::tokensLine(tokens, grants, true);
        CHECK_EQ(
            unsaid.value(QStringLiteral("4")).toObject().value(QStringLiteral("rights")).toString(),
            QStringLiteral("watch"));
        // A native feed's line: the bare tokens.
        const QJsonObject native = sharedfeedrules::tokensLine(tokens, grants, false);
        CHECK(native.value(QStringLiteral("2")).isString());
    }

    SECTION("Shared feed — a place given back twice is given back once, whichever door goes "
            "first; a relaunch no longer carries its token, and a new join draws a new one");
    {
        using sharedfeedrules::releasePlace;
        // A guest's stream detached, then stopped; and the other way round.
        for (int order = 0; order < 2; ++order) {
            QHash<int, QByteArray> tokens{{3, feedpipe::newToken()}};
            QSet<int> guests{3};
            QSet<int> riders;
            const sharedfeedrules::Released first = releasePlace(tokens, guests, riders, 3);
            const sharedfeedrules::Released second = releasePlace(tokens, guests, riders, 3);
            CHECK(first.revoke);
            CHECK(first.guest);
            CHECK(!first.rider);
            CHECK(!first.watchedAfter);
            CHECK(!second.revoke);
            CHECK(!second.guest);
            CHECK(!second.rider);
            CHECK(!second.watchedAfter);
            CHECK(tokens.isEmpty());
            CHECK(guests.isEmpty());
        }
        // An owner's slot that rode, with a guest still on: the feed stays
        // watched, and the line a relaunch opens with has the guest alone.
        QHash<int, QByteArray> tokens{{0, feedpipe::newToken()}, {2, feedpipe::newToken()}};
        QSet<int> guests{2};
        QSet<int> riders{0};
        const QByteArray old = tokens.value(0);
        const sharedfeedrules::Released owner = releasePlace(tokens, guests, riders, 0);
        CHECK(owner.revoke);
        CHECK(owner.rider);
        CHECK(owner.watchedAfter);
        const QJsonObject line = sharedfeedrules::tokensLine(tokens, {}, true);
        CHECK(!line.contains(QStringLiteral("0")));
        CHECK(line.contains(QStringLiteral("2")));
        // Its next join: a token drawn now, not the old one.
        bool drawn = false;
        const QByteArray fresh =
            sharedfeedrules::tokenOf(tokens, 0, [] { return feedpipe::newToken(); }, &drawn);
        CHECK(drawn);
        CHECK(!fresh.isEmpty());
        CHECK(!feedpipe::sameToken(fresh, old));
        // Held already: the same one, nothing drawn.
        CHECK(sharedfeedrules::tokenOf(tokens, 0, [] { return QByteArray("x"); }, &drawn) == fresh);
        CHECK(!drawn);
        // The last one gone: nobody watches.
        CHECK(!releasePlace(tokens, guests, riders, 2).watchedAfter);
        CHECK(!releasePlace(tokens, guests, riders, 0).watchedAfter);
    }

    SECTION("Shared feed — the devices on its pipe: counted by its worker and said once per "
            "change, never once it finishes; heard exactly, from its own worker only; a feed "
            "with none stops, and is not launched again");
    {
        using feedcount::Act;
        // The worker's count: a change is said once; none at first.
        feedcount::Tally tally;
        CHECK(!tally.due().has_value());
        tally.joined();
        tally.joined();
        CHECK(tally.due() == std::optional<int>(2));
        CHECK(!tally.due().has_value());
        // In and out between two reports: nothing new to say.
        tally.joined();
        tally.left();
        CHECK(!tally.due().has_value());
        tally.left();
        tally.left();
        tally.left(); // never below none
        CHECK(tally.count() == 0);
        CHECK(tally.due() == std::optional<int>(0));
        // Finishing: what it closes is not said.
        tally.joined();
        tally.stop();
        tally.left();
        CHECK(!tally.due().has_value());
        tally.joined();
        CHECK(!tally.due().has_value());

        // The server reads exactly the worker's line, held to the slots.
        CHECK(feedcount::readReport(feedcount::reportLine(3)) == std::optional<int>(3));
        CHECK(feedcount::readReport(feedcount::reportLine(0)) == std::optional<int>(0));
        CHECK(feedcount::readReport(feedcount::reportLine(40)) ==
              std::optional<int>(feedcount::kMaxCount));
        CHECK(feedcount::readReport(feedcount::reportLine(-2)) == std::optional<int>(0));
        QJsonObject extra = feedcount::reportLine(1);
        extra.insert(QStringLiteral("slot"), 2);
        CHECK(!feedcount::readReport(extra).has_value());
        QJsonObject other = feedcount::reportLine(1);
        other.insert(QStringLiteral("event"), QStringLiteral("feedSubscriber"));
        CHECK(!feedcount::readReport(other).has_value());
        const auto withCount = [](const QJsonValue& count) {
            return QJsonObject{{QStringLiteral("event"), QStringLiteral("feedSubscribers")},
                               {QStringLiteral("count"), count}};
        };
        CHECK(!feedcount::readReport(withCount(1.5)).has_value());
        CHECK(!feedcount::readReport(withCount(QStringLiteral("1"))).has_value());
        CHECK(!feedcount::readReport(withCount(true)).has_value());
        CHECK(!feedcount::readReport(withCount(QJsonValue())).has_value());
        CHECK(!feedcount::readReport(
                   QJsonObject{{QStringLiteral("event"), QStringLiteral("feedSubscribers")}})
                   .has_value());

        // The server's side. Two workers: the feed's, and one it no longer runs.
        int feedWorker = 0;
        int oldWorker = 0;
        feedcount::Watch watch;
        watch.launched();
        // Up before anyone said anything: the stop is armed.
        CHECK(watch.up() == Act::ArmStop);
        // Nothing heard yet: a death is launched again while the slots watch.
        CHECK(watch.relaunch(true));
        CHECK(!watch.relaunch(false));
        CHECK(watch.report(&feedWorker, &feedWorker, 2) == Act::CancelStop);
        CHECK(watch.up() == Act::Nothing);
        // Another worker's count is not heard, whatever it says.
        CHECK(watch.report(&oldWorker, &feedWorker, 0) == Act::Nothing);
        CHECK(watch.count() == 2);
        CHECK(watch.report(&feedWorker, nullptr, 0) == Act::Nothing);
        CHECK(watch.report(nullptr, nullptr, 0) == Act::Nothing);
        CHECK(watch.count() == 2);
        CHECK(watch.relaunch(true));
        // None on its pipe: it stops, and a death then is not launched again,
        // even with slots that still say they watch.
        CHECK(watch.report(&feedWorker, &feedWorker, 0) == Act::ArmStop);
        CHECK(!watch.relaunch(true));
        // A count past the slots is held to them.
        CHECK(watch.report(&feedWorker, &feedWorker, 99) == Act::CancelStop);
        CHECK(watch.count() == feedcount::kMaxCount);
        // Relaunched: nothing heard from the new worker yet; its devices come
        // back on its pipe, then leave it.
        watch.launched();
        CHECK(watch.count() == feedcount::Watch::kUnknown);
        CHECK(watch.up() == Act::ArmStop);
        CHECK(watch.report(&feedWorker, &feedWorker, 1) == Act::CancelStop);
        CHECK(watch.report(&feedWorker, &feedWorker, 0) == Act::ArmStop);
        CHECK(!watch.relaunch(true));
    }
}
