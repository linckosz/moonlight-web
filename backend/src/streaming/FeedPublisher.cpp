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

#include "FeedPublisher.h"

#include "mw/native/FeedWire.h"

#include <QDebug>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QRandomGenerator>
#include <QThread>
#include <QTimer>

#include <chrono>
#include <map>
#include <mutex>
#include <vector>

namespace feed = mw::native::feed;

static_assert(feed::kMaxInputPayload == feed::kMaxInputWirePayload,
              "the wire's bound on an input is the codec's own");

namespace {

int64_t steadyNowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::vector<uint8_t> controlBytes(const QJsonObject& message)
{
    const QByteArray json = QJsonDocument(message).toJson(QJsonDocument::Compact);
    feed::Header h;
    h.kind = feed::Kind::Control;
    h.publishedUs = steadyNowUs();
    return feed::message(h, reinterpret_cast<const uint8_t*>(json.constData()),
                         static_cast<size_t>(json.size()));
}

} // namespace

namespace feedpipe {

QString newName(const QString& edition)
{
    QString tag;
    for (const QChar c : edition)
        tag += c.isLetterOrNumber() ? c : QLatin1Char('-');
    const quint64 nonce = QRandomGenerator::system()->generate64();
    return QStringLiteral("mw-feed-%1-%2").arg(tag).arg(nonce, 16, 16, QLatin1Char('0'));
}

QByteArray newToken()
{
    quint32 words[4];
    QRandomGenerator::system()->fillRange(words);
    return QByteArray(reinterpret_cast<const char*>(words), sizeof(words)).toHex();
}

bool sameToken(const QByteArray& a, const QByteArray& b)
{
    // The length is not the secret (every token is 32 hex characters); the
    // bytes are, and every one of them is looked at.
    if (a.isEmpty() || a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (qsizetype i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

} // namespace feedpipe

// ── The pipe's own thread ───────────────────────────────────────────────────

class FeedPublisher::Server : public QObject
{
public:
    explicit Server(FeedPublisher* owner)
        : m_Owner(owner)
    {}

    // ── Shared with the publishing threads, under m_Mutex ──────────────────
    std::mutex m_Mutex;
    /// One queue per subscriber that is in, by id.
    std::map<int, feed::FreshestQueue> m_Queues;
    QJsonObject m_Info;
    /// The pointer's last shape (setCursorShape), for a newcomer.
    QJsonObject m_CursorShape;
    QJsonObject m_Codec;
    /// Its last position (setCursorPosition), for a newcomer.
    QJsonObject m_CursorPosition;
    std::atomic<bool> m_FlushPending{false};

    /// From any thread: have the pipe's thread write what waits.
    void scheduleFlush()
    {
        if (m_FlushPending.exchange(true, std::memory_order_acq_rel)) return;
        QMetaObject::invokeMethod(this, [this]() { flush(); }, Qt::QueuedConnection);
    }

    // ── The pipe's thread only ─────────────────────────────────────────────

    bool listen(const QString& name, QString* error)
    {
        m_Server = new QLocalServer(this);
        // This user only: the subscribers run as the feed does, by design.
        m_Server->setSocketOptions(QLocalServer::UserAccessOption);
        // A socket file left by a feed that died (Unix); a no-op on Windows.
        QLocalServer::removeServer(name);
        // Before listen(): on Windows, a guest that reaches the pipe while it
        // opens is announced from inside listen(), and never again (the cold
        // join of 21/10: its hello sat unread until it gave up).
        QObject::connect(m_Server, &QLocalServer::newConnection, this, [this]() { accept(); });
        if (!m_Server->listen(name)) {
            if (error) *error = m_Server->errorString();
            delete m_Server;
            m_Server = nullptr;
            return false;
        }
        // Whatever came in before the signal was wired, all the same.
        accept();
        return true;
    }

    void close()
    {
        for (auto& [id, sub] : m_Subs) {
            if (sub.socket) {
                QObject::disconnect(sub.socket, nullptr, this, nullptr);
                sub.socket->abort();
                sub.socket->deleteLater();
            }
        }
        m_Subs.clear();
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Queues.clear();
        }
        m_Owner->m_Subscribers.store(0, std::memory_order_release);
        if (m_Server) {
            m_Server->close();
            delete m_Server;
            m_Server = nullptr;
        }
    }

private:
    struct Sub
    {
        QPointer<QLocalSocket> socket;
        bool in = false;
        int slot = -1;
        /// Its token's, as the server gave them; never its own word.
        feed::Rights rights = feed::Rights::Watch;
        /// A TV on plain HTTP: the short list of what may act on the host.
        bool plainHttp = false;
        feed::InputBucket bucket;
        QByteArray inbox;
    };

    void accept()
    {
        while (QLocalSocket* socket = m_Server->nextPendingConnection()) {
            const int id = m_NextId++;
            Sub& sub = m_Subs[id];
            sub.socket = socket;
            socket->setParent(this);
            QObject::connect(socket, &QLocalSocket::readyRead, this, [this, id]() { read(id); });
            QObject::connect(socket, &QLocalSocket::bytesWritten, this, [this]() { flush(); });
            QObject::connect(socket, &QLocalSocket::disconnected, this,
                             [this, id]() { drop(id, QStringLiteral("disconnected")); });
            // Nothing is said to it before it has proven it was invited.
            QTimer::singleShot(kHelloTimeoutMs, this, [this, id]() {
                auto it = m_Subs.find(id);
                if (it != m_Subs.end() && !it->second.in)
                    drop(id, QStringLiteral("no hello in time"));
            });
        }
    }

    void read(int id)
    {
        {
            auto it = m_Subs.find(id);
            if (it == m_Subs.end() || !it->second.socket) return;
            it->second.inbox.append(it->second.socket->readAll());
        }
        for (;;) {
            // Looked up again at every message: handling one may drop it.
            auto it = m_Subs.find(id);
            if (it == m_Subs.end()) return;
            QByteArray& inbox = it->second.inbox;
            feed::Header h;
            std::string why;
            const auto* bytes = reinterpret_cast<const uint8_t*>(inbox.constData());
            const feed::Parse p =
                feed::decodeHeader(bytes, static_cast<size_t>(inbox.size()), h, &why);
            if (p == feed::Parse::NeedMore) return;
            if (p == feed::Parse::Bad) {
                drop(id, QStringLiteral("unreadable message: ") + QString::fromStdString(why));
                return;
            }
            // Pictures and sound only ever go the other way; before its hello,
            // a subscriber sends nothing but that hello. Refused on the header
            // alone, before a payload is waited for.
            if (h.kind == feed::Kind::Frame || h.kind == feed::Kind::Audio) {
                drop(id, QStringLiteral("a subscriber sent a picture or sound"));
                return;
            }
            if (h.kind == feed::Kind::Input && !it->second.in) {
                drop(id, QStringLiteral("refused: no valid hello"));
                return;
            }
            if (h.kind == feed::Kind::Control && h.payloadSize > kMaxControlFromSubscriber) {
                drop(id, QStringLiteral("a control message larger than any it may send"));
                return;
            }
            const qsizetype whole = static_cast<qsizetype>(feed::kHeaderSize + h.payloadSize);
            if (inbox.size() < whole) return;
            if (h.kind == feed::Kind::Input) {
                const QByteArray payload = inbox.mid(static_cast<qsizetype>(feed::kHeaderSize),
                                                     static_cast<qsizetype>(h.payloadSize));
                inbox.remove(0, whole);
                if (!handleInput(id, payload)) return;
                continue;
            }
            const QJsonObject msg =
                QJsonDocument::fromJson(inbox.mid(static_cast<qsizetype>(feed::kHeaderSize),
                                                  static_cast<qsizetype>(h.payloadSize)))
                    .object();
            inbox.remove(0, whole);
            if (!handle(id, msg)) return;
        }
    }

    /// False when the subscriber was dropped for it.
    bool handle(int id, const QJsonObject& msg)
    {
        Sub& sub = m_Subs[id];
        const QString type = msg.value(QStringLiteral("type")).toString();
        if (!sub.in) {
            feed::Rights rights = feed::Rights::Watch;
            bool plainHttp = false;
            const int slot =
                type == QLatin1String("hello")
                    ? m_Owner->slotOf(msg.value(QStringLiteral("token")).toString().toLatin1(),
                                      &rights, &plainHttp)
                    : -1;
            if (slot < 0) {
                drop(id, QStringLiteral("refused: no valid hello"));
                return false;
            }
            // One subscriber per token: a second one with it, while the
            // first is in, is refused.
            for (const auto& [other, s] : m_Subs) {
                if (other != id && s.in && s.slot == slot) {
                    drop(id, QStringLiteral("refused: its token is already in use"));
                    return false;
                }
            }
            sub.in = true;
            // Its token's slot and rights: the slot it names is not taken on
            // its word, and it names no rights at all.
            sub.slot = slot;
            sub.rights = rights;
            sub.plainHttp = plainHttp;
            {
                std::lock_guard<std::mutex> lock(m_Mutex);
                feed::FreshestQueue& q = m_Queues[id];
                // What it joins, before any picture.
                if (!m_Info.isEmpty()) q.pushControl(controlBytes(m_Info));
                // And the pointer it draws at its own mouse.
                if (!m_CursorShape.isEmpty()) q.pushControl(controlBytes(m_CursorShape));
                if (!m_Codec.isEmpty()) q.pushControl(controlBytes(m_Codec));
                // And where the host has it, for a page that draws it there.
                if (!m_CursorPosition.isEmpty()) q.pushPosition(controlBytes(m_CursorPosition));
            }
            m_Owner->m_Subscribers.fetch_add(1, std::memory_order_acq_rel);
            qInfo() << "[FeedPublisher] subscriber" << id << "in (slot" << sub.slot << ")";
            emit m_Owner->subscriberJoined(id, sub.slot);
            flush();
            return true;
        }
        // No command over the session: quitting, relaunching, its size or its
        // rate stay the server's.
        // Every control of a subscriber that is in costs it as an input does.
        if (!sub.bucket.take(steadyNowUs())) {
            drop(id, QStringLiteral("control faster than anyone sends it"));
            return false;
        }
        // Its page still beats: no field read, none kept, nothing logged.
        if (type == QLatin1String("alive")) {
            emit m_Owner->subscriberAlive(id);
            return true;
        }
        if (type != QLatin1String("idr") && type != QLatin1String("link") &&
            type != QLatin1String("bye")) {
            drop(id, QStringLiteral("a control message a subscriber may not send"));
            return false;
        }
        emit m_Owner->controlReceived(id, msg);
        return true;
    }

    /// One input of a subscriber that is in. False when it was dropped for it.
    bool handleInput(int id, const QByteArray& payload)
    {
        Sub& sub = m_Subs[id];
        // Counted before it is even read: a flood of malformed or refused
        // inputs costs its sender just the same.
        if (!sub.bucket.take(steadyNowUs())) {
            drop(id, QStringLiteral("input faster than anyone sends it"));
            return false;
        }
        feed::InputRecord input;
        std::string why;
        if (!feed::decodeInput(reinterpret_cast<const uint8_t*>(payload.constData()),
                               static_cast<size_t>(payload.size()), input, &why)) {
            // The reason names the rule broken, never what was sent.
            drop(id, QStringLiteral("malformed input: ") + QString::fromStdString(why));
            return false;
        }
        if (!feed::allowed(sub.rights, input.type)) {
            m_Owner->m_InputsRefused.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        emit m_Owner->inputReceived(id, sub.slot, sub.rights, sub.plainHttp, input);
        return true;
    }

    void drop(int id, const QString& why)
    {
        auto it = m_Subs.find(id);
        if (it == m_Subs.end()) return;
        Sub sub = std::move(it->second);
        m_Subs.erase(it);
        int64_t lost = 0;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            auto q = m_Queues.find(id);
            if (q != m_Queues.end()) {
                lost = q->second.dropped();
                m_Queues.erase(q);
            }
        }
        if (sub.socket) {
            QObject::disconnect(sub.socket, nullptr, this, nullptr);
            sub.socket->abort();
            sub.socket->deleteLater();
        }
        if (sub.in) {
            m_Owner->m_Subscribers.fetch_sub(1, std::memory_order_acq_rel);
            qInfo() << "[FeedPublisher] subscriber" << id << "(slot" << sub.slot << ") gone:" << why
                    << "— pictures it could not take in time:" << lost;
            emit m_Owner->subscriberLeft(id, sub.slot);
        } else {
            qWarning() << "[FeedPublisher] connection" << id << "closed:" << why;
        }
    }

public:
    /// Close every subscriber that came in with the token of @p slot.
    void dropSlot(int slot)
    {
        std::vector<int> ids;
        for (const auto& [id, sub] : m_Subs)
            if (sub.in && sub.slot == slot) ids.push_back(id);
        for (const int id : ids)
            drop(id, QStringLiteral("its slot's token was withdrawn"));
    }

    /// The subscriber of @p slot may send @p rights from now on; told to let
    /// go of what it held when they went down.
    void applyRights(int slot, feed::Rights rights)
    {
        std::vector<int> lowered;
        for (auto& [id, sub] : m_Subs) {
            if (!sub.in || sub.slot != slot) continue;
            if (feed::lowers(sub.rights, rights)) lowered.push_back(id);
            sub.rights = rights;
        }
        for (const int id : lowered)
            emit m_Owner->rightsLowered(id, slot, rights);
    }

    /// The subscriber of @p slot is a TV on plain HTTP from now on; told to
    /// let go of what it held outside the short list.
    void applyPlain(int slot)
    {
        std::vector<int> raised;
        for (auto& [id, sub] : m_Subs) {
            if (!sub.in || sub.slot != slot || sub.plainHttp) continue;
            sub.plainHttp = true;
            raised.push_back(id);
        }
        for (const int id : raised)
            emit m_Owner->plainHttpRaised(id, slot);
    }

private:
    void flush()
    {
        m_FlushPending.store(false, std::memory_order_release);
        // Over a copy of the ids: a write that fails may drop its subscriber.
        std::vector<int> ids;
        ids.reserve(m_Subs.size());
        for (const auto& [id, sub] : m_Subs)
            if (sub.in) ids.push_back(id);
        for (const int id : ids) {
            for (;;) {
                auto it = m_Subs.find(id);
                if (it == m_Subs.end() || !it->second.socket) break;
                QLocalSocket* socket = it->second.socket;
                if (socket->bytesToWrite() >= kHighWaterBytes) break;
                feed::FreshestQueue::Item item;
                {
                    std::lock_guard<std::mutex> lock(m_Mutex);
                    auto q = m_Queues.find(id);
                    if (q == m_Queues.end() || q->second.empty()) break;
                    item = q->second.take();
                }
                socket->write(reinterpret_cast<const char*>(item.bytes.data()),
                              static_cast<qint64>(item.bytes.size()));
            }
        }
    }

    FeedPublisher* m_Owner;
    QLocalServer* m_Server = nullptr;
    std::map<int, Sub> m_Subs;
    int m_NextId = 1;
};

// ── FeedPublisher ───────────────────────────────────────────────────────────

FeedPublisher::FeedPublisher(QString name, QObject* parent)
    : QObject(parent)
    , m_Name(std::move(name))
{}

feed::Rights FeedPublisher::clampUnknown(int slot, const Grant& held, feed::Rights rights)
{
    if (held.plainKnown || rights == feed::Rights::Watch) return rights;
    m_RightsRefused.fetch_add(1, std::memory_order_relaxed);
    qWarning() << "[FeedPublisher] slot" << slot << "rights refused: plain HTTP never said";
    return feed::Rights::Watch;
}

void FeedPublisher::grant(int slot, const QByteArray& token, feed::Rights rights,
                          std::optional<bool> plainHttp)
{
    if (slot < 0 || token.isEmpty()) return;
    bool replaced = false;
    {
        std::lock_guard<std::mutex> lock(m_TokenMutex);
        auto it = m_Tokens.find(slot);
        if (it != m_Tokens.end() && feedpipe::sameToken(it->second.token, token)) {
            Grant& held = it->second;
            // A TV stays one: the same token never lifts plain HTTP. Said now
            // for the first time, its subscriber already in gets it at once.
            const bool raise = plainHttp.value_or(false) && !held.plainHttp;
            held.plainHttp = held.plainHttp || plainHttp.value_or(false);
            held.plainKnown = held.plainKnown || plainHttp.has_value();
            rights = clampUnknown(slot, held, rights);
            Server* server = m_Server;
            if (raise && server)
                QMetaObject::invokeMethod(
                    server, [server, slot]() { server->applyPlain(slot); }, Qt::QueuedConnection);
            // The same token: its subscriber stays, with the rights given now.
            if (held.rights != rights) {
                held.rights = rights;
                if (server)
                    QMetaObject::invokeMethod(
                        server, [server, slot, rights]() { server->applyRights(slot, rights); },
                        Qt::QueuedConnection);
            }
            return;
        }
        replaced = it != m_Tokens.end();
        Grant fresh{token, feed::Rights::Watch, plainHttp.value_or(false), plainHttp.has_value()};
        fresh.rights = clampUnknown(slot, fresh, rights);
        m_Tokens[slot] = fresh;
    }
    // Whoever came in with the old token holds nothing any more.
    if (Server* server = m_Server; replaced && server)
        QMetaObject::invokeMethod(
            server, [server, slot]() { server->dropSlot(slot); }, Qt::QueuedConnection);
}

void FeedPublisher::revoke(int slot)
{
    {
        std::lock_guard<std::mutex> lock(m_TokenMutex);
        if (m_Tokens.erase(slot) == 0) return;
    }
    // Queued behind any hello already read with it: that subscriber is in by
    // then, and goes with the rest.
    if (Server* server = m_Server)
        QMetaObject::invokeMethod(
            server, [server, slot]() { server->dropSlot(slot); }, Qt::QueuedConnection);
}

void FeedPublisher::setRights(int slot, feed::Rights rights)
{
    {
        std::lock_guard<std::mutex> lock(m_TokenMutex);
        auto it = m_Tokens.find(slot);
        if (it == m_Tokens.end()) return;
        // Going down is always allowed; up, only once plain HTTP was said.
        rights = clampUnknown(slot, it->second, rights);
        if (it->second.rights == rights) return;
        it->second.rights = rights;
    }
    // Queued behind any hello already read: that subscriber is in by then,
    // and gets the new rights with the rest.
    if (Server* server = m_Server)
        QMetaObject::invokeMethod(
            server, [server, slot, rights]() { server->applyRights(slot, rights); },
            Qt::QueuedConnection);
}

int FeedPublisher::slotOf(const QByteArray& token, feed::Rights* rights, bool* plainHttp) const
{
    std::lock_guard<std::mutex> lock(m_TokenMutex);
    int match = -1;
    uint8_t matchRights = static_cast<uint8_t>(feed::Rights::Watch);
    int matchPlain = 0;
    // Every token is compared, whichever matches, with no early way out.
    for (const auto& [slot, held] : m_Tokens) {
        const int same = feedpipe::sameToken(token, held.token) ? 1 : 0;
        match = same * slot + (1 - same) * match;
        matchRights = static_cast<uint8_t>(same * static_cast<int>(held.rights) +
                                           (1 - same) * static_cast<int>(matchRights));
        matchPlain = same * (held.plainHttp ? 1 : 0) + (1 - same) * matchPlain;
    }
    if (rights) *rights = static_cast<feed::Rights>(matchRights);
    if (plainHttp) *plainHttp = matchPlain != 0;
    return match;
}

bool FeedPublisher::readGrant(const QJsonValue& entry, QByteArray* token, feed::Rights* rights,
                              bool* plainHttp, bool* plainKnown)
{
    *rights = feed::Rights::Watch;
    *plainHttp = false;
    if (plainKnown) *plainKnown = false;
    // A bare token: a subscriber that sends nothing up (a native feed's
    // guest, whose own worker presses its input).
    if (entry.isString()) {
        *token = entry.toString().toLatin1();
        return !token->isEmpty();
    }
    if (!entry.isObject()) return false;
    const QJsonObject o = entry.toObject();
    *token = o.value(QStringLiteral("token")).toString().toLatin1();
    if (token->isEmpty()) return false;
    // No rights named: the same bare token.
    if (!o.contains(QStringLiteral("rights"))) return true;
    // Rights named: whether it is a TV on plain HTTP is said too, or the
    // token is refused. There is no older server to read it from.
    const QJsonValue plain = o.value(QStringLiteral("plainHttp"));
    if (!plain.isBool()) return false;
    *plainHttp = plain.toBool();
    if (plainKnown) *plainKnown = true;
    *rights = rightsOf(o.value(QStringLiteral("rights")).toString());
    return true;
}

feed::Rights FeedPublisher::rightsOf(const QString& word)
{
    if (word == QLatin1String("full")) return feed::Rights::Full;
    if (word == QLatin1String("pad")) return feed::Rights::Pad;
    if (word == QLatin1String("desk")) return feed::Rights::Desk;
    return feed::Rights::Watch;
}

void FeedPublisher::publishTo(int id, const QJsonObject& message)
{
    if (!m_Server) return;
    std::vector<uint8_t> bytes = controlBytes(message);
    {
        std::lock_guard<std::mutex> lock(m_Server->m_Mutex);
        auto q = m_Server->m_Queues.find(id);
        if (q == m_Server->m_Queues.end()) return;
        q->second.pushControl(std::move(bytes));
    }
    m_Server->scheduleFlush();
}

FeedPublisher::~FeedPublisher()
{
    stop();
}

bool FeedPublisher::start(QString* error)
{
    if (m_Thread) return true;
    m_Thread = new QThread();
    m_Thread->setObjectName(QStringLiteral("feed-publisher"));
    m_Server = new Server(this);
    m_Server->moveToThread(m_Thread);
    m_Thread->start(QThread::HighestPriority);
    bool ok = false;
    QString why;
    QMetaObject::invokeMethod(
        m_Server, [this, &ok, &why]() { ok = m_Server->listen(m_Name, &why); },
        Qt::BlockingQueuedConnection);
    if (!ok) {
        if (error) *error = why;
        qWarning() << "[FeedPublisher] cannot listen on" << m_Name << ":" << why;
        stop();
        return false;
    }
    qInfo() << "[FeedPublisher] feed listening on" << m_Name;
    return true;
}

void FeedPublisher::stop()
{
    if (!m_Thread) return;
    if (m_Server)
        QMetaObject::invokeMethod(
            m_Server, [this]() { m_Server->close(); }, Qt::BlockingQueuedConnection);
    m_Thread->quit();
    m_Thread->wait();
    delete m_Server;
    m_Server = nullptr;
    delete m_Thread;
    m_Thread = nullptr;
}

void FeedPublisher::publishFrame(const uint8_t* data, size_t size, bool keyframe,
                                 const Stamps& stamps)
{
    if (!m_Server || !data || size == 0) return;
    if (m_Subscribers.load(std::memory_order_acquire) == 0) return;
    feed::Header h;
    h.kind = feed::Kind::Frame;
    h.keyframe = keyframe;
    h.frameNumber = stamps.frameNumber;
    h.presentUs = stamps.presentUs;
    h.capturedUs = stamps.capturedUs;
    h.submittedUs = stamps.submittedUs;
    h.convertedUs = stamps.convertedUs;
    h.encodedUs = stamps.encodedUs;
    h.publishedUs = steadyNowUs();
    std::vector<uint8_t> bytes = feed::message(h, data, size);
    {
        std::lock_guard<std::mutex> lock(m_Server->m_Mutex);
        int64_t dropped = 0;
        size_t left = m_Server->m_Queues.size();
        for (auto& [id, q] : m_Server->m_Queues) {
            // The last one takes the bytes themselves; the others a copy.
            dropped += q.pushFrame(--left == 0 ? std::move(bytes) : bytes, keyframe);
        }
        if (dropped) m_Dropped.fetch_add(dropped, std::memory_order_relaxed);
    }
    m_Server->scheduleFlush();
}

void FeedPublisher::publishAudio(const uint8_t* data, size_t size, uint32_t samplesPerChannel,
                                 int64_t capturedUs)
{
    if (!m_Server || !data || size == 0 || size > feed::kMaxAudioPayload) return;
    if (!feed::isAudioFrameSamples(samplesPerChannel)) return;
    if (m_Subscribers.load(std::memory_order_acquire) == 0) return;
    feed::Header h;
    h.kind = feed::Kind::Audio;
    h.frameNumber = samplesPerChannel;
    h.capturedUs = capturedUs;
    h.publishedUs = steadyNowUs();
    std::vector<uint8_t> bytes = feed::message(h, data, size);
    {
        std::lock_guard<std::mutex> lock(m_Server->m_Mutex);
        size_t left = m_Server->m_Queues.size();
        for (auto& [id, q] : m_Server->m_Queues)
            q.pushAudio(--left == 0 ? std::move(bytes) : bytes);
    }
    m_Server->scheduleFlush();
}

void FeedPublisher::publishControl(const QJsonObject& message)
{
    if (!m_Server) return;
    const std::vector<uint8_t> bytes = controlBytes(message);
    {
        std::lock_guard<std::mutex> lock(m_Server->m_Mutex);
        for (auto& [id, q] : m_Server->m_Queues)
            q.pushControl(bytes);
    }
    m_Server->scheduleFlush();
}

void FeedPublisher::setInfo(const QJsonObject& info)
{
    if (!m_Server) return;
    const std::vector<uint8_t> bytes = controlBytes(info);
    {
        std::lock_guard<std::mutex> lock(m_Server->m_Mutex);
        m_Server->m_Info = info;
        for (auto& [id, q] : m_Server->m_Queues)
            q.pushControl(bytes);
    }
    m_Server->scheduleFlush();
}

void FeedPublisher::setCursorShape(const QJsonObject& shape)
{
    if (!m_Server) return;
    const std::vector<uint8_t> bytes = controlBytes(shape);
    {
        std::lock_guard<std::mutex> lock(m_Server->m_Mutex);
        m_Server->m_CursorShape = shape;
        for (auto& [id, q] : m_Server->m_Queues)
            q.pushControl(bytes);
    }
    m_Server->scheduleFlush();
}

void FeedPublisher::setCodec(const QString& codec)
{
    if (!m_Server) return;
    const QJsonObject news{{QStringLiteral("type"), QStringLiteral("codec")},
                           {QStringLiteral("codec"), codec}};
    const std::vector<uint8_t> bytes = controlBytes(news);
    {
        std::lock_guard<std::mutex> lock(m_Server->m_Mutex);
        m_Server->m_Codec = news;
        for (auto& [id, q] : m_Server->m_Queues)
            q.pushControl(bytes);
    }
    m_Server->scheduleFlush();
}

void FeedPublisher::setCursorPosition(const QJsonObject& position)
{
    if (!m_Server) return;
    const std::vector<uint8_t> bytes = controlBytes(position);
    {
        std::lock_guard<std::mutex> lock(m_Server->m_Mutex);
        m_Server->m_CursorPosition = position;
        for (auto& [id, q] : m_Server->m_Queues)
            q.pushPosition(bytes);
    }
    m_Server->scheduleFlush();
}
