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

// The end of a restart told by the worker service (common/EndingEvent.h,
// common/ServiceEnding.h): the event's name, the security both sides demand of
// it, the processes the service waits for, and the server's watch on a real
// event of the test's own (never the edition's Global one).

#include "test_framework.h"

#include <QtGlobal>

#ifdef Q_OS_WIN

#include "common/Edition.h"
#include "common/EndingEvent.h"
#include "common/ServiceEnding.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QEventLoop>

#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <sddl.h>

namespace {

using mw::endingevent::Ace;
using mw::endingevent::Security;
using mw::endingevent::Trust;

/// The verdict on a security descriptor written in SDDL; Unreadable when the
/// text is not one.
Trust judgeText(const wchar_t* text)
{
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &sd,
                                                                nullptr))
        return Trust::Unreadable;
    const Trust trust = mw::endingevent::judge(mw::endingevent::securityOfDescriptor(sd));
    ::LocalFree(sd);
    return trust;
}

/// An event of the test's own, with @p text as its access list (no owner in it:
/// the owner is then this process's account, never the system).
HANDLE makeEvent(const std::wstring& name, const wchar_t* text)
{
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &sd,
                                                                nullptr))
        return nullptr;
    SECURITY_ATTRIBUTES sa = {sizeof(sa), sd, FALSE};
    HANDLE event = ::CreateEventW(&sa, TRUE, FALSE, name.empty() ? nullptr : name.c_str());
    ::LocalFree(sd);
    return event;
}

/// The loop turned until @p done or @p ms have passed.
template <typename Done> bool spinUntil(Done done, int ms)
{
    QDeadlineTimer deadline(ms);
    while (!done() && !deadline.hasExpired())
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

std::wstring testName(const wchar_t* what)
{
    // Session-local, of this process: never the edition's Global name.
    return L"MoonlightWebTests-ending-" + std::wstring(what) + L"-" +
           std::to_wstring(::GetCurrentProcessId());
}

} // namespace

