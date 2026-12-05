/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * Signing out of Windows, a restart or a shutdown end the server as its quit
 * route does (common/SessionEnd.h): one hidden top-level window, not
 * message-only; WM_QUERYENDSESSION is answered "yes" and calls nothing;
 * WM_ENDSESSION with TRUE calls once, and is answered only once the release
 * is over or its budget spent; with FALSE it calls nothing. In a second
 * process of this runner, the window is told by the test itself: only the
 * window of that child's own process id AND of this unit's class, never a
 * window found by its class alone, never a broadcast. Windows only.
 */
#include "test_framework.h"

#include <QtGlobal>

#ifdef Q_OS_WIN

#include "common/QuitSignals.h"
#include "common/SessionEnd.h"
#include "network/BoundedRun.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QObject>
#include <QProcess>
#include <QThread>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <thread>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

HWND ownWindow()
{
    return static_cast<HWND>(mw::sessionend::window());
}

struct Look
{
    DWORD pid = 0;
    HWND found = nullptr;
    int count = 0;
};

BOOL CALLBACK lookAt(HWND window, LPARAM param)
{
    auto* look = reinterpret_cast<Look*>(param);
    DWORD owner = 0;
    ::GetWindowThreadProcessId(window, &owner);
    if (owner != look->pid) return TRUE;
    wchar_t name[64] = {};
    if (::GetClassNameW(window, name, 64) == 0) return TRUE;
    if (std::wcscmp(name, mw::sessionend::windowClass()) != 0) return TRUE;
    look->found = window;
    ++look->count;
    return TRUE;
}

/// The window of this unit's class owned by @p pid: the child's, and only
/// when it has exactly one.
HWND windowOf(qint64 pid)
{
    Look look;
    look.pid = static_cast<DWORD>(pid);
    ::EnumWindows(lookAt, reinterpret_cast<LPARAM>(&look));
    return look.count == 1 ? look.found : nullptr;
}

/// Told to that window only, as Windows tells it; waits for its answer.
bool tell(HWND window, UINT message, WPARAM wParam, LPARAM lParam, DWORD_PTR* result)
{
    return ::SendMessageTimeoutW(window, message, wParam, lParam, SMTO_NORMAL, 15000, result) != 0;
}

/// A second process of this runner: `--session-end-child <mode>`.
struct Child
{
    QProcess process;
    QByteArray said;

    bool start(const char* mode)
    {
        process.setProcessChannelMode(QProcess::SeparateChannels);
        process.start(QCoreApplication::applicationFilePath(),
                      {QStringLiteral("--session-end-child"), QString::fromLatin1(mode)});
        return process.waitForStarted(5000) && waitFor("ready", 10000);
    }

    bool waitFor(const char* word, int ms)
    {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms) {
            said += process.readAllStandardOutput();
            if (said.contains(word)) return true;
            if (process.state() == QProcess::NotRunning) {
                said += process.readAllStandardOutput();
                return said.contains(word);
            }
            process.waitForReadyRead(100);
        }
        return false;
    }

    bool endedWith(int code, int ms)
    {
        if (!process.waitForFinished(ms)) return false;
        said += process.readAllStandardOutput();
        return process.exitStatus() == QProcess::NormalExit && process.exitCode() == code;
    }

    ~Child()
    {
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished(5000);
        }
    }
};

} // namespace

