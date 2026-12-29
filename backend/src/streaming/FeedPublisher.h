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

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>

#include "mw/native/FeedInput.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

class QThread;

namespace feedpipe {

/// The pipe's name for this instance: "mw-feed-<edition>-<nonce>", so a
/// --dev instance, the DEV edition and the installed one never meet on one
/// machine, and a feed that is relaunched never reuses a name a stale
/// subscriber might still hold. A named pipe on Windows, a socket beside the
/// temporary files elsewhere (QLocalServer's own rules).
QString newName(const QString& edition);

/// 128 random bits, hex: what a subscriber presents before anything else.
QByteArray newToken();

/// Constant-time comparison of two tokens.
bool sameToken(const QByteArray& a, const QByteArray& b);

} // namespace feedpipe

/**
 * @brief The producer's end of the guests' shared feed (plan « flux commun des
 * invités », S3).
 *
 * A native host's guests watch one stream, encoded once by the `feed` worker;
 * each guest's own worker subscribes to it over a local pipe and carries it to
 * its browser. This class is that pipe's server, in the feed worker.
 *
 * ── Who gets in ─────────────────────────────────────────────────────────────
 *
 * A subscriber's first message must be `hello` with the token of its slot,
 * and nothing is sent to it before. The server draws one token per slot,
 * hands it to that slot's worker and to this one (grant()), and takes it back
 * when the slot leaves (revoke()), which also closes the subscriber let in
 * with it. A token no slot holds, anything else first, or silence past
 * kHelloTimeoutMs: the connection is closed, with no reason given to it. The
 * slot a subscriber is counted as is its token's, never one it names. The
 * tokens are never logged. The pipe is also created for this user only
 * (QLocalServer::UserAccessOption): the subscribers are launched in the same
 * context as the feed — the service's SYSTEM, an elevated task, or a plain
 * child — precisely so that this holds. A token lets in one subscriber at a
 * time: a hello with a token whose subscriber is still in is refused too.
 *
 * ── What a subscriber may send ──────────────────────────────────────────────
 *
 * Its hello; then the controls idr, link and bye, of at most
 * kMaxControlFromSubscriber bytes; and, as its rights allow, its inputs
 * (Kind::Input, FeedInput.h). Any picture, sound, other control or malformed
 * input closes it, and it alone. Its inputs are held to an InputBucket: past
 * it, it is closed too. An input its rights do not allow is dropped and
 * counted, and it stays.
 *
 * ── Never waiting for a guest ───────────────────────────────────────────────
 *
 * publishFrame() runs on the encoder's thread and only copies: into one
 * FreshestQueue per subscriber, under a mutex held for the copies. The writes
 * happen on this class's own thread, and only while a subscriber's pipe holds
 * less than kHighWaterBytes: past that, its queue keeps the freshest picture
 * and drops the rest (FeedWire.h), and the capture of every other picture —
 * the owner's too, in its own process — never notices.
 *
 * Every signal is emitted on the feed's own thread.
 */
class FeedPublisher : public QObject
{
    Q_OBJECT

public:
    /// The frame's number and stamps, as EncodedFrame carries them.
    struct Stamps
    {
        uint32_t frameNumber = 0;
        int64_t presentUs = 0;
        int64_t capturedUs = 0;
        int64_t submittedUs = 0;
        int64_t convertedUs = 0;
        int64_t encodedUs = 0;
    };

    /// A subscriber must have said hello this soon after connecting.
    static constexpr int kHelloTimeoutMs = 3000;
    /// Unwritten bytes a subscriber's pipe may hold before its pictures wait
    /// in its queue instead (where the freshest wins).
    static constexpr qint64 kHighWaterBytes = 4 * 1024 * 1024;

    explicit FeedPublisher(QString name, QObject* parent = nullptr);
    ~FeedPublisher() override;

    /// Listen, on a thread of its own. False, with @p error, when the name
    /// cannot be taken.
    bool start(QString* error = nullptr);
    /// Close every subscriber and the server, and join the thread.
    /// Idempotent.
    void stop();

    QString name() const { return m_Name; }

