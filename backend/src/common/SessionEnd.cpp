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

#include "common/SessionEnd.h"

#ifdef Q_OS_WIN

#include <QCoreApplication>
#include <QThread>

#include <atomic>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

constexpr wchar_t kClass[] = L"MoonlightWebSessionEnd";

HWND g_Window = nullptr;
std::function<void(mw::sessionend::End)> g_OnEnd;
/// Once per process: the first WM_ENDSESSION with TRUE takes it.
std::atomic<bool> g_Ended{false};
std::atomic<bool> g_Watching{false};
std::atomic<bool> g_MayEnd{false};

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_QUERYENDSESSION: g_MayEnd.store(true); return TRUE;
    case WM_ENDSESSION:
        if (wParam == FALSE) {
            // Cancelled by someone: nothing was done that needs undoing.
            g_MayEnd.store(false);
            return 0;
        }
        g_MayEnd.store(true);
        if (g_Ended.exchange(true)) return 0;
        if (g_Watching.load() && g_OnEnd)
            g_OnEnd(mw::sessionend::endOf(static_cast<quintptr>(lParam)));
        return 0;
    case WM_NCDESTROY:
        // Destroyed by someone else (a WM_CLOSE sent to every window of the
        // process, as a service wrapper does to stop it): forgotten here.
        if (hwnd == g_Window) g_Window = nullptr;
        break;
    default: break;
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

namespace mw::sessionend {

End endOf(quintptr lParam)
{
    End end;
    if (lParam & ENDSESSION_CLOSEAPP)
        end.kind = Kind::AppClose;
    else if (lParam & ENDSESSION_LOGOFF)
        end.kind = Kind::SignOut;
    else
        end.kind = Kind::Shutdown;
    end.forced = (lParam & ENDSESSION_CRITICAL) != 0;
    return end;
}

QString nameOf(Kind kind)
{
    switch (kind) {
    case Kind::SignOut: return QStringLiteral("sign-out");
    case Kind::Shutdown: return QStringLiteral("shutdown");
    case Kind::AppClose: return QStringLiteral("app close");
    }
    return QString();
}

bool install(std::function<void(End)> onEnd, QString* why)
{
    auto fail = [why](const QString& text) {
        if (why) *why = text;
        return false;
    };
    if (g_Window) return fail(QStringLiteral("already installed"));
    // The quit path first, and kept whatever happens to the window below: the
    // worker service's word (endFromService()) reaches it without the window.
    g_OnEnd = std::move(onEnd);
    g_Watching.store(true);
    QCoreApplication* app = QCoreApplication::instance();
    if (!app || QThread::currentThread() != app->thread())
        return fail(QStringLiteral("not on the thread of the event loop"));

    const HINSTANCE module = ::GetModuleHandleW(nullptr);
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = windowProc;
    windowClass.hInstance = module;
    windowClass.lpszClassName = kClass;
    if (!::RegisterClassExW(&windowClass) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return fail(QStringLiteral("window class refused (%1)").arg(::GetLastError()));

    // Top-level (no parent), never shown, no taskbar button. Not HWND_MESSAGE:
    // a message-only window is not told that the session ends.
    HWND window = ::CreateWindowExW(WS_EX_TOOLWINDOW, kClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                                    nullptr, module, nullptr);
    if (!window) return fail(QStringLiteral("window refused (%1)").arg(::GetLastError()));

    g_Window = window;
    return true;
}

void stopWatching()
{
    g_Watching.store(false);
}

bool mayEnd()
{
    return g_MayEnd.load();
}

bool endFromService()
{
    g_MayEnd.store(true);
    if (g_Ended.exchange(true)) return false;
    if (!g_Watching.load() || !g_OnEnd) return false;
    End end;
    end.kind = Kind::Shutdown;
    end.byService = true;
    g_OnEnd(end);
    return true;
}

const wchar_t* windowClass()
{
    return kClass;
}

void* window()
{
    return g_Window;
}

void resetForTests()
{
    if (g_Window) ::DestroyWindow(g_Window);
    g_Window = nullptr;
    g_OnEnd = nullptr;
    g_Ended.store(false);
    g_Watching.store(false);
    g_MayEnd.store(false);
}

} // namespace mw::sessionend

#endif
