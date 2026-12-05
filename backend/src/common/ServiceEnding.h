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

#include <QtGlobal>

#ifdef Q_OS_WIN

#include "common/EndingEvent.h"

#include <QElapsedTimer>
#include <QTimer>

#include <functional>
#include <memory>
#include <string>

class QWinEventNotifier;

/**
 * The server's side of the end of a restart told by the worker service
 * (common/EndingEvent.h): it waits on the service's event, and when the event
 * is set, the server quits as at the end of its Windows session
 * (mw::sessionend::endFromService()).
 *
 * It only opens the event to wait on it and to read its security, and uses it
 * only when judge() trusts it. The service may start after the server (a boot
 * task): the event is looked for again every 10 s for the first minute, then
 * every minute. A server in session 0 that has found no trusted event after a
 * minute is told so once (Note::Missing): there, nothing else tells it of a
 * restart.
 */
namespace mw::serviceending {

/// After this long without a trusted event, a server in session 0 is told.
inline constexpr qint64 kWarnAfterMs = 60000;

/// When to look for the event again, @p sinceStartMs after the watch started.
int nextTryMs(qint64 sinceStartMs);

/// Whether to tell now that no trusted event was found: in session 0 only,
/// once, kWarnAfterMs after the start.
bool warnNow(bool sessionZero, qint64 sinceStartMs, bool warned);

/// This process runs in session 0.
bool runsInSessionZero();

class Watch
{
public:
    enum class Note
    {
        /// The event is trusted and waited on.
        Watched,
        /// The same, after Missing was told.
        WatchedLate,
        /// An event of that name is there but not trusted (the Trust says why):
        /// it is not looked for again in this run.
        Refused,
        /// Session 0, a minute, no trusted event yet.
        Missing,
    };

    struct Options
    {
        /// Empty: mw::endingevent::name().
        std::wstring name;
        bool sessionZero = false;
        /// Empty: mw::endingevent::judge(securityOf()). Tests only.
        std::function<mw::endingevent::Trust(void*)> judge;
    };

    /// @p onEnding runs at most once, on the thread of the loop that runs the
    /// watch, when the trusted event is set. @p note says what the watch found.
    Watch(Options options, std::function<void()> onEnding,
          std::function<void(Note, mw::endingevent::Trust)> note);
    ~Watch();
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;

    /// On the thread of the event loop: the first look, now.
    void start();
    /// A trusted event is waited on.
    bool watching() const;

private:
    void look();

    Options m_Options;
    std::function<void()> m_OnEnding;
    std::function<void(Note, mw::endingevent::Trust)> m_Note;
    QElapsedTimer m_Since;
    QTimer m_Timer;
    void* m_Event = nullptr;
    std::unique_ptr<QWinEventNotifier> m_Notifier;
    bool m_Done = false;
    bool m_Warned = false;
    bool m_Fired = false;
};

} // namespace mw::serviceending

#endif
