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
        "vsyncgrid",     "fpsstep",        "aroadnack",         "aroadack",   "codec_fallback",
        "cursorfollow"};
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
    // A level moved while it plays: its inputs follow, and nothing else opens.
    const QJsonObject all{{"gamepad", true}, {"keyboardMouse", true}, {"hid", true}};
    CHECK(!policyFromCommand(all, true).hid);
    CHECK(policyFromCommand(all, true).plainHttp);
    CHECK(!policyFromCommand(all, true).unrestricted());
    CHECK(!allowed("clipboardpaste", policyFromCommand(all, true)));
    CHECK(allowed("keydown", policyFromCommand(all, true)));
    CHECK(!allowed("keydown", policyFromCommand({{"gamepad", true}}, true)));
    CHECK(!allowed("gamepad", policyFromCommand({}, true)));
    CHECK(policyFromCommand(all, false).hid && policyFromCommand(all, false).unrestricted());
    CHECK(!policyFromCommand({{"plainHttp", true}}, false).plainHttp);
    CHECK(!policyFromCommand({}, false).hid && !policyFromCommand({}, false).keyboardMouse);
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

    SECTION("InputPolicy — the host logs a page codec fallback once, from a closed set");

    // Every player may say it: the owner, a TV, a guest who only watches.
    Policy viewOnly;
    viewOnly.gamepad = false;
    viewOnly.keyboardMouse = false;
    viewOnly.hid = false;
    CHECK(allowed("codec_fallback", owner));
    CHECK(allowed("codec_fallback", tv));
    CHECK(allowed("codec_fallback", viewOnly));
    CHECK(allowedPlainHttp("codec_fallback"));
    Policy tvViewOnly = viewOnly;
    tvViewOnly.plainHttp = true;
    CHECK(allowed("codec_fallback", tvViewOnly));

    // Asking where the host's pointer is, to draw it: about what a guest sees,
    // so a guest without the mouse may ask, on plain HTTP too.
    CHECK(allowed("cursorfollow", owner));
    CHECK(allowed("cursorfollow", viewOnly));
    CHECK(allowed("cursorfollow", tvViewOnly));
    CHECK(allowedPlainHttp("cursorfollow"));
    // While the pointer's mode itself stays with the mouse, and asking changes
    // nothing of what the guest may do: its mouse and keys stay refused.
    CHECK(!allowed("cursormode", viewOnly));
    for (const char* type :
         {"mousemove", "mousedown", "mouseup", "mousewheel", "keydown", "keyup", "textinput"}) {
        CHECK(allowed("cursorfollow", viewOnly));
        CHECK(!allowed(QString::fromLatin1(type), viewOnly));
        CHECK(!allowed(QString::fromLatin1(type), tvViewOnly));
    }

    // The line: the codecs the host streams, anything else as "other", HDR only
    // for a JSON true.
    CHECK(codecFallbackLine(QJsonObject{{"from", "hevc"}, {"to", "h264"}, {"hdr", false}}) ==
          QStringLiteral("hevc -> h264 SDR"));
    CHECK(codecFallbackLine(QJsonObject{{"from", "hevc"}, {"to", "av1"}, {"hdr", true}}) ==
          QStringLiteral("hevc -> av1 HDR"));
    CHECK(codecFallbackLine(QJsonObject{{"from", "av1"}, {"to", "h264"}}) ==
          QStringLiteral("av1 -> h264 SDR"));
    const QString odd = QString(4096, QLatin1Char('x')) + QStringLiteral("\n[Session] \x1b[31m");
    for (const QString& s : {odd, QStringLiteral("HEVC"), QStringLiteral("h264 "),
                             QStringLiteral(""), QStringLiteral("vp9")}) {
        const QString line = codecFallbackLine(QJsonObject{{"from", s}, {"to", s}});
        CHECK(line == QStringLiteral("other -> other SDR"));
    }
    // Wrong field types: no line at all.
    CHECK(codecFallbackLine(QJsonObject{}).isEmpty());
    CHECK(codecFallbackLine(QJsonObject{{"from", 1}, {"to", "h264"}}).isEmpty());
    CHECK(codecFallbackLine(QJsonObject{{"from", "hevc"}, {"to", QJsonArray{}}}).isEmpty());
    CHECK(codecFallbackLine(QJsonObject{{"from", "hevc"}, {"to", "h264"}, {"hdr", "true"}})
              .isEmpty());
    CHECK(codecFallbackLine(QJsonObject{{"from", "hevc"}, {"to", "h264"}, {"hdr", 1}}).isEmpty());

    // One line in a relay's life: the first message uses it up, malformed or not.
    {
        CodecFallbackLog log;
        const QJsonObject good{{"from", "hevc"}, {"to", "h264"}, {"hdr", false}};
        const auto first = log.take(good);
        CHECK(first.has_value() && *first == QStringLiteral("hevc -> h264 SDR"));
        CHECK(!log.take(good).has_value());
        CHECK(!log.take(good).has_value());
    }
    {
        CodecFallbackLog log;
        CHECK(!log.take(QJsonObject{{"from", 1}}).has_value());
        CHECK(!log.take(QJsonObject{{"from", "hevc"}, {"to", "h264"}}).has_value());
    }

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
         {"ping",         "inputstate",    "locksync",       "cursormode",        "requestidr",
          "request_idr",  "invalidateref", "framefloor",     "clientrefresh",     "clientbitrate",
          "clientfpscap", "clientstats",   "linkstats",      "decodequeue",       "vsyncgrid",
          "fpsstep",      "aroadnack",     "aroadack",       "gamepaddisconnect", "hidattach",
          "hiddetach",    "hidreply",      "uprobe",         "unblockinput",      "",
          "KEYDOWN",      "keydown ",      "codec_fallback", "cursorfollow"})
        CHECK(!InputActivity::isActivity(QString::fromLatin1(t)));

    // Noted, then read once: the worker's beat says it, then nothing until
    // somebody acts again.
    InputActivity::take();
    CHECK(!InputActivity::take());
    InputActivity::noteIfActivity(QStringLiteral("ping"));
    CHECK(!InputActivity::take());
    // A page's codec fallback keeps no session alive, whoever sends it.
    InputActivity::noteIfActivity(QStringLiteral("codec_fallback"));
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
