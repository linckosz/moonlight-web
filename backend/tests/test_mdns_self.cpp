/*
 * MoonlightWeb — Backend TNR. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */

/**
 * The GameStream service this machine advertises itself (MdnsSelf.h): asked
 * on the loopback address only when its .local label is this machine's host
 * name AND its port is Sunshine's HTTP port. A look-alike name or another
 * port takes the usual path (resolve the name, ask that address).
 */

#include "../src/backend/MdnsSelf.h"

#include "test_framework.h"

namespace {

const QString kHere = QStringLiteral("mw-debian");

void ownName()
{
    CHECK(MdnsSelf::namesThisMachine("mw-debian.local.", kHere));
    CHECK(MdnsSelf::namesThisMachine("mw-debian.local", kHere));
    CHECK(MdnsSelf::namesThisMachine("MW-Debian.LOCAL.", kHere));
    // A host name given with a domain: its first label.
    CHECK(MdnsSelf::namesThisMachine("mw-debian.local.", QStringLiteral("mw-debian.lan")));
}

void notOwnName()
{
    CHECK(!MdnsSelf::namesThisMachine("mw-debian-evil.local.", kHere));
    CHECK(!MdnsSelf::namesThisMachine("evil-mw-debian.local.", kHere));
    CHECK(
        !MdnsSelf::namesThisMachine("mw-debian-2.local.", kHere)); // Avahi conflict name: not taken
    CHECK(!MdnsSelf::namesThisMachine("mw-debia.local.", kHere));
    CHECK(!MdnsSelf::namesThisMachine("mw-debian.example.", kHere));
    CHECK(!MdnsSelf::namesThisMachine("mw-debian", kHere));
    CHECK(!MdnsSelf::namesThisMachine(".local.", kHere));
    CHECK(!MdnsSelf::namesThisMachine("", kHere));
    CHECK(!MdnsSelf::namesThisMachine("mw-debian.local.", QString()));
}

void portRule()
{
    CHECK(MdnsSelf::askedOnLoopback("mw-debian.local.", 47989, kHere));
    // Own name, another port: never a loopback request to a port it names.
    CHECK(!MdnsSelf::askedOnLoopback("mw-debian.local.", 8080, kHere));
    CHECK(!MdnsSelf::askedOnLoopback("mw-debian.local.", 47984, kHere));
    CHECK(!MdnsSelf::askedOnLoopback("mw-debian.local.", 0, kHere));
    // Sunshine's port, a look-alike name.
    CHECK(!MdnsSelf::askedOnLoopback("mw-debian-evil.local.", 47989, kHere));
}

} // namespace

void run_mdns_self_tests()
{
    ownName();
    notOwnName();
    portRule();
}
