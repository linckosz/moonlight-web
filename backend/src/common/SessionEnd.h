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

#include <QString>

#include <functional>

/**
 * Signing out of Windows, a restart or a shutdown end the server as its quit
 * route does (Windows; the Unix side is common/QuitSignals.h).
 *
 * Windows tells each top-level window of the process that the session ends
 * (WM_QUERYENDSESSION, then WM_ENDSESSION), and may end the process at any
 * moment once they have answered. What runs after the event loop is then
 * never reached. install() makes one hidden window of this unit's own, whose
 * procedure calls @p onEnd INSIDE WM_ENDSESSION, before it answers: there
 * the server takes what it holds off the router, within a budget shorter than
 * the system's wait, then asks its loop to end.
 *
 * The window is top-level and never shown; it is not message-only, which
 * would not be told. WM_QUERYENDSESSION is always answered "yes": the end of
 * the session is never blocked nor cancelled from here, and nothing is done
 * that would need undoing if another program cancels it. Of the message,
 * only wParam and three flags of lParam are read.
 *
 * Who can send it the message: a process of the same user, on the same
 * desktop, at the same integrity or above. It can already end the server.
 */
namespace mw::sessionend {

enum class Kind
{
    /// The user signs out (ENDSESSION_LOGOFF).
    SignOut,
    /// The PC restarts or shuts down (no flag).
    Shutdown,
    /// Only this application is asked to close: the Restart Manager of an
    /// installer or of Windows Update (ENDSESSION_CLOSEAPP). Windows does not
    /// end the process itself then: it must go.
    AppClose,
};

/// What WM_ENDSESSION's lParam says: three flags, nothing else.
struct End
{
    Kind kind = Kind::Shutdown;
    /// ENDSESSION_CRITICAL: Windows will not wait for anyone.
    bool forced = false;
    /// Told by the edition's worker service (endFromService()), not by a
    /// WM_ENDSESSION.
    bool byService = false;
};
End endOf(quintptr lParam);

/// "sign-out", "shutdown", "app close".
QString nameOf(Kind kind);

/// The budget of the release inside WM_ENDSESSION, and after the event loop
/// when the session may be ending (mayEnd()): under the system's usual wait,
/// so that Windows never shows this application as one keeping the PC from
/// shutting down. No reason is ever given to that screen.
inline constexpr int kReleaseBudgetMs = 2500;

/// Once, on the server's path, on the thread of the event loop, with the
/// application object made and before its loop runs. False with @p why when
/// the window could not be made: WM_ENDSESSION is then not seen, but @p onEnd
/// is kept all the same, and endFromService() still reaches it.
/// @p onEnd runs at most once per process, on that thread.
bool install(std::function<void(End)> onEnd, QString* why = nullptr);

/// From here on WM_ENDSESSION calls nothing (the loop is over: what @p onEnd
/// would use may be gone). The messages are still answered.
void stopWatching();

/// Windows said the session may end (WM_QUERYENDSESSION), and has not said
/// since that it was cancelled (WM_ENDSESSION with FALSE).
bool mayEnd();

/// The edition's worker service says that the PC is shutting down
/// (common/ServiceEnding.h): for a server that no WM_ENDSESSION reaches, a
/// server in session 0. On the thread of the event loop. It goes through the
/// same once-per-process guard as WM_ENDSESSION, whichever comes first: @p onEnd
/// runs once, with a Shutdown that is byService. True when it ran it. From then
/// on mayEnd() is true, so the release after the loop keeps the short budget.
bool endFromService();

/// The window's class: a test looks for its child's window by this class
/// AND by the child's process id, never by the class alone.
const wchar_t* windowClass();

/// The window (tests): null before install().
void* window();

/// Tests only: the window destroyed and every state back to before install().
void resetForTests();

} // namespace mw::sessionend

#endif
