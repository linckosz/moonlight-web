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

#include "InputWatchdog.h"

#include <QDebug>
#include <QMetaObject>
#include <QMutexLocker>
#include <QPair>
#include <QSet>
#include <QThread>
#include <QTimer>

InputWatchdog::InputWatchdog(Sink sink, QObject* parent)
    : QObject(parent)
    , m_Sink(std::move(sink))
{
    m_Clock.start();
    m_Now = [this]() { return m_Clock.elapsed(); };
    // Created here, on the owning thread, so it has the right affinity from
    // the start; the feeds only ever start and stop it through arm().
    m_Timer = new QTimer(this);
    m_Timer->setTimerType(Qt::CoarseTimer);
    connect(m_Timer, &QTimer::timeout, this, &InputWatchdog::tick);
}

// --- Feeds -------------------------------------------------------------------

bool InputWatchdog::noteKey(const HeldKey& key, bool down)
{
    bool repeat = false;
    {
        QMutexLocker lock(&m_Mutex);
        if (down) {
            repeat = m_HeldKeys.contains(key.keyCode);
            m_HeldKeys.insert(key.keyCode, key);
        } else {
            m_HeldKeys.remove(key.keyCode);
        }
        // Pressed or let go of for real: no heartbeat speaks for it any more.
        m_RepressKeys.remove(key.keyCode);
    }
    arm();
    return repeat;
}

bool InputWatchdog::noteChar(const QString& ch, const CharKeyHints& hints, bool down)
{
    if (ch.isEmpty()) return true;
    bool forward = true;
    {
        QMutexLocker lock(&m_Mutex);
        if (down) {
            m_ReleasedChars.remove(ch);
            m_HeldChars.insert(ch, hints);
        } else {
            forward = !m_ReleasedChars.remove(ch);
            m_HeldChars.remove(ch);
        }
    }
    arm();
    return forward;
}

void InputWatchdog::noteButton(int button, bool down, bool hold)
{
    const quint32 bit = (button >= 1 && button <= 32) ? (1u << (button - 1)) : 0u;
    {
        QMutexLocker lock(&m_Mutex);
        if (down) {
            m_HeldButtons |= bit;
            if (hold) m_HeldButtonsHold = true;
        } else {
            m_HeldButtons &= ~bit;
            if (m_HeldButtons == 0) m_HeldButtonsHold = false;
        }
        m_RepressButtons &= ~bit;
    }
    arm();
}

void InputWatchdog::notePad(short controller, short mask, bool atRest)
{
    {
        QMutexLocker lock(&m_Mutex);
        if (atRest)
            m_ActivePads.remove(controller);
        else
            m_ActivePads.insert(controller, mask);
    }
    arm();
}

void InputWatchdog::notePen(bool down)
{
    {
        QMutexLocker lock(&m_Mutex);
        m_PenDown = down;
    }
    arm();
}

void InputWatchdog::noteTouch(bool anyDown)
{
    {
        QMutexLocker lock(&m_Mutex);
        m_TouchDown = anyDown;
    }
    arm();
}

bool InputWatchdog::padAtRest(int buttonFlags, unsigned char leftTrigger,
                              unsigned char rightTrigger, short leftStickX, short leftStickY,
                              short rightStickX, short rightStickY)
{
    static constexpr short kStickAtRest = 4096;
    return buttonFlags == 0 && leftTrigger == 0 && rightTrigger == 0 &&
           qAbs(leftStickX) < kStickAtRest && qAbs(leftStickY) < kStickAtRest &&
           qAbs(rightStickX) < kStickAtRest && qAbs(rightStickY) < kStickAtRest;
}

qint64 InputWatchdog::noteClientAlive()
{
    QMutexLocker lock(&m_Mutex);
    const qint64 now = m_Now();
    // Only a silence the tick acted on: an idle client that simply had
    // nothing to say, with nothing held, is not a freeze.
    const qint64 silentMs =
        (m_ShortFired || m_LongFired) && m_LastAliveMs >= 0 ? now - m_LastAliveMs : 0;
    m_LastAliveMs = now;
    m_ShortFired = false;
    m_LongFired = false;
    return silentMs;
}

