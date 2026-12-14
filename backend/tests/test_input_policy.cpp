/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * What a stream's client may send to the host, and a TV on plain HTTP above
 * all (issue #42): a whitelist of messages, walked type by type, never an
 * unrestricted session, and the user's own desktop only.
 */

#include "test_framework.h"
#include "../src/streaming/InputActivity.h"
#include "../src/streaming/InputPolicy.h"
#include "../src/streaming/InputPolicyConfig.h"
#include "../src/streaming/MicUplink.h"
#include "platform/SignInScreen.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

void run_input_policy_tests()
{
    using namespace InputMsg;

    // Every type a client sends, on any of the three relays and the signalling
    // fallback, as read in the code on 13/11/2026 (DataChannelRelay,
    // MediaTrackRelay, StreamRelay, SignalingServer::handleWsFallbackInput).
    const QStringList tvMay = {
        "gamepad",       "gamepadconnect", "gamepaddisconnect", "keydown",    "keyup",
        "inputstate",    "locksync",       "textinput",         "mousemove",  "mousedown",
        "mouseup",       "mousewheel",     "mousehwheel",       "cursormode", "ping",
        "requestidr",    "request_idr",    "invalidateref",     "framefloor", "clientrefresh",
        "clientbitrate", "clientfpscap",   "clientstats",       "linkstats",  "decodequeue",
        "vsyncgrid",     "fpsstep",        "aroadnack",         "aroadack"};
    const QStringList tvMayNot = {
        "secureattention",    "unblockinput", "clipboardpaste", "hidattach",
        "hiddetach",          "hidreply",     "uprobe",         "",
        "a-type-added-later", "KEYDOWN",      "gamepadx",       "hid"};

    SECTION("InputPolicy — a TV on plain HTTP: the messages it may send, one by one");

    Policy tv;
    tv.gamepad = true;
    tv.keyboardMouse = true;
    tv.hid = false;
    tv.plainHttp = true;
    for (const QString& type : tvMay) {
        CHECK(allowedPlainHttp(type));
        CHECK(allowed(type, tv));
    }
    // Ctrl+Alt+Del, minimising every window, the clipboard, a HID device, the
    // bench's probe, and any type a later version adds: refused until named.
    for (const QString& type : tvMayNot) {
        CHECK(!allowedPlainHttp(type));
        CHECK(!allowed(type, tv));
    }

    SECTION("InputPolicy — a TV is never unrestricted");

    CHECK(!tv.unrestricted());
    // Hence no microphone (and no clipboard, Session.cpp), even on this machine.
    for (const MicSender who :
         {MicSender::Owner, MicSender::JoinedDevice, MicSender::InvitedPlayer}) {
        const std::string sender =
            MicUplink::senderRefusal(who, tv.gamepad, tv.keyboardMouse, tv.plainHttp);
        CHECK(!MicUplink::refusal(true, sender, true).empty());
    }
    // A TV without a keyboard in its policy still has none.
    Policy padOnly = tv;
    padOnly.keyboardMouse = false;
    CHECK(allowed("gamepad", padOnly));
    CHECK(!allowed("keydown", padOnly));
    CHECK(!allowed("mousemove", padOnly));
    CHECK(allowed("ping", padOnly));

    SECTION("InputPolicy — the owner and the guests, unchanged");

    const Policy owner;
    CHECK(owner.unrestricted());
    CHECK(!owner.plainHttp);
    for (const QString& type : tvMay)
        CHECK(allowed(type, owner));
    CHECK(allowed("secureattention", owner));
    CHECK(allowed("clipboardpaste", owner));
    CHECK(allowed("hidattach", owner));
    CHECK(allowed("unblockinput", owner));

    Policy guest;
    guest.gamepad = true;
    guest.keyboardMouse = false;
    guest.hid = false;
    CHECK(!guest.unrestricted());
    CHECK(allowed("gamepad", guest));
    CHECK(!allowed("keydown", guest));
    CHECK(!allowed("hidattach", guest));
    CHECK(allowed("ping", guest));
    CHECK(allowed("inputstate", guest));

    SECTION("InputActivity — somebody using the stream, for the idle timeout");

    // A person: keys, the mouse (a finger comes as the mouse), a pen as a pen,
    // fingers as touch contacts, a pad.
    for (const char* t : {"keydown", "keyup", "textinput", "secureattention", "clipboardpaste",
                          "mousemove", "mousedown", "mouseup", "mousewheel", "mousehwheel", "pen",
                          "touch", "gamepad", "gamepadconnect"})
        CHECK(InputActivity::isActivity(QString::fromLatin1(t)));
    // What a page sends on its own, and the held-input state it repeats while
    // something is down: never somebody using the stream.
    for (const char* t :
         {"ping",         "inputstate",    "locksync",   "cursormode",        "requestidr",
          "request_idr",  "invalidateref", "framefloor", "clientrefresh",     "clientbitrate",
          "clientfpscap", "clientstats",   "linkstats",  "decodequeue",       "vsyncgrid",
          "fpsstep",      "aroadnack",     "aroadack",   "gamepaddisconnect", "hidattach",
          "hiddetach",    "hidreply",      "uprobe",     "unblockinput",      "",
          "KEYDOWN",      "keydown "})
        CHECK(!InputActivity::isActivity(QString::fromLatin1(t)));

    // Noted, then read once: the worker's beat says it, then nothing until
    // somebody acts again.
    InputActivity::take();
    CHECK(!InputActivity::take());
    InputActivity::noteIfActivity(QStringLiteral("ping"));
    CHECK(!InputActivity::take());
    InputActivity::noteIfActivity(QStringLiteral("mousemove"));
    InputActivity::noteIfActivity(QStringLiteral("keydown"));
    CHECK(InputActivity::take());
    CHECK(!InputActivity::take());
    CHECK(InputActivity::kReportMs <= 60 * 1000);
    // The idle time's clock only goes forward.
    const qint64 before = InputActivity::monotonicMs();
    CHECK(InputActivity::monotonicMs() >= before);

    SECTION("SignInScreen — the user's own desktop");

    using mw::native::platform::isUserDesktop;
    CHECK(isUserDesktop("Default"));
    CHECK(isUserDesktop("default"));
    CHECK(isUserDesktop("DEFAULT"));
    // The secure desktop, as SYSTEM reads it and as a user's process does.
    CHECK(!isUserDesktop("Winlogon"));
    CHECK(!isUserDesktop(""));
    CHECK(!isUserDesktop("Screen-saver"));
    CHECK(!isUserDesktop("Defaul"));
    CHECK(!isUserDesktop("Default "));
    CHECK(!isUserDesktop("Defaultx"));

    SECTION("InputPolicy — a worker's config grants input field by field, nothing unnamed");

    const auto none = [](const Policy& p) { return !p.gamepad && !p.keyboardMouse && !p.hid; };
    // No policy at all: the stream shows the host and sends nothing to it.
    CHECK(none(policyFromConfig(QJsonObject{})));
    CHECK(!policyGiven(QJsonObject{}));
    // The owner's own stream: everything, named.
    {
        const QJsonObject owner{
            {"inputPolicy",
             QJsonObject{{"gamepad", true}, {"keyboardMouse", true}, {"hid", true}}}};
        const Policy p = policyFromConfig(owner);
        CHECK(p.gamepad && p.keyboardMouse && p.hid);
        CHECK(p.unrestricted());
        CHECK(policyGiven(owner));
    }
    // A TV on plain HTTP: what it says, and plainHttp is never read here.
    {
        const Policy p = policyFromConfig(
            QJsonObject{{"inputPolicy",
                         QJsonObject{{"gamepad", true}, {"keyboardMouse", true}, {"hid", false}}},
                        {"plainHttp", true}});
        CHECK(p.gamepad && p.keyboardMouse && !p.hid);
        CHECK(!p.plainHttp);
    }
    // Not an object: nothing.
    for (const QJsonValue& notAnObject :
         {QJsonValue(QJsonArray{true, true, true}), QJsonValue(QStringLiteral("all")),
          QJsonValue(true), QJsonValue(1), QJsonValue(QJsonValue::Null)}) {
        const QJsonObject cfg{{"inputPolicy", notAnObject}};
        CHECK(none(policyFromConfig(cfg)));
        CHECK(!policyGiven(cfg));
    }
    // Part of one: what it names, and nothing else.
    {
        const Policy p =
            policyFromConfig(QJsonObject{{"inputPolicy", QJsonObject{{"gamepad", true}}}});
        CHECK(p.gamepad && !p.keyboardMouse && !p.hid);
    }
    // A field that is not a JSON true grants nothing: a string, a number, null.
    {
        const Policy p = policyFromConfig(
            QJsonObject{{"inputPolicy", QJsonObject{{"gamepad", QStringLiteral("true")},
                                                    {"keyboardMouse", 1},
                                                    {"hid", QJsonValue(QJsonValue::Null)}}}});
        CHECK(none(p));
    }
}