    /// A picture, from any thread — the encoder's. Copied once per subscriber
    /// that is in; never blocks on a pipe.
    void publishFrame(const uint8_t* data, size_t size, bool keyframe, const Stamps& stamps);

    /// One Opus packet of the host's sound, from any thread — the audio
    /// encoder's — for every subscriber that is in. @p samplesPerChannel:
    /// its frame size (240, 480 or 960). A packet of no Opus size, or of
    /// another frame size, is not sent. Never blocks on a pipe; past what a
    /// subscriber may have waiting, its oldest packets go (FeedWire.h).
    void publishAudio(const uint8_t* data, size_t size, uint32_t samplesPerChannel,
                      int64_t capturedUs);

    /// A control message for every subscriber that is in (cursor,
    /// displayFormat, bye). Any thread; never dropped.
    void publishControl(const QJsonObject& message);

    /// What a subscriber is told the moment it is in — the session's
    /// description (`info`). Kept, and sent to each newcomer; a change is sent
    /// to every subscriber already in as well. Any thread.
    void setInfo(const QJsonObject& info);

    /// The host pointer's shape (feedcursor::build), which each subscriber's
    /// page draws at its own mouse. Kept like `info`: sent to every subscriber
    /// in, then to each newcomer after its `info`. Any thread.
    void setCursorShape(const QJsonObject& shape);

    /// The feed goes to @p codec, and ends in a moment: its subscribers come
    /// back in the new one. Kept like `info`: said to every subscriber in,
    /// and to each newcomer until the pipe closes. Any thread.
    void setCodec(const QString& codec);

    /// The host pointer's position (feedcursor::buildPosition), for the pages
    /// that draw the pointer where the host has it. Kept for a newcomer like
    /// the shape; while a subscriber's pipe is backed up only the latest one
    /// waits for it (FreshestQueue::pushPosition). Any thread.
    void setCursorPosition(const QJsonObject& position);

    /// The slot @p slot may come in with @p token (feedpipe::newToken()). A
    /// slot holds one token: a new one replaces the old, and whoever came in
    /// with the old is closed. Any thread, before start() too.
    ///
    /// @p rights is what its subscriber may send up the pipe (FeedInput.h):
    /// given here, by the server, and never by the subscriber. Watch by
    /// default: a subscriber whose own worker presses its input sends none.
    /// The same token with other rights changes only the rights (setRights).
    ///
    /// @p plainHttp marks a TV on plain HTTP: the feed lets only the short
    /// list of InputMsg::allowedPlainHttp act on the host for it. The same
    /// token granted again never lifts it; granted again with it, the
    /// subscriber already in gets it at once (plainHttpRaised()).
    ///
    /// A token whose plainHttp has never been said (no value) stays Watch:
    /// rights above it, here or by setRights(), are refused until it is.
    void grant(int slot, const QByteArray& token,
               mw::native::feed::Rights rights = mw::native::feed::Rights::Watch,
               std::optional<bool> plainHttp = std::nullopt);
    /// One `feedTokens` entry, or a `grant` line, read: a bare token (sends
    /// nothing up), or {token, rights, plainHttp}. An entry that names rights
    /// without a boolean plainHttp is refused (false), as is one with no
    /// token. @p plainKnown, whether plainHttp was said. Never logged: it
    /// carries the token.
    static bool readGrant(const QJsonValue& entry, QByteArray* token,
                          mw::native::feed::Rights* rights, bool* plainHttp,
                          bool* plainKnown = nullptr);
    /// "full", "pad", "desk"; anything else is Watch.
    static mw::native::feed::Rights rightsOf(const QString& word);
    /// What the subscriber of @p slot may send from now on. Taking anything
    /// away (feed::lowers, Full to Desk included):
    /// rightsLowered() is emitted for it, for the feed to let go of what it
    /// holds for it. Higher than Watch for a token whose plainHttp was never
    /// said: refused, the rights stay Watch. Any thread; a slot with no token
    /// is ignored.
    void setRights(int slot, mw::native::feed::Rights rights);
    /// Rights refused because plainHttp was never said, since start.
    int64_t rightsRefused() const { return m_RightsRefused.load(std::memory_order_relaxed); }
    /// The slot @p slot leaves: its token lets nobody in any more, and the
    /// subscribers that came in with it are closed. Any thread.
    void revoke(int slot);

