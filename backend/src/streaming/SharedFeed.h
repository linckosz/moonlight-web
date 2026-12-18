/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "FeedSubscriberCount.h"
#include "SharedFeedRules.h"
#include "StreamWorkerHost.h"
#include "../server/SharedStream.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>

/**
 * @brief The guests' shared feed of this machine's native host, from the
 * server's side (plan « flux commun des invités », S5).
 *
 * The owner keeps a stream of their own, untouched. Their guests — up to three
 * — used to get one each too: a capture and an encoder per guest, all encoding
 * the same picture at the same moment, the owner's encode waiting behind theirs
 * (bench §8q: on an RTX, the owner's host total doubles with three). Here they
 * share one: a `feed` worker captures and encodes the owner's display once, and
 * each guest's worker carries its pictures to that guest's browser (the pipe:
 * FeedPublisher / FeedSubscriber).
 *
 * This class decides when that worker runs: launched by the first guest's
 * join, stopped kIdleStopMs after the last one left (a guest back sooner costs
 * nothing), relaunched under the same pipe name when it dies — its guests
 * wait for it (FeedSubscriber::kRejoinMs) — and given up after kMaxFailures
 * deaths in a row: its guests then rejoin on encoders of their own.
 * Whatever the slots say, it also stops when no device has been on its pipe
 * for feedcount::kEmptyStopMs, as its worker counts them, and is not launched
 * again when it dies with none on it (FeedSubscriberCount.h).
 *
 * Main thread only.
 */
class SharedFeed : public QObject
{
    Q_OBJECT

public:
    /// What a feed shows and how. Two guests share one when it shows the same
    /// display at the same height; the codec is not a reason for two feeds
    /// (an H.264 one serves every browser).
    struct Spec
    {
        QString hostUuid;
        int appId = 0;
        int width = 0;
        int height = 1080;
        int bitrateKbps = 10000;
        /// This guest's browser decodes no HEVC.
        bool h264 = false;
        /// The machine's own, as every native session carries them.
        QString videoPipeline;
        QString tuning;
        QString portalToken;
        /// What of the host's sound its guests hear (audio_source), the same
        /// for every guest: the feed captures it once for them all.
        QString audioSource;
        /// The height is Auto (issue #67, step 2): the feed follows its
        /// guests' screens, and @p height is this guest's wish.
        bool autoHeight = false;
        /// This guest's own Auto height: what it weighs once the feed is in Auto.
        int wantHeight = 1080;
        /// The host's shape (width / height) and this guest's network, which
        /// the feed's width and Auto bitrate follow.
        double aspectRatio = 16.0 / 9.0;
        bool lan = true;
        /// The host's own screen, which Auto never goes above; 0 unknown.
        int hostScreenHeight = 0;
        /// Several devices on one stream (multi_session_enabled, issue #68): the
        /// feed is the app's one stream at the shared stream's rules
        /// (SharedStream.h), @p base under its ceilings, whatever the guests'
        /// heights or the owner's rung. @p lan is then this device's network as
        /// AuthManager::fromThisLan read it on the request that opened its stream.
        bool shared = false;
        /// The owner's stream on that screen as it started (its size;
        /// SharedStream::ownerBase), the host's own when none streams.
        SharedStream::Base base;
        /// The host's provider (sharedfeedrules::providerOf): this machine's
        /// native host, or a GameStream host (sharedfeedrules::opensFor), whose
        /// feed holds one session on it and plays its subscribers' input there.
        QString backendType = QStringLiteral("native");
        /// A GameStream host's fields, as a guest's worker gets them
        /// (sharedfeedrules::hostFieldsOf): on the feed's configuration line only.
        QJsonObject hostFields;
        /// What this guest may send up the feed's pipe (sharedfeedrules::rightsFor), and
        /// whether it is a TV on plain HTTP. Said to a GameStream host's feed
        /// with its token; a native feed's guests press their input
        /// themselves.
        QString rights = QStringLiteral("watch");
        bool plainHttp = false;
        /// A GameStream host of one session, where the owner's direct stream
        /// can ride the feed once cut (OwnerFeed::holdsForCut): a new feed is
        /// held — no session opened there — until that stream is gone
        /// (ownerCut).
        bool holdForCut = false;
        /// A GameStream host offered a second session, beside such a stream
        /// of the owner: a new feed whose session the host refuses is held
        /// the same way instead of counted as a death (refusedBeside).
        bool beside = false;

