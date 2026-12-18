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

#include "OwnerAccount.h"
#include "Edition.h"

#include <QByteArray>
#include <QDir>
#include <QRegularExpression>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <sddl.h>
#include <shellapi.h>

#include <string>
#include <vector>
#endif

namespace mw::owneraccount {

#ifdef Q_OS_WIN
namespace {

const wchar_t kValue[] = L"OwnerSid";

HKEY rootOf(const Store& store)
{
    return store.hive == Store::Hive::Machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
}

/// A SID read from its text form, to be freed with LocalFree; null when the
/// text is not one.
PSID sidFromText(const QString& text)
{
    if (text.isEmpty()) return nullptr;
    PSID sid = nullptr;
    if (!::ConvertStringSidToSidW(text.toStdWString().c_str(), &sid)) return nullptr;
    return sid;
}

} // namespace
#endif

Store machineStore()
{
    // Where the installer keeps what it knows of this installation: the key
    // its own values live under (installer/moonlightweb.iss, VDisplaySetupKey)
    return {Store::Hive::Machine,
            QStringLiteral("SOFTWARE\\") + mw::edition::productName() + QStringLiteral("\\Setup")};
}

bool record(const Store& store, QString* why)
{
    const auto fail = [why](const QString& reason) {
        if (why) *why = reason;
        return false;
    };
#ifdef Q_OS_WIN
    // Without a key the value would land on the hive's root
    if (store.key.isEmpty()) return fail(QStringLiteral("no key to record the account under"));
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
        return fail(QStringLiteral("this process's account cannot be read, error %1")
                        .arg(::GetLastError()));
    const QString sid = accountOf(token);
    ::CloseHandle(token);
    if (sid.isEmpty()) return fail(QStringLiteral("this process's account cannot be read"));
    // An installer the system runs (a service updating itself, a deployment
    // tool) is nobody's: what an earlier install recorded stays
    if (isServiceAccount(sid))
        return fail(QStringLiteral("this process runs as the system, which is nobody's account"));

    HKEY key = nullptr;
    LSTATUS status = ::RegCreateKeyExW(rootOf(store), store.key.toStdWString().c_str(), 0, nullptr,
                                       0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (status != ERROR_SUCCESS)
        return fail(
            QStringLiteral("the installation's key cannot be opened, error %1").arg(status));
    const std::wstring text = sid.toStdWString();
    status = ::RegSetValueExW(key, kValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(text.c_str()),
                              static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t)));
    ::RegCloseKey(key);
    if (status != ERROR_SUCCESS)
        return fail(QStringLiteral("the account cannot be recorded, error %1").arg(status));
    return true;
#else
    Q_UNUSED(store);
    return fail(QStringLiteral("not on this system"));
#endif
}

void forget(const Store& store)
{
#ifdef Q_OS_WIN
    if (store.key.isEmpty()) return;
    HKEY key = nullptr;
    if (::RegOpenKeyExW(rootOf(store), store.key.toStdWString().c_str(), 0, KEY_SET_VALUE, &key) !=
        ERROR_SUCCESS)
        return;
    ::RegDeleteValueW(key, kValue);
    ::RegCloseKey(key);
#else
    Q_UNUSED(store);
#endif
}

QString recorded(const Store& store)
{
#ifdef Q_OS_WIN
    if (store.key.isEmpty()) return {};
    wchar_t text[256];
    DWORD size = sizeof(text);
    if (::RegGetValueW(rootOf(store), store.key.toStdWString().c_str(), kValue, RRF_RT_REG_SZ,
                       nullptr, text, &size) != ERROR_SUCCESS)
        return {};
    return QString::fromWCharArray(text);
#else
    Q_UNUSED(store);
    return {};
#endif
}

QString accountOf(void* token)
{
#ifdef Q_OS_WIN
    if (!token) return {};
    DWORD size = 0;
    ::GetTokenInformation(static_cast<HANDLE>(token), TokenUser, nullptr, 0, &size);
    if (size == 0) return {};
    std::vector<unsigned char> buffer(size);
    if (!::GetTokenInformation(static_cast<HANDLE>(token), TokenUser, buffer.data(), size, &size))
        return {};
    LPWSTR text = nullptr;
    if (!::ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(buffer.data())->User.Sid,
                                  &text))
        return {};
    const QString sid = QString::fromWCharArray(text);
    ::LocalFree(text);
    return sid;
#else
    Q_UNUSED(token);
    return {};
#endif
}

QString accountOfProcess(quint32 pid)
{
#ifdef Q_OS_WIN
    const HANDLE process =
        ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!process) return {};
    QString sid;
    HANDLE token = nullptr;
    if (::OpenProcessToken(process, TOKEN_QUERY, &token)) {
        sid = accountOf(token);
        ::CloseHandle(token);
    }
    ::CloseHandle(process);
    return sid;
