// MoonlightWeb — Copyright (C) 2026 Bruno Martin. GPLv3 — see repository LICENSE.
#pragma once

#include <QRandomGenerator>

#include <string>

/// The ICE credentials of every agent the server makes: a stream's (both
/// relays, on a socket of its own or on the shared ports) and the control
/// tunnel's. Drawn here from the system's generator and handed to
/// libdatachannel (rtc::Configuration::iceUfrag and icePwd, or
/// rtc::IceSharedSockets), which refuses a pair that is not valid.
namespace mw::ice {

struct Credentials
{
    std::string ufrag;
    std::string pwd;
};

/// The characters ICE allows in a fragment or a password (RFC 8839 ice-char).
inline bool isIceChar(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' ||
           c == '/';
}

/// `count` ice-chars, six random bits each.
inline std::string randomIceString(int count)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
        out.push_back(alphabet[QRandomGenerator::system()->bounded(64)]);
    return out;
}

/// A fragment of 12 characters (72 bits) and a password of 24 (144 bits).
inline Credentials newCredentials()
{
    return {randomIceString(12), randomIceString(24)};
}

/// What libdatachannel accepts: ice-chars, ufrag 4 to 256, pwd 22 to 256.
inline bool valid(const Credentials& c)
{
    auto ok = [](const std::string& s, size_t min) {
        if (s.size() < min || s.size() > 256) return false;
        for (char ch : s)
            if (!isIceChar(ch)) return false;
        return true;
    };
    return ok(c.ufrag, 4) && ok(c.pwd, 22);
}

} // namespace mw::ice
