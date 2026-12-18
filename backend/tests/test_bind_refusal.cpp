/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * What the host reads from a hello that names no key, and what it tells the
 * browser before closing on a MW-BIND-v1 refusal (streaming/BindRefusal.h):
 * a fixed list of reasons, a fixed list of codes, nothing for a session
 * without a key.
 */
#include "test_framework.h"
#include "streaming/BindRefusal.h"

using namespace mw::bind;

namespace {

void theReasons()
{
    CHECK(helloWhy("no_crypto") == "no_crypto");
    CHECK(helloWhy("store") == "store");
    CHECK(helloWhy("timeout") == "timeout");
    CHECK(helloWhy("loopback") == "loopback");
    CHECK(helloWhy("error") == "error");
    // Anything else is "other", never the text itself
    CHECK(helloWhy("") == "other");
    CHECK(helloWhy("Store") == "other");
    CHECK(helloWhy("store ") == "other");
    CHECK(helloWhy("store\nERROR forged line") == "other");
    CHECK(helloWhy("QuotaExceededError: user@example") == "other");
}

void theHello()
{
    // A session without a key takes any hello, empty or not
    CHECK(forHello(false, "", "") == Refusal::None);
    CHECK(forHello(false, "abc", "") == Refusal::None);
    // A session with a key: an empty key id is "no key", at once
    CHECK(forHello(true, "", "abc") == Refusal::NoKey);
    // …another key is "other key"
    CHECK(forHello(true, "abd", "abc") == Refusal::OtherKey);
    // …its own key goes on
    CHECK(forHello(true, "abc", "abc") == Refusal::None);
}

void theMessage()
{
    CHECK(code(Refusal::NoKey) == "no_key");
    CHECK(code(Refusal::OtherKey) == "other_key");
    CHECK(code(Refusal::NoHello) == "no_hello");
    CHECK(code(Refusal::BadSig) == "bad_sig");
    CHECK(code(Refusal::None).isEmpty());

    const QJsonObject m = message(true, Refusal::NoKey);
    CHECK(m.size() == 2);
    CHECK(m.value("type").toString() == "bind_refused");
    CHECK(m.value("why").toString() == "no_key");
    CHECK(message(true, Refusal::BadSig).value("why").toString() == "bad_sig");
    // Nothing for a session without a key, whatever the refusal
    CHECK(message(false, Refusal::NoKey).isEmpty());
    CHECK(message(false, Refusal::BadSig).isEmpty());
    // Nothing when the close is not a pairing refusal
    CHECK(message(true, Refusal::None).isEmpty());
}

} // namespace

void run_bind_refusal_tests()
{
    theReasons();
    theHello();
    theMessage();
}