        /// In Auto, every guest of the display shares the feed whatever its
        /// own height; on a rung, those at that height do. And only those who
        /// hear the same sound. The shared stream is the app's one, at its own
        /// size.
        bool sameFeed(const Spec& o) const
        {
            if (hostUuid != o.hostUuid || appId != o.appId || autoHeight != o.autoHeight ||
                audioSource != o.audioSource || shared != o.shared)
                return false;
            return shared || autoHeight || height == o.height;
        }
    };

    /// What a guest's worker needs to join the feed, and how it must be
    /// started to be let in (the pipe is its user's only).
    struct Ticket
    {
        QString pipe;
        QByteArray token;
        StreamWorkerHost::Launch launch = StreamWorkerHost::Launch::Plain;
    };

    static constexpr int kIdleStopMs = 10000;
    static constexpr int kMaxFailures = 3;
    /// A feed that ran this long before it died starts the count again.
    static constexpr qint64 kHealthyMs = 60000;
    /// A feed held for the owner's cut waits this long from its hold; past
    /// it, the feed is given up on for this share (its owner's stream stays).
    static constexpr int kHoldMs = 12000;
    /// Once the owner's stream is gone, the host's moment to let its session
    /// go before the feed asks for one.
    static constexpr int kCutSettleMs = 500;

    /// @p edition names the pipes (feedpipe::newName): an instance's feed
    /// never meets another instance's.
    explicit SharedFeed(QString edition, QObject* parent = nullptr);
    ~SharedFeed() override;

    /// Whether the guests of this machine's native host share one feed: on
    /// Windows, with @p setting (AppSettings::sharedFeedEnabled) on and
    /// MW_SHARED_FEED not "0". Off, every guest encodes on its own, exactly
    /// as before.
    static bool enabled(bool setting);

    /// Whether the guest of @p slot leaving asks the host to end its session,
    /// as the feed stands now (sharedfeedrules::guestCancelsHost).
    bool guestCancelsHost(int slot) const
    {
        return sharedfeedrules::guestCancelsHost(m_Guests.contains(slot), m_Spec.backendType);
    }
    /// The owner moved the guest of @p slot on the board: a GameStream
    /// host's feed is told what it may send from now on.
    void setRights(int slot, bool gamepad, bool keyboardMouse);

    /// The feed for @p spec, for the guest of @p slot, launched now when none
    /// runs. False: this guest encodes on its own — another display's feed
    /// has guests on it, or this share's feed failed for good.
    bool acquire(const Spec& spec, int slot, Ticket& out);

    /**
     * The owner's stream on @p slot (an owner slot) watches the running feed
     * of @p hostUuid / @p appId, whatever its picture (OwnerFeed): it gets its
     * own token, the same one while it holds it. A rider keeps the feed from
     * its idle stop, and counts for nothing else — not for Auto, the wishes
     * or the network. False when no shared feed of that app runs, and when
     * the owner's browser decodes no HEVC (@p h264) while the feed carries
     * it: the feed then goes H.264, as for such a guest. On a GameStream
     * host's feed, whose input the feed plays, the owner sends everything
     * ("full"), @p plainHttp said with it; who may ride is the caller's
     * (OwnerFeed::mayRide).
     */
    bool join(const QString& hostUuid, int appId, int slot, Ticket& out, bool h264 = false,
              bool plainHttp = false);

    /**
     * The owner's start on @p slot after its stream was cut, on a GameStream
     * host of one session — only once its ticket was taken
     * (OwnerFeed::Relaunch::takes): as join, onto that app's feed running,
     * held for this cut, or on its way back under the same pipe. The one way
     * onto a held feed (sharedfeedrules::joinable).
     */
    bool joinAfterCut(const QString& hostUuid, int appId, int slot, Ticket& out,
                      bool plainHttp = false);

