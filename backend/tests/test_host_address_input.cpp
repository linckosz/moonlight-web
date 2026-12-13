/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The address typed in "Add manually", split into a host and a port.
 *
 * A bare IPv6 address keeps all its groups and gets the default port; a port
 * next to an IPv6 address needs brackets. Text that is not an address or a
 * name is refused before any DNS lookup or connection.
 */
#include "test_framework.h"

#include "../src/backend/HostAddressInput.h"

namespace {
bool parsesTo(const QString& text, const QString& host, quint16 port)
{
    const HostAddressInput r = parseHostAddressInput(text, 47989);
    return r.ok && r.host == host && r.port == port;
}

bool refused(const QString& text)
{
    return !parseHostAddressInput(text, 47989).ok;
}
} // namespace

void run_host_address_input_tests()
{
    SECTION("HostAddressInput — names and IPv4, with or without a port");
    CHECK(parsesTo("192.168.1.42", "192.168.1.42", 47989));
    CHECK(parsesTo("192.168.1.42:47990", "192.168.1.42", 47990));
    CHECK(parsesTo("  192.168.1.42  ", "192.168.1.42", 47989));
    CHECK(parsesTo("gaming-pc", "gaming-pc", 47989));
    CHECK(parsesTo("gaming-pc.local:1", "gaming-pc.local", 1));
    CHECK(parsesTo("gaming-pc:65535", "gaming-pc", 65535));

    SECTION("HostAddressInput — IPv6, bare or in brackets");
    CHECK(parsesTo("fe80::1", "fe80::1", 47989));
    CHECK(parsesTo("2001:db8::10", "2001:db8::10", 47989));
    CHECK(parsesTo("::1", "::1", 47989));
    CHECK(parsesTo("[2001:db8::10]", "2001:db8::10", 47989));
    CHECK(parsesTo("[2001:db8::10]:47990", "2001:db8::10", 47990));
    CHECK(parsesTo("[::1]:1", "::1", 1));

    SECTION("HostAddressInput — ports outside 1-65535 or not plain digits");
    CHECK(refused("192.168.1.42:0"));
    CHECK(refused("192.168.1.42:65536"));
    CHECK(refused("192.168.1.42:99999"));
    CHECK(refused("192.168.1.42:000047989"));
    CHECK(refused("192.168.1.42:abc"));
    CHECK(refused("192.168.1.42:+80"));
    CHECK(refused("192.168.1.42:-1"));
    CHECK(refused("192.168.1.42:"));
    CHECK(refused("[2001:db8::10]:0"));
    CHECK(refused("[2001:db8::10]:"));
    CHECK(refused("[2001:db8::10]47990"));

    SECTION("HostAddressInput — brackets hold an IPv6 address and nothing else");
    CHECK(refused("[gaming-pc]"));
    CHECK(refused("[192.168.1.42]:47989"));
    CHECK(refused("[]"));
    CHECK(refused("[2001:db8::10"));
    CHECK(refused("2001:db8::10]"));
    CHECK(refused("gaming[pc]"));
    CHECK(refused("a:b:c"));
    CHECK(refused(":47989"));

    SECTION("HostAddressInput — text that is not an address or a name");
    CHECK(refused(""));
    CHECK(refused("   "));
    CHECK(refused("gaming pc"));
    CHECK(refused("gaming\tpc"));
    CHECK(refused(QString("gaming") + QChar(0x01) + "pc"));
    CHECK(refused(QString("gaming") + QChar(0x7f) + "pc"));
    CHECK(refused(QString("gaming") + QChar(0x00a0) + "pc"));
    CHECK(refused(QString("gaming") + QChar(0x200b) + "pc"));
    CHECK(refused(QString("gaming") + QChar(0x202e) + "pc"));
    CHECK(refused("http://192.168.1.42"));
    CHECK(refused("192.168.1.42/serverinfo"));
    CHECK(refused("user@192.168.1.42"));
    CHECK(refused("192.168.1.42?x=1"));
    CHECK(refused("192.168.1.42#x"));
    CHECK(parsesTo(QString(255, QLatin1Char('a')), QString(255, QLatin1Char('a')), 47989));
    CHECK(refused(QString(256, QLatin1Char('a'))));
}