void run_ending_event_tests()
{
    SECTION("ending event: the name comes from the compiled edition, nothing else");
    {
        const std::wstring installed = mw::endingevent::nameFor(false);
        const std::wstring dev = mw::endingevent::nameFor(true);
        CHECK(installed == L"Global\\MoonlightWeb-ending");
        CHECK(dev == L"Global\\MoonlightWebDev-ending");
        CHECK(installed != dev);
        CHECK(mw::endingevent::name() == mw::endingevent::nameFor(mw::edition::isDevBuild()));
        // A --dev run (devFlag) keeps the edition's name: the flag is not read.
        CHECK(mw::endingevent::name().find(L"-dev-") == std::wstring::npos);
    }

    SECTION("ending event: the service's own security is trusted");
    {
        CHECK(std::wstring(mw::endingevent::sddl()) == L"O:SYD:P(A;;GA;;;SY)(A;;0x00120000;;;WD)");
        CHECK(judgeText(mw::endingevent::sddl()) == Trust::Trusted);
        // Protected, nothing inherited, and the system as the owner.
        PSECURITY_DESCRIPTOR sd = nullptr;
        CHECK(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            mw::endingevent::sddl(), SDDL_REVISION_1, &sd, nullptr));
        if (sd) {
            SECURITY_DESCRIPTOR_CONTROL control = 0;
            DWORD revision = 0;
            CHECK(::GetSecurityDescriptorControl(sd, &control, &revision));
            CHECK((control & SE_DACL_PROTECTED) != 0);
            const Security security = mw::endingevent::securityOfDescriptor(sd);
            CHECK(security.read);
            CHECK(security.owner == QStringLiteral("S-1-5-18"));
            CHECK(security.daclPresent);
            CHECK(security.aces.size() == 2);
            ::LocalFree(sd);
        }
    }

    SECTION("ending event: anything more open, or not the system's, is refused");
    {
        // Another account may set it, or do more than wait and read.
        CHECK(judgeText(L"O:SYD:P(A;;GA;;;SY)(A;;0x00120002;;;WD)") == Trust::TooOpen);
        CHECK(judgeText(L"O:SYD:P(A;;GA;;;SY)(A;;GA;;;WD)") == Trust::TooOpen);
        CHECK(judgeText(L"O:SYD:P(A;;GA;;;SY)(A;;GW;;;WD)") == Trust::TooOpen);
        CHECK(judgeText(L"O:SYD:P(A;;GA;;;SY)(A;;0x00140000;;;WD)") == Trust::TooOpen);
        CHECK(judgeText(L"O:SYD:P(A;;GA;;;SY)(A;;0x00180000;;;WD)") == Trust::TooOpen);
        CHECK(judgeText(L"O:SYD:P(A;;GA;;;SY)(A;;0x00110000;;;WD)") == Trust::TooOpen);
        // An unknown bit is refused like a known one.
        CHECK(judgeText(L"O:SYD:P(A;;GA;;;SY)(A;;0x00120100;;;WD)") == Trust::TooOpen);
        // Administrators are not the system, as owner or as a holder.
        CHECK(judgeText(L"O:SYD:P(A;;GA;;;SY)(A;;GA;;;BA)") == Trust::TooOpen);
        CHECK(judgeText(L"O:BAD:P(A;;GA;;;SY)(A;;0x00120000;;;WD)") == Trust::NotTheSystem);
        CHECK(judgeText(L"O:WDD:P(A;;GA;;;SY)(A;;0x00120000;;;WD)") == Trust::NotTheSystem);
        // The NULL access list, and none at all.
        CHECK(judgeText(L"O:SYD:NO_ACCESS_CONTROL") == Trust::NoAccessList);
        CHECK(judgeText(L"O:SY") == Trust::NoAccessList);
        // An entry that denies takes nothing away from the verdict.
        CHECK(judgeText(L"O:SYD:P(A;;GA;;;SY)(A;;0x00120000;;;WD)(D;;GA;;;AN)") == Trust::Trusted);
    }

    SECTION("ending event: an unread or unknown entry is refused");
    {
        Security security;
        security.read = true;
        security.owner = QStringLiteral("S-1-5-18");
        security.daclPresent = true;
        Ace system;
        system.type = Ace::Type::Allowed;
        system.sid = QStringLiteral("S-1-5-18");
        system.mask = 0x1F0003;
        security.aces.append(system);
        CHECK(mw::endingevent::judge(security) == Trust::Trusted);
        Ace other;
        other.type = Ace::Type::Other;
        security.aces.append(other);
        CHECK(mw::endingevent::judge(security) == Trust::UnknownEntry);
        security.aces.removeLast();
        security.read = false;
        CHECK(mw::endingevent::judge(security) == Trust::Unreadable);
        CHECK(mw::endingevent::judge(Security{}) == Trust::Unreadable);
        CHECK(!mw::endingevent::trustText(Trust::TooOpen).contains(QStringLiteral("S-1-")));
    }

    SECTION("ending event: read from a real event (this account owns it)");
    {
        HANDLE event = makeEvent(std::wstring(), L"D:P(A;;GA;;;SY)(A;;0x00120000;;;WD)");
        CHECK(event != nullptr);
        if (event) {
            const Security security = mw::endingevent::securityOf(event);
            CHECK(security.read);
            CHECK(security.daclPresent);
            CHECK(security.owner.startsWith(QStringLiteral("S-1-")));
            CHECK(security.owner != QStringLiteral("S-1-5-18"));
            CHECK(security.aces.size() == 2);
            bool everyone = false;
            for (const Ace& ace : security.aces)
                if (ace.sid == QStringLiteral("S-1-1-0")) everyone = ace.mask == 0x00120000;
            CHECK(everyone);
            CHECK(mw::endingevent::judge(security) == Trust::NotTheSystem);
            ::CloseHandle(event);
        }
    }

    SECTION("ending event: the processes the service waits for");
    {
        using mw::endingevent::Seen;
        std::vector<Seen> seen = {
            {10, 0, true},  // a server in session 0: waited for
            {11, 1, true},  // a session of a user: not
            {12, 0, false}, // another program: not
            {13, 0, true},  // the service itself: not
            {0, 0, true},   // no process: not
            {14, 0, true},
        };
        const std::vector<quint32> waited = mw::endingevent::waitedFor(seen, 13);
        CHECK(waited.size() == 2);
        CHECK(waited.size() == 2 && waited[0] == 10 && waited[1] == 14);
        std::vector<Seen> many;
        for (quint32 pid = 100; pid < 200; ++pid)
            many.push_back({pid, 0, true});
        CHECK(static_cast<int>(mw::endingevent::waitedFor(many, 1).size()) ==
              mw::endingevent::kWaitedMax);
        CHECK(mw::endingevent::kServiceWaitMs <
              static_cast<int>(mw::endingevent::kPreshutdownTimeoutMs));
    }

    SECTION("ending watch: when to look again, when to tell");
    {
        using namespace mw::serviceending;
        CHECK(nextTryMs(0) == 10000);
        CHECK(nextTryMs(59999) == 10000);
        CHECK(nextTryMs(60000) == 60000);
        CHECK(!warnNow(true, 59999, false));
        CHECK(warnNow(true, 60000, false));
        CHECK(!warnNow(true, 60000, true));
        CHECK(!warnNow(false, 600000, false));
    }

    SECTION("ending watch: an event not owned by the system is refused, and never fires");
    {
        using Note = mw::serviceending::Watch::Note;
        const std::wstring name = testName(L"refused");
        HANDLE event = makeEvent(name, L"D:P(A;;GA;;;SY)(A;;0x00120000;;;WD)");
        CHECK(event != nullptr);
        int notes = 0;
        Note last = Note::Watched;
        Trust why = Trust::Trusted;
        int endings = 0;
        mw::serviceending::Watch::Options options;
        options.name = name;
        {
            mw::serviceending::Watch watch(
                options, [&endings]() { ++endings; },
                [&](Note note, Trust trust) {
                    ++notes;
                    last = note;
                    why = trust;
                });
            watch.start();
            CHECK(notes == 1);
            CHECK(last == Note::Refused);
            CHECK(why == Trust::NotTheSystem);
            CHECK(!watch.watching());
            if (event) ::SetEvent(event);
            spinUntil([&endings]() { return endings > 0; }, 200);
            CHECK(endings == 0);
        }
        if (event) ::CloseHandle(event);
    }

    SECTION("ending watch: a trusted event fires once, on the loop");
    {
        using Note = mw::serviceending::Watch::Note;
        const std::wstring name = testName(L"trusted");
        int notes = 0;
        Note last = Note::Refused;
        int endings = 0;
        mw::serviceending::Watch::Options options;
        options.name = name;
        // The test's event is its own account's: the verdict is the test's.
        options.judge = [](void*) { return Trust::Trusted; };
        mw::serviceending::Watch watch(
            options, [&endings]() { ++endings; },
            [&](Note note, Trust) {
                ++notes;
                last = note;
            });
        // Not made yet: nothing said outside session 0, looked for again later.
        watch.start();
        CHECK(notes == 0);
        CHECK(!watch.watching());
        HANDLE event = makeEvent(name, L"D:P(A;;GA;;;SY)(A;;0x00120000;;;WD)");
        CHECK(event != nullptr);
        // The next look comes 10 s later: the test does not wait for it.
        mw::serviceending::Watch::Options again;
        again.name = name;
        again.judge = options.judge;
        int endings2 = 0;
        mw::serviceending::Watch watch2(
            again, [&endings2]() { ++endings2; },
            [&](Note note, Trust) {
                ++notes;
                last = note;
            });
        watch2.start();
        CHECK(notes == 1);
        CHECK(last == Note::Watched);
        CHECK(watch2.watching());
        spinUntil([&endings2]() { return endings2 > 0; }, 100);
        CHECK(endings2 == 0);
        if (event) {
            ::SetEvent(event);
            CHECK(spinUntil([&endings2]() { return endings2 > 0; }, 2000));
            CHECK(endings2 == 1);
            // Set it stays: still once.
            spinUntil([&endings2]() { return endings2 > 1; }, 200);
            CHECK(endings2 == 1);
            ::CloseHandle(event);
        }
        CHECK(endings == 0);
    }

    SECTION("ending watch: an event already set when found fires at once");
    {
        const std::wstring name = testName(L"set");
        HANDLE event = makeEvent(name, L"D:P(A;;GA;;;SY)(A;;0x00120000;;;WD)");
        CHECK(event != nullptr);
        if (event) ::SetEvent(event);
        int endings = 0;
        mw::serviceending::Watch::Options options;
        options.name = name;
        options.judge = [](void*) { return Trust::Trusted; };
        mw::serviceending::Watch watch(options, [&endings]() { ++endings; }, nullptr);
        watch.start();
        CHECK(spinUntil([&endings]() { return endings > 0; }, 2000));
        CHECK(endings == 1);
        if (event) ::CloseHandle(event);
    }
}

#else

void run_ending_event_tests() {}

#endif
