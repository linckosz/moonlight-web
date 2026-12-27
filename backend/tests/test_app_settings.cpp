/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 */
#include "test_framework.h"
#include "server/AppSettings.h"
#include "common/Edition.h"
#include "common/Logger.h"
#include "server/MultiSessionPin.h"

#include "mw/native/VideoPipeline.h"

#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDir>
#include <QSet>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
// Holds a file so that nobody else can read it, for as long as it lives, while
// it can still be replaced by a rename: a handle shared for delete only on
// Windows, no permissions elsewhere. held() is false where that does not stop
// this process (running as root).
class FileHold
{
public:
    explicit FileHold(const QString& path)
        : m_Path(path)
    {
#ifdef Q_OS_WIN
        m_Handle = CreateFileW(
            reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(path).utf16()), GENERIC_READ,
            FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
#else
        m_Perms = QFile::permissions(path);
        QFile::setPermissions(path, QFileDevice::Permissions{});
#endif
        QFile probe(path);
        m_Held = !probe.open(QIODevice::ReadOnly);
    }
    ~FileHold()
    {
#ifdef Q_OS_WIN
        if (m_Handle != INVALID_HANDLE_VALUE) CloseHandle(m_Handle);
#else
        QFile::setPermissions(m_Path, m_Perms);
#endif
    }
    bool held() const { return m_Held; }

private:
    QString m_Path;
    bool m_Held = false;
#ifdef Q_OS_WIN
    HANDLE m_Handle = INVALID_HANDLE_VALUE;
#else
    QFileDevice::Permissions m_Perms;
#endif
};
} // namespace

