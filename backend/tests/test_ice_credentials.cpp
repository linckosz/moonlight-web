/*
 * MoonlightWeb — Backend TNR. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */

/**
 * The ICE credentials the server draws for each agent (IceCredentials.h).
 *
 * What every connection relies on: a fragment of 12 ice-chars and a password
 * of 24, new at each draw, and the rule libdatachannel applies to a pair it is
 * given (libdatachannel-ice-credentials.patch), the same here.
 */

#include "../src/streaming/IceCredentials.h"

#include "test_framework.h"

#include <set>
#include <string>

namespace {

void testShapeOfADraw()
{
    const mw::ice::Credentials c = mw::ice::newCredentials();
    CHECK_EQ(c.ufrag.size(), size_t(12));
    CHECK_EQ(c.pwd.size(), size_t(24));
    bool allIceChars = true;
    for (char ch : c.ufrag + c.pwd)
        allIceChars = allIceChars && mw::ice::isIceChar(ch);
    CHECK(allIceChars);
    CHECK(mw::ice::valid(c));
}

void testEveryDrawIsNew()
{
    std::set<std::string> ufrags, pwds;
    for (int i = 0; i < 10000; ++i) {
        const mw::ice::Credentials c = mw::ice::newCredentials();
        ufrags.insert(c.ufrag);
        pwds.insert(c.pwd);
    }
    CHECK_EQ(ufrags.size(), size_t(10000));
    CHECK_EQ(pwds.size(), size_t(10000));
}

void testWhatIsRefused()
{
    const std::string pwd22(22, 'a');
    CHECK(mw::ice::valid({"abcd", pwd22}));
    CHECK(!mw::ice::valid({"abc", pwd22}));                 // fragment too short
    CHECK(!mw::ice::valid({"abcd", std::string(21, 'a')})); // password too short
    CHECK(mw::ice::valid({std::string(256, 'a'), std::string(256, 'b')}));
    CHECK(!mw::ice::valid({std::string(257, 'a'), pwd22})); // longer than libjuice keeps
    CHECK(!mw::ice::valid({"abcd", std::string(257, 'b')}));
    CHECK(!mw::ice::valid({"ab:d", pwd22})); // not an ice-char
    CHECK(!mw::ice::valid({"abcd", pwd22.substr(1) + " "}));
    CHECK(!mw::ice::valid({"", ""}));
    CHECK(mw::ice::valid({"A+/9", "Zz09+/Zz09+/Zz09+/Zz09"}));
}

} // namespace

void run_ice_credentials_tests()
{
    testShapeOfADraw();
    testEveryDrawIsNew();
    testWhatIsRefused();
}