bool InputWatchdog::anythingHeld() const
{
    QMutexLocker lock(&m_Mutex);
    return anythingHeldLocked();
}

// --- Timer -------------------------------------------------------------------

void InputWatchdog::arm()
{
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(this, [this]() { arm(); }, Qt::QueuedConnection);
        return;
    }

    bool run;
    {
        QMutexLocker lock(&m_Mutex);
        run = m_HeartbeatSeen && anythingHeldLocked();
    }
    if (!run) {
        m_Timer->stop();
        return;
    }
    if (!m_Timer->isActive()) m_Timer->start(kTickMs);
}

void InputWatchdog::tick()
{
    qint64 silentMs;
    bool longFire = false;
    bool shortFire = false;
    {
        QMutexLocker lock(&m_Mutex);
        // The timer only runs past the handshake; a tick driven by hand (the
        // tests) is held to the same rule.
        if (!m_HeartbeatSeen || m_LastAliveMs < 0) return;
        silentMs = m_Now() - m_LastAliveMs;
        if (silentMs >= kStaleHoldMs && !m_LongFired) {
            m_LongFired = m_ShortFired = longFire = true;
        } else if (silentMs >= kStaleMs && !m_ShortFired) {
            m_ShortFired = shortFire = true;
        }
    }

    if (longFire) {
        qWarning() << "[InputWatchdog] Input link silent for" << silentMs
                   << "ms — releasing every held input";
        release(true);
    } else if (shortFire) {
        qInfo() << "[InputWatchdog] Input link silent for" << silentMs
                << "ms — releasing held inputs (hold-flagged ones and modifiers kept)";
        release(false, true);
    }
}

void InputWatchdog::setClock(std::function<qint64()> nowMs)
{
    QMutexLocker lock(&m_Mutex);
    m_Now = std::move(nowMs);
}

// --- Release and resync ------------------------------------------------------

bool InputWatchdog::isModifierVk(short vk)
{
    switch (vk) {
    case 0x10: // VK_SHIFT
    case 0x11: // VK_CONTROL
    case 0x12: // VK_MENU
    case 0xA0: // VK_LSHIFT
    case 0xA1: // VK_RSHIFT
    case 0xA2: // VK_LCONTROL
    case 0xA3: // VK_RCONTROL
    case 0xA4: // VK_LMENU
    case 0xA5: // VK_RMENU
    case 0x5B: // VK_LWIN
    case 0x5C: // VK_RWIN
        return true;
    default: return false;
    }
}

void InputWatchdog::release(bool includeHold, bool keepModifiers)
{
    QVector<HeldKey> keys;
    QVector<QPair<QString, CharKeyHints>> chars;
    quint32 buttons = 0;
    QHash<short, short> pads;
    bool pen = false;
    bool touch = false;
    {
        QMutexLocker lock(&m_Mutex);
        for (auto it = m_HeldKeys.begin(); it != m_HeldKeys.end();) {
            if (!includeHold && (it->hold || (keepModifiers && isModifierVk(it.key())))) {
                ++it;
                continue;
            }
            keys.append(it.value());
            it = m_HeldKeys.erase(it);
        }
        for (auto it = m_HeldChars.begin(); it != m_HeldChars.end();) {
            if (it->hold && !includeHold) {
                ++it;
                continue;
            }
            chars.append({it.key(), it.value()});
            m_ReleasedChars.insert(it.key());
            it = m_HeldChars.erase(it);
        }
        if (m_HeldButtons != 0 && (includeHold || !m_HeldButtonsHold)) {
            buttons = m_HeldButtons;
            m_HeldButtons = 0;
            m_HeldButtonsHold = false;
        }
        // Gamepads are gaming input by definition: only the long grace period
        // (link presumed dead) neutralizes them.
        if (includeHold) {
            pads = m_ActivePads;
            m_ActivePads.clear();
        }
        // A pen down too: a line cut in two by a hiccup is worse than one
        // held through it. Asked of the engine at every release of
        // everything, whatever notePen() last said: the engine knows whether
        // its host holds one, and a press noted a moment late must not escape.
        // Touch contacts likewise, whatever noteTouch() last said.
        if (includeHold) {
            pen = true;
            m_PenDown = false;
            touch = true;
            m_TouchDown = false;
        }
    }

    // Modifiers cleared on release, like the client's own focus-loss path: the
    // modifier keys are in this same set and are released alongside.
    if (m_Sink.releaseKey) {
        for (const HeldKey& k : keys)
            m_Sink.releaseKey(k);
    }
    if (m_Sink.releaseChar) {
        for (const auto& [ch, hints] : chars)
            m_Sink.releaseChar(ch, hints);
    }
    if (m_Sink.releaseButton) {
        for (int b = 1; b <= 32; ++b) {
            if (buttons & (1u << (b - 1))) m_Sink.releaseButton(b);
        }
    }
    if (m_Sink.neutralizePad) {
        for (auto it = pads.constBegin(); it != pads.constEnd(); ++it)
            m_Sink.neutralizePad(it.key(), it.value());
    }
    if (pen && m_Sink.liftPen) m_Sink.liftPen();
    if (touch && m_Sink.cancelTouch) m_Sink.cancelTouch();
    if (m_Sink.released) m_Sink.released(includeHold, keepModifiers);

    arm();
}