void run_app_settings_tests()
{
    SECTION("AppSettings: audio_source reads in its one form, all apps otherwise");
    CHECK_EQ(AppSettings::canonicalAudioSource("focused"), QString("focused"));
    CHECK_EQ(AppSettings::canonicalAudioSource("app:Discord.EXE"), QString("app:discord.exe"));
    for (const char* other :
         {"", "all", "Focused", "app:", "app:discord", "app:a\\b.exe", "app:a/b.exe"})
        CHECK_EQ(AppSettings::canonicalAudioSource(other), QString("all"));

    SECTION("AppSettings");

    QTemporaryDir tmp;
    CHECK(tmp.isValid());

    AppSettings s;
    // Redirect persistence to a hermetic temp file (m_FilePath is public).
    s.m_FilePath = tmp.path() + "/settings.json";
    CHECK_EQ(s.filePath(), s.m_FilePath);

    // Fallbacks when the file is empty / key absent.
    CHECK_EQ(s.httpPort(8080), quint16(8080));
    CHECK_EQ(s.httpsPort(8443), quint16(8443));
    // A fresh install's preset is Balanced (frontend/js/util/StreamPreset.js).
    CHECK_EQ(s.streamPreset(), QString("balanced"));

    // VDEXDEF (16/11/2026): a browser that never chose follows the admin's
    // box itself; the key an older server wrote false is ignored, then
    // dropped by the next change of the box.
    {
        CHECK(!s.virtualDisplayExclusive());
        CHECK(!s.virtualDisplayExclusiveInherited());
        QJsonObject obj = s.readAll();
        obj["virtual_display_exclusive"] = true;
        obj["virtual_display_exclusive_inherited"] = false;
        s.writeAll(obj);
        CHECK(s.virtualDisplayExclusiveInherited());
        s.setVirtualDisplayExclusive(true);
        CHECK(!s.readAll().contains("virtual_display_exclusive_inherited"));
        CHECK(s.virtualDisplayExclusiveInherited());
        s.setVirtualDisplayExclusive(false);
        CHECK(!s.virtualDisplayExclusiveInherited());
        obj = s.readAll();
        obj.remove("virtual_display_exclusive");
        s.writeAll(obj);
    }

    // Round-trips: numbers and ports.
    s.setHttpPort(80);
    CHECK_EQ(s.httpPort(1), quint16(80));
    s.setHttpsPort(443);
    CHECK_EQ(s.httpsPort(1), quint16(443));

    // The ports the listeners took are written, a fallback included; a port
    // from the command line is for its run only, and so is its fallback.
    s.keepListenerPorts(8080, false, 8443, false);
    CHECK_EQ(s.httpPort(1), quint16(8080));
    CHECK_EQ(s.httpsPort(1), quint16(8443));
    s.keepListenerPorts(48080, true, 48443, true);
    CHECK_EQ(s.httpPort(1), quint16(8080));
    CHECK_EQ(s.httpsPort(1), quint16(8443));
    s.keepListenerPorts(80, true, 443, false); // each port on its own
    CHECK_EQ(s.httpPort(1), quint16(8080));
    CHECK_EQ(s.httpsPort(1), quint16(443));
    s.keepListenerPorts(80, false, 0, false); // no HTTPS listener: its port stays
    CHECK_EQ(s.httpPort(1), quint16(80));
    CHECK_EQ(s.httpsPort(1), quint16(443));
    s.setStreamBitrate(30000);
    CHECK_EQ(s.streamBitrate(), 30000);
    s.setStreamHeight(1440);
    CHECK_EQ(s.streamHeight(), 1440);
    s.setStreamFps(120);
    CHECK_EQ(s.streamFps(), 120);
    // A file that holds a setting a preset holds, and names no preset, comes
    // from before presets: the browser reads which one its values are.
    CHECK_EQ(s.streamPreset(), QString());
    s.setStreamPreset("quality");
    CHECK_EQ(s.streamPreset(), QString("quality"));
    s.setStreamPreset("ultra");
    CHECK_EQ(s.streamPreset(), QString("quality"));
    // The preset Custom was left from, for its share of the Auto bitrate:
    // one of the three, never Custom; "" removes it.
    CHECK_EQ(s.streamBitratePreset(), QString());
    s.setStreamBitratePreset("performance");
    CHECK_EQ(s.streamBitratePreset(), QString("performance"));
    s.setStreamBitratePreset("custom");
    CHECK_EQ(s.streamBitratePreset(), QString());
    s.setStreamBitratePreset("quality");
    s.setStreamBitratePreset("");
    CHECK_EQ(s.streamBitratePreset(), QString());
    // The presets' own resolution rules are modes the file keeps.
    s.setStreamResolution("auto-balanced");
    CHECK_EQ(s.streamResolution(), QString("auto-balanced"));
    s.setStreamResolution("auto");

    // Video codec enum <-> string mapping.
    CHECK_EQ(AppSettings::videoCodecToString(VideoCodec::H264), QString("h264"));
    CHECK_EQ(AppSettings::videoCodecToString(VideoCodec::HEVC), QString("hevc"));
    CHECK_EQ(AppSettings::videoCodecToString(VideoCodec::AV1), QString("av1"));
    CHECK_EQ(AppSettings::videoCodecToString(VideoCodec::Auto), QString("auto"));
    CHECK(AppSettings::videoCodecFromString("av1") == VideoCodec::AV1);
    CHECK(AppSettings::videoCodecFromString("garbage") == VideoCodec::Auto);
    s.setVideoCodec(VideoCodec::HEVC);
    CHECK(s.videoCodec() == VideoCodec::HEVC);

    // Boolean round-trips.
    s.setGamingMode(true);
    CHECK_EQ(s.gamingMode(), true);
    s.setShowPerformanceStats(true);
    CHECK_EQ(s.showPerformanceStats(), true);
    CHECK_EQ(s.packetMarking(), true); // marked unless the admin unticks it
    s.setPacketMarking(false);
    CHECK_EQ(s.packetMarking(), false);
    CHECK_EQ(s.iceTcpPassive(), true);          // listens while the checks run, since 0.4.1
    CHECK_EQ(s.debugIceDropUdp(), false);       // a bench switch, never on by itself
    CHECK_EQ(s.debugDevStandardPorts(), false); // and so is this one
    CHECK_EQ(s.debugIceMuxRefuse(), false);     // and this one
    // The streams' shared ports and the router's TCP 443, on by default since
    // 0.5.0 on the systems where a real stream on them has been seen. What the
    // file says wins, and what is not a boolean asks for nothing.
    for (const bool onByDefault : {false, true}) {
        CHECK_EQ(AppSettings::iceUdpMuxChoice(QJsonValue(QJsonValue::Undefined), onByDefault),
                 onByDefault);
        CHECK_EQ(AppSettings::iceUdpMuxChoice(QJsonValue(true), onByDefault), true);
        CHECK_EQ(AppSettings::iceUdpMuxChoice(QJsonValue(false), onByDefault), false);
        for (const QJsonValue& odd :
             {QJsonValue(QJsonValue::Null), QJsonValue(QStringLiteral("true")), QJsonValue(1)}) {
            CHECK_EQ(AppSettings::iceUdpMuxChoice(odd, onByDefault), false);
        }
    }
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    const bool sharedByDefault = true;
#else
    const bool sharedByDefault = false;
#endif
    // Nothing in the file yet (the seed has not run): the system's default,
    // and reading never writes the keys.
    CHECK_EQ(s.iceUdpMux(), sharedByDefault);
    CHECK_EQ(s.iceTcp443(), sharedByDefault);
    {
        QFile f(s.m_FilePath);
        CHECK(f.open(QIODevice::ReadOnly));
        QJsonObject edited = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        CHECK(!edited.contains("ice_udp_mux"));
        CHECK(!edited.contains("ice_tcp_443"));
        CHECK(!edited.contains("debug_ice_mux_refuse"));
        const QByteArray asFound = QJsonDocument(edited).toJson();
        for (const bool asked : {true, false}) {
            edited["ice_udp_mux"] = asked;
            edited["ice_tcp_443"] = asked;
            CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QJsonDocument(edited).toJson());
            f.close();
            CHECK_EQ(s.iceUdpMux(), asked);
            CHECK_EQ(s.iceTcp443(), asked);
        }
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(asFound);
        f.close();
        CHECK_EQ(s.iceUdpMux(), sharedByDefault);
    }
    s.setHdrEnabled(true);
    CHECK_EQ(s.hdrEnabled(), true);
    s.setChroma444Enabled(true);
    CHECK_EQ(s.chroma444Enabled(), true);
    s.setUpnpEnabled(false);
    CHECK_EQ(s.upnpEnabled(), false);
    s.setAutoIpDetection(false);
    CHECK_EQ(s.autoIpDetection(), false);
    s.setInternetAccessEnabled(true);
    CHECK_EQ(s.internetAccessEnabled(), true);
    // A LAN-only instance reads it as off, whatever the file says.
    qputenv("MW_LAN_ONLY", "1");
    CHECK_EQ(s.internetAccessEnabled(), false);
    qunsetenv("MW_LAN_ONLY");
    CHECK_EQ(s.internetAccessEnabled(), true);
    s.setCertAuthEnabled(true);
    CHECK_EQ(s.certAuthEnabled(), true);

    // String round-trips.
    s.setStreamAspect("21:9");
    CHECK_EQ(s.streamAspect(), QString("21:9"));
    s.setVideoEnhancement("on");
    CHECK_EQ(s.videoEnhancement(), QString("on"));
    s.setVideoEnhancementAlgo("fsr1");
    CHECK_EQ(s.videoEnhancementAlgo(), QString("fsr1"));
    s.setStunServer("stun:example.org:3478");
    CHECK_EQ(s.stunServer(), QString("stun:example.org:3478"));
    s.setTransportMode("webrtc-dc-udp");
    CHECK_EQ(s.transportMode(), QString("webrtc-dc-udp"));

    // The picture chain of a native session (admin → Advanced): auto until
    // the admin picks one — Windows' names and Linux's, in any case, nothing
    // else. A refused value leaves the stored one in place, and a file edited
    // by hand to something else reads as the default, not as a chain that
    // does not exist.
    CHECK_EQ(s.nativeVideoPipeline(), QString("auto"));
    CHECK(s.setNativeVideoPipeline("Vulkan"));
    CHECK_EQ(s.nativeVideoPipeline(), QString("vulkan"));
    CHECK(s.setNativeVideoPipeline("vaapi"));
    CHECK_EQ(s.nativeVideoPipeline(), QString("vaapi"));
    CHECK(s.setNativeVideoPipeline("d3d12"));
    CHECK_EQ(s.nativeVideoPipeline(), QString("d3d12"));
    CHECK(s.setNativeVideoPipeline(" D3D11 "));
    CHECK_EQ(s.nativeVideoPipeline(), QString("d3d11"));
    CHECK(!s.setNativeVideoPipeline("d3d13"));
    CHECK(!s.setNativeVideoPipeline(""));
    CHECK_EQ(s.nativeVideoPipeline(), QString("d3d11"));
    {
        QFile f(s.m_FilePath);
        CHECK(f.open(QIODevice::ReadOnly));
        QJsonObject edited = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        edited["native_video_pipeline"] = "d3d10";
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(edited).toJson());
        f.close();
        CHECK_EQ(s.nativeVideoPipeline(), QString("auto"));
    }
    // What the worker is handed is what the engine reads: every name the
    // setting can answer parses on the native side, to the chain it names.
    {
        const struct
        {
            const char* stored;
            mw::native::VideoPipeline engine;
        } names[] = {{"auto", mw::native::VideoPipeline::Auto},
                     {"d3d11", mw::native::VideoPipeline::D3d11},
                     {"d3d12", mw::native::VideoPipeline::D3d12},
                     {"vaapi", mw::native::VideoPipeline::Vaapi},
                     {"vulkan", mw::native::VideoPipeline::Vulkan}};
        for (const auto& n : names) {
            CHECK(s.setNativeVideoPipeline(n.stored));
            mw::native::VideoPipeline parsed = mw::native::VideoPipeline::Auto;
            CHECK(mw::native::parseVideoPipeline(s.nativeVideoPipeline().toStdString(), parsed));
            CHECK(parsed == n.engine);
        }
    }
    // The native host's apps: none until some are set; stored trimmed with
    // server-made ids, refused whole when one entry is not valid — the file is
    // then left as it was — and an entry edited by hand into nonsense left out.
    {
        CHECK_EQ(s.hostApps().size(), 0);
        QJsonArray apps;
        apps.append(QJsonObject{{"name", "  RetroArch "}, {"command", " retroarch -f "}});
        apps.append(QJsonObject{{"name", "Heroic"}, {"command", "heroic --no-gui"}});
        QString why;
        CHECK(s.setHostApps(apps, &why));
        QJsonArray stored = s.hostApps();
        CHECK_EQ(stored.size(), 2);
        const QJsonObject retro = stored.at(0).toObject();
        CHECK_EQ(retro.value("name").toString(), QString("RetroArch"));
        CHECK_EQ(retro.value("command").toString(), QString("retroarch -f"));
        CHECK_EQ(retro.value("source").toString(), QString("user"));
        CHECK_EQ(retro.value("app_id").toInt(), AppSettings::kHostAppIdFirst);
        CHECK_EQ(retro.value("id").toString().size(), 36);
        CHECK_EQ(stored.at(1).toObject().value("app_id").toInt(), AppSettings::kHostAppIdFirst + 1);
        CHECK_EQ(s.hostApp(AppSettings::kHostAppIdFirst + 1).value("name").toString(),
                 QString("Heroic"));
        CHECK(s.hostApp(4242).isEmpty());

        QJsonArray bad = apps;
        bad.append(QJsonObject{{"name", "Two lines"}, {"command", "a\nb"}});
        CHECK(!s.setHostApps(bad, &why));
        CHECK(why.contains("one line"));
        QJsonArray unnamed;
        unnamed.append(QJsonObject{{"name", "   "}, {"command", "x"}});
        CHECK(!s.setHostApps(unnamed, &why));
        QJsonArray tooLong;
        tooLong.append(QJsonObject{{"name", QString(41, 'n')}, {"command", "x"}});
        CHECK(!s.setHostApps(tooLong, &why));
        QJsonArray tooMany;
        for (int i = 0; i <= AppSettings::kHostAppsMax; ++i)
            tooMany.append(QJsonObject{{"name", QString("App %1").arg(i)}, {"command", "x"}});
        CHECK(!s.setHostApps(tooMany, &why));
        CHECK_EQ(s.hostApps().size(), 2);

        // Removing the first keeps the second's card id, and a new one gets a
        // fresh id — never the removed one's. The page cannot set the server's
        // fields: a forged app_id, source or image is ignored.
        QJsonObject heroic = s.hostApps().at(1).toObject();
        heroic["app_id"] = 1;
        heroic["source"] = "steam";
        heroic["image"] = "0123456789abcdef";
        QJsonArray edited;
        edited.append(heroic);
        edited.append(QJsonObject{{"name", "New"}, {"command", "new"}, {"app_id", 5}});
        QStringList removed;
        CHECK(s.setHostApps(edited, &why, &removed));
        CHECK_EQ(removed.size(), 1);
        CHECK_EQ(removed.at(0), retro.value("id").toString());
        stored = s.hostApps();
        CHECK_EQ(stored.at(0).toObject().value("app_id").toInt(), AppSettings::kHostAppIdFirst + 1);
        CHECK_EQ(stored.at(0).toObject().value("source").toString(), QString("user"));
        CHECK(!stored.at(0).toObject().contains("image"));
        CHECK_EQ(stored.at(1).toObject().value("app_id").toInt(), AppSettings::kHostAppIdFirst + 2);

        // The image's hash is the server's to record.
        const QString heroicId = stored.at(0).toObject().value("id").toString();
        CHECK(s.setHostAppImage(heroicId, "0123456789abcdef"));
        CHECK_EQ(s.hostApps().at(0).toObject().value("image").toString(),
                 QString("0123456789abcdef"));
        CHECK(s.setHostAppImage(heroicId, QString()));
        CHECK(!s.hostApps().at(0).toObject().contains("image"));
        CHECK(!s.setHostAppImage("not-an-id", "0123456789abcdef"));

        // Hand-edited nonsense is left out.
        QFile f(s.m_FilePath);
        CHECK(f.open(QIODevice::ReadOnly));
        QJsonObject file = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        QJsonArray hand = file["host_apps"].toArray();
        hand.append(QJsonObject{{"name", "Hand-made"}});
        hand.append(QString("not an object"));
        file["host_apps"] = hand;
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(file).toJson());
        f.close();
        CHECK_EQ(s.hostApps().size(), 2);

        CHECK(s.setHostApps(QJsonArray(), &why));
        CHECK_EQ(s.hostApps().size(), 0);
    }
    // Launchers found on this PC: seeded once per version; a seeded card the
    // owner removes is dismissed, never seeded again, and can be restored.
    {
        QJsonArray found;
        found.append(QJsonObject{{"source", "steam"},
                                 {"name", "Steam Big Picture"},
                                 {"command", "steam://open/bigpicture"},
                                 {"quit_command", "steam://close/bigpicture"}});
        found.append(QJsonObject{{"source", "user"}, {"name", "Not a launcher"}, {"command", "x"}});
        QJsonArray added;
        CHECK(s.seedHostApps(found, "0.4.0", &added));
        CHECK_EQ(added.size(), 1);
        CHECK_EQ(s.hostApps().size(), 1);
        const QJsonObject steam = s.hostApps().at(0).toObject();
        CHECK_EQ(steam.value("source").toString(), QString("steam"));
        CHECK_EQ(steam.value("quit_command").toString(), QString("steam://close/bigpicture"));
        // Same version: nothing more, even a launcher found since.
        CHECK(!s.seedHostApps(found, "0.4.0", &added));

        // Renamed by the owner, it stays the Steam card.
        QJsonArray renamed;
        QJsonObject mine = steam;
        mine["name"] = "Big Picture";
        renamed.append(mine);
        QString why;
        CHECK(s.setHostApps(renamed, &why));
        CHECK_EQ(s.hostApps().at(0).toObject().value("source").toString(), QString("steam"));
        CHECK_EQ(s.hostApps().at(0).toObject().value("quit_command").toString(),
                 QString("steam://close/bigpicture"));

        // Removed: dismissed, and the next version leaves it out.
        CHECK(s.setHostApps(QJsonArray(), &why));
        CHECK_EQ(s.hostAppsDismissed(), QStringList{"steam"});
        added = QJsonArray();
        CHECK(s.seedHostApps(found, "0.4.1", &added));
        CHECK_EQ(added.size(), 0);
        CHECK_EQ(s.hostApps().size(), 0);

        // Restored at the owner's request: back, with a new card id.
        const QJsonObject back = s.restoreHostApp(found.at(0).toObject(), &why);
        CHECK(!back.isEmpty());
        CHECK(back.value("app_id").toInt() > steam.value("app_id").toInt());
        CHECK(s.hostAppsDismissed().isEmpty());
        CHECK(s.restoreHostApp(found.at(0).toObject(), &why).isEmpty());
        CHECK(why.contains("already"));
        CHECK(s.setHostApps(QJsonArray(), &why));
    }
    // The betas' gamescope_apps move to host_apps, keeping their card ids.
    {
        QFile f(s.m_FilePath);
        CHECK(f.open(QIODevice::ReadOnly));
        QJsonObject file = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        file.remove("host_apps");
        QJsonArray old;
        old.append(QJsonObject{{"name", "RetroArch"}, {"command", "retroarch"}});
        old.append(QJsonObject{{"name", "Lutris"}, {"command", "lutris"}});
        file["gamescope_apps"] = old;
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(file).toJson());
        f.close();
        s.migrateHostApps();
        const QJsonArray moved = s.hostApps();
        CHECK_EQ(moved.size(), 2);
        CHECK_EQ(moved.at(0).toObject().value("app_id").toInt(), 1100);
        CHECK_EQ(moved.at(1).toObject().value("app_id").toInt(), 1101);
        CHECK_EQ(moved.at(1).toObject().value("name").toString(), QString("Lutris"));
        CHECK(!s.readAll().contains("gamescope_apps"));
        s.migrateHostApps(); // idempotent
        CHECK_EQ(s.hostApps().size(), 2);
        QString why;
        CHECK(s.setHostApps(QJsonArray(), &why));
    }

    s.setUniqueId("abcd1234");
    CHECK_EQ(s.uniqueId(), QString("abcd1234"));

    // The desktop portal's consent. Empty until one is granted — that emptiness
    // is what makes the very first session raise a dialog, so it is the answer
    // this getter has to give on a fresh install, not a placeholder.
    CHECK_EQ(s.portalRestoreToken(), QString());
    s.setPortalRestoreToken("portal-token-1");
    CHECK_EQ(s.portalRestoreToken(), QString("portal-token-1"));
    // Stored verbatim, never parsed: the token means something to the portal
    // that issued it and to nothing else, so anything it hands back survives
    // the round trip unchanged.
    s.setPortalRestoreToken("a/b+c=~ \xC3\xA9");
    CHECK_EQ(s.portalRestoreToken(), QString::fromUtf8("a/b+c=~ \xC3\xA9"));
    // Re-granted: a portal that asked again wins over what was remembered.
    s.setPortalRestoreToken("portal-token-2");
    CHECK_EQ(s.portalRestoreToken(), QString("portal-token-2"));
    // Writing the same value again is a no-op, not a rewrite of server.json:
    // every session on the portal route would otherwise touch the file for a
    // token that did not change. Proved by re-writing the very same object by
    // hand in COMPACT form — writeAll() always indents, so a file that gained
    // newlines is a file that was written.
    {
        QFile f(s.m_FilePath);
        CHECK(f.open(QIODevice::ReadOnly));
        const QJsonObject same = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(same).toJson(QJsonDocument::Compact));
        f.close();

        s.setPortalRestoreToken("portal-token-2");
        CHECK(f.open(QIODevice::ReadOnly));
        CHECK(!f.readAll().contains('\n'));
        f.close();
        CHECK_EQ(s.portalRestoreToken(), QString("portal-token-2"));

        // The positive control, without which the check above passes for a
        // getter that does nothing at all: a DIFFERENT token does write.
        s.setPortalRestoreToken("portal-token-3");
        CHECK(f.open(QIODevice::ReadOnly));
        CHECK(f.readAll().contains('\n'));
        f.close();
        CHECK_EQ(s.portalRestoreToken(), QString("portal-token-3"));
    }

    // The display rates the capture did not hold (vddmatch): none on a fresh
    // install; one per GPU and rate; the same refusal again counts one more
    // in a row and is dated anew; a retry that holds clears it; another app
    // version's entries go with the next refusal.
    CHECK_EQ(s.vddMatchRefused().size(), 0);
    CHECK_EQ(s.addVddMatchRefusal("GPU A", 330000, "1.0", 1000), 1);
    s.addVddMatchRefusal("GPU A", 288000, "1.0", 1000);
    s.addVddMatchRefusal("GPU B", 330000, "1.0", 1000);
    CHECK_EQ(s.addVddMatchRefusal("GPU A", 330000, "1.0", 5000), 2);
    CHECK_EQ(s.vddMatchRefused().size(), 3);
    {
        const QJsonObject again = s.vddMatchRefused().at(2).toObject();
        CHECK_EQ(again.value("gpu").toString(), QString("GPU A"));
        CHECK_EQ(again.value("milli_hz").toInt(), 330000);
        CHECK_EQ(again.value("version").toString(), QString("1.0"));
        CHECK_EQ(again.value("at").toInteger(), 5000);
        CHECK_EQ(again.value("count").toInt(), 2);
    }
    CHECK_EQ(s.vddMatchRefused().at(0).toObject().value("count").toInt(), 1);
    s.clearVddMatchRefusal("GPU A", 330000);
    CHECK_EQ(s.vddMatchRefused().size(), 2);
    CHECK_EQ(s.addVddMatchRefusal("GPU A", 330000, "1.0", 9000), 1);
    s.clearVddMatchRefusal("GPU C", 330000);
    CHECK_EQ(s.vddMatchRefused().size(), 3);
    CHECK_EQ(s.addVddMatchRefusal("GPU A", 0, "1.0", 9000), 0);
    CHECK_EQ(s.vddMatchRefused().size(), 3);
    s.addVddMatchRefusal("GPU A", 330000, "1.1", 9000);
    CHECK_EQ(s.vddMatchRefused().size(), 1);
    CHECK_EQ(s.vddMatchRefused().at(0).toObject().value("version").toString(), QString("1.1"));
    for (int hz = 241; hz < 251; ++hz)
        s.addVddMatchRefusal("GPU A", hz * 1000, "1.1", 9000);
    CHECK_EQ(s.vddMatchRefused().size(), 8);
    CHECK_EQ(s.vddMatchRefused().at(7).toObject().value("milli_hz").toInt(), 250000);
    // The other settings were left alone.
    CHECK_EQ(s.portalRestoreToken(), QString("portal-token-3"));

    s.setPublicIp("1.2.3.4");
    CHECK_EQ(s.publicIp(), QString("1.2.3.4"));
    s.setCertPem("MW_CERT_PEM");
    CHECK_EQ(s.certPem(), QString("MW_CERT_PEM"));
    s.setCertKey("MW_CERT_KEY");
    CHECK_EQ(s.certKey(), QString("MW_CERT_KEY"));
    s.setCertificateToken("token-xyz");
    CHECK_EQ(s.certificateToken(), QString("token-xyz"));

    // HMAC key (Base64 binary) round-trip.
    QByteArray key("\x01\x02\x03\x04binarykey", 13);
    s.setHmacKey(key);
    CHECK_EQ(s.hmacKey(), key);

    // domain(): a stored FQDN is a user-owned domain and must survive verbatim.
    // Everything else resolves to nothing — this host registers no name, and
    // handing out a sub-domain nothing points at would poison the Host-header
    // trust and every entry-point URL.
    qputenv("MW_DOMAIN", "example.test");
    s.setUniqueId("abcd1234");
    s.setDomain("MW_DOMAIN");
    CHECK_EQ(s.domain(), QString());
    s.setDomain("my.host.example.com");
    CHECK_EQ(s.domain(), QString("my.host.example.com"));
    // A stored value that is not a valid FQDN is not a domain at all.
    s.setDomain("nodot");
    CHECK_EQ(s.domain(), QString());
    // The name a pre-0.3 install registered is excluded by name: it is left in
    // server.json on every upgraded machine, and it is not the user's.
    s.setDomain("abcd1234.example.test");
    CHECK_EQ(s.domain(), QString());
    s.setDomain("MW_DOMAIN");
    qunsetenv("MW_DOMAIN");

    // Consent record: versioned since the DNS mechanism started retiring. A
    // fresh write carries version 2 + the mechanism it was worded for; the
    // version reader maps "no record" to 0 (a legacy record without the field
    // reads as 1, the DNS-era wording).
    CHECK_EQ(s.internetConsentVersion(), 0);
    s.setInternetConsent("agreement text", "admin", "rendezvous");
    CHECK_EQ(s.internetConsentVersion(), 2);
    CHECK_EQ(s.internetConsent().value("mechanism").toString(), QString("rendezvous"));
    CHECK_EQ(s.internetConsent().value("source").toString(), QString("admin"));

    // ── Statistics reporting ──────────────────────────────────────────────
    // On unless someone says otherwise. Neither census carries a field that
    // identifies anyone, so the switch is the whole rule: no question is put,
    // and an unanswered machine is a reporting machine.
    CHECK_EQ(s.metricsConsentDecision(), QString());
    CHECK(s.sessionMetricsAllowed());
    CHECK(s.updateRelayAllowed());

    // One answer, both censuses: the disclosure describes them as one thing.
    s.setMetricsReporting(false);
    CHECK(!s.sessionMetricsAllowed());
    CHECK(!s.updateRelayAllowed());
    s.setMetricsReporting(true);
    CHECK(s.sessionMetricsAllowed());
    CHECK(s.updateRelayAllowed());

    // The switch and a hand-edited server.json are the same control, and
    // each key still silences its own census alone.
    {
        QJsonObject obj = s.readAll();
        obj["session_metrics_enabled"] = false;
        s.writeAll(obj);
        CHECK(!s.sessionMetricsAllowed());
        CHECK(s.updateRelayAllowed()); // the other switch is untouched
        obj = s.readAll();
        obj["session_metrics_enabled"] = true;
        s.writeAll(obj);
    }

    // ── Statistics consent, dormant ───────────────────────────────────────
    // The machinery still records what it is given — wording, entry point,
    // timestamp, version — and still refuses to let an answer given to a
    // narrower question cover a wider one. What it no longer does is decide
    // anything: a refusal recorded by an older version does not silence a
    // machine, and a grant does not speak for it either.
    s.setMetricsConsent(false, "the wording that was displayed", "banner");
    CHECK_EQ(s.metricsConsentDecision(), QString("denied"));
    CHECK(s.sessionMetricsAllowed());
    CHECK(s.updateRelayAllowed());

    s.setMetricsConsent(true, "the wording that was displayed", "banner");
    CHECK_EQ(s.metricsConsentDecision(), QString("granted"));
    // The record has to say what was agreed to, and when.
    CHECK_EQ(s.metricsConsent().value("message").toString(),
             QString("the wording that was displayed"));
    CHECK_EQ(s.metricsConsent().value("source").toString(), QString("banner"));
    CHECK(!s.metricsConsent().value("at").toString().isEmpty());

    // An answer given to an older, narrower wording still reads as unasked, so
    // the day this goes back in the path it asks again instead of inheriting.
    {
        QJsonObject obj = s.readAll();
        QJsonObject consent = obj["metrics_consent"].toObject();
        consent["version"] = AppSettings::kMetricsConsentVersion - 1;
        obj["metrics_consent"] = consent;
        s.writeAll(obj);
        CHECK_EQ(s.metricsConsentDecision(), QString());
        // …and still reports, because the switch is what decides.
        CHECK(s.sessionMetricsAllowed());
        CHECK(s.updateRelayAllowed());
    }

    // Documented file-only defaults are idempotently seeded.
    s.seedDocumentedDefaults();
    s.audioTimeStretch(); // exercised (value documented as true by default)
    CHECK(s.readAll().contains("native_host_enabled"));

    // The shared ports and TCP 443 are never seeded: absent after the seed,
    // they follow the code's default, and the owner's word wins over it.
    {
        CHECK(!s.readAll().contains("ice_udp_mux"));
        CHECK(!s.readAll().contains("ice_tcp_443"));
        CHECK_EQ(s.iceUdpMux(), sharedByDefault);
        CHECK_EQ(s.iceTcp443(), sharedByDefault);
        QJsonObject obj = s.readAll();
        for (const bool asked : {false, true}) {
            obj["ice_udp_mux"] = asked;
            obj["ice_tcp_443"] = asked;
            s.writeAll(obj);
            s.seedDocumentedDefaults();
            CHECK_EQ(s.iceUdpMux(), asked);
            CHECK_EQ(s.iceTcp443(), asked);
        }
        obj["ice_tcp_443"] = "yes";
        s.writeAll(obj);
        s.seedDocumentedDefaults();
        CHECK(!s.iceTcp443()); // not a wish, and not taken back by a seed
        CHECK(s.readAll().value("ice_tcp_443").isString());
        obj.remove("ice_udp_mux");
        obj.remove("ice_tcp_443");
        s.writeAll(obj);
        s.seedDocumentedDefaults();
        CHECK(!s.readAll().contains("ice_udp_mux"));
        CHECK(!s.readAll().contains("ice_tcp_443"));
    }

    // The admin page's box of the router's ports (setRouterSwitches): a
    // ticked box on a system whose default is on takes its key out of the
    // file, so it stays unseeded; an unticked one writes false; elsewhere a
    // ticked one writes true. UPnP is written as asked. What is not asked is
    // left as it is, "ice_tcp_443" always: no switch writes it any more.
    {
        using RS = AppSettings::RouterSwitches;
        CHECK_EQ(AppSettings::sharedPortsByDefault(), sharedByDefault);
        for (const bool onByDefault : {true, false}) {
            QJsonObject obj{{"other", 7}, {"ice_tcp_443", false}};
            AppSettings::applyRouterSwitches(obj, RS{std::nullopt, false}, onByDefault);
            CHECK(obj.value("ice_udp_mux").isBool() && !obj.value("ice_udp_mux").toBool());
            AppSettings::applyRouterSwitches(obj, RS{std::nullopt, true}, onByDefault);
            if (onByDefault)
                CHECK(!obj.contains("ice_udp_mux"));
            else
                CHECK(obj.value("ice_udp_mux") == QJsonValue(true));
            AppSettings::applyRouterSwitches(obj, RS{false, std::nullopt}, onByDefault);
            CHECK(obj.value("upnp_enabled") == QJsonValue(false));
            CHECK(obj.value("ice_tcp_443") == QJsonValue(false)); // typed by hand: kept
            CHECK(obj.value("other") == QJsonValue(7));
            CHECK(!obj.contains("debug_dev_standard_ports"));
            CHECK(!obj.contains("debug_ice_mux_refuse"));
        }
        // Through the file: untick then tick again leaves no key behind on a
        // system whose default is on, and the getter follows. Absent, the key
        // of 443 says what the system's default says.
        s.setRouterSwitches(RS{std::nullopt, false});
        CHECK(!s.iceUdpMux());
        s.setRouterSwitches(RS{std::nullopt, true});
        CHECK(s.iceUdpMux());
        CHECK_EQ(s.readAll().contains("ice_udp_mux"), !sharedByDefault);
        CHECK(!s.readAll().contains("ice_tcp_443"));
        CHECK_EQ(s.iceTcp443(), sharedByDefault);
    }

    // keyboard_layout_fidelity: three values, "auto" by default. A boolean from
    // 0.4.0 or before cannot tell a choice from the seed (false since 19/09),
    // so false moves to the new default, and true to the value that keeps its
    // meaning; the file is rewritten once, and an owner's word is kept.
    {
        QJsonObject obj = s.readAll();
        CHECK_EQ(obj.value("keyboard_layout_fidelity").toString(), QString("auto"));
        CHECK_EQ(s.keyboardLayoutFidelity(), QString("auto"));
        obj["keyboard_layout_fidelity"] = false;
        s.writeAll(obj);
        CHECK_EQ(s.keyboardLayoutFidelity(), QString("auto")); // read before any migration
        s.seedDocumentedDefaults();
        CHECK_EQ(s.readAll().value("keyboard_layout_fidelity").toString(), QString("auto"));
        obj["keyboard_layout_fidelity"] = true;
        s.writeAll(obj);
        CHECK_EQ(s.keyboardLayoutFidelity(), QString("always"));
        s.seedDocumentedDefaults();
        CHECK_EQ(s.readAll().value("keyboard_layout_fidelity").toString(), QString("always"));
        obj["keyboard_layout_fidelity"] = "never";
        s.writeAll(obj);
        s.seedDocumentedDefaults();
        CHECK_EQ(s.keyboardLayoutFidelity(), QString("never"));
        obj["keyboard_layout_fidelity"] = " Always ";
        s.writeAll(obj);
        CHECK_EQ(s.keyboardLayoutFidelity(), QString("always"));
        obj["keyboard_layout_fidelity"] = "sometimes";
        s.writeAll(obj);
        CHECK_EQ(s.keyboardLayoutFidelity(), QString("auto"));
        obj["keyboard_layout_fidelity"] = 1;
        s.writeAll(obj);
        s.seedDocumentedDefaults();
        CHECK_EQ(s.readAll().value("keyboard_layout_fidelity").toString(), QString("auto"));
    }

    // The host's administrator windows stay closed to invited players unless
    // the owner wrote a real true: seeded as false so it can be found, absent
    // reads as false, and nothing short of a JSON true opens them.
    {
        CHECK(s.readAll().contains("share_guests_admin_windows"));
        CHECK_EQ(s.readAll().value("share_guests_admin_windows").toBool(true), false);
        CHECK(!s.shareGuestsAdminWindows());
        QJsonObject obj = s.readAll();
        obj["share_guests_admin_windows"] = true;
        s.writeAll(obj);
        CHECK(s.shareGuestsAdminWindows());
        // The seed never takes the owner's choice back.
        s.seedDocumentedDefaults();
        CHECK(s.shareGuestsAdminWindows());
        obj["share_guests_admin_windows"] = "true";
        s.writeAll(obj);
        CHECK(!s.shareGuestsAdminWindows());
        obj["share_guests_admin_windows"] = 1;
        s.writeAll(obj);
        CHECK(!s.shareGuestsAdminWindows());
        obj.remove("share_guests_admin_windows");
        s.writeAll(obj);
        CHECK(!s.shareGuestsAdminWindows());
        s.seedDocumentedDefaults();
    }

    // A booth lets no guest in unless the owner wrote a real true (issue #40):
    // seeded as false, absent reads as false, a string or 1 is not a decision.
    {
        CHECK(s.readAll().contains("share_in_booth_mode"));
        CHECK_EQ(s.readAll().value("share_in_booth_mode").toBool(true), false);
        CHECK(!s.shareInBoothMode());
        QJsonObject obj = s.readAll();
        obj["share_in_booth_mode"] = true;
        s.writeAll(obj);
        CHECK(s.shareInBoothMode());
        s.seedDocumentedDefaults();
        CHECK(s.shareInBoothMode());
        obj["share_in_booth_mode"] = "true";
        s.writeAll(obj);
        CHECK(!s.shareInBoothMode());
        obj["share_in_booth_mode"] = 1;
        s.writeAll(obj);
        CHECK(!s.shareInBoothMode());
        obj.remove("share_in_booth_mode");
        s.writeAll(obj);
        CHECK(!s.shareInBoothMode());
        s.seedDocumentedDefaults();
    }

    // Several devices on one stream (issue #68): on when absent (seeded true),
    // off on a real false or any value that is not a bool, no PIN
    // unless the stream join PIN exists and is on (below), everyone at full
    // unless one of the four levels is
    // named (anything else: viewer), and the idle timeout at 30 minutes
    // unless a whole number from 0 to 1440 is.
    {
        QJsonObject obj = s.readAll();
        CHECK(obj.contains("multi_session_enabled"));
        CHECK(obj.contains("multi_session_pin"));
        CHECK(obj.contains("multi_session_level"));
        CHECK(obj.contains("session_idle_timeout_minutes"));
        CHECK(obj.value("multi_session_enabled") == QJsonValue(true));
        CHECK(s.multiSessionEnabled());
        CHECK(s.multiSessionPin().isEmpty());
        CHECK(s.multiSessionLevel() == QStringLiteral("full"));
        CHECK_EQ(s.sessionIdleTimeoutMinutes(), 30);

        obj["multi_session_enabled"] = false;
        s.writeAll(obj);
        CHECK(!s.multiSessionEnabled());
        s.seedDocumentedDefaults(); // a seed never undoes the owner's word
        CHECK(!s.multiSessionEnabled());
        CHECK(s.readAll().value("multi_session_enabled") == QJsonValue(false));
        s.seedDocumentedDefaults(); // nor does the next start
        CHECK(!s.multiSessionEnabled());
        for (const QJsonValue notBool :
             {QJsonValue(QStringLiteral("true")), QJsonValue(1), QJsonValue()}) {
            obj["multi_session_enabled"] = notBool;
            s.writeAll(obj);
            CHECK(!s.multiSessionEnabled());
        }
        obj["multi_session_enabled"] = true;
        s.writeAll(obj);
        CHECK(s.multiSessionEnabled());

        // The stream join PIN: hidden by default, its switch on, no code
        // until it exists.
        CHECK(obj.value("multi_session_pin") == QJsonValue(false));
        CHECK(obj.value("multi_session_pin_enabled") == QJsonValue(true));
        CHECK(!obj.contains("multi_session_pin_code"));
        CHECK(!s.multiSessionPinShown());
        CHECK(s.multiSessionPinEnabled());
        CHECK(s.multiSessionPin().isEmpty());

        // Shown: the next start draws a code of four digits and keeps it.
        obj["multi_session_enabled"] = true;
        obj["multi_session_pin"] = true;
        s.writeAll(obj);
        s.seedDocumentedDefaults();
        obj = s.readAll();
        const QString drawn = s.multiSessionPinCode();
        CHECK(AppSettings::isMultiSessionPin(drawn));
        CHECK(obj.value("multi_session_pin_code").toString() == drawn);
        CHECK(s.multiSessionPin() == drawn);
        s.seedDocumentedDefaults(); // kept across restarts
        CHECK(s.multiSessionPinCode() == drawn);

        // Each of the three switches closes it; multi_session_enabled too.
        s.setMultiSessionPinEnabled(false);
        CHECK(!s.multiSessionPinEnabled());
        CHECK(s.multiSessionPin().isEmpty());
        CHECK(s.multiSessionPinCode() == drawn); // the code stays
        s.setMultiSessionPinEnabled(true);
        CHECK(s.multiSessionPin() == drawn);
        obj = s.readAll();
        obj["multi_session_enabled"] = false;
        s.writeAll(obj);
        CHECK(s.multiSessionPin().isEmpty());
        obj["multi_session_enabled"] = true;
        obj["multi_session_pin"] = false;
        s.writeAll(obj);
        CHECK(s.multiSessionPin().isEmpty());
        obj["multi_session_pin"] = true;
        s.writeAll(obj);

        // Only a real false turns the switch off; only a real true shows it.
        for (const QJsonValue notFalse : {QJsonValue(QStringLiteral("false")), QJsonValue(0)}) {
            obj["multi_session_pin_enabled"] = notFalse;
            s.writeAll(obj);
            CHECK(s.multiSessionPinEnabled());
            CHECK(s.multiSessionPin() == drawn);
        }
        obj["multi_session_pin_enabled"] = true;
        for (const QJsonValue notTrue : {QJsonValue(QStringLiteral("true")), QJsonValue(1)}) {
            obj["multi_session_pin"] = notTrue;
            s.writeAll(obj);
            CHECK(!s.multiSessionPinShown());
            CHECK(s.multiSessionPin().isEmpty());
        }
        obj["multi_session_pin"] = true;

        // A code out of shape while it runs: a PIN that nothing typed matches,
        // never no PIN; the admin route draws a new one (ensure…).
        for (const QJsonValue bad :
             {QJsonValue(QStringLiteral("482")), QJsonValue(QStringLiteral("48213")),
              QJsonValue(QStringLiteral("48a1")), QJsonValue(QStringLiteral("482 ")),
              QJsonValue(4821), QJsonValue(true)}) {
            obj["multi_session_pin_code"] = bad;
            s.writeAll(obj);
            CHECK(!s.multiSessionPin().isEmpty());
            CHECK(!MultiSessionPin::wellFormed(s.multiSessionPin()));
            CHECK(s.multiSessionPinCode().isEmpty());
        }
        obj.remove("multi_session_pin_code");
        s.writeAll(obj);
        CHECK(!s.multiSessionPin().isEmpty());
        CHECK(!MultiSessionPin::wellFormed(s.multiSessionPin()));
        const QString ensured = s.ensureMultiSessionPinCode();
        CHECK(AppSettings::isMultiSessionPin(ensured));
        CHECK(s.multiSessionPin() == ensured);
        CHECK(s.ensureMultiSessionPinCode() == ensured); // drawn once

        // Regenerate: a new code, stored.
        QSet<QString> codes{ensured};
        for (int i = 0; i < 8; ++i)
            codes.insert(s.regenerateMultiSessionPin());
        CHECK(codes.size() > 1);
        CHECK(AppSettings::isMultiSessionPin(s.multiSessionPinCode()));
        CHECK(s.multiSessionPin() == s.multiSessionPinCode());

        // One PIN for the server unless the file says "stream", that word
        // exactly; the next start puts anything else back to "server".
        obj = s.readAll();
        CHECK(obj.value("multi_session_pin_mode") == QJsonValue(QStringLiteral("server")));
        CHECK(!s.multiSessionPinPerStream());
        obj["multi_session_pin_mode"] = QStringLiteral("stream");
        s.writeAll(obj);
        CHECK(s.multiSessionPinPerStream());
        s.seedDocumentedDefaults();
        CHECK(s.multiSessionPinPerStream());
        for (const QJsonValue bad : {QJsonValue(QStringLiteral("Stream")), QJsonValue(true),
                                     QJsonValue(QString()), QJsonValue()}) {
            obj["multi_session_pin_mode"] = bad;
            s.writeAll(obj);
            CHECK(!s.multiSessionPinPerStream());
            s.seedDocumentedDefaults();
            CHECK(s.readAll().value("multi_session_pin_mode") ==
                  QJsonValue(QStringLiteral("server")));
        }

        // Four ASCII digits exactly, zeros kept.
        CHECK(AppSettings::isMultiSessionPin(QStringLiteral("0000")));
        CHECK(AppSettings::isMultiSessionPin(QStringLiteral("0427")));
        for (const char* bad : {"", "427", "04271", "427 ", " 427", "42a7"})
            CHECK(!AppSettings::isMultiSessionPin(QString::fromLatin1(bad)));
        // Digits of another script are not ASCII digits.
        const QString arabicIndic =
            QString(QChar(0x0664)) + QChar(0x0662) + QChar(0x0667) + QChar(0x0660);
        CHECK(!AppSettings::isMultiSessionPin(arabicIndic));
        for (int i = 0; i < 200; ++i)
            CHECK(AppSettings::isMultiSessionPin(AppSettings::drawMultiSessionPin()));

        obj = s.readAll();
        obj["multi_session_pin"] = false;
        obj.remove("multi_session_pin_code");
        s.writeAll(obj);

        for (const char* level : {"viewer", "gamer", "desktop", "full"}) {
            obj["multi_session_level"] = QString::fromLatin1(level);
            s.writeAll(obj);
            CHECK(s.multiSessionLevel() == QString::fromLatin1(level));
        }
        for (const QJsonValue bad :
             {QJsonValue(QStringLiteral("Full")), QJsonValue(QStringLiteral("admin")),
              QJsonValue(QString()), QJsonValue(3), QJsonValue(true)}) {
            obj["multi_session_level"] = bad;
            s.writeAll(obj);
            CHECK(s.multiSessionLevel() == QStringLiteral("viewer"));
        }

        for (const int m : {0, 1, 30, 1440}) {
            obj["session_idle_timeout_minutes"] = m;
            s.writeAll(obj);
            CHECK_EQ(s.sessionIdleTimeoutMinutes(), m);
        }
        for (const QJsonValue bad : {QJsonValue(-1), QJsonValue(1441), QJsonValue(2.5),
                                     QJsonValue(QStringLiteral("0")), QJsonValue(false)}) {
            obj["session_idle_timeout_minutes"] = bad;
            s.writeAll(obj);
            CHECK_EQ(s.sessionIdleTimeoutMinutes(), 30);
        }

        obj.remove("multi_session_enabled");
        obj.remove("multi_session_pin");
        obj.remove("multi_session_pin_enabled");
        obj.remove("multi_session_level");
        obj.remove("session_idle_timeout_minutes");
        s.writeAll(obj);
        CHECK(s.multiSessionEnabled());
        CHECK(s.multiSessionPin().isEmpty());
        CHECK(!s.multiSessionPinShown());
        CHECK(s.multiSessionPinEnabled());
        CHECK(s.multiSessionLevel() == QStringLiteral("full"));
        CHECK_EQ(s.sessionIdleTimeoutMinutes(), 30);
        s.seedDocumentedDefaults();
        CHECK(s.readAll().value("multi_session_enabled") == QJsonValue(true));
    }

    // The stream PIN's keys of 0.5.0 leave the file at the next start, and
    // nothing of them is carried over: a file of 0.5.0 has no
    // multi_session_enabled, which takes its own default, on.
    {
        QJsonObject obj = s.readAll();
        obj.remove("multi_session_enabled");
        obj["booth_stream_pin"] = true;
        obj["booth_join_level"] = QStringLiteral("full");
        obj["booth_takeover_idle_minutes"] = 5;
        s.writeAll(obj);
        s.seedDocumentedDefaults();
        const QJsonObject after = s.readAll();
        CHECK(!after.contains("booth_stream_pin"));
        CHECK(!after.contains("booth_join_level"));
        CHECK(!after.contains("booth_takeover_idle_minutes"));
        CHECK(s.multiSessionEnabled());
        CHECK(after.value("multi_session_enabled") == QJsonValue(true));
        // The others are kept, share_in_booth_mode among them.
        CHECK(after.contains("share_in_booth_mode"));
    }

    // Its log lines name the file actually read, as --config may give
    // another than server.json.
    {
        AppSettings other;
        other.m_FilePath = tmp.path() + "/my-config.json";
        other.writeAll(QJsonObject{{"booth_stream_pin", true},
                                   {"multi_session_pin", "12345"},
                                   {"multi_session_pin_enabled", "67890"}});
        QStringList lines;
        Logger::instance()->setTap(
            [&lines](Logger::Level, const QString& line) { lines.append(line); });
        other.seedDocumentedDefaults();
        Logger::instance()->setTap({});
        const auto said = [&lines](const QString& start) {
            for (const QString& line : lines)
                if (line.startsWith(start)) return true;
            return false;
        };
        CHECK(said(QStringLiteral("my-config.json: booth_stream_pin, booth_join_level and ")));
        CHECK(said(QStringLiteral("my-config.json: multi_session_pin is not true or false")));
        CHECK(
            said(QStringLiteral("my-config.json: multi_session_pin_enabled is not true or false")));
        // Never a value as written.
        for (const QString& line : lines) {
            CHECK(!line.contains(QStringLiteral("12345")));
            CHECK(!line.contains(QStringLiteral("67890")));
        }
        const QJsonObject after = other.readAll();
        CHECK(after.value("multi_session_pin") == QJsonValue(false));
        CHECK(after.value("multi_session_pin_enabled") == QJsonValue(true));
        CHECK(!after.contains("multi_session_pin_code"));

        // Shown, with a code out of shape: a new one is drawn, said without
        // either value.
        other.writeAll(
            QJsonObject{{"multi_session_pin", true}, {"multi_session_pin_code", "98765"}});
        lines.clear();
        Logger::instance()->setTap(
            [&lines](Logger::Level, const QString& line) { lines.append(line); });
        other.seedDocumentedDefaults();
        Logger::instance()->setTap({});
        CHECK(said(QStringLiteral("my-config.json: multi_session_pin_code is not four digits")));
        const QString code = other.multiSessionPinCode();
        CHECK(AppSettings::isMultiSessionPin(code));
        for (const QString& line : lines) {
            CHECK(!line.contains(QStringLiteral("98765")));
            if (line.contains(QStringLiteral("multi_session"))) CHECK(!line.contains(code));
        }
        // Drawn where none was: no line at all.
        other.writeAll(QJsonObject{{"multi_session_pin", true}});
        lines.clear();
        Logger::instance()->setTap(
            [&lines](Logger::Level, const QString& line) { lines.append(line); });
        other.seedDocumentedDefaults();
        Logger::instance()->setTap({});
        CHECK(!said(QStringLiteral("my-config.json: multi_session_pin_code")));
        for (const QString& line : lines)
            if (line.contains(QStringLiteral("multi_session")))
                CHECK(!line.contains(other.multiSessionPinCode()));
    }

    // The native host is offered unless someone says otherwise — and an absent
    // key says nothing, which is the state every install before this setting is
    // in. Only an explicit false hides the card.
    {
        QJsonObject obj = s.readAll();
        obj.remove("native_host_enabled");
        s.writeAll(obj);
        CHECK(s.nativeHostEnabled());

        s.setNativeHostEnabled(false);
        CHECK(!s.nativeHostEnabled());
        s.setNativeHostEnabled(true);
        CHECK(s.nativeHostEnabled());
    }

    // ── Router ports (sticky UPnP allocation) ─────────────────────────────
    // Absent key = nothing remembered, on every axis.
    {
        QJsonObject obj = s.readAll();
        obj.remove("router_ports");
        s.writeAll(obj);
    }
    CHECK(s.rememberedTunnelPorts().isEmpty());
    CHECK_EQ(s.rememberedMediaPort(0), quint16(0));
    CHECK_EQ(s.rememberedMuxPort(0), quint16(0));
    CHECK_EQ(s.rememberedMuxPort(1), quint16(0));
    CHECK_EQ(s.routerLanIp(), QString());

    // Tunnel ports keep the order they were obtained in, without duplicates.
    s.rememberTunnelPort(3478);
    s.rememberTunnelPort(5349);
    s.rememberTunnelPort(3478);
    CHECK_EQ(s.rememberedTunnelPorts(), (QList<quint16>{3478, 5349}));
    s.forgetTunnelPort(3478);
    CHECK_EQ(s.rememberedTunnelPorts(), (QList<quint16>{5349}));
    s.forgetTunnelPort(4242); // never held: a no-op, not an error
    CHECK_EQ(s.rememberedTunnelPorts(), (QList<quint16>{5349}));
    s.rememberTunnelPort(0); // never a port
    CHECK_EQ(s.rememberedTunnelPorts(), (QList<quint16>{5349}));

    // Media ports are per slot, and forgetting one leaves the others alone.
    s.rememberMediaPort(0, 48010);
    s.rememberMediaPort(1, 46100);
    CHECK_EQ(s.rememberedMediaPort(0), quint16(48010));
    CHECK_EQ(s.rememberedMediaPort(1), quint16(46100));
    CHECK_EQ(s.rememberedMediaPort(2), quint16(0));
    // All of them at once, as (slot, port)
    CHECK(s.rememberedMediaPorts() ==
          (QList<QPair<int, quint16>>{{0, quint16(48010)}, {1, quint16(46100)}}));
    s.forgetMediaPort(0);
    CHECK(s.rememberedMediaPorts() == (QList<QPair<int, quint16>>{{1, quint16(46100)}}));
    CHECK_EQ(s.rememberedMediaPort(0), quint16(0));
    CHECK_EQ(s.rememberedMediaPort(1), quint16(46100));

    // The streams' shared ports (ice_udp_mux): one number for each of the
    // two, 0 the conferencing port and 1 the stream block's, and no other.
    s.rememberMuxPort(0, 3480);
    s.rememberMuxPort(1, 48550);
    CHECK_EQ(s.rememberedMuxPort(0), quint16(3480));
    CHECK_EQ(s.rememberedMuxPort(1), quint16(48550));
    s.rememberMuxPort(0, 3481); // the latest one
    CHECK_EQ(s.rememberedMuxPort(0), quint16(3481));
    s.rememberMuxPort(0, 0); // never a port
    CHECK_EQ(s.rememberedMuxPort(0), quint16(3481));
    s.rememberMuxPort(2, 5000); // not one of the two
    s.rememberMuxPort(-1, 5000);
    CHECK_EQ(s.rememberedMuxPort(2), quint16(0));
    CHECK_EQ(s.rememberedMuxPort(-1), quint16(0));
    s.forgetMuxPort(2); // a no-op, not an error
    s.forgetMuxPort(0);
    CHECK_EQ(s.rememberedMuxPort(0), quint16(0));
    CHECK_EQ(s.rememberedMuxPort(1), quint16(48550));
    s.forgetMuxPort(0); // forgotten already
    CHECK_EQ(s.rememberedMuxPort(1), quint16(48550));
    {
        const QJsonObject mux =
            s.readAll().value("router_ports").toObject().value("mux").toObject();
        CHECK_EQ(mux.size(), qsizetype(1));
        CHECK_EQ(mux.value("block").toInt(), 48550);
    }
    // The others are as they were.
    CHECK_EQ(s.rememberedMediaPort(1), quint16(46100));
    CHECK_EQ(s.rememberedTunnelPorts(), (QList<quint16>{5349}));

    // The LAN address the ports were obtained under, and all of them live in
    // one object so a reader of server.json sees them together.
    s.setRouterLanIp("192.168.1.20");
    CHECK_EQ(s.routerLanIp(), QString("192.168.1.20"));
    CHECK_EQ(s.rememberedTunnelPorts(), (QList<quint16>{5349}));
    {
        const QJsonObject rp = s.readAll().value("router_ports").toObject();
        CHECK(rp.contains("lan_ip"));
        CHECK(rp.contains("tunnel"));
        CHECK(rp.contains("media"));
        CHECK(rp.contains("mux"));
    }
    // Not seeded: it is state, not a preference to discover in the file.
    {
        QJsonObject obj = s.readAll();
        obj.remove("router_ports");
        s.writeAll(obj);
        s.seedDocumentedDefaults();
        CHECK(!s.readAll().contains("router_ports"));
    }

    // The admin's codec of a native session is gone (PyroWave is each
    // browser's choice now): a file that still names it loses the key at the
    // next start, and nothing else in it moves.
    {
        QJsonObject obj = s.readAll();
        obj["native_video_codec"] = "pyrowave";
        s.writeAll(obj);
        s.seedDocumentedDefaults();
        const QJsonObject after = s.readAll();
        CHECK(!after.contains("native_video_codec"));
        CHECK_EQ(after.value("native_video_pipeline").toString(),
                 obj.value("native_video_pipeline").toString());
        CHECK_EQ(after.value("native_host_enabled").toBool(), true);
    }

    // The bench's engine knobs: absent, empty and never seeded; read trimmed
    // once hand-added.
    CHECK(s.nativeTuning().isEmpty());
    {
        s.seedDocumentedDefaults();
        CHECK(!s.readAll().contains("native_tuning"));
        QJsonObject obj = s.readAll();
        obj["native_tuning"] = " namedrops=1 ";
        s.writeAll(obj);
        CHECK_EQ(s.nativeTuning(), QString("namedrops=1"));
        obj.remove("native_tuning");
        s.writeAll(obj);
        CHECK(s.nativeTuning().isEmpty());
    }

    // The administrator's ceilings (issue #53): seeded at 0, read in every
    // form Bruno's examples give, and anything else is no limit.
    {
        s.seedDocumentedDefaults();
        const QJsonObject seeded = s.readAll();
        CHECK_EQ(seeded.value("max_allowed_frame_rate").toInt(-1), 0);
        CHECK_EQ(seeded.value("max_allowed_bitrate").toInt(-1), 0);
        CHECK_EQ(seeded.value("max_allowed_stream_resolution").toString(), QString("0x0"));
        CHECK(!s.streamLimits().any());

        int w = -1, h = -1;
        CHECK(AppSettings::parseStreamResolution("1920x1080", &w, &h));
        CHECK(w == 1920 && h == 1080);
        CHECK(AppSettings::parseStreamResolution("1920", &w, &h));
        CHECK(w == 1920 && h == 1920);
        CHECK(AppSettings::parseStreamResolution(" 0x1440 ", &w, &h));
        CHECK(w == 0 && h == 1440);
        CHECK(AppSettings::parseStreamResolution("0", &w, &h));
        CHECK(w == 0 && h == 0);
        CHECK(AppSettings::parseStreamResolution("0x0", &w, &h));
        CHECK(w == 0 && h == 0);
        CHECK(AppSettings::parseStreamResolution("2560X1440", &w, &h));
        CHECK(w == 2560 && h == 1440);
        for (const char* bad : {"", "x", "1920x", "1920*1080", "-1", "1080p", "1920x1080x2"})
            CHECK(!AppSettings::parseStreamResolution(bad, &w, &h));

        QJsonObject obj = s.readAll();
        obj["max_allowed_frame_rate"] = 60;
        obj["max_allowed_bitrate"] = "40";
        obj["max_allowed_stream_resolution"] = 1920;
        s.writeAll(obj);
        AppSettings::StreamLimits limits = s.streamLimits();
        CHECK_EQ(limits.fps, 60);
        CHECK_EQ(limits.bitrateMbps, 40);
        CHECK(limits.width == 1920 && limits.height == 1920);
        obj["max_allowed_frame_rate"] = -5;
        obj["max_allowed_bitrate"] = "a lot";
        obj["max_allowed_stream_resolution"] = "big";
        s.writeAll(obj);
        CHECK(!s.streamLimits().any());

        s.setMaxAllowedFrameRate(30);
        s.setMaxAllowedBitrate(15);
        s.setMaxAllowedStreamResolution(0, 1080);
        CHECK_EQ(s.readAll().value("max_allowed_stream_resolution").toString(), QString("0x1080"));
        limits = s.streamLimits();
        CHECK(limits.fps == 30 && limits.bitrateMbps == 15 && limits.width == 0 &&
              limits.height == 1080);
        // A hand edit of the file stays as it was written at the next start.
        s.seedDocumentedDefaults();
        CHECK_EQ(s.streamLimits().fps, 30);
        obj = s.readAll();
        obj.remove("max_allowed_frame_rate");
        obj.remove("max_allowed_bitrate");
        obj.remove("max_allowed_stream_resolution");
        s.writeAll(obj);
    }

    // The size a launch keeps under the resolution ceiling.
    {
        AppSettings::StreamLimits box;
        box.width = 1920;
        box.height = 1080;
        // An explicit size keeps its shape.
        auto r = AppSettings::limitStreamSize(box, 2560, 1440, false, false, false, 0, 0);
        CHECK(r.changed && r.width == 1920 && r.height == 1080 && !r.fitBox);
        r = AppSettings::limitStreamSize(box, 2560, 1080, false, false, false, 0, 0);
        CHECK(r.width == 1920 && r.height == 810);
        // Under it: untouched.
        r = AppSettings::limitStreamSize(box, 1280, 720, false, false, false, 0, 0);
        CHECK(!r.changed && r.width == 1280 && r.height == 720);
        // A portrait phone's own size, literally inside 1920x1080.
        r = AppSettings::limitStreamSize(box, 1170, 2532, false, false, false, 0, 0);
        CHECK(r.height == 1080 && r.width == 498);
        // The native host's box is clipped side by side; "Match my screen"
        // keeps its shape, its fallback box is clipped.
        r = AppSettings::limitStreamSize(box, 2560, 1600, true, false, true, 0, 0);
        CHECK(r.fitBox && r.width == 1920 && r.height == 1080);
        r = AppSettings::limitStreamSize(box, 2560, 1600, true, true, true, 2560, 1440);
        CHECK(r.width == 1728 && r.height == 1080 && r.fallbackWidth == 1920 &&
              r.fallbackHeight == 1080);
        // Its own size becomes the ceiling's box; its fixed height, a box as
        // wide as the ceiling.
        r = AppSettings::limitStreamSize(box, 0, 0, false, false, true, 0, 0);
        CHECK(r.fitBox && r.width == 1920 && r.height == 1080);
        r = AppSettings::limitStreamSize(box, 1920, 1080, false, false, true, 0, 0);
        CHECK(r.changed && r.fitBox && r.width == 1920 && r.height == 1080);
        // The height alone: a free width.
        AppSettings::StreamLimits tall;
        tall.height = 1440;
        r = AppSettings::limitStreamSize(tall, 3840, 2160, false, false, true, 0, 0);
        CHECK(!r.fitBox && r.width == 2560 && r.height == 1440);
        r = AppSettings::limitStreamSize(tall, 0, 0, false, false, true, 0, 0);
        CHECK(r.fitBox && r.width == AppSettings::kLimitMax && r.height == 1440);
        // No ceiling: nothing moves.
        r = AppSettings::limitStreamSize({}, 0, 0, false, false, true, 0, 0);
        CHECK(!r.changed && r.width == 0 && r.height == 0 && !r.fitBox);
    }

    // Low-level access.
    QJsonObject all = s.readAll();
    CHECK(all.contains("http_port"));
    all["custom_key"] = 99;
    s.writeAll(all);
    CHECK_EQ(s.readAll().value("custom_key").toInt(), 99);

    // The native host's display cards keep their ids. The N95 of 16/10/2026:
    // our virtual display, made primary, went first on the Intel GPU, and
    // "Display 1" moved from rank 0 to rank 1 — its card's id with it.
    {
        const QString display1 = "\\\\?\\DISPLAY#BNQ7F6B#5&1d3b2c2&0&UID4352#{e6f07b5f}";
        const QString vdd = "\\\\?\\DISPLAY#MTT1337#1&15ecd195&0&UID256#{e6f07b5f}";
        // First seen: each gets the id its card had as a rank (rank + 1).
        CHECK(s.displayAppIds({display1, vdd}, {1, 2}) == (QList<int>{1, 2}));
        // Ours turns on and goes first (no card numbered here: empty key):
        // the others keep theirs at their new ranks.
        CHECK(s.displayAppIds({QString(), display1, vdd}, {1, 2, 3}) == (QList<int>{0, 1, 2}));
        // Any case: Windows promises none for a device path.
        CHECK(s.displayAppIds({vdd.toUpper(), display1}, {1, 2}) == (QList<int>{2, 1}));
        // A new screen whose rank id is taken gets the lowest free one; one
        // unplugged keeps its id for when it comes back.
        CHECK(s.displayAppIds({display1, "dp-3", vdd}, {1, 2, 3}) == (QList<int>{1, 3, 2}));
        CHECK(s.displayAppIds({display1, vdd}, {1, 2}) == (QList<int>{1, 2}));
        CHECK(s.displayAppIds({"dp-3"}, {1}) == (QList<int>{3}));
        CHECK_EQ(s.readAll().value("display_app_ids").toObject().size(), 3);
        // A kept id wins over whatever rank the screen has now.
        CHECK(s.displayAppIds({display1}, {9}) == (QList<int>{1}));
        // A card's key while its screen is not listed (asleep): what a
        // worker waits for. In lower case, as kept; none for an id not kept.
        CHECK_EQ(s.displayKeyOf(2), vdd.toLower());
        CHECK_EQ(s.displayKeyOf(3), QString("dp-3"));
        CHECK(s.displayKeyOf(4).isEmpty());
        CHECK(s.displayKeyOf(0).isEmpty());
        CHECK(s.displayKeyOf(AppSettings::kDisplayAppIdEnd).isEmpty());
        // Every id taken: a screen not here gives its own up, the lowest.
        QJsonObject full;
        for (int id = 1; id < AppSettings::kDisplayAppIdEnd; ++id)
            full[QString("screen-%1").arg(id)] = id;
        QJsonObject file = s.readAll();
        file["display_app_ids"] = full;
        s.writeAll(file);
        CHECK(s.displayAppIds({"screen-1", "new"}, {1, 2}) == (QList<int>{1, 2}));
        CHECK(!s.readAll().value("display_app_ids").toObject().contains("screen-2"));
        file.remove("display_app_ids");
        s.writeAll(file);
    }

    // FQDN validation.
    CHECK(AppSettings::isValidFqdn("host.example.com"));
    CHECK(AppSettings::isValidFqdn("a.b"));
    CHECK(!AppSettings::isValidFqdn("nodot"));
    CHECK(!AppSettings::isValidFqdn(".leadingdot.com"));
    CHECK(!AppSettings::isValidFqdn("trailingdot."));
    CHECK(!AppSettings::isValidFqdn(""));

    // --config: every instance built afterwards uses that file, made absolute,
    // its directory created; an empty path goes back to the data directory.
    {
        const QString defaultPath = AppSettings().filePath();
        const QString custom = tmp.path() + "/managed/conf/settings.json";
        AppSettings::setFileOverride(custom);
        CHECK_EQ(AppSettings::fileOverride(), QFileInfo(custom).absoluteFilePath());
        AppSettings managed;
        CHECK_EQ(managed.filePath(), QFileInfo(custom).absoluteFilePath());
        CHECK(QFileInfo(tmp.path() + "/managed/conf").isDir());
        managed.setHttpsPort(9443);
        CHECK_EQ(AppSettings().httpsPort(1), quint16(9443));
        CHECK_EQ(s.httpsPort(1), quint16(443)); // built before: its own file

        AppSettings::setFileOverride("relative.json");
        CHECK(QFileInfo(AppSettings::fileOverride()).isAbsolute());

        AppSettings::setFileOverride(QString());
        CHECK(AppSettings::fileOverride().isEmpty());
        CHECK_EQ(AppSettings().filePath(), defaultPath);
    }

    // --config is refused when its file is missing, a directory or broken, and
    // accepted when it exists, empty or holding an object. A refused file is
    // never created or written.
    {
        const QString dir = tmp.path() + "/cfgstrict";
        QDir().mkpath(dir);
        const auto put = [](const QString& path, const QByteArray& data) {
            QFile f(path);
            CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(data);
        };
        const QString missing = dir + "/missing.json";
        CHECK(AppSettings::fileOverrideProblem(missing).contains("does not exist"));
        CHECK(!QFileInfo::exists(missing));
        CHECK(AppSettings::fileOverrideProblem(QString()).contains("needs a file path"));
        CHECK(AppSettings::fileOverrideProblem(dir).contains("needs a file path"));

        const QString empty = dir + "/empty.json";
        put(empty, "");
        CHECK(AppSettings::fileOverrideProblem(empty).isEmpty());
        const QString object = dir + "/object.json";
        put(object, "{\"https_port\": 9443}");
        CHECK(AppSettings::fileOverrideProblem(object).isEmpty());

        const QString broken = dir + "/broken.json";
        put(broken, "{\"https_port\": ");
        CHECK(AppSettings::fileOverrideProblem(broken).contains("is not a JSON object"));
        const QString array = dir + "/array.json";
        put(array, "[1]");
        CHECK(AppSettings::fileOverrideProblem(array).contains("not an object"));
        QFile kept(broken);
        CHECK(kept.open(QIODevice::ReadOnly));
        CHECK(kept.readAll() == QByteArray("{\"https_port\": "));
    }

    SECTION("AppSettings: settings.json is copied to server.json as it is, once");
    {
        using M = AppSettings::Migration;
        const QString dir = tmp.path() + "/serverjson";
        QDir().mkpath(dir);
        const QString legacy = dir + "/settings.json";
        const QString current = dir + "/server.json";
        const auto bytes = [](const QString& path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("(unreadable)");
        };
        const auto put = [](const QString& path, const QByteArray& data) {
            QFile f(path);
            CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(data);
        };
        CHECK_EQ(QString(AppSettings::kFileName), QString("server.json"));
        CHECK_EQ(QString(AppSettings::kLegacyFileName), QString("settings.json"));

        // Nothing to copy: nothing made.
        CHECK(AppSettings::migrateLegacyFile(legacy, current) == M::NoLegacy);
        CHECK(!QFileInfo::exists(current));

        // The keys that decide what reaches the Internet keep their values, a
        // default never replaces one, and no consent appears that was not there.
        const QByteArray written =
            "{\n    \"upnp_enabled\": false,\n    \"internet_access_enabled\": true,\n"
            "    \"remote_admin_internet\": false,\n    \"https_port\": 9443,\n"
            "    \"rendezvous_token\": \"secret-token-value\"\n}\n";
        put(legacy, written);
#ifndef Q_OS_WIN
        QFile::setPermissions(legacy, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                          QFileDevice::ReadGroup | QFileDevice::ReadOther);
#endif
        CHECK(AppSettings::migrateLegacyFile(legacy, current) == M::Copied);
        CHECK(bytes(current) == written);
        CHECK(bytes(legacy) == written); // left as it was
        {
            AppSettings m;
            m.m_FilePath = current;
            CHECK(!m.upnpEnabled());
            CHECK_EQ(m.httpsPort(1), quint16(9443));
            const QJsonObject now = m.readAll();
            CHECK(!now.contains("internet_consent"));
            CHECK_EQ(now.value("upnp_enabled").toBool(true), false);
            CHECK_EQ(now.value("internet_access_enabled").toBool(false), true);
            CHECK_EQ(now.value("remote_admin_internet").toBool(true), false);
        }
        // Never wider than the legacy file: owner's bits only.
#ifndef Q_OS_WIN
        const QFileDevice::Permissions others = QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                                                QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                                QFileDevice::WriteOther | QFileDevice::ExeOther;
        CHECK(!(QFile::permissions(current) & others));
        CHECK(QFile::permissions(current) & QFileDevice::ReadOwner);
        CHECK(QFile::permissions(current) & QFileDevice::WriteOwner);
#else
        CHECK(QFileInfo(current).isWritable());
#endif

        // Once there, server.json is never written over, and the same content
        // says nothing.
        CHECK(AppSettings::migrateLegacyFile(legacy, current) == M::BothSame);
        const QByteArray changed = "{\"upnp_enabled\": false, \"https_port\": 443}";
        put(current, changed);
        CHECK(AppSettings::migrateLegacyFile(legacy, current) == M::BothDiffer);
        CHECK(bytes(current) == changed);
        CHECK(bytes(legacy) == written);

        // What differs is named by key, never by value.
        const QStringList keys = AppSettings::differingKeys(written, changed);
        CHECK_EQ(keys.join(','), QString("https_port,internet_access_enabled,remote_admin_internet,"
                                         "rendezvous_token"));
        CHECK(!keys.join(',').contains("secret-token-value"));
        CHECK(AppSettings::differingKeys(written, written).isEmpty());
        CHECK(AppSettings::differingKeys("", "{}").isEmpty());
        CHECK_EQ(AppSettings::differingKeys("{", "{}").join(','),
                 QString("(not a settings document)"));

        // An empty legacy file is copied too: it read as no settings, and still does.
        QFile::remove(current);
        put(legacy, QByteArray());
        CHECK(AppSettings::migrateLegacyFile(legacy, current) == M::Copied);
        CHECK(QFileInfo::exists(current));
        CHECK_EQ(QFileInfo(current).size(), qint64(0));

        // A legacy file that cannot be read leaves no server.json: an empty one
        // would start from the defaults, UPnP on.
        QFile::remove(current);
        put(legacy, written);
        {
            FileHold hold(legacy);
            if (hold.held()) {
                CHECK(AppSettings::migrateLegacyFile(legacy, current) == M::Failed);
                CHECK(!QFileInfo::exists(current));
                CHECK(QDir(dir).entryList({"server.json*"}, QDir::Files).isEmpty());
            } else {
                Logger::info("[test] the file could not be held here: skipping the held part");
            }
        }
        // Readable again: copied at the next try.
        CHECK(AppSettings::migrateLegacyFile(legacy, current) == M::Copied);
        CHECK(bytes(current) == written);
    }

    SECTION("AppSettings: a file that cannot be read is never written over");
    {
        AppSettings h;
        h.m_FilePath = tmp.path() + "/held/settings.json";
        QDir().mkpath(tmp.path() + "/held");
        h.setHttpPort(81);
        // The key an earlier version kept in this file, as it left it there.
        const QString key = QStringLiteral("a-key-of-an-earlier-version");
        {
            QJsonObject withKey = h.readAll();
            withKey["local_key"] = key;
            h.writeAll(withKey);
        }
        const QByteArray signing = h.hostSigningKeyPem();
        CHECK(!signing.isEmpty());
        bool complete = false;
        CHECK_EQ(h.readAll(&complete).value("http_port").toInt(), 81);
        CHECK(complete);
        // The date host sessions are older than: written once, then read back.
        const qint64 before = h.hostSessionRepairBefore();
        CHECK(before > 0);
        CHECK(before <= QDateTime::currentSecsSinceEpoch());
        CHECK_EQ(h.readAll(&complete).value("host_session_repair_before").toInteger(), before);
        CHECK_EQ(h.hostSessionRepairBefore(), before);

        bool held = false;
        {
            FileHold hold(h.m_FilePath);
            held = hold.held();
            if (held) {
                h.setHttpsPort(9443); // not written
                CHECK(h.hostSigningKeyPem().isEmpty());
                CHECK(!h.forgetLocalKey()); // nothing removed from a file not read whole
                CHECK_EQ(h.hostSessionRepairBefore(), qint64(0)); // none made in its place
                h.readAll(&complete);
                CHECK(!complete);
            } else {
                Logger::info("[test] the file could not be held here: skipping the held part");
            }
        }
        if (held) {
            // The file reads again by the time the write comes: what that read
            // missed is still not written over it.
            QJsonObject one;
            one["https_port"] = 9443;
            h.writeAll(one);
        }

        CHECK_EQ(h.httpPort(1), quint16(81));
        CHECK_EQ(h.httpsPort(1), quint16(1));
        CHECK_EQ(h.readAll().value("local_key").toString(), key);
        CHECK(h.hostSigningKeyPem() == signing);
        CHECK_EQ(h.hostSessionRepairBefore(), before);
        // The earlier version's key leaves the file once it reads, and takes
        // nothing else with it.
        CHECK(h.forgetLocalKey());
        CHECK(!h.readAll().contains("local_key"));
        CHECK(!h.forgetLocalKey()); // nothing left to remove
        CHECK_EQ(h.httpPort(1), quint16(81));
        CHECK(h.hostSigningKeyPem() == signing);
        CHECK_EQ(h.hostSessionRepairBefore(), before);
        h.setHttpsPort(9443); // and written again once it reads
        CHECK_EQ(h.httpsPort(1), quint16(9443));
        CHECK_EQ(h.httpPort(1), quint16(81));

        // A missing file and an empty one hold nothing: read whole, written freely.
        AppSettings e;
        e.m_FilePath = tmp.path() + "/held/none.json";
        e.readAll(&complete);
        CHECK(complete);
        QFile empty(e.m_FilePath);
        CHECK(empty.open(QIODevice::WriteOnly));
        empty.close();
        e.readAll(&complete);
        CHECK(complete);
        e.setHttpPort(82);
        CHECK_EQ(e.httpPort(1), quint16(82));
    }

    SECTION("AppSettings: a file that is not a settings document is kept aside");
    {
        const QString dir = tmp.path() + "/bad";
        QDir().mkpath(dir);
        AppSettings b;
        b.m_FilePath = dir + "/settings.json";
        for (const QByteArray& content :
             {QByteArray("{\"http_port\": 81,"), QByteArray("[1, 2]")}) {
            for (const QFileInfo& old : QDir(dir).entryInfoList(QDir::Files))
                QFile::remove(old.absoluteFilePath());
            QFile f(b.m_FilePath);
            CHECK(f.open(QIODevice::WriteOnly));
            f.write(content);
            f.close();

            bool complete = false;
            CHECK(b.readAll(&complete).isEmpty());
            CHECK(complete);
            const QStringList aside =
                QDir(dir).entryList({"settings.json.unreadable-*"}, QDir::Files);
            CHECK_EQ(aside.size(), 1);
            if (!aside.isEmpty()) {
                QFile kept(dir + "/" + aside.first());
                CHECK(kept.open(QIODevice::ReadOnly));
                CHECK(kept.readAll() == content);
            }
            b.setHttpPort(83); // starts from the defaults
            CHECK_EQ(b.httpPort(1), quint16(83));
        }
    }

    SECTION("AppSettings: one Debug box, and the old verbose_logs still turns it on");
    {
        const QString dir = tmp.path() + "/diag";
        QDir().mkpath(dir);
        AppSettings d;
        d.m_FilePath = dir + "/settings.json";
        const bool edition = mw::edition::isDevBuild();
        auto write = [&](const QJsonObject& obj) {
            QFile f(d.m_FilePath);
            CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QJsonDocument(obj).toJson());
            f.close();
        };
        auto read = [&]() {
            QFile f(d.m_FilePath);
            CHECK(f.open(QIODevice::ReadOnly));
            return QJsonDocument::fromJson(f.readAll()).object();
        };

        // Neither key: the edition's default, and no second default behind it.
        write(QJsonObject{});
        CHECK_EQ(d.debugMode(), edition);
        // Only the old key: it is what this file asked for.
        write(QJsonObject{{"verbose_logs", true}});
        CHECK(d.debugMode());
        write(QJsonObject{{"verbose_logs", false}});
        CHECK_EQ(d.debugMode(), edition);
        // Both keys: either one on is on.
        write(QJsonObject{{"debug_mode", false}, {"verbose_logs", true}});
        CHECK(d.debugMode());
        write(QJsonObject{{"debug_mode", true}, {"verbose_logs", false}});
        CHECK(d.debugMode());
        write(QJsonObject{{"debug_mode", false}, {"verbose_logs", false}});
        CHECK(!d.debugMode());
        // A DEV tester's unticked box holds: the old key's absence adds nothing.
        write(QJsonObject{{"debug_mode", false}});
        CHECK(!d.debugMode());

        // Saving the box leaves one key, and the rest of the file as it was.
        write(QJsonObject{{"debug_mode", false}, {"verbose_logs", true}, {"http_port", 81}});
        d.setDebugMode(false);
        QJsonObject saved = read();
        CHECK(!saved.contains("verbose_logs"));
        CHECK_EQ(saved.value("debug_mode").toBool(true), false);
        CHECK_EQ(saved.value("http_port").toInt(), 81);
        CHECK(!d.debugMode());
        d.setDebugMode(true);
        saved = read();
        CHECK(saved.value("debug_mode").toBool(false));
        CHECK(!saved.contains("verbose_logs"));
        CHECK(d.debugMode());
    }
}
