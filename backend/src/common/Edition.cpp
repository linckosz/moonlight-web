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

#include "common/Edition.h"

#include <cstring>

// Baked in by CMake. Fallback keeps the test runner (which does not define it)
// and tooling builds compiling.
#ifndef MW_VERSION
#define MW_VERSION "0.0.0-dev"
#endif

namespace mw::edition {

namespace {

bool g_devFlag = false;

constexpr bool kDevBuild =
#ifdef MW_EDITION_DEV
    true;
#else
    false;
#endif

} // namespace

QString productNameFor(bool devBuild)
{
    return devBuild ? QStringLiteral("MoonlightWebDev") : QStringLiteral("MoonlightWeb");
}

QString dataNameFor(bool devBuild, bool devFlag)
{
    QString name = productNameFor(devBuild);
    if (devFlag) name += QStringLiteral("-dev");
    return name;
}

QString productName()
{
    return productNameFor(kDevBuild);
}

QString displayNameFor(bool devBuild, bool devFlag)
{
    return devBuild || devFlag ? QStringLiteral("MoonlightWebDev") : QStringLiteral("MoonlightWeb");
}

QString versionFor(const QString& base, bool dev)
{
    // CI stamps the suffix itself (0.3.0.gb7c-dev), dotted in the Linux build
    // (0.3.0.gb7c.dev) because rpm refuses dashes.
    if (!dev || base.endsWith(QLatin1String("-dev")) || base.endsWith(QLatin1String(".dev")))
        return base;
    return base + QStringLiteral("-dev");
}

bool isStagingVersion(const QString& version)
{
    return version.endsWith(QLatin1String("-stg")) || version.endsWith(QLatin1String(".stg"));
}

bool isStagingBuild()
{
    return isStagingVersion(QStringLiteral(MW_VERSION));
}

void init(int argc, char** argv)
{
    g_devFlag = false;
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--dev") == 0) g_devFlag = true;
}

bool isDevBuild()
{
    return kDevBuild;
}

bool devFlag()
{
    return g_devFlag;
}

bool isDev()
{
    return kDevBuild || g_devFlag;
}

QString dataName()
{
    return dataNameFor(kDevBuild, g_devFlag);
}

QString displayName()
{
    return displayNameFor(kDevBuild, g_devFlag);
}

QString version()
{
    return versionFor(QStringLiteral(MW_VERSION), isDev());
}

quint16 defaultHttpPort()
{
    return isDev() ? kDevHttpPort : quint16(80);
}

quint16 defaultHttpsPort()
{
    return isDev() ? kDevHttpsPort : quint16(443);
}

QString iconAsset(const QString& file)
{
    return (isDev() ? QStringLiteral("assets/dev/") : QStringLiteral("assets/")) + file;
}

bool lanOnlyFrom(const QByteArray& value)
{
    const QByteArray v = value.trimmed().toLower();
    return v == "1" || v == "true" || v == "yes" || v == "on";
}

bool lanOnly()
{
    QByteArray value = qgetenv("MW_LAN_ONLY");
#ifdef MW_LAN_ONLY
    // Embedded at configure time (backend/CMakeLists.txt); the environment wins.
    if (value.isEmpty()) value = QByteArray(MW_LAN_ONLY);
#endif
    return lanOnlyFrom(value);
}

QString lanOnlyRefusal()
{
    return QStringLiteral("This instance is LAN-only (MW_LAN_ONLY is set): Internet access "
                          "cannot be enabled. Open it at its LAN address instead.");
}

bool stdoutIsPayload(int argc, char** argv)
{
    // Internal modes (a protocol, a helper's answer), the operator commands,
    // and the parser's own texts: two INFO lines ahead of the usage text is
    // exactly the kind of noise that breaks `moonlightweb --help | less`.
    static const char* const kModes[] = {"--stream-worker",
                                         "--worker-service",
                                         "--worker-service-install",
                                         "--worker-service-remove",
                                         "--owner-record",
                                         "--native-probe",
                                         "--vdisplay-apply",
                                         "--vdisplay-guard",
                                         "--vhid-apply",
                                         "--update-apply",
                                         "--open-on-desktop",
                                         "--status",
                                         "--new-pin",
                                         "--enable-internet",
                                         "--set-admin-password",
                                         "--clear-admin-password",
                                         "--open-link",
                                         "--print-link",
                                         "--wait-link",
                                         "--help",
                                         "--help-all",
                                         "-h",
                                         "-?",
                                         "--version",
                                         "-v"};
    // The stream limits and the viewers' microphone: operator commands too,
    // given with a value. And a script's request to the running server: its
    // answer is the output.
    static const char* const kWithValue[] = {"--max-allowed-frame-rate", "--max-allowed-bitrate",
                                             "--max-allowed-stream-resolution",
                                             "--allow-viewer-microphone", "--local-request"};
    for (int i = 1; i < argc; ++i) {
        for (const char* mode : kModes)
            if (std::strcmp(argv[i], mode) == 0) return true;
        for (const char* mode : kWithValue) {
            const std::size_t n = std::strlen(mode);
            if (std::strncmp(argv[i], mode, n) == 0 && (argv[i][n] == '\0' || argv[i][n] == '='))
                return true;
        }
    }
    return false;
}

bool isTransientCommand(const char* arg)
{
    // Both spellings: --status and --native-bench=<spec>. Matching the bare
    // prefix would also swallow a future --status-something, so the word ends
    // there or at its '='.
    static const char* const kTransient[] = {
        "--native-bench", "--status", "--new-pin", "--set-admin-password", "--clear-admin-password",
        "--enable-internet", "--update-apply", "--open-on-desktop", "--owner-record",
        "--remove-host-data",
        // A script's request to the running server, and the commands that hand
        // out or open a link to it: each runs beside a server that already
        // writes moonlightweb.log, and a run of its own there read as a start.
        "--local-request", "--print-link", "--open-link", "--wait-link"};
    if (!arg) return false;
    for (const char* flag : kTransient) {
        const std::size_t n = std::strlen(flag);
        if (std::strncmp(arg, flag, n) == 0 && (arg[n] == '\0' || arg[n] == '=')) return true;
    }
    return false;
}

} // namespace mw::edition
