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

#include <QList>
#include <QString>

#include <string>
#include <vector>

/**
 * The end of a restart, told by the worker service to the servers of its
 * edition (Windows).
 *
 * A server that runs in session 0 (a boot task, a service wrapper) is not told
 * that Windows restarts: its window gets no WM_ENDSESSION (common/SessionEnd.h)
 * before the process is ended. A service is told: PRESHUTDOWN, before the
 * services stop. The edition's worker service (streaming/WorkerService.cpp,
 * LocalSystem, started at boot) makes one named event; on PRESHUTDOWN it sets
 * it, and every server of the edition that waits on it quits as at the end of
 * its session (common/ServiceEnding.h).
 *
 * Only the system may set the event. Anyone may wait on it and read who owns
 * it, nothing more: what it tells is only that the PC is shutting down. Both
 * sides check its owner and its access list before using it (judge()), so an
 * event of the same name made by another account first is refused by both.
 */
namespace mw::endingevent {

/// `Global\<product name>-ending`, from the edition this program was compiled
/// as (mw::edition::productName()) and from nothing else: not the settings,
/// not --config, not the environment, not the command line. The DEV edition
/// and the installed one never share it.
std::wstring name();
/// The same, for either edition: what name() is made of.
std::wstring nameFor(bool devBuild);

/// The security the service gives the event: owned by the system, which alone
/// may do anything with it; everyone else may wait on it (SYNCHRONIZE) and read
/// its security (READ_CONTROL). Protected: nothing is inherited.
const wchar_t* sddl();

/// What the event's security says, read from it (securityOf()) or written by a
/// test. SIDs as text (S-1-5-18).
struct Ace
{
    enum class Type
    {
        Allowed,
        Denied,
        /// Any other kind of entry: callback, object, conditional.
        Other,
    };
    Type type = Type::Other;
    QString sid;
    quint32 mask = 0;
};

struct Security
{
    /// False when the owner or the access list could not be read.
    bool read = false;
    QString owner;
    /// An access list is there and is not the NULL one (which lets anyone do
    /// anything).
    bool daclPresent = false;
    QList<Ace> aces;
};

enum class Trust
{
    Trusted,
    Unreadable,
    /// Owned by an account other than the system (administrators included).
    NotTheSystem,
    /// No access list, or the NULL one.
    NoAccessList,
    /// An entry lets an account other than the system do more than wait on
    /// it and read its security.
    TooOpen,
    /// An entry of a kind not read here.
    UnknownEntry,
};

/// Whether the event may be used. Trusted only when it is owned by the system,
/// has an access list, and every entry that allows something to an account
/// other than the system allows SYNCHRONIZE and READ_CONTROL at most. An entry
/// that denies is fine; an entry of any other kind is not.
Trust judge(const Security& security);

/// For the log: a few words, no SID.
QString trustText(Trust trust);

/// The owner and the access list of @p event (a HANDLE, opened with
/// READ_CONTROL at least).
Security securityOf(void* event);
/// The same, read from a security descriptor (a PSECURITY_DESCRIPTOR).
Security securityOfDescriptor(const void* descriptor);

/// The service waits at shutdown for the processes of its own executable in
/// session 0 to end, this long at most.
inline constexpr int kServiceWaitMs = 3000;
/// And for this many at most.
inline constexpr int kWaitedMax = 32;
/// The preshutdown timeout the service asks of the system at install: above
/// the wait, so that the system never ends the service while it waits.
inline constexpr unsigned kPreshutdownTimeoutMs = 5000;

/// A process the service saw at shutdown.
struct Seen
{
    quint32 pid = 0;
    quint32 session = 0;
    /// Its executable is the service's own.
    bool sameExecutable = false;
};

/// The processes the service waits for: same executable, session 0, not the
/// service itself, kWaitedMax at most, in the order seen.
std::vector<quint32> waitedFor(const std::vector<Seen>& seen, quint32 ownPid);

} // namespace mw::endingevent

#endif
