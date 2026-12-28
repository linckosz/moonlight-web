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

#include "streaming/StreamEnds.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>

class MultiSessionPin;

/**
 * The PIN of each stream (issue #68), while multi_session_pin_mode is "stream":
 * six digits drawn when the stream is up, typed by a device to join it, and
 * drawn again once that device is in.
 *
 * A stream is known by its key (MultiSessionGate::HeldStreams::keyOf: the host
 * and the screen it captures) and, from its birth to its end, by a number of
 * its own. A request works its stream out once (find) and uses the number from
 * there on: what was asked of one stream never reaches the next one on the
 * same screen.
 *
 * A stream keeps its number and its PIN through a change of quality, a restart
 * by its page and a link that dropped, for as long as sweep sees it alive, and
 * kGraceMs after.
 *
 * The tries are held to MultiSessionPin's ladder, by session and by address,
 * one count for every stream. A PIN tried wrong kTriesPerPin times, by whoever,
 * is drawn again; nobody else is kept waiting by it.
 *
 * In memory only, never written, never logged. Not thread-safe: the server's
 * main thread owns it. Pure, with clocks and a draw it can be handed: covered
 * by tests/test_stream_pins.cpp.
 */
class StreamPins
{
public:
    static constexpr int kDigits = 6;
    /// The wrong tries one PIN takes; the last of them has it drawn again.
    static constexpr int kTriesPerPin = 10;
    /// How long the PIN before the current one is told from a wrong one.
    static constexpr qint64 kChangedMs = 60 * 1000;
    /// How long a stream with nobody on it is kept: a dropped link's grace.
    static constexpr qint64 kGraceMs = StreamEnds::kDropGraceMs;

    /// A stream's own number, never 0.
    using Number = quint64;

    enum class Result
    {
        Entered,     ///< the seat is given, and the PIN drawn again
        Wrong,       ///< not the PIN
        Changed,     ///< the PIN before this one, a moment ago: not counted
        RateLimited, ///< the session or the address is held back; not tried
        NoStream,    ///< that stream is over
        NoSeat,      ///< nothing wrong with the PIN, but no seat was given
    };

    struct Outcome
    {
        Result result = Result::Wrong; // fail closed
        /// Wrong: the tries left before the next lockout.
        int remainingAttempts = 0;
        /// Seconds until the caller may try again, 0 when it may.
        int lockoutSeconds = 0;
        /// This wrong try had the PIN drawn again.
        bool redrawn = false;
    };

    struct Ask
    {
        QString typed;
        /// What the tries count under (StartPin::bucketKey, and
        /// AuthManager::rateLimitKey of the address).
        QString sessionKey;
        QString addressKey;
        /// Whether the caller types the PIN at all. The ladder, too, is only
        /// for who types.
        bool asked = true;
    };

    explicit StreamPins(MultiSessionPin& ladder);

    /// The stream of @p key is up: its number, drawn with its PIN the first
    /// time and the same ones while it lives.
    Number born(const QString& key);
    /// The stream of @p key is over, now.
    void end(const QString& key);
    /// The streams of @p live are seen alive; one unseen for more than
    /// kGraceMs is over. The numbers of those that ended.
    QList<Number> sweep(const QSet<QString>& live);

    /// The number of @p key's stream, nullopt when there is none.
    std::optional<Number> find(const QString& key) const;
    /// The PIN of a stream, empty when it is over.
    QString pin(Number number) const;
    /// How many times the PIN of a stream was drawn, 0 when it is over. Not a
    /// secret: a page compares it to know that its PIN is out of date.
    quint64 generation(Number number) const;

    /// Draws the PIN of a stream again, never the same one twice in a row.
    /// False when the stream is over.
    bool redraw(Number number);
    /// The same for every stream: the PIN is asked again after it was not.
    void redrawAll();

    /// A device comes in: the PIN is checked, @p seat gives the seat (false:
    /// none left), and the PIN is drawn again, all in one pass. Two devices
    /// with the same PIN: one enters. @p seat never runs the event loop, and
    /// is called only when the PIN is right or not asked.
    Outcome enter(Number number, const Ask& ask, const std::function<bool()>& seat);

    /// The steady clock its streams go by (ms), for what is kept with them.
    qint64 nowMs() const { return m_Clock(); }

    int size() const { return static_cast<int>(m_Streams.size()); }

    /// Six ASCII digits, nothing else.
    static bool wellFormed(const QString& pin);
    /// Six digits from the system's random source, zeros kept.
    static QString draw();

    /// For tests: a steady clock (ms), and the draw.
    void setClockForTesting(std::function<qint64()> nowMs);
    void setDrawForTesting(std::function<QString()> draw);

private:
    struct Stream
    {
        Number number = 0;
        QString pin;
        QString previous;
        qint64 changedMs = 0;
        qint64 lastLiveMs = 0;
        quint64 generation = 0;
        int wrongTries = 0;
    };

    Stream* byNumber(Number number);
    const Stream* byNumber(Number number) const;
    void redraw(Stream& stream);

    MultiSessionPin& m_Ladder;
    QHash<QString, Stream> m_Streams;
    std::function<qint64()> m_Clock;
    std::function<QString()> m_Draw;
};
