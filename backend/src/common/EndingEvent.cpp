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

#include "common/EndingEvent.h"

#ifdef Q_OS_WIN

#include "common/Edition.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

namespace {

const QString kSystem = QStringLiteral("S-1-5-18");

/// What an account other than the system may hold: wait, read the security.
constexpr quint32 kWaitAndRead = SYNCHRONIZE | READ_CONTROL;

QString sidText(PSID sid)
{
    if (!sid || !::IsValidSid(sid)) return {};
    LPWSTR text = nullptr;
    if (!::ConvertSidToStringSidW(sid, &text)) return {};
    const QString out = QString::fromWCharArray(text);
    ::LocalFree(text);
    return out;
}

} // namespace

namespace mw::endingevent {

std::wstring name()
{
    return nameFor(mw::edition::isDevBuild());
}

std::wstring nameFor(bool devBuild)
{
    return L"Global\\" + mw::edition::productNameFor(devBuild).toStdWString() + L"-ending";
}

const wchar_t* sddl()
{
    // 0x00120000: SYNCHRONIZE | READ_CONTROL.
    return L"O:SYD:P(A;;GA;;;SY)(A;;0x00120000;;;WD)";
}

Trust judge(const Security& security)
{
    if (!security.read) return Trust::Unreadable;
    if (security.owner != kSystem) return Trust::NotTheSystem;
    if (!security.daclPresent) return Trust::NoAccessList;
    for (const Ace& ace : security.aces) {
        switch (ace.type) {
        case Ace::Type::Denied: break;
        case Ace::Type::Other: return Trust::UnknownEntry;
        case Ace::Type::Allowed:
            if (ace.sid == kSystem) break;
            if ((ace.mask & ~kWaitAndRead) != 0) return Trust::TooOpen;
            break;
        }
    }
    return Trust::Trusted;
}

QString trustText(Trust trust)
{
    switch (trust) {
    case Trust::Trusted: return QStringLiteral("trusted");
    case Trust::Unreadable: return QStringLiteral("its owner or access list could not be read");
    case Trust::NotTheSystem: return QStringLiteral("not owned by the system");
    case Trust::NoAccessList: return QStringLiteral("no access list");
    case Trust::TooOpen: return QStringLiteral("another account may do more than wait on it");
    case Trust::UnknownEntry: return QStringLiteral("an access entry of an unknown kind");
    }
    return QString();
}

Security securityOf(void* event)
{
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (::GetSecurityInfo(static_cast<HANDLE>(event), SE_KERNEL_OBJECT,
                          OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, nullptr, nullptr,
                          nullptr, nullptr, &sd) != ERROR_SUCCESS)
        return {};
    const Security out = securityOfDescriptor(sd);
    ::LocalFree(sd);
    return out;
}

Security securityOfDescriptor(const void* descriptor)
{
    Security out;
    auto* sd = const_cast<PSECURITY_DESCRIPTOR>(descriptor);
    if (!sd || !::IsValidSecurityDescriptor(sd)) return out;
    PSID owner = nullptr;
    BOOL ownerDefaulted = FALSE;
    if (!::GetSecurityDescriptorOwner(sd, &owner, &ownerDefaulted)) return out;
    BOOL present = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL dacl = nullptr;
    if (!::GetSecurityDescriptorDacl(sd, &present, &dacl, &daclDefaulted)) return out;
    out.owner = sidText(owner);
    // No access list, and the NULL one (present, but a null pointer), are the
    // same here: both let anyone do anything.
    out.daclPresent = present && dacl != nullptr;
    bool readable = !out.owner.isEmpty();
    if (dacl) {
        for (DWORD i = 0; i < dacl->AceCount && readable; ++i) {
            void* raw = nullptr;
            if (!::GetAce(dacl, i, &raw) || !raw) {
                readable = false;
                break;
            }
            const auto* header = static_cast<const ACE_HEADER*>(raw);
            Ace ace;
            if (header->AceType == ACCESS_ALLOWED_ACE_TYPE) {
                const auto* allowed = static_cast<const ACCESS_ALLOWED_ACE*>(raw);
                ace.type = Ace::Type::Allowed;
                ace.mask = allowed->Mask;
                ace.sid = sidText(const_cast<DWORD*>(&allowed->SidStart));
                readable = !ace.sid.isEmpty();
            } else if (header->AceType == ACCESS_DENIED_ACE_TYPE) {
                const auto* denied = static_cast<const ACCESS_DENIED_ACE*>(raw);
                ace.type = Ace::Type::Denied;
                ace.mask = denied->Mask;
                ace.sid = sidText(const_cast<DWORD*>(&denied->SidStart));
            } else {
                ace.type = Ace::Type::Other;
            }
            out.aces.append(ace);
        }
    }
    out.read = readable;
    return out;
}

std::vector<quint32> waitedFor(const std::vector<Seen>& seen, quint32 ownPid)
{
    std::vector<quint32> out;
    for (const Seen& s : seen) {
        if (static_cast<int>(out.size()) >= kWaitedMax) break;
        if (s.pid == 0 || s.pid == ownPid || s.session != 0 || !s.sameExecutable) continue;
        out.push_back(s.pid);
    }
    return out;
}

} // namespace mw::endingevent

#endif