bool InputWatchdog::heartbeatFreshLocked(qint64 clientMs)
{
    if (clientMs < 0) return true; // an older client: no clock to judge by
    const qint64 offset = m_Now() - clientMs;
    // The quickest arrival is the reference. It creeps up a little at each
    // heartbeat, so a clock drifting the other way is followed, and starts
    // over with a new page, whose clock starts over too.
    if (m_LastClientMs < 0 || clientMs < m_LastClientMs)
        m_BestOffsetMs = offset;
    else
        m_BestOffsetMs = qMin(m_BestOffsetMs + kOffsetCreepMs, offset);
    m_LastClientMs = clientMs;
    return offset - m_BestOffsetMs <= kQueuedHeartbeatMs;
}

InputWatchdog::SyncDiff InputWatchdog::sync(const QVector<HeldKey>& keys, quint32 buttonMask,
                                            bool buttonsHold, qint64 clientMs)
{
    SyncDiff diff;
    {
        QMutexLocker lock(&m_Mutex);
        m_HeartbeatSeen = true;
        const bool fresh = heartbeatFreshLocked(clientMs);

        QSet<short> clientKeys;
        clientKeys.reserve(keys.size());
        QSet<short> repress;
        for (const HeldKey& k : keys) {
            clientKeys.insert(k.keyCode);
            auto it = m_HeldKeys.find(k.keyCode);
            if (it != m_HeldKeys.end()) {
                it->hold = k.hold; // mouse mode may have flipped mid-hold
            } else if (fresh && m_RepressKeys.contains(k.keyCode)) {
                m_HeldKeys.insert(k.keyCode, k);
                diff.press.append(k);
            } else if (fresh) {
                repress.insert(k.keyCode); // the next fresh heartbeat decides
            }
        }
        // A queued heartbeat breaks the run: only two fresh ones in a row,
        // with nothing let go of between them, press again.
        m_RepressKeys = repress;
        for (auto it = m_HeldKeys.begin(); it != m_HeldKeys.end();) {
            if (clientKeys.contains(it.key())) {
                ++it;
                continue;
            }
            diff.release.append(it.value());
            it = m_HeldKeys.erase(it);
        }

        // A mouse button the same way: pressed again on a queued heartbeat's
        // word, it is a click the viewer never made.
        quint32 pressed = 0;
        quint32 repressButtons = 0;
        for (int b = 1; b <= 32; ++b) {
            const quint32 bit = 1u << (b - 1);
            if ((buttonMask & bit) && !(m_HeldButtons & bit)) {
                if (fresh && (m_RepressButtons & bit)) {
                    diff.buttonsDown.append(b);
                    pressed |= bit;
                } else if (fresh) {
                    repressButtons |= bit;
                }
            } else if (!(buttonMask & bit) && (m_HeldButtons & bit)) {
                diff.buttonsUp.append(b);
            }
        }
        m_HeldButtons = (m_HeldButtons & buttonMask) | pressed;
        m_RepressButtons = repressButtons;
        m_HeldButtonsHold = m_HeldButtons != 0 && buttonsHold;
    }

    arm();
    return diff;
}