    /// No direct stream of the owner is left on the feed's host and app, its
    /// worker gone: a feed held for that cut opens its session on the host
    /// kCutSettleMs later.
    void ownerCut();

    /// The guest or rider of @p slot is gone (or never made it in): its token
    /// is withdrawn. The last one leaving stops the feed after kIdleStopMs.
    void release(int slot);

    /// The owner stopped: the feed goes now, and the next share starts
    /// afresh (a feed given up on is tried again).
    void reset();

    /// The browser of the guest of @p slot has its stream: in Auto, its
    /// screen counts from now on (issue #67, G1), and the feed may go up.
    void guestConnected(int slot);

    bool running() const { return !m_Worker.isNull(); }
    /// The host the current feed is of, empty when none was ever asked for.
    const QString& hostUuid() const { return m_Spec.hostUuid; }
    int appId() const { return m_Spec.appId; }
    /// The feed is the app's one stream of several devices (Spec::shared).
    bool shared() const { return m_Spec.shared; }
    /// The feed is a GameStream host's (Spec::backendType): it holds a session
    /// on that host, and plays its subscribers' input there.
    bool hostFeed() const;
    /// The provider of the feed's host (Spec::backendType).
    const QString& backendType() const { return m_Spec.backendType; }
    int guestCount() const { return static_cast<int>(m_Guests.size()); }
    bool isRider(int slot) const { return m_Riders.contains(slot); }
    /// Held for the owner's cut: guests on it, no session opened yet.
    bool held() const { return m_Held; }
    /// How long the GameStream host's session of the running feed has been up,
    /// -1 with none.
    qint64 sessionUpForMs() const { return m_SessionUp.isValid() ? m_SessionUp.elapsed() : -1; }

signals:
    /// The host refused the feed's first session beside the owner's own
    /// stream (Spec::beside): it takes one session. The feed is held for the
    /// owner's cut, and nothing was counted as a death.
    void refusedBeside();
    /// A GameStream host's feed has its session there (sessionUpForMs).
    void sessionUp();
    /// The feed died kMaxFailures times in a row, or was given up on: the
    /// guests of @p guestSlots must leave and rejoin, each on an encoder of its
    /// own, and the owner slots of @p riderSlots that watched it go back to
    /// their own encoder.
    void failedForGood(const QSet<int>& guestSlots, const QSet<int>& riderSlots);
    /// Guests came or went, or the feed was given up: the owner's switch
    /// (OwnerFeed::Switch) reads guestCount() again.
    void guestsChanged();

private:
    /// Start the worker for m_Spec on m_Pipe; @p how, the way the previous
    /// one ran, when it is a relaunch its guests are waiting for.
    bool launch(bool relaunch);
    /// A relaunch under the same pipe is on its way (a death's, or a new
    /// height's), or the feed is held for the owner's cut: the guests on the
    /// feed are waiting for it.
    bool relaunchDue() const { return m_RestartTimer.isActive() || m_Resizing || m_Held; }
    /// join and joinAfterCut: who joins, and how.
    bool joinAs(sharedfeedrules::JoinBy by, const QString& hostUuid, int appId, int slot,
                Ticket& out, bool h264, bool plainHttp);
    /// Hold the new feed for the owner's cut: no worker, kHoldMs at most.
    void hold(const char* why);
    /// The held feed opens its session, once the owner's stream is gone and
    /// any worker the host refused has left the pipe.
    void launchHeld();
    /// Nobody waits for the held feed any more: it goes back to idle.
    void unhold();
    /// The feed is given up on for this share: its guests take their own way,
    /// its riders' streams end with it.
    void giveUp(const char* why);
    void stopWorker();
    /// The feed switches codec: its worker tells its guests (their pages
    /// rejoin the way a codec fallback does) and ends itself.
    void retireForCodec(const QString& codec);
    void onEnded(StreamWorkerHost* worker);
    /// What a count of the devices on the pipe does to m_EmptyTimer.
    void onPipe(feedcount::Act act);
    /// Rebuild a feed with guests on it at m_Spec (already set) under the same
    /// pipe; an idle one stops. @p why is the log's.
    void rebuild(const char* why);
    /// In Auto: where the connected guests want the feed (feedAutoTarget), and
    /// a rebuild there when it is not — at most one a minute (G2), the next
    /// one waiting on m_AutoTimer.
    void reconsider();
    /// Several devices on one stream: the feed's picture from its devices'
    /// networks (an Internet one at once, back to this network's after
    /// SharedStream::kBackToLanMs with none back), rebuilt when it changes.
    void applyShared();
    /// The token of @p slot, drawn now if it has none (a running feed is
    /// told: grant).
    QByteArray tokenFor(int slot);
    /// Someone watches the feed: a guest or a rider. What its worker's life
    /// (idle stop, relaunch, rebuild) follows.
    bool watched() const { return !m_Guests.isEmpty() || !m_Riders.isEmpty(); }
    /// The feed goes for good: its riders' tokens with it. Their streams end
    /// with the feed, and their pages come back on encoders of their own.
    void dropRiders();