/// The second process: the window installed as the server installs it, with
/// a release that runs on a thread of its own through runWithin(), as the
/// router's does, and posts nothing to the main thread.
///   quick  the release takes 1 s (within the budget)
///   slow   the release takes 6 s (past the budget)
int run_session_end_child(int argc, char** argv)
{
    if (argc < 3) return 2;
    const QByteArray mode(argv[2]);
    const int releaseMs = mode == "slow" ? 6000 : 1000;
    QCoreApplication app(argc, argv);
    QThread thread;
    QObject releaser;
    releaser.moveToThread(&thread);
    thread.start();
    QString why;
    const bool installed = mw::sessionend::install(
        [&releaser, releaseMs](mw::sessionend::End end) {
            std::printf("ended %s forced=%d\n", qPrintable(mw::sessionend::nameOf(end.kind)),
                        end.forced ? 1 : 0);
            std::fflush(stdout);
            mw::beginQuit();
            const bool inTime = mw::runWithin(
                &releaser,
                [releaseMs]() {
                    QThread::msleep(static_cast<unsigned long>(releaseMs));
                    std::printf("released\n");
                    std::fflush(stdout);
                },
                mw::sessionend::kReleaseBudgetMs);
            std::printf("after-release inTime=%d quitting=%d\n", inTime ? 1 : 0,
                        mw::quitting() ? 1 : 0);
            std::fflush(stdout);
            QCoreApplication::exit(0);
        },
        &why);
    if (!installed) {
        std::printf("install-failed %s\n", qPrintable(why));
        std::fflush(stdout);
        return 3;
    }
    std::printf("ready\n");
    std::fflush(stdout);
    const int code = app.exec();
    mw::sessionend::stopWatching();
    std::printf("after-exec\n");
    std::fflush(stdout);
    thread.quit();
    thread.wait();
    return code;
}

