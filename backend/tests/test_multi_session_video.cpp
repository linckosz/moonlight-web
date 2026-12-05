/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The video of a stream with several devices on it (server/MultiSessionVideo.h,
 * issue #68): server.json's for every device, each value held to its bounds,
 * and a device only ever steps the codec down.
 */
#include "test_framework.h"
#include "server/MultiSessionVideo.h"

#include <QJsonObject>

namespace {

using MultiSessionVideo::Video;

bool isDefault(const Video& v)
{
    return v.codec == VideoCodec::H264 && v.height == 1080 && v.width == 0 && v.aspect.isEmpty() &&
           v.fps == 60 && v.bitrateAuto && v.bitrateKbps == 0;
}

void testDefaults()
{
    SECTION("multi-session video: no value is H.264, 1080 lines at the host's shape, 60 fps, "
            "the server's bitrate");
    const Video v = MultiSessionVideo::fixed(QJsonObject());
    CHECK(isDefault(v));
    CHECK(v.rejected.isEmpty());
}

void testCodec()
{
    SECTION("multi-session video: the codec server.json names, else H.264");
    using MultiSessionVideo::fixed;
    CHECK(fixed({{"video_codec", "hevc"}}).codec == VideoCodec::HEVC);
    CHECK(fixed({{"video_codec", "AV1"}}).codec == VideoCodec::AV1);
    CHECK(fixed({{"video_codec", "h264"}}).codec == VideoCodec::H264);
    // "auto" is each browser's own pick: the default, and no error.
    const Video automatic = fixed({{"video_codec", "auto"}});
    CHECK(automatic.codec == VideoCodec::H264);
    CHECK(automatic.rejected.isEmpty());
    // Anything else: the default, named.
    for (const QJsonValue& bad : {QJsonValue("vp9"), QJsonValue(2), QJsonValue(true)}) {
        const Video v = fixed({{"video_codec", bad}});
        CHECK(v.codec == VideoCodec::H264);
        CHECK_EQ(v.rejected, QStringList{"video_codec"});
    }
}

void testResolution()
{
    SECTION("multi-session video: a fixed rung or a custom pair, else 1080 lines");
    using MultiSessionVideo::fixed;
    // "fixed": one of the rungs Settings offers.
    for (const int rung : {720, 1080, 1440, 2160}) {
        const Video v = fixed({{"stream_resolution", "fixed"}, {"stream_height", rung}});
        CHECK_EQ(v.height, rung);
        CHECK_EQ(v.width, 0);
        CHECK(v.rejected.isEmpty());
    }
    for (const QJsonValue& bad : {QJsonValue(900), QJsonValue(0), QJsonValue(-1080),
                                  QJsonValue(100000), QJsonValue(1080.5), QJsonValue("1440")}) {
        const Video v = fixed({{"stream_resolution", "fixed"}, {"stream_height", bad}});
        CHECK_EQ(v.height, 1080);
        CHECK_EQ(v.rejected, QStringList{"stream_height"});
    }
    // "custom": the pair, each side within [360, 4096], even.
    {
        const Video v = fixed({{"stream_resolution", "custom"},
                               {"stream_custom_width", 2560},
                               {"stream_custom_height", 1081}});
        CHECK_EQ(v.width, 2560);
        CHECK_EQ(v.height, 1080);
        CHECK(v.rejected.isEmpty());
    }
    {
        const Video v = fixed({{"stream_resolution", "custom"},
                               {"stream_custom_width", 360},
                               {"stream_custom_height", 4096}});
        CHECK_EQ(v.width, 360);
        CHECK_EQ(v.height, 4096);
    }
    // A side out of bounds: the default size, not half a pair.
    {
        const Video v = fixed({{"stream_resolution", "custom"},
                               {"stream_custom_width", 5000},
                               {"stream_custom_height", 1440}});
        CHECK_EQ(v.width, 0);
        CHECK_EQ(v.height, 1080);
        CHECK_EQ(v.rejected, QStringList{"stream_custom_width"});
    }
    {
        const Video v = fixed({{"stream_resolution", "custom"},
                               {"stream_custom_width", 1920},
                               {"stream_custom_height", 359}});
        CHECK_EQ(v.width, 0);
        CHECK_EQ(v.height, 1080);
        CHECK_EQ(v.rejected, QStringList{"stream_custom_height"});
    }
    // Half a pair: the default size, its missing side named.
    {
        const Video v = fixed({{"stream_resolution", "custom"}, {"stream_custom_width", 2560}});
        CHECK_EQ(v.width, 0);
        CHECK_EQ(v.height, 1080);
        CHECK_EQ(v.rejected, QStringList{"stream_custom_height"});
    }
    {
        const Video v = fixed({{"stream_resolution", "custom"}, {"stream_custom_height", 1440}});
        CHECK_EQ(v.width, 0);
        CHECK_EQ(v.height, 1080);
        CHECK_EQ(v.rejected, QStringList{"stream_custom_width"});
    }
    // No pair written: Settings' own default pair.
    {
        const Video v = fixed({{"stream_resolution", "custom"}});
        CHECK_EQ(v.width, 1920);
        CHECK_EQ(v.height, 1080);
    }
    // A size that depends on each device's screen fixes nothing for everyone:
    // 1080 lines, whatever stream_height says, and no error.
    for (const char* mode : {"auto", "device", "auto-perf", "auto-balanced"}) {
        const Video v = fixed({{"stream_resolution", mode}, {"stream_height", 2160}});
        CHECK_EQ(v.height, 1080);
        CHECK_EQ(v.width, 0);
        CHECK(v.rejected.isEmpty());
    }
    // A mode no Settings writes: the default, named.
    {
        const Video v = fixed({{"stream_resolution", "huge"}, {"stream_height", 2160}});
        CHECK_EQ(v.height, 1080);
        CHECK_EQ(v.rejected, QStringList{"stream_resolution"});
    }
}

void testAspect()
{
    SECTION("multi-session video: the shape server.json names, else the host's own");
    using MultiSessionVideo::fixed;
    CHECK_EQ(fixed({{"stream_aspect", "21:9"}}).aspect, QString("21:9"));
    const Video automatic = fixed({{"stream_aspect", "auto"}});
    CHECK(automatic.aspect.isEmpty());
    CHECK(automatic.rejected.isEmpty());
    for (const QJsonValue& bad : {QJsonValue("7:3"), QJsonValue("99999:1"), QJsonValue(1.78)}) {
        const Video v = fixed({{"stream_aspect", bad}});
        CHECK(v.aspect.isEmpty());
        CHECK_EQ(v.rejected, QStringList{"stream_aspect"});
    }
}

void testFrameRate()
{
    SECTION("multi-session video: the frame rate server.json names, else 60");
    using MultiSessionVideo::fixed;
    CHECK_EQ(fixed({{"stream_fps", 120}}).fps, 120);
    CHECK_EQ(fixed({{"stream_fps", 240}}).fps, 240);
    // 0 is each device's own screen rate: 60, and no error.
    const Video automatic = fixed({{"stream_fps", 0}});
    CHECK_EQ(automatic.fps, 60);
    CHECK(automatic.rejected.isEmpty());
    for (const QJsonValue& bad :
         {QJsonValue(241), QJsonValue(-5), QJsonValue(59.94), QJsonValue("120")}) {
        const Video v = fixed({{"stream_fps", bad}});
        CHECK_EQ(v.fps, 60);
        CHECK_EQ(v.rejected, QStringList{"stream_fps"});
    }
}

void testBitrate()
{
    SECTION("multi-session video: the owner's own bitrate, else the server's automatic one");
    using MultiSessionVideo::fixed;
    {
        const Video v = fixed({{"stream_bitrate_auto", false}, {"stream_bitrate", 30000}});
        CHECK(!v.bitrateAuto);
        CHECK_EQ(v.bitrateKbps, 30000);
    }
    {
        const Video v = fixed({{"stream_bitrate_auto", false}, {"stream_bitrate", 5000}});
        CHECK_EQ(v.bitrateKbps, 5000);
        const Video top = fixed({{"stream_bitrate_auto", false}, {"stream_bitrate", 150000}});
        CHECK_EQ(top.bitrateKbps, 150000);
    }
    // Automatic: the value written beside it is not the stream's.
    {
        const Video v = fixed({{"stream_bitrate_auto", true}, {"stream_bitrate", 30000}});
        CHECK(v.bitrateAuto);
        CHECK_EQ(v.bitrateKbps, 0);
        CHECK(v.rejected.isEmpty());
    }
    // Manual with no value: automatic.
    CHECK(fixed({{"stream_bitrate_auto", false}}).bitrateAuto);
    for (const QJsonValue& bad :
         {QJsonValue(4999), QJsonValue(150001), QJsonValue(-1), QJsonValue("30000")}) {
        const Video v = fixed({{"stream_bitrate_auto", false}, {"stream_bitrate", bad}});
        CHECK(v.bitrateAuto);
        CHECK_EQ(v.rejected, QStringList{"stream_bitrate"});
    }
    {
        const Video v = fixed({{"stream_bitrate_auto", "no"}, {"stream_bitrate", 30000}});
        CHECK(v.bitrateAuto);
        CHECK_EQ(v.rejected, QStringList{"stream_bitrate_auto"});
    }
}

void testTheHostState()
{
    SECTION("multi-session video: HDR, 4:4:4, the host's speakers and sound are server.json's");
    using MultiSessionVideo::fixed;
    {
        const Video v = fixed(QJsonObject());
        CHECK(!v.hdr);
        CHECK(!v.yuv444);
        CHECK(v.muteHostAudio);
        CHECK(v.audioSource.isEmpty());
    }
    {
        const Video v = fixed({{"hdr_enabled", true},
                               {"chroma_444_enabled", true},
                               {"mute_host_audio", false},
                               {"audio_source", "focused"}});
        CHECK(v.hdr);
        CHECK(v.yuv444);
        CHECK(!v.muteHostAudio);
        CHECK_EQ(v.audioSource, QString("focused"));
        CHECK(v.rejected.isEmpty());
    }
    // Plain booleans and a name only: anything else, the default, named.
    {
        const Video v = fixed({{"hdr_enabled", "yes"},
                               {"chroma_444_enabled", 1},
                               {"mute_host_audio", "false"},
                               {"audio_source", 3}});
        CHECK(!v.hdr);
        CHECK(!v.yuv444);
        CHECK(v.muteHostAudio);
        CHECK(v.audioSource.isEmpty());
        CHECK_EQ(v.rejected, (QStringList{"hdr_enabled", "chroma_444_enabled", "mute_host_audio",
                                          "audio_source"}));
    }
}

void testADeviceOnlyTurnsHdrAnd444Off()
{
    SECTION("multi-session video: a device turns HDR and 4:4:4 off for itself, never on");
    using MultiSessionVideo::forLaunch;
    const QJsonObject on{{"hdr_enabled", true}, {"chroma_444_enabled", true}};
    const QJsonObject off{{"hdr_enabled", false}, {"chroma_444_enabled", false}};
    // server.json on: a device that says false streams without them...
    {
        const std::optional<Video> v = forLaunch(true, on, off);
        CHECK(v && !v->hdr && !v->yuv444);
    }
    // ...one that says true, or nothing, or no boolean, keeps them.
    for (const QJsonObject& launch :
         {on, QJsonObject(), QJsonObject{{"hdr_enabled", "no"}, {"chroma_444_enabled", 0}}}) {
        const std::optional<Video> v = forLaunch(true, on, launch);
        CHECK(v && v->hdr && v->yuv444);
    }
    // server.json off: no device turns them on.
    {
        const std::optional<Video> v = forLaunch(true, off, on);
        CHECK(v && !v->hdr && !v->yuv444);
    }
}

void testNoBrowserCodec()
{
    SECTION("multi-session video: no device asks for the browser's own codec");
    using MultiSessionVideo::ultraCodec;
    const QJsonObject launch{{"ultra_codec", "pyrowave"}};
    CHECK(ultraCodec(MultiSessionVideo::forLaunch(true, QJsonObject(), launch), launch).isEmpty());
    // The key off: the launch's, as ever.
    CHECK_EQ(ultraCodec(std::nullopt, launch), QString("pyrowave"));
    CHECK(ultraCodec(std::nullopt, QJsonObject{{"ultra_codec", 1}}).isEmpty());
}

void testACodecOnlyStepsDown()
{
    SECTION("multi-session video: a device steps the codec down to one it decodes, never up");
    using MultiSessionVideo::deviceCodec;
    CHECK(deviceCodec(VideoCodec::HEVC, "h264") == VideoCodec::H264);
    CHECK(deviceCodec(VideoCodec::AV1, "hevc") == VideoCodec::HEVC);
    CHECK(deviceCodec(VideoCodec::AV1, " H264 ") == VideoCodec::H264);
    // Never up.
    CHECK(deviceCodec(VideoCodec::H264, "hevc") == VideoCodec::H264);
    CHECK(deviceCodec(VideoCodec::H264, "av1") == VideoCodec::H264);
    CHECK(deviceCodec(VideoCodec::HEVC, "av1") == VideoCodec::HEVC);
    // Nothing, or nothing it names: the server's.
    for (const QJsonValue& asked :
         {QJsonValue(), QJsonValue("auto"), QJsonValue("vp9"), QJsonValue(0), QJsonValue(true)})
        CHECK(deviceCodec(VideoCodec::HEVC, asked) == VideoCodec::HEVC);
}

void testTheLaunchAsksForNothing()
{
    SECTION("multi-session video: with the key on, the launch's video counts for nothing");
    using MultiSessionVideo::forLaunch;
    // Everything a page could send, a multi_session it made up included.
    const QJsonObject launch{{"multi_session", false},
                             {"video_codec", "av1"},
                             {"stream_height", 2160},
                             {"stream_aspect", "32:9"},
                             {"stream_fit_box", true},
                             {"stream_match_display", true},
                             {"stream_fps", 144},
                             {"stream_fps_max", 240},
                             {"client_refresh_mhz", 144000},
                             {"stream_bitrate_auto", false},
                             {"stream_bitrate", 150000},
                             {"hdr_enabled", true},
                             {"chroma_444_enabled", true},
                             {"mute_host_audio", false},
                             {"audio_source", "focused"},
                             {"ultra_codec", "pyrowave"}};
    const std::optional<Video> v = forLaunch(true, QJsonObject(), launch);
    CHECK(v.has_value());
    if (v) {
        CHECK(isDefault(*v));
        CHECK(!v->hdr && !v->yuv444 && v->muteHostAudio && v->audioSource.isEmpty());
        CHECK(MultiSessionVideo::ultraCodec(v, launch).isEmpty());
    }
    // The key off: no video of the server's, the launch keeps its own.
    CHECK(!forLaunch(false, QJsonObject(), launch).has_value());
    CHECK(!forLaunch(false, {{"multi_session_enabled", true}}, {{"multi_session", true}})
               .has_value());
    // A simpler codec than server.json's is the only thing a launch changes.
    const std::optional<Video> lower =
        forLaunch(true, {{"video_codec", "hevc"}, {"stream_fps", 30}}, {{"video_codec", "h264"}});
    CHECK(lower.has_value());
    if (lower) {
        CHECK(lower->codec == VideoCodec::H264);
        CHECK_EQ(lower->fps, 30);
    }
}

void testWhatThePageReads()
{
    SECTION("multi-session video: what the page reads, to show the choices it cannot make");
    Video v;
    v.codec = VideoCodec::HEVC;
    v.width = 2560;
    v.height = 1080;
    v.fps = 120;
    v.bitrateAuto = false;
    v.bitrateKbps = 40000;
    const QJsonObject obj = MultiSessionVideo::toJson(v);
    CHECK_EQ(obj.value("video_codec").toString(), QString("hevc"));
    CHECK_EQ(obj.value("stream_width").toInt(), 2560);
    CHECK_EQ(obj.value("stream_height").toInt(), 1080);
    CHECK_EQ(obj.value("stream_aspect").toString(), QString("auto"));
    CHECK_EQ(obj.value("stream_fps").toInt(), 120);
    CHECK(!obj.value("stream_bitrate_auto").toBool(true));
    CHECK_EQ(obj.value("stream_bitrate").toInt(), 40000);
    CHECK(!obj.value("hdr_enabled").toBool(true));
    CHECK(!obj.value("chroma_444_enabled").toBool(true));
    CHECK(obj.value("mute_host_audio").toBool(false));
    CHECK_EQ(obj.size(), 10);
}

} // namespace

void run_multi_session_video_tests()
{
    testDefaults();
    testCodec();
    testResolution();
    testAspect();
    testFrameRate();
    testBitrate();
    testTheHostState();
    testADeviceOnlyTurnsHdrAnd444Off();
    testNoBrowserCodec();
    testACodecOnlyStepsDown();
    testTheLaunchAsksForNothing();
    testWhatThePageReads();
}