    /// What a guest on the feed would like, as Auto weighs it.
    struct Want
    {
        int height = 1080;
        bool lan = true;
        bool connected = false;
    };

    QString m_Edition;
    Spec m_Spec;
    QString m_Pipe;
    /// slot → its own token on the feed's pipe (feedpipe::newToken()), drawn
    /// at its acquire, withdrawn at its release. Only ever given to the
    /// workers: never to a page, an API answer or a log.
    QHash<int, QByteArray> m_SlotTokens;
    /// slot → what it may send and whether it is on plain HTTP, said with
    /// its token to a GameStream host's feed.
    using Grant = sharedfeedrules::Grant;
    QHash<int, Grant> m_SlotGrants;
    QPointer<StreamWorkerHost> m_Worker;
    StreamWorkerHost::Launch m_Launch = StreamWorkerHost::Launch::Plain;
    QSet<int> m_Guests;
    /// The owner slots watching the feed (join): never in m_Guests.
    QSet<int> m_Riders;
    /// slot → that guest's wish; kept for every guest, so that the owner
    /// picking Auto under a running feed knows them already.
    QHash<int, Want> m_Wants;
    /// The last rebuild Auto did (G2), and the one waiting for its minute.
    QElapsedTimer m_LastAutoRebuild;
    QTimer m_AutoTimer;
    QTimer m_IdleTimer;
    /// The devices on the pipe, as the running worker said last, and the stop
    /// it arms when there are none.
    feedcount::Watch m_OnPipe;
    QTimer m_EmptyTimer;
    QTimer m_RestartTimer;
    QElapsedTimer m_RunningFor;
    int m_Failures = 0;
    /// The feed is being rebuilt at a new height: the old worker is on its
    /// way out, the new one starts once it is gone (the pipe is its name).
    bool m_Resizing = false;
    /// Given up on for this share: its guests encode on their own until the
    /// owner stops (reset()).
    bool m_Failed = false;
    /// Held for the owner's cut (Spec::holdForCut, refusedBeside): its pipe
    /// named, its guests' tokens drawn, no worker. m_HoldTimer bounds the
    /// wait; m_CutTimer is the host's moment once the owner's stream is gone
    /// (m_CutDue after it).
    bool m_Held = false;
    bool m_CutDue = false;
    QTimer m_HoldTimer;
    QTimer m_CutTimer;
    /// A worker whose session the host refused beside the owner's stream: the
    /// pipe is its name until it is gone.
    QPointer<StreamWorkerHost> m_Leaving;
    /// Since when the running GameStream host's feed has its session there.
    QElapsedTimer m_SessionUp;
    /// Several devices on one stream: whether one is on the Internet, the
    /// rebuilds that follows (one per window), and the network the running
    /// feed was started for. m_NetTimer asks again when either is due.
    SharedStream::FeedNetwork m_Net;
    bool m_LiveInternet = false;
    QTimer m_NetTimer;
    QElapsedTimer m_Clock;
};