    /// Subscribers that are in (said hello with a slot's token).
    int subscribers() const { return m_Subscribers.load(std::memory_order_acquire); }
    /// Pictures dropped for subscribers whose pipe fell behind, since start.
    int64_t dropped() const { return m_Dropped.load(std::memory_order_relaxed); }
    /// Inputs dropped because their subscriber's rights do not allow them.
    int64_t inputsRefused() const { return m_InputsRefused.load(std::memory_order_relaxed); }

    /// A control message for the subscriber @p id alone (what its own pad
    /// is told: rumble and the like). Any thread; never dropped; ignored once
    /// that subscriber has gone.
    void publishTo(int id, const QJsonObject& message);

    /// The largest control message a subscriber may send (idr, link, bye are
    /// a few dozen bytes); a header announcing more cuts it at once, before
    /// its payload is read.
    static constexpr uint32_t kMaxControlFromSubscriber = 4096;

signals:
    /// A subscriber is in. @p slot is its token's (the guest's slot on the
    /// share board), for the log and the arbitration.
    void subscriberJoined(int id, int slot);
    /// A subscriber that was in has gone.
    void subscriberLeft(int id, int slot);
    /// A control message from a subscriber that is in: idr, link, bye
    /// (`alive` comes out as subscriberAlive). Each takes from the same bucket
    /// as its inputs: one past it cuts that subscriber.
    void controlReceived(int id, const QJsonObject& message);
    /// An input from a subscriber that is in, read whole and within its ranges,
    /// and allowed by its rights. Emitted on the pipe's own thread, and meant
    /// for a direct connection: the order of a subscriber's inputs is theirs.
    /// @p slot is its token's; @p rights, what the server lets it send, for the
    /// feed to check the input once more before it acts on the host.
    /// @p plainHttp, whether it is a TV on plain HTTP (grant).
    void inputReceived(int id, int slot, mw::native::feed::Rights rights, bool plainHttp,
                       const mw::native::feed::InputRecord& input);
    /// Subscriber @p id says its page still beats (`alive`, at most once a
    /// second): what it holds may stay held. Nothing in it is read. On the
    /// pipe's thread.
    void subscriberAlive(int id);
    /// The rights of subscriber @p id went down, to @p rights: what the feed
    /// holds for it (keys, buttons, pads) is to be let go of, and its pads
    /// taken off if @p rights allow none. Emitted on the pipe's thread.
    void rightsLowered(int id, int slot, mw::native::feed::Rights rights);
    /// Subscriber @p id is a TV on plain HTTP from now on: what the feed holds
    /// for it outside the short list is to be let go of. On the pipe's thread.
    void plainHttpRaised(int id, int slot);

private:
    class Server;
    friend class Server;

    /// The slot whose token @p token is, or -1. Every token held is compared,
    /// in constant time and to the end, whichever matches.
    int slotOf(const QByteArray& token, mw::native::feed::Rights* rights = nullptr,
               bool* plainHttp = nullptr) const;

    struct Grant
    {
        QByteArray token;
        mw::native::feed::Rights rights = mw::native::feed::Rights::Watch;
        bool plainHttp = false;
        /// Whether plainHttp was ever said for this token.
        bool plainKnown = false;
    };

    /// Rights above Watch for a grant whose plainHttp was never said come
    /// back as Watch, counted and logged with the slot alone.
    mw::native::feed::Rights clampUnknown(int slot, const Grant& held,
                                          mw::native::feed::Rights rights);

    QString m_Name;
    /// slot → its token, under m_TokenMutex.
    mutable std::mutex m_TokenMutex;
    std::map<int, Grant> m_Tokens;
    QThread* m_Thread = nullptr;
    Server* m_Server = nullptr; ///< lives on m_Thread
    std::atomic<int> m_Subscribers{0};
    std::atomic<int64_t> m_Dropped{0};
    std::atomic<int64_t> m_InputsRefused{0};
    std::atomic<int64_t> m_RightsRefused{0};
};

Q_DECLARE_METATYPE(mw::native::feed::InputRecord)