void run_session_end_tests()
{
    using mw::sessionend::Kind;

    SECTION("session end: what WM_ENDSESSION's lParam says");
    {
        CHECK(mw::sessionend::endOf(0).kind == Kind::Shutdown);
        CHECK(!mw::sessionend::endOf(0).forced);
        CHECK(mw::sessionend::endOf(ENDSESSION_LOGOFF).kind == Kind::SignOut);
        CHECK(mw::sessionend::endOf(ENDSESSION_CLOSEAPP).kind == Kind::AppClose);
        CHECK(mw::sessionend::endOf(ENDSESSION_CLOSEAPP | ENDSESSION_LOGOFF).kind ==
              Kind::AppClose);
        CHECK(mw::sessionend::endOf(ENDSESSION_CRITICAL).kind == Kind::Shutdown);
        CHECK(mw::sessionend::endOf(ENDSESSION_CRITICAL).forced);
        CHECK(mw::sessionend::endOf(ENDSESSION_CRITICAL | ENDSESSION_LOGOFF).forced);
        // Any other bit says nothing.
        CHECK(mw::sessionend::endOf(0x2).kind == Kind::Shutdown);
        CHECK(!mw::sessionend::endOf(0x2).forced);
        CHECK(mw::sessionend::nameOf(Kind::SignOut) == QStringLiteral("sign-out"));
        CHECK(mw::sessionend::nameOf(Kind::Shutdown) == QStringLiteral("shutdown"));
        CHECK(mw::sessionend::nameOf(Kind::AppClose) == QStringLiteral("app close"));
    }

    SECTION("session end: one hidden top-level window of this process, not message-only");
    {
        mw::sessionend::resetForTests();
        CHECK(mw::sessionend::window() == nullptr);
        QString why;
        CHECK(mw::sessionend::install([](mw::sessionend::End) {}, &why));
        const HWND window = ownWindow();
        CHECK(window != nullptr);
        CHECK(::GetAncestor(window, GA_PARENT) == ::GetDesktopWindow());
        CHECK(!::IsWindowVisible(window));
        CHECK((::GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0);
        DWORD owner = 0;
        CHECK(::GetWindowThreadProcessId(window, &owner) == ::GetCurrentThreadId());
        CHECK(owner == ::GetCurrentProcessId());
        CHECK(windowOf(::GetCurrentProcessId()) == window);
        // Once only.
        CHECK(!mw::sessionend::install([](mw::sessionend::End) {}, &why));
        mw::sessionend::resetForTests();
        CHECK(windowOf(::GetCurrentProcessId()) == nullptr);
        // Only on the thread of the event loop.
        bool elsewhere = true;
        std::thread other([&elsewhere]() {
            QString otherWhy;
            elsewhere = mw::sessionend::install([](mw::sessionend::End) {}, &otherWhy);
        });
        other.join();
        CHECK(!elsewhere);
        CHECK(mw::sessionend::window() == nullptr);
        mw::sessionend::resetForTests();
    }

    SECTION("session end: no window made, the service's word still quits, once");
    {
        mw::sessionend::resetForTests();
        int calls = 0;
        mw::sessionend::End seen;
        // Made elsewhere than on the thread of the loop: no window.
        bool made = true;
        std::thread other([&made, &calls, &seen]() {
            made = mw::sessionend::install([&calls, &seen](mw::sessionend::End end) {
                ++calls;
                seen = end;
            });
        });
        other.join();
        CHECK(!made);
        CHECK(mw::sessionend::window() == nullptr);
        CHECK(mw::sessionend::endFromService());
        CHECK(calls == 1);
        CHECK(seen.byService);
        CHECK(!mw::sessionend::endFromService());
        CHECK(calls == 1);
        mw::sessionend::resetForTests();
    }

    SECTION("session end: asked, cancelled, then ended: one call, only at the end");
    {
        mw::sessionend::resetForTests();
        int calls = 0;
        mw::sessionend::End seen;
        CHECK(mw::sessionend::install([&calls, &seen](mw::sessionend::End end) {
            ++calls;
            seen = end;
        }));
        const HWND window = ownWindow();
        CHECK(!mw::sessionend::mayEnd());
        CHECK(::SendMessageW(window, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF) == TRUE);
        CHECK(calls == 0);
        CHECK(mw::sessionend::mayEnd());
        CHECK(::SendMessageW(window, WM_ENDSESSION, FALSE, ENDSESSION_LOGOFF) == 0);
        CHECK(calls == 0);
        CHECK(!mw::sessionend::mayEnd());
        CHECK(::SendMessageW(window, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF) == TRUE);
        CHECK(::SendMessageW(window, WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF) == 0);
        CHECK(calls == 1);
        CHECK(seen.kind == Kind::SignOut);
        CHECK(!seen.forced);
        CHECK(mw::sessionend::mayEnd());
        // A second end calls nothing.
        CHECK(::SendMessageW(window, WM_ENDSESSION, TRUE, 0) == 0);
        CHECK(calls == 1);
        mw::sessionend::resetForTests();
    }

    SECTION("session end: once the loop is over, the end calls nothing");
    {
        mw::sessionend::resetForTests();
        int calls = 0;
        CHECK(mw::sessionend::install([&calls](mw::sessionend::End) { ++calls; }));
        mw::sessionend::stopWatching();
        CHECK(::SendMessageW(ownWindow(), WM_QUERYENDSESSION, 0, 0) == TRUE);
        CHECK(::SendMessageW(ownWindow(), WM_ENDSESSION, TRUE, 0) == 0);
        CHECK(calls == 0);
        CHECK(mw::sessionend::mayEnd());
        mw::sessionend::resetForTests();
    }

    SECTION("session end: told by the service first, then WM_ENDSESSION: one call");
    {
        mw::sessionend::resetForTests();
        int calls = 0;
        mw::sessionend::End seen;
        CHECK(mw::sessionend::install([&calls, &seen](mw::sessionend::End end) {
            ++calls;
            seen = end;
        }));
        CHECK(!mw::sessionend::mayEnd());
        CHECK(mw::sessionend::endFromService());
        CHECK(calls == 1);
        CHECK(seen.kind == Kind::Shutdown);
        CHECK(seen.byService);
        CHECK(!seen.forced);
        CHECK(mw::sessionend::mayEnd());
        CHECK(::SendMessageW(ownWindow(), WM_ENDSESSION, TRUE, 0) == 0);
        CHECK(!mw::sessionend::endFromService());
        CHECK(calls == 1);
        mw::sessionend::resetForTests();
    }

    SECTION("session end: WM_ENDSESSION first, then the service: one call");
    {
        mw::sessionend::resetForTests();
        int calls = 0;
        mw::sessionend::End seen;
        CHECK(mw::sessionend::install([&calls, &seen](mw::sessionend::End end) {
            ++calls;
            seen = end;
        }));
        CHECK(::SendMessageW(ownWindow(), WM_QUERYENDSESSION, 0, 0) == TRUE);
        CHECK(::SendMessageW(ownWindow(), WM_ENDSESSION, TRUE, 0) == 0);
        CHECK(calls == 1);
        CHECK(!seen.byService);
        CHECK(!mw::sessionend::endFromService());
        CHECK(calls == 1);
        mw::sessionend::resetForTests();
    }

    SECTION("session end: once the loop is over, the service's word calls nothing");
    {
        mw::sessionend::resetForTests();
        int calls = 0;
        CHECK(mw::sessionend::install([&calls](mw::sessionend::End) { ++calls; }));
        mw::sessionend::stopWatching();
        CHECK(!mw::sessionend::endFromService());
        CHECK(calls == 0);
        CHECK(mw::sessionend::mayEnd());
        mw::sessionend::resetForTests();
    }

    SECTION("session end: a window closed by someone else is forgotten");
    {
        mw::sessionend::resetForTests();
        CHECK(mw::sessionend::install([](mw::sessionend::End) {}));
        const HWND window = ownWindow();
        ::SendMessageW(window, WM_CLOSE, 0, 0);
        CHECK(!::IsWindow(window));
        CHECK(mw::sessionend::window() == nullptr);
        mw::sessionend::resetForTests();
    }

    SECTION("session end (second process): the release is over before the end is answered");
    {
        Child child;
        CHECK(child.start("quick"));
        const HWND window = windowOf(child.process.processId());
        CHECK(window != nullptr);
        if (window) {
            DWORD_PTR answer = 0;
            CHECK(tell(window, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF, &answer));
            CHECK(answer == TRUE);
            CHECK(tell(window, WM_ENDSESSION, FALSE, ENDSESSION_LOGOFF, &answer));
            QThread::msleep(300);
            child.said += child.process.readAllStandardOutput();
            CHECK(!child.said.contains("ended"));
            CHECK(child.process.state() != QProcess::NotRunning);
            QElapsedTimer clock;
            clock.start();
            CHECK(tell(window, WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF, &answer));
            const qint64 took = clock.elapsed();
            CHECK(took >= 900);
            CHECK(took < mw::sessionend::kReleaseBudgetMs);
            CHECK(child.waitFor("after-release", 2000));
            CHECK(child.said.contains("ended sign-out forced=0"));
            CHECK(child.said.contains("after-release inTime=1 quitting=1"));
            CHECK(child.said.indexOf("released") < child.said.indexOf("after-release"));
            CHECK(child.endedWith(0, 5000));
            CHECK(child.said.contains("after-exec"));
        }
    }

    SECTION("session end (second process): a release past its budget, answered at the budget");
    {
        Child child;
        CHECK(child.start("slow"));
        const HWND window = windowOf(child.process.processId());
        CHECK(window != nullptr);
        if (window) {
            DWORD_PTR answer = 0;
            QElapsedTimer clock;
            clock.start();
            CHECK(tell(window, WM_ENDSESSION, TRUE, 0, &answer));
            const qint64 took = clock.elapsed();
            CHECK(took >= mw::sessionend::kReleaseBudgetMs - 100);
            CHECK(took < mw::sessionend::kReleaseBudgetMs + 1500);
            CHECK(child.waitFor("after-release", 2000));
            CHECK(child.said.contains("ended shutdown forced=0"));
            CHECK(child.said.contains("after-release inTime=0 quitting=1"));
            CHECK(child.endedWith(0, 10000));
        }
    }

    SECTION("session end (second process): only this application asked to close, it goes");
    {
        Child child;
        CHECK(child.start("quick"));
        const HWND window = windowOf(child.process.processId());
        CHECK(window != nullptr);
        if (window) {
            DWORD_PTR answer = 0;
            CHECK(tell(window, WM_QUERYENDSESSION, 0, ENDSESSION_CLOSEAPP, &answer));
            CHECK(answer == TRUE);
            CHECK(tell(window, WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP, &answer));
            CHECK(child.endedWith(0, 5000));
            CHECK(child.said.contains("ended app close forced=0"));
            CHECK(child.said.contains("after-release inTime=1 quitting=1"));
            CHECK(child.said.contains("after-exec"));
        }
    }
}

#else

int run_session_end_child(int, char**)
{
    return 2;
}

void run_session_end_tests() {}

#endif
