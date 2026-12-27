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
#include "server/StreamPins.h"

#include "server/MultiSessionPin.h"

#include <QRandomGenerator>

#include <chrono>
#include <utility>

StreamPins::StreamPins(MultiSessionPin& ladder)
    : m_Ladder(ladder)
    , m_Clock([]() {
        return static_cast<qint64>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now().time_since_epoch())
                                       .count());
    })
    , m_Draw(&StreamPins::draw)
{}

void StreamPins::setClockForTesting(std::function<qint64()> nowMs)
{
    m_Clock = std::move(nowMs);
}

void StreamPins::setDrawForTesting(std::function<QString()> draw)
{
    m_Draw = std::move(draw);
}

bool StreamPins::wellFormed(const QString& pin)
{
    if (pin.size() != kDigits) return false;
    for (const QChar& c : pin)
        if (c < QLatin1Char('0') || c > QLatin1Char('9')) return false;
    return true;
}

QString StreamPins::draw()
{
    // bounded() draws without bias; the zeros on the left are digits too.
    return QStringLiteral("%1").arg(QRandomGenerator::system()->bounded(1000000), kDigits, 10,
                                    QLatin1Char('0'));
}

StreamPins::Stream* StreamPins::byNumber(Number number)
{
    return const_cast<Stream*>(std::as_const(*this).byNumber(number));
}

const StreamPins::Stream* StreamPins::byNumber(Number number) const
{
    if (number == 0) return nullptr;
    for (auto it = m_Streams.constBegin(); it != m_Streams.constEnd(); ++it)
        if (it->number == number) return &it.value();
    return nullptr;
}

StreamPins::Number StreamPins::born(const QString& key)
{
    const auto it = m_Streams.find(key);
    if (it != m_Streams.end()) {
        it->lastLiveMs = m_Clock();
        return it->number;
    }
    Stream s;
    do {
        s.number = QRandomGenerator::system()->generate64();
    } while (s.number == 0 || byNumber(s.number));
    s.pin = m_Draw();
    s.generation = 1;
    s.lastLiveMs = m_Clock();
    m_Streams.insert(key, s);
    return s.number;
}

void StreamPins::end(const QString& key)
{
    m_Streams.remove(key);
}

QList<StreamPins::Number> StreamPins::sweep(const QSet<QString>& live)
{
    const qint64 now = m_Clock();
    QList<Number> ended;
    for (auto it = m_Streams.begin(); it != m_Streams.end();) {
        if (live.contains(it.key())) {
            it->lastLiveMs = now;
        } else if (now - it->lastLiveMs > kGraceMs) {
            ended.append(it->number);
            it = m_Streams.erase(it);
            continue;
        }
        ++it;
    }
    return ended;
}

std::optional<StreamPins::Number> StreamPins::find(const QString& key) const
{
    const auto it = m_Streams.constFind(key);
    if (it == m_Streams.constEnd()) return std::nullopt;
    return it->number;
}

QString StreamPins::pin(Number number) const
{
    const Stream* s = byNumber(number);
    return s ? s->pin : QString();
}

quint64 StreamPins::generation(Number number) const
{
    const Stream* s = byNumber(number);
    return s ? s->generation : 0;
}

void StreamPins::redraw(Stream& stream)
{
    QString next;
    do {
        next = m_Draw();
    } while (next == stream.pin);
    stream.previous = std::exchange(stream.pin, next);
    stream.changedMs = m_Clock();
    stream.generation++;
    stream.wrongTries = 0;
}

bool StreamPins::redraw(Number number)
{
    Stream* s = byNumber(number);
    if (!s) return false;
    redraw(*s);
    return true;
}

void StreamPins::redrawAll()
{
    for (Stream& s : m_Streams) redraw(s);
}

StreamPins::Outcome StreamPins::enter(Number number, const Ask& ask,
                                      const std::function<bool()>& seat)
{
    Outcome out;
    Stream* s = byNumber(number);
    if (!s) {
        out.result = Result::NoStream;
        return out;
    }

    if (ask.asked) {
        out.lockoutSeconds = m_Ladder.ladderHeldFor(ask.sessionKey, ask.addressKey);
        if (out.lockoutSeconds > 0) {
            out.result = Result::RateLimited;
            return out;
        }
        // Six ASCII digits typed, or a wrong try: nothing else is compared.
        const bool shaped = wellFormed(ask.typed);
        if (!shaped || !MultiSessionPin::samePin(ask.typed, s->pin)) {
            if (shaped && m_Clock() - s->changedMs <= kChangedMs &&
                MultiSessionPin::samePin(ask.typed, s->previous)) {
                out.result = Result::Changed;
                return out;
            }
            const MultiSessionPin::Outcome counted =
                m_Ladder.countOnLadder(ask.sessionKey, ask.addressKey);
            out.result = Result::Wrong;
            out.remainingAttempts = counted.remainingAttempts;
            out.lockoutSeconds = counted.lockoutSeconds;
            if (++s->wrongTries >= kTriesPerPin) {
                redraw(*s);
                out.redrawn = true;
            }
            return out;
        }
    }

    if (!seat()) {
        out.result = Result::NoSeat;
        return out;
    }
    out.result = Result::Entered;
    // Looked up again: the seat was given by the caller's code.
    redraw(number);
    return out;
}
