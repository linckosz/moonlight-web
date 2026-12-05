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

#include "common/ServiceEnding.h"

#ifdef Q_OS_WIN

#include <QWinEventNotifier>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace mw::serviceending {

int nextTryMs(qint64 sinceStartMs)
{
    return sinceStartMs < kWarnAfterMs ? 10000 : 60000;
}

bool warnNow(bool sessionZero, qint64 sinceStartMs, bool warned)
{
    return sessionZero && !warned && sinceStartMs >= kWarnAfterMs;
}

bool runsInSessionZero()
{
    DWORD session = 0;
    return ::ProcessIdToSessionId(::GetCurrentProcessId(), &session) != FALSE && session == 0;
}

Watch::Watch(Options options, std::function<void()> onEnding,
             std::function<void(Note, mw::endingevent::Trust)> note)
    : m_Options(std::move(options))
    , m_OnEnding(std::move(onEnding))
    , m_Note(std::move(note))
{
    if (m_Options.name.empty()) m_Options.name = mw::endingevent::name();
    m_Timer.setSingleShot(true);
    QObject::connect(&m_Timer, &QTimer::timeout, &m_Timer, [this]() { look(); });
}

Watch::~Watch()
{
    m_Timer.stop();
    m_Notifier.reset();
    if (m_Event) ::CloseHandle(static_cast<HANDLE>(m_Event));
}

void Watch::start()
{
    m_Since.start();
    look();
}

bool Watch::watching() const
{
    return m_Notifier != nullptr;
}

void Watch::look()
{
    using mw::endingevent::Trust;
    if (m_Done) return;
    // To wait on it and to read who owns it: nothing that could set it.
    HANDLE event = ::OpenEventW(SYNCHRONIZE | READ_CONTROL, FALSE, m_Options.name.c_str());
    if (event) {
        const Trust trust = m_Options.judge
                                ? m_Options.judge(event)
                                : mw::endingevent::judge(mw::endingevent::securityOf(event));
        m_Done = true;
        if (trust != Trust::Trusted) {
            ::CloseHandle(event);
            if (m_Note) m_Note(Note::Refused, trust);
            return;
        }
        m_Event = event;
        m_Notifier = std::make_unique<QWinEventNotifier>(event);
        QObject::connect(m_Notifier.get(), &QWinEventNotifier::activated, m_Notifier.get(),
                         [this]() {
                             m_Notifier->setEnabled(false);
                             if (m_Fired) return;
                             m_Fired = true;
                             if (m_OnEnding) m_OnEnding();
                         });
        if (m_Note) m_Note(m_Warned ? Note::WatchedLate : Note::Watched, Trust::Trusted);
        return;
    }
    const qint64 since = m_Since.elapsed();
    if (warnNow(m_Options.sessionZero, since, m_Warned)) {
        m_Warned = true;
        if (m_Note) m_Note(Note::Missing, Trust::Unreadable);
    }
    m_Timer.start(nextTryMs(since));
}

} // namespace mw::serviceending

#endif
