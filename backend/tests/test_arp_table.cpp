/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A host's MAC read from the text of Linux's /proc/net/arp, for Wake-on-LAN.
 */
#include "test_framework.h"

#include "../src/network/ArpTable.h"

namespace {
const QByteArray kHeader =
    "IP address       HW type     Flags       HW address            Mask     Device\n";

QByteArray row(const char* ip, const char* flags, const char* mac)
{
    return QByteArray(ip) + "    0x1         " + flags + "         " + mac + "     *        eth0\n";
}
} // namespace

void run_arp_table_tests()
{
    const QByteArray mac = QByteArray::fromHex("02005e10a4f7");

    SECTION("ArpTable — the MAC of the address asked for");
    const QByteArray table = kHeader + row("192.0.2.25", "0x2", "aa:aa:aa:aa:aa:aa") +
                             row("192.0.2.251", "0x2", "02:00:5e:10:a4:f7") +
                             row("192.0.2.1", "0x2", "bb:bb:bb:bb:bb:bb");
    CHECK(ArpTable::macFor(table, "192.0.2.251") == mac);
    CHECK(ArpTable::macFor(table, "192.0.2.25") == QByteArray(6, '\xaa'));
    // A static entry carries more flags than the complete one.
    CHECK(ArpTable::macFor(kHeader + row("10.0.0.5", "0x6", "02:00:5e:10:a4:f7"), "10.0.0.5") ==
          mac);

    SECTION("ArpTable — nothing usable gives nothing");
    CHECK(ArpTable::macFor(table, "192.0.2.2").isEmpty());
    CHECK(ArpTable::macFor(table, "").isEmpty());
    CHECK(ArpTable::macFor(table, "fe80::1").isEmpty());
    CHECK(ArpTable::macFor(table, "gaming-pc").isEmpty());
    CHECK(ArpTable::macFor(QByteArray(), "192.0.2.251").isEmpty());
    CHECK(ArpTable::macFor(kHeader, "192.0.2.251").isEmpty());
    // An address that never answered: incomplete, and all zeros.
    CHECK(ArpTable::macFor(row("10.0.0.5", "0x0", "02:00:5e:10:a4:f7"), "10.0.0.5").isEmpty());
    CHECK(ArpTable::macFor(row("10.0.0.5", "0x2", "00:00:00:00:00:00"), "10.0.0.5").isEmpty());
    // Cut short or malformed.
    CHECK(ArpTable::macFor("10.0.0.5 0x1\n", "10.0.0.5").isEmpty());
    CHECK(ArpTable::macFor(row("10.0.0.5", "0x2", "02:00:5e"), "10.0.0.5").isEmpty());
    CHECK(ArpTable::macFor(row("10.0.0.5", "0x2", "zz:00:5e:10:a4:f7"), "10.0.0.5").isEmpty());
}
