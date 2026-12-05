/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "streaming/StreamConfig.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>

#include <optional>

/**
 * The video of a stream with several devices on it (multi_session_enabled,
 * issue #68): the server's, from server.json, and never a device's own
 * Settings, so that no device sets the picture of the others.
 *
 * Every value is held to the bounds the Settings routes write it with; one
 * outside them, or of the wrong type, takes the default below and is named in
 * Video::rejected. A setting that depends on each device's own screen (an
 * "Auto" or "Same as your device" resolution, an "Auto" frame rate or codec)
 * takes the default too, since it fixes nothing for everyone:
 *
 *   codec        H.264, which every browser decodes
 *   resolution   1080 lines at the host's shape
 *   frame rate   60
 *   bitrate      the server's automatic one (GuestProfile::autoBitrateKbps,
 *                for the size streamed once the administrator's ceilings hold)
 *
 * The host's own state follows server.json too, never one device: HDR and
 * 4:4:4 (each device may only turn them off, for a screen or a decoder that
 * cannot take them), the host's speakers and the sound the stream carries.
 * The browser's own codec (PyroWave) is never asked for.
 *
 * The administrator's ceilings (max_allowed_*) apply after this, as for any
 * other stream. Pure: the caller reads server.json and applies the result.
 */
namespace MultiSessionVideo {

inline constexpr int kDefaultHeight = 1080;
inline constexpr int kDefaultFps = 60;
/// The bounds AppSettings::setStreamFps, setStreamBitrate and
/// setStreamCustomSize write with.
inline constexpr int kFpsMax = 240;
inline constexpr int kBitrateMinKbps = 5000;
inline constexpr int kBitrateMaxKbps = 150000;
inline constexpr int kCustomSizeMin = 360;
inline constexpr int kCustomSizeMax = 4096;

struct Video
{
    VideoCodec codec = VideoCodec::H264;
    /// Lines of the picture.
    int height = kDefaultHeight;
    /// The width, for a "custom" size only; 0 = from the height and the shape.
    int width = 0;
    /// The host's shape as server.json names it ("16:9"…), or empty for the
    /// host's own, as the server knows it.
    QString aspect;
    int fps = kDefaultFps;
    /// The server's automatic bitrate, or bitrateKbps.
    bool bitrateAuto = true;
    int bitrateKbps = 0;
    /// HDR and 4:4:4, as server.json says, unless this device turned them off.
    bool hdr = false;
    bool yuv444 = false;
    /// The host's speakers muted while it streams (mute_host_audio).
    bool muteHostAudio = true;
    /// The sound the stream carries, as server.json names it; empty for the
    /// host's default (AppSettings::canonicalAudioSource reads it).
    QString audioSource;
    /// The keys of server.json whose value was out of bounds and took the
    /// default.
    QStringList rejected;
};

namespace detail {

/// @p value as a whole number, if it is one.
inline std::optional<int> wholeNumber(const QJsonValue& value)
{
    if (!value.isDouble()) return std::nullopt;
    const double d = value.toDouble();
    if (d < -1e9 || d > 1e9 || d != static_cast<double>(static_cast<int>(d))) return std::nullopt;
    return static_cast<int>(d);
}

inline std::optional<VideoCodec> namedCodec(const QString& name)
{
    if (name == QLatin1String("h264")) return VideoCodec::H264;
    if (name == QLatin1String("hevc")) return VideoCodec::HEVC;
    if (name == QLatin1String("av1")) return VideoCodec::AV1;
    return std::nullopt;
}

/// The ratios AppSettings::setStreamAspect writes.
inline bool knownAspect(const QString& aspect)
{
    static const QStringList kAspects = {"16:9", "16:10", "21:9", "4:3", "3:2", "32:9", "5:4"};
    return kAspects.contains(aspect);
}

/// How far a codec stands from the one every browser decodes.
inline int rank(VideoCodec codec)
{
    switch (codec) {
    case VideoCodec::H264: return 0;
    case VideoCodec::HEVC: return 1;
    case VideoCodec::AV1: return 2;
    case VideoCodec::Auto: break;
    }
    return -1;
}

} // namespace detail

/// The video server.json fixes for every device, @p file being its content.
inline Video fixed(const QJsonObject& file)
{
    using detail::wholeNumber;
    Video v;
    const auto reject = [&v](const char* key) { v.rejected.append(QLatin1String(key)); };

    // Codec. "auto" is each browser's own pick: H.264, like no value.
    if (file.contains(QLatin1String("video_codec"))) {
        const QJsonValue value = file.value(QLatin1String("video_codec"));
        const QString name = value.isString() ? value.toString().trimmed().toLower() : QString();
        if (const std::optional<VideoCodec> codec = detail::namedCodec(name))
            v.codec = *codec;
        else if (name != QLatin1String("auto"))
            reject("video_codec");
    }

    // Resolution: "fixed" (a rung) and "custom" (a pair) hold for everyone;
    // the others depend on each device's screen.
    const QJsonValue modeValue = file.value(QLatin1String("stream_resolution"));
    const QString mode = modeValue.isString() ? modeValue.toString() : QString();
    static const QStringList kDeviceModes = {"auto", "auto-perf", "auto-balanced", "device"};
    if (mode == QLatin1String("fixed")) {
        if (file.contains(QLatin1String("stream_height"))) {
            const std::optional<int> h = wholeNumber(file.value(QLatin1String("stream_height")));
            if (h && (*h == 720 || *h == 1080 || *h == 1440 || *h == 2160))
                v.height = *h;
            else
                reject("stream_height");
        }
    } else if (mode == QLatin1String("custom")) {
        const auto side = [&file](const char* key) -> std::optional<int> {
            if (!file.contains(QLatin1String(key))) return 0;
            const std::optional<int> n = wholeNumber(file.value(QLatin1String(key)));
            if (!n || *n < kCustomSizeMin || *n > kCustomSizeMax) return std::nullopt;
            return *n & ~1;
        };
        const std::optional<int> w = side("stream_custom_width");
        const std::optional<int> h = side("stream_custom_height");
        if (!w) reject("stream_custom_width");
        if (!h) reject("stream_custom_height");
        // Both sides, or neither (Settings' own 1920x1080): half a pair is
        // no size anyone asked for, and its missing side is named.
        if (w && h) {
            if (*w > 0 && *h > 0) {
                v.width = *w;
                v.height = *h;
            } else if (*w == 0 && *h == 0) {
                v.width = 1920;
                v.height = 1080;
            } else {
                reject(*w == 0 ? "stream_custom_width" : "stream_custom_height");
            }
        }
    } else if (!modeValue.isUndefined() && !kDeviceModes.contains(mode)) {
        reject("stream_resolution");
    }

    // The host's shape, where server.json names one; "auto" is the host's own.
    if (file.contains(QLatin1String("stream_aspect"))) {
        const QJsonValue value = file.value(QLatin1String("stream_aspect"));
        const QString aspect = value.isString() ? value.toString() : QString();
        if (detail::knownAspect(aspect))
            v.aspect = aspect;
        else if (aspect != QLatin1String("auto"))
            reject("stream_aspect");
    }

    // Frame rate: 0 is each device's own screen rate, so 60.
    if (file.contains(QLatin1String("stream_fps"))) {
        const std::optional<int> fps = wholeNumber(file.value(QLatin1String("stream_fps")));
        if (fps && *fps > 0 && *fps <= kFpsMax)
            v.fps = *fps;
        else if (!fps || *fps != 0)
            reject("stream_fps");
    }

    // Bitrate: a value of the owner's own, else the server's automatic one.
    bool automatic = true;
    if (file.contains(QLatin1String("stream_bitrate_auto"))) {
        const QJsonValue value = file.value(QLatin1String("stream_bitrate_auto"));
        if (value.isBool())
            automatic = value.toBool();
        else
            reject("stream_bitrate_auto");
    }
    if (!automatic && file.contains(QLatin1String("stream_bitrate"))) {
        const std::optional<int> kbps = wholeNumber(file.value(QLatin1String("stream_bitrate")));
        if (kbps && *kbps >= kBitrateMinKbps && *kbps <= kBitrateMaxKbps) {
            v.bitrateAuto = false;
            v.bitrateKbps = *kbps;
        } else {
            reject("stream_bitrate");
        }
    }

    // The host's state: plain booleans, and a name AppSettings checks.
    const auto flag = [&file, &reject](const char* key, bool fallback) {
        if (!file.contains(QLatin1String(key))) return fallback;
        const QJsonValue value = file.value(QLatin1String(key));
        if (value.isBool()) return value.toBool();
        reject(key);
        return fallback;
    };
    v.hdr = flag("hdr_enabled", false);
    v.yuv444 = flag("chroma_444_enabled", false);
    v.muteHostAudio = flag("mute_host_audio", true);
    if (file.contains(QLatin1String("audio_source"))) {
        const QJsonValue value = file.value(QLatin1String("audio_source"));
        if (value.isString())
            v.audioSource = value.toString();
        else
            reject("audio_source");
    }
    return v;
}

/// The codec a device streams in: the fixed one, or the one it asks for
/// (@p asked, its launch's "video_codec") when that one is simpler to decode
/// (H.264 under HEVC, either under AV1). Never a codec above the fixed one:
/// a device that cannot decode the server's codec steps down, and no device
/// steps everyone's stream up.
inline VideoCodec deviceCodec(VideoCodec fixedCodec, const QJsonValue& asked)
{
    if (!asked.isString()) return fixedCodec;
    const std::optional<VideoCodec> codec =
        detail::namedCodec(asked.toString().trimmed().toLower());
    if (!codec) return fixedCodec;
    return detail::rank(*codec) < detail::rank(fixedCodec) ? *codec : fixedCodec;
}

/// The video of a launch: none when the key is off (@p keyOn, the server's
/// own state, HttpRequest::multiSession), and the launch keeps its own;
/// otherwise the fixed one, whatever the launch asks for, but for a simpler
/// codec (deviceCodec), and HDR or 4:4:4 turned off by a launch that says
/// false. A launch that says nothing keeps server.json's.
inline std::optional<Video> forLaunch(bool keyOn, const QJsonObject& file,
                                      const QJsonObject& launch)
{
    if (!keyOn) return std::nullopt;
    Video v = fixed(file);
    v.codec = deviceCodec(v.codec, launch.value(QLatin1String("video_codec")));
    const auto turnedOff = [&launch](const char* key) {
        const QJsonValue value = launch.value(QLatin1String(key));
        return value.isBool() && !value.toBool();
    };
    if (turnedOff("hdr_enabled")) v.hdr = false;
    if (turnedOff("chroma_444_enabled")) v.yuv444 = false;
    return v;
}

/// The browser's own codec a launch asks for ("ultra_codec"): never with
/// several devices on the stream (@p ms), since it reconfigures the host's
/// encoder for that one browser.
inline QString ultraCodec(const std::optional<Video>& ms, const QJsonObject& launch)
{
    if (ms) return QString();
    const QJsonValue value = launch.value(QLatin1String("ultra_codec"));
    return value.isString() ? value.toString() : QString();
}

inline QString codecName(VideoCodec codec)
{
    switch (codec) {
    case VideoCodec::H264: return QStringLiteral("h264");
    case VideoCodec::HEVC: return QStringLiteral("hevc");
    case VideoCodec::AV1: return QStringLiteral("av1");
    case VideoCodec::Auto: break;
    }
    return QStringLiteral("h264");
}

/// What GET /api/settings/streaming tells the page, which shows the choices
/// it cannot make: the fixed video, before the administrator's ceilings
/// (which the page reads beside it).
inline QJsonObject toJson(const Video& v)
{
    QJsonObject obj;
    obj[QStringLiteral("video_codec")] = codecName(v.codec);
    obj[QStringLiteral("stream_height")] = v.height;
    obj[QStringLiteral("stream_width")] = v.width;
    obj[QStringLiteral("stream_aspect")] = v.aspect.isEmpty() ? QStringLiteral("auto") : v.aspect;
    obj[QStringLiteral("stream_fps")] = v.fps;
    obj[QStringLiteral("stream_bitrate_auto")] = v.bitrateAuto;
    obj[QStringLiteral("stream_bitrate")] = v.bitrateKbps;
    obj[QStringLiteral("hdr_enabled")] = v.hdr;
    obj[QStringLiteral("chroma_444_enabled")] = v.yuv444;
    obj[QStringLiteral("mute_host_audio")] = v.muteHostAudio;
    return obj;
}

} // namespace MultiSessionVideo