#else
    Q_UNUSED(pid);
    return {};
#endif
}

bool same(const QString& recordedSid, const QString& accountSid)
{
#ifdef Q_OS_WIN
    const PSID a = sidFromText(recordedSid);
    const PSID b = sidFromText(accountSid);
    const bool equal = a && b && ::EqualSid(a, b) != 0;
    if (a) ::LocalFree(a);
    if (b) ::LocalFree(b);
    return equal;
#else
    Q_UNUSED(recordedSid);
    Q_UNUSED(accountSid);
    return false;
#endif
}

bool isServiceAccount(const QString& sid)
{
#ifdef Q_OS_WIN
    const PSID parsed = sidFromText(sid);
    if (!parsed) return false;
    const bool service = ::IsWellKnownSid(parsed, WinLocalSystemSid) ||
                         ::IsWellKnownSid(parsed, WinLocalServiceSid) ||
                         ::IsWellKnownSid(parsed, WinNetworkServiceSid);
    ::LocalFree(parsed);
    return service;
#else
    Q_UNUSED(sid);
    return false;
#endif
}

bool isOwner(const Store& store, void* token)
{
    const QString account = accountOf(token);
    return !isServiceAccount(account) && same(recorded(store), account);
}

StartAs startAs(bool privileged, const QString& recordedSid, const QString& accountSid)
{
    if (privileged || isServiceAccount(accountSid)) return StartAs::MoreRights;
    return same(recordedSid, accountSid) ? StartAs::Yes : StartAs::OtherAccount;
}

SetupAccount setupAccount(const QString& sid)
{
#ifdef Q_OS_WIN
    const PSID parsed = sidFromText(sid);
    if (!parsed) return SetupAccount::Unknown;
    const bool system = ::IsWellKnownSid(parsed, WinLocalSystemSid);
    ::LocalFree(parsed);
    return system ? SetupAccount::System : SetupAccount::Person;
#else
    Q_UNUSED(sid);
    return SetupAccount::Unknown;
#endif
}

bool isPersonSidText(const QString& sid)
{
    static const QRegularExpression person(
        QStringLiteral("\\AS-1-(5-21|12-1)(-[0-9]{1,10}){4}\\z"));
    return person.match(sid).hasMatch();
}

bool isAccountSidVerb(int argc, char** argv)
{
    return argc == 4 && argv[1] && qstrcmp(argv[1], "--account-sid") == 0;
}

AccountSid runAccountSidVerb()
{
#ifdef Q_OS_WIN
    int count = 0;
    LPWSTR* args = ::CommandLineToArgvW(::GetCommandLineW(), &count);
    if (!args) return AccountSid::BadArguments;
    const std::wstring account = count == 4 ? std::wstring(args[2]) : std::wstring();
    const std::wstring file = count == 4 ? std::wstring(args[3]) : std::wstring();
    ::LocalFree(args);
    if (account.empty() || file.empty() ||
        !QDir::isAbsolutePath(QString::fromStdWString(file)))
        return AccountSid::BadArguments;

    DWORD sidSize = 0;
    DWORD domainSize = 0;
    SID_NAME_USE use = SidTypeUnknown;
    ::LookupAccountNameW(nullptr, account.c_str(), nullptr, &sidSize, nullptr, &domainSize, &use);
    if (sidSize == 0 || domainSize == 0) return AccountSid::NotAPerson;
    std::vector<BYTE> sid(sidSize);
    std::vector<wchar_t> domain(domainSize);
    if (!::LookupAccountNameW(nullptr, account.c_str(), sid.data(), &sidSize, domain.data(),
                              &domainSize, &use) ||
        use != SidTypeUser)
        return AccountSid::NotAPerson;
    LPWSTR text = nullptr;
    if (!::ConvertSidToStringSidW(sid.data(), &text)) return AccountSid::NotAPerson;
    const QString sidText = QString::fromWCharArray(text);
    ::LocalFree(text);
    if (!isPersonSidText(sidText)) return AccountSid::NotAPerson;

    // CREATE_NEW: never through a file, or a link, that was there before.
    const HANDLE out = ::CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return AccountSid::NotWritten;
    const QByteArray bytes = sidText.toLatin1();
    DWORD written = 0;
    const bool ok = ::WriteFile(out, bytes.constData(), static_cast<DWORD>(bytes.size()),
                                &written, nullptr) &&
                    written == static_cast<DWORD>(bytes.size());
    ::CloseHandle(out);
    if (!ok) {
        ::DeleteFileW(file.c_str());
        return AccountSid::NotWritten;
    }
    return AccountSid::Written;
#else
    return AccountSid::BadArguments;
#endif
}

} // namespace mw::owneraccount
