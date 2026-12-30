# ============================================================================
# MoonlightWeb backend — cross-platform build (Windows x64/ARM64, Linux, macOS)
# Replaces the Windows-only qmake (.pro) + .bat toolchain.
#
#   cmake -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build -j
#
# Native deps (libdatachannel, miniupnpc, qmdnsengine, moonlight-common-c) are
# built statically from their own upstream CMakeLists via git submodules.
# OpenSSL: system package on Linux/macOS, prebuilt under libs/windows on Windows.
# ============================================================================
cmake_minimum_required(VERSION 3.21)
project(moonlightweb-backend VERSION 0.0.0 LANGUAGES C CXX)

# Single source of truth for the shipped version string. Priority:
#   1. -DMW_VERSION=x.y.z on the command line (release CI passes the v* tag)
#   2. `git describe` against the latest v* tag (local/dev builds; a build
#      past the tag reports e.g. 0.3.0.g412 — dots, not dashes, so the
#      string stays legal for rpm; UpdateChecker reads it as the tag itself,
#      so the release it was cut from is never offered as an update)
#   3. 0.0.0-dev, and nothing else. There is deliberately no literal release
#      number to fall back on: such a literal stops being true the day the
#      next release ships, and a build carrying it then claims to BE that
#      release. That is not hypothetical — a bench machine built from sources
#      without tags reported 0.2.1 long after 0.2.4 was out, wore it in the
#      header, and was offered an "update" that would have rolled it back.
#      0.0.0-dev cannot be mistaken for a release, by a reader or by
#      UpdateChecker, which refuses to nag a build that has no version.
set(MW_VERSION "" CACHE STRING "Application version override (empty = derive from git tag)")
if(NOT MW_VERSION)
    find_package(Git QUIET)
    if(Git_FOUND)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" describe --tags --match "v[0-9]*"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            RESULT_VARIABLE _mw_git_rc
            OUTPUT_VARIABLE _mw_git_describe
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    endif()
    if(Git_FOUND AND _mw_git_rc EQUAL 0)
        # v0.3.0-55-g41221df2 → 0.3.0.g412: the commit count is dropped and the
        # sha cut to three characters, as CI stamps it. Two commits sharing
        # those three characters then read the same; that is accepted.
        string(REGEX REPLACE "^v" "" _mw_git_describe "${_mw_git_describe}")
        string(REGEX REPLACE "-[0-9]+-g([0-9a-f][0-9a-f][0-9a-f])[0-9a-f]*$" ".g\\1"
               _mw_git_describe "${_mw_git_describe}")
        string(REPLACE "-" "." _mw_git_describe "${_mw_git_describe}")
        set(MW_VERSION "${_mw_git_describe}")
        # Watching these makes a plain `cmake --build` re-configure and pick up
        # the new version. HEAD alone is not enough: on a branch it only says
        # "ref: refs/heads/main" and no commit touches it — logs/HEAD (the
        # reflog) is what every commit, checkout and reset appends to. A new
        # tag lands as a loose file under refs/tags, which rewrites that
        # directory but neither of the files; missing it once left a build of
        # the v0.3.0 commit calling itself 0.2.4.548 and offering to "update"
        # to the release it already was.
        foreach(_mw_git_state HEAD logs/HEAD packed-refs refs/tags)
            if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../.git/${_mw_git_state}")
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                             "${CMAKE_CURRENT_SOURCE_DIR}/../.git/${_mw_git_state}")
            endif()
        endforeach()
    else()
        # Said out loud at configure time, because this is the one path where
        # the version is not derived from anything — and discovering that from
        # a wrong number in an already-running build costs far more than a
        # warning here does.
        set(MW_VERSION "0.0.0-dev")
        message(WARNING
            "No v* tag found (git missing, or sources copied without .git / "
            "cloned without tags): this build reports ${MW_VERSION} rather "
            "than a version. Pass -DMW_VERSION=x.y.z if it needs a real one.")
    endif()
endif()
message(STATUS "MW_VERSION: ${MW_VERSION}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# Export compile_commands.json (clangd / clang-tidy / IDE IntelliSense).
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# All third-party deps are linked statically into mw-server.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ── OpenSSL ────────────────────────────────────────────────────────────────
# Windows: prebuilt under libs/windows (committed). Non-standard layout
# (include/<arch>/openssl, lib/<arch>, import libs -> DLLs) so we point the
# OpenSSL_* cache vars explicitly; they propagate to the dep subprojects too.
# Linux/macOS: system package via find_package.
if(WIN32)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
        set(_mw_ssl_arch arm64)
    else()
        set(_mw_ssl_arch x64)
    endif()
    set(_mw_ssl "${CMAKE_CURRENT_SOURCE_DIR}/libs/windows")
    # Use the committed prebuilt when present for this arch (x64 and ARM64, made
    # by scripts/build-openssl-windows.ps1). Otherwise fall back to find_package
    # — supply OpenSSL via a vcpkg toolchain or OPENSSL_ROOT_DIR.
    if(EXISTS "${_mw_ssl}/lib/${_mw_ssl_arch}/libssl.lib")
        set(_mw_ssl_prebuilt ON)
        set(OPENSSL_ROOT_DIR     "${_mw_ssl}")
        set(OPENSSL_INCLUDE_DIR  "${_mw_ssl}/include/${_mw_ssl_arch}" CACHE PATH "" FORCE)
        set(OPENSSL_SSL_LIBRARY    "${_mw_ssl}/lib/${_mw_ssl_arch}/libssl.lib"    CACHE FILEPATH "" FORCE)
        set(OPENSSL_CRYPTO_LIBRARY "${_mw_ssl}/lib/${_mw_ssl_arch}/libcrypto.lib" CACHE FILEPATH "" FORCE)
        # Under MSVC, FindOpenSSL runs its own search and sets the two variables
        # above from what it found. Its search results are cache entries:
        # pinning them to the import libraries above pins the answer.
        foreach(_cfg RELEASE DEBUG)
            set(LIB_EAY_${_cfg} "${OPENSSL_CRYPTO_LIBRARY}" CACHE FILEPATH "" FORCE)
            set(SSL_EAY_${_cfg} "${OPENSSL_SSL_LIBRARY}" CACHE FILEPATH "" FORCE)
        endforeach()
    else()
        message(STATUS "No committed OpenSSL for ${_mw_ssl_arch} — relying on find_package")
    endif()
elseif(APPLE)
    # Homebrew keeps OpenSSL keg-only; help find_package locate it.
    foreach(_brew_ssl /opt/homebrew/opt/openssl@3 /usr/local/opt/openssl@3)
        if(EXISTS "${_brew_ssl}")
            set(OPENSSL_ROOT_DIR "${_brew_ssl}")
            break()
        endif()
    endforeach()
endif()
find_package(OpenSSL 1.1 REQUIRED)

# ── Qt 6 ───────────────────────────────────────────────────────────────────
# EntryPoint provides WinMain->main for the windowless (WIN32_EXECUTABLE) build.
find_package(Qt6 REQUIRED COMPONENTS Core Network WebSockets Widgets)
find_package(Qt6 QUIET COMPONENTS EntryPoint)
set(CMAKE_AUTOMOC ON)

# ── Threads (pthread on Unix) ──────────────────────────────────────────────
find_package(Threads REQUIRED)

# Declared here rather than next to the test targets below: native-host/ is
# added before them and gates its own test executable on this option.
# enable_testing() has to precede any add_test() in a subdirectory, hence here
# too — calling it again next to the security tests is harmless.
option(MW_BUILD_TESTS "Build cross-platform unit tests" ON)
if(MW_BUILD_TESTS)
    enable_testing()
endif()

# ── Native capture & encoding engine ───────────────────────────────────────
# MoonlightWeb's own capture/encode engine, for streaming THIS machine without
# Sunshine. Deliberately isolated: it links no Qt and no GPL dependency, so it
# stays relicensable on its own (backend/native-host/LICENSE.md), and a build
# step enforces that boundary. External hosts (Sunshine/Apollo/Wolf) keep the
# GameStream path and are untouched by it.
add_subdirectory(native-host)

# ── Native dependencies (static, built from submodules) ────────────────────

# moonlight-common-c (+ bundled ENet, nanors FEC). Its CMakeLists picks the
# right ENet platform sources (win32.c vs unix.c) and links OpenSSL crypto.
add_subdirectory(third_party/moonlight-common-c)

# Our patches on submodules, kept as files in third_party/patches rather than a
# fork: each is applied to the submodule's working tree at configure time, once
# (a patch that already reverses cleanly is left alone). A later patch may rewrite
# lines an earlier one wrote, and the earlier one then no longer reverses on a tree
# holding both: REQUIRED_BY names the later patches, and if one of them reverses, the earlier
# one is in.
find_package(Git REQUIRED)
function(mw_apply_patch dir patch)
    cmake_parse_arguments(PARSE_ARGV 2 ARG "" "" "REQUIRED_BY")
    set(patches "${CMAKE_CURRENT_SOURCE_DIR}/third_party/patches")
    # The checks below mean something only in the submodule's own repository. A
    # submodule never checked out is a plain folder inside ours: git then reads the
    # patch's paths from our root, ignores them all as outside the folder, and
    # "--reverse --check" passes on nothing, so the patch is taken as applied and
    # the build fails much later, at a call the patch was there to add.
    # Outside any repository, the patches apply to the files as they are.
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${dir}" rev-parse --show-toplevel
                    RESULT_VARIABLE no_repo OUTPUT_VARIABLE top ERROR_QUIET
                    OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(no_repo EQUAL 0)
        file(REAL_PATH "${dir}" want)
        file(REAL_PATH "${top}" top)
        if(NOT top STREQUAL want)
            file(RELATIVE_PATH sub "${CMAKE_CURRENT_SOURCE_DIR}" "${dir}")
            message(FATAL_ERROR "${dir} is not a checked-out submodule, so ${patch} cannot "
                                "be applied to it. Check the submodules out, then configure "
                                "again:\n"
                                "  git -C \"${CMAKE_CURRENT_SOURCE_DIR}\" submodule update "
                                "--init --recursive \"${sub}\"")
        endif()
    endif()
    foreach(in_tree IN ITEMS ${ARG_REQUIRED_BY} ${patch})
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${dir}" apply --reverse --check
                                "${patches}/${in_tree}"
                        RESULT_VARIABLE applied OUTPUT_QUIET ERROR_QUIET)
        if(applied EQUAL 0)
            return()
        endif()
    endforeach()
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${dir}" apply "${patches}/${patch}"
                    RESULT_VARIABLE failed ERROR_VARIABLE why)
    if(NOT failed EQUAL 0)
        message(FATAL_ERROR "${patch} does not apply to ${dir}: ${why}"
                            "Either the submodule moved (refresh the patch), or this tree "
                            "holds an earlier version of one of our patches. For the second, "
                            "put the submodule's files back and configure again. This drops "
                            "every change made in that folder; a file one of our patches added "
                            "stays there as untracked and must be deleted too:\n"
                            "  git -C \"${dir}\" checkout -- .\n"
                            "  git -C \"${dir}\" status --short")
    endif()
    message(STATUS "applied ${patch}")
endfunction()

# libdatachannel: the DSCP of outgoing packets settable (rtc::SetDscpSettings),
# where upstream writes EF / AF42 / AF11 in. The server puts the sound in EF and
# the rest in AF41 (plan « le son et la priorité des paquets », D5 and D9).
mw_apply_patch("${CMAKE_CURRENT_SOURCE_DIR}/third_party/libdatachannel"
               libdatachannel-dscp-settings.patch
               REQUIRED_BY libdatachannel-track-video-dscp.patch)
# DtlsSrtpTransport copies every RTP packet with make_message(size, orig), which
# dropped the DSCP the track had set: the sound left in the video's class, never
# its own (bench of 21/10). A patch of its own, so a tree with the one above
# already applied takes it too.
mw_apply_patch("${CMAKE_CURRENT_SOURCE_DIR}/third_party/libdatachannel"
               libdatachannel-srtp-dscp.patch)
# A track's class follows the type of its section, so the frames on the audio
# road (an audio section) would leave in the sound's class. Track::setVideoDscp
# keeps them in the video's. A patch of its own, for the same reason.
mw_apply_patch("${CMAKE_CURRENT_SOURCE_DIR}/third_party/libdatachannel"
               libdatachannel-track-video-dscp.patch)
# libjuice gives up marking on Windows without trying; on Windows 11 an
# unelevated setsockopt(IP_TOS) does mark, under the service too. Chosen over a
# QoS policy laid by the installer, which Windows leaves out of force after a
# reboot on a PC outside a domain (bench of 12/10, even with "Do not use NLA").
option(MW_LIBJUICE_WINDOWS_DSCP "Let libjuice set the DSCP on Windows" ON)
set(MW_LIBJUICE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libdatachannel/deps/libjuice")
if(WIN32 AND MW_LIBJUICE_WINDOWS_DSCP)
    mw_apply_patch("${MW_LIBJUICE_DIR}" libjuice-windows-diffserv.patch)
else()
    # Switched back off: the patch comes out again.
    set(p "${CMAKE_CURRENT_SOURCE_DIR}/third_party/patches/libjuice-windows-diffserv.patch")
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${MW_LIBJUICE_DIR}" apply --reverse --check "${p}"
                    RESULT_VARIABLE applied OUTPUT_QUIET ERROR_QUIET)
    if(applied EQUAL 0)
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${MW_LIBJUICE_DIR}" apply --reverse "${p}")
        message(STATUS "took libjuice-windows-diffserv.patch out")
    endif()
endif()
# macOS refuses IP_TOS on libjuice's dual-stack socket and IPV6_TCLASS marks
# IPv6 only: a stream to an IPv4 peer left unmarked (bench of 16/10). Each such
# packet carries the class itself instead.
if(APPLE)
    mw_apply_patch("${MW_LIBJUICE_DIR}" libjuice-macos-diffserv.patch)
endif()
# libjuice's ICE-TCP only dials, and a browser only dials too (it never even
# signals its TCP candidates): where UDP is blocked, no pair could form (bench of
# 23/10). This one listens as well, on the TCP side of the agent's UDP port and
# only while the checks run, behind a gate that reads nothing past an
# authenticated Binding request. A connection asks for it through
# rtc::Configuration::enableIceTcpPassive, the second patch; the server does
# when the owner sets ice_tcp_passive. docs/design/ice-tcp-passive.md
mw_apply_patch("${MW_LIBJUICE_DIR}" libjuice-ice-tcp-passive.patch
               REQUIRED_BY libjuice-ice-mux.patch)
mw_apply_patch("${CMAKE_CURRENT_SOURCE_DIR}/third_party/libdatachannel"
               libdatachannel-ice-tcp-passive.patch
               REQUIRED_BY libdatachannel-ice-mux.patch libdatachannel-ice-credentials.patch)
# A datagram longer than libjuice's read buffer: Windows reports it as an error,
# other systems cut it short. With this one libjuice drops it there too.
mw_apply_patch("${MW_LIBJUICE_DIR}" libjuice-udp-long-datagram.patch)
# Every stream on the same UDP ports, each in its own worker process: an agent
# can send on sockets another process holds and reads, and take its datagrams
# from a feed socket, each behind a header naming where it came from and which
# socket it came in on (juice_set_shared_sockets). One pair per peer address and
# socket, the first socket preferred. Nothing changes for an agent that is given
# no such sockets. It rewrites lines of the patch above, hence REQUIRED_BY there.
mw_apply_patch("${MW_LIBJUICE_DIR}" libjuice-ice-mux.patch)
# And the way to it through libdatachannel: rtc::Configuration::iceSharedSockets
# gives a PeerConnection's agent such sockets, with ICE credentials of its own.
mw_apply_patch("${CMAKE_CURRENT_SOURCE_DIR}/third_party/libdatachannel"
               libdatachannel-ice-mux.patch
               REQUIRED_BY libdatachannel-ice-credentials.patch)
# rtc::Configuration::iceUfrag and icePwd: every agent takes the ICE credentials the server draws
# (mw::ice::newCredentials). A pair that is not valid refuses the connection. After the patch
# above: it rewrites lines next to those of the two libdatachannel patches above, hence
# REQUIRED_BY there. It does not apply without them.
mw_apply_patch("${CMAKE_CURRENT_SOURCE_DIR}/third_party/libdatachannel"
               libdatachannel-ice-credentials.patch)
# No socket or pipe of libjuice passes to a process the program starts: created closed at exec,
# or not inheritable on Windows. Applied after the passive TCP: it touches lines that one wrote.
mw_apply_patch("${MW_LIBJUICE_DIR}" libjuice-no-inherit.patch)
# Random bytes from the system alone (arc4random_buf, getrandom, /dev/urandom, BCryptGenRandom).
# Without a working source no agent is made, and a running agent goes to FAILED and sends
# nothing more. None of the patches above touches random.c.
mw_apply_patch("${MW_LIBJUICE_DIR}" libjuice-random.patch)

# libdatachannel (WebRTC DataChannel + media). Match the previous .bat flags.
set(NO_WEBSOCKET ON  CACHE BOOL "" FORCE)
set(NO_MEDIA     OFF CACHE BOOL "" FORCE)
set(NO_EXAMPLES  ON  CACHE BOOL "" FORCE)
set(NO_TESTS     ON  CACHE BOOL "" FORCE)
# Prevent libsrtp (sub-dep) from building its test drivers (cipher_driver, etc.),
# which otherwise clutter the run-target list in IDEs like Qt Creator.
set(LIBSRTP_TEST_APPS OFF CACHE BOOL "" FORCE)
set(USE_GNUTLS   OFF CACHE BOOL "" FORCE)
set(USE_MBEDTLS  OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/libdatachannel)

# miniupnpc (UPnP-IGD port mapping). Static only.
set(UPNPC_BUILD_STATIC ON  CACHE BOOL "" FORCE)
set(UPNPC_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(UPNPC_BUILD_TESTS  OFF CACHE BOOL "" FORCE)
set(UPNPC_BUILD_SAMPLE OFF CACHE BOOL "" FORCE)
# No socket of miniupnpc passes to a process the program starts either. Its sockets are opened
# when a stream asks the router for a hole, so as a worker starts.
mw_apply_patch("${CMAKE_CURRENT_SOURCE_DIR}/third_party/miniupnp" miniupnpc-no-inherit.patch)
add_subdirectory(third_party/miniupnp/miniupnpc miniupnpc-build)

# miniupnpc ships flat headers in include/, but our code includes them as
# <miniupnpc/*.h>; stage a miniupnpc/-prefixed copy in the build tree.
file(COPY third_party/miniupnp/miniupnpc/include/
     DESTINATION ${CMAKE_CURRENT_BINARY_DIR}/miniupnpc_include/miniupnpc)

# qmdnsengine (mDNS discovery). The vendored CMakeLists hardcodes Qt5, so build
# it ourselves as a static Qt6 library instead of add_subdirectory.
set(QMDNS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/qmdnsengine/qmdnsengine/src)
configure_file(
    ${QMDNS_DIR}/qmdnsengine_export.h.in
    ${CMAKE_CURRENT_BINARY_DIR}/qmdnsengine_gen/qmdnsengine_export.h
)
file(GLOB QMDNS_SOURCES ${QMDNS_DIR}/src/*.cpp)
file(GLOB QMDNS_HEADERS ${QMDNS_DIR}/include/qmdnsengine/*.h)
add_library(qmdnsengine STATIC ${QMDNS_SOURCES} ${QMDNS_HEADERS})
set_target_properties(qmdnsengine PROPERTIES AUTOMOC ON)
target_include_directories(qmdnsengine PUBLIC
    ${QMDNS_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}/qmdnsengine_gen
)
target_link_libraries(qmdnsengine PUBLIC Qt6::Network)

# ── mw-server target ───────────────────────────────────────────────────────
# Explicit source list (excludes unused EnetControlStream/
# InputCrypto/InputEncoder which are not part of the current build).
add_executable(mw-server
    src/main.cpp
    src/common/PairingCrypto.cpp
    src/common/PinBinding.cpp
    src/streaming/SdpFingerprint.cpp
    src/server/AuthManager.cpp
    src/server/AppSettings.cpp
    src/server/AudioApps.cpp
    src/server/Provisioning.cpp
    src/server/ConnectionGuard.cpp
    src/server/HostKeyVault.cpp
    src/server/OwnerHandoff.cpp
    src/server/HttpServer.cpp
    src/server/ControlChannel.cpp
    src/server/LocalChannel.cpp
    src/server/LocalRequest.cpp
    src/server/ControlTunnel.cpp
    src/server/InternetAccessOff.cpp
    src/server/HttpParser.cpp
    src/server/RequestGuard.cpp
    src/server/LanHttp.cpp
    src/server/LanHttpPairing.cpp
    src/server/ConnectionHistory.cpp
    src/server/CertManager.cpp
    src/server/StaticFileHandler.cpp
    src/server/HomeScreenShell.cpp
    src/server/AppLinks.cpp
    src/server/RestRouter.cpp
    src/server/ShareManager.cpp
    src/server/GuestProfile.cpp
    src/server/MultiSessionPin.cpp
    src/server/StreamPins.cpp
    src/server/StreamRoles.cpp
    src/server/StreamDesk.cpp
    src/server/StartPin.cpp
    src/server/MultiSessionGate.cpp
    src/server/OwnerProof.cpp
    src/server/SessionPool.cpp
    src/server/ServerRestart.cpp
    src/server/SharedPortsRestart.cpp
    src/server/StreamOwner.cpp
    src/server/EncodeGpuAsk.cpp
    src/server/SeatClaims.cpp
    src/server/routes/AuthRoutes.cpp
    src/server/routes/AuthStatusRoute.cpp
    src/server/routes/HostKeyRoute.cpp
    src/server/routes/LaunchGate.cpp
    src/server/routes/PinProofRoutes.cpp
    src/server/routes/HostRoutes.cpp
    src/server/routes/HostAppRoutes.cpp
    src/server/routes/AppLinkRoutes.cpp
    src/server/HostAppImage.cpp
    src/server/HostAppLauncher.cpp
    src/server/LauncherDetect.cpp
    src/server/routes/ShareRoutes.cpp
    src/server/routes/JoinRoutes.cpp
    src/server/routes/JoinPinRoutes.cpp
    src/server/routes/SystemRoutes.cpp
    src/server/routes/LogRoutes.cpp
    src/server/routes/ErrorRoutes.cpp
    src/server/ErrorReports.cpp
    src/server/Feedback.cpp
    src/server/routes/FeedbackRoutes.cpp
    src/server/routes/PairRequestRoutes.cpp
    src/server/routes/LanHttpRoutes.cpp
    src/server/HouseLink.cpp
    src/server/PhonePairing.cpp
    src/server/LogArchive.cpp
    src/server/LogScrubber.cpp
    src/server/ClientLogLines.cpp
    src/common/Logger.cpp
    src/common/PrivilegedPlace.cpp
    src/common/RunFlags.cpp
    src/common/ZipWriter.cpp
    src/common/CrashHandler.cpp
    src/common/DesktopSession.cpp
    src/common/LoopbackKey.cpp
    src/common/Edition.cpp
    src/common/OwnerAccount.cpp
    src/common/LinuxCapabilities.cpp
    src/common/RendezvousId.cpp
    src/common/InheritedEnvironment.cpp
    # OpenSSL never reads a configuration file (first thing in main()).
    src/common/OpensslNoConfig.cpp
    # A child of the server gets its standard channels and nothing else.
    src/common/ChildStdio.cpp
    # A stop by signal quits as the quit route does (Unix), and no worker starts after it.
    src/common/QuitSignals.cpp
    # The end of the Windows session quits as the quit route does.
    src/common/SessionEnd.cpp
    # A restart told by the worker service, to a server no WM_ENDSESSION reaches.
    src/common/EndingEvent.cpp
    src/common/ServiceEnding.cpp
    src/network/RendezvousClient.cpp
    src/network/AddressRace.cpp
    src/network/UPNPClient.cpp
    src/network/LinkAddresses.cpp
    src/network/RouterPortCore.cpp
    src/network/RouterHoles.cpp
    src/network/SocketTables.cpp
    src/network/PortIdentity.cpp
    src/network/IceMuxCore.cpp
    src/network/IceMux.cpp
    src/network/IceMuxTcpCore.cpp
    src/network/IceMuxTcp.cpp
    src/network/IceMuxPorts.cpp
    src/network/SharedPortsReach.cpp
    src/network/SharedPortsCheck.cpp
    src/network/Tcp443Guard.cpp
    src/network/Tcp443Demand.cpp
    src/network/AllowedPorts.cpp
    src/network/Tcp443Probe.cpp
    src/network/RouterPortAllocator.cpp
    src/network/StunClient.cpp
    src/network/InternetAccessManager.cpp
    src/network/GeoIpService.cpp
    src/network/SessionMetrics.cpp
    src/network/UpdateChecker.cpp
    src/network/SelfUpdater.cpp
    src/network/UpdateApply.cpp
    src/network/UpdateApplyRules.cpp
    src/network/MdnsAdvertiser.cpp
    src/TrayManager.cpp
    src/ViewerNotices.cpp
    src/HostTranslator.cpp
    src/Autostart.cpp
    src/DisplaySleep.cpp
    src/LatencyFlag.cpp
    src/LatencyBeep.cpp
    src/backend/NvHTTP.cpp
    src/backend/NvComputer.cpp
    src/backend/HostCertCheck.cpp
    src/backend/ComputerManager.cpp
    src/backend/IdentityManager.cpp
    src/backend/NvPairingManager.cpp
    src/backend/PairingChain.cpp
    src/backend/SunshineRestClient.cpp
    src/backend/WolfApiClient.cpp
    src/backend/MultiSeatApiClient.cpp
    src/backend/streambackend/BackendProbe.cpp
    src/backend/streambackend/HostOsProbe.cpp
    src/backend/streambackend/StreamBackendRegistry.cpp
    src/backend/streambackend/GameStreamBackend.cpp
    src/backend/streambackend/WolfBackend.cpp
    src/backend/streambackend/MultiSeatBackend.cpp
    src/backend/streambackend/NativeHostBackend.cpp
    src/backend/streambackend/NativeCapabilitiesJson.cpp
    src/backend/streambackend/NativeProbeService.cpp
    src/backend/streambackend/StreamBackendSetup.cpp
    src/backend/SunshineInstaller.cpp
    src/backend/GamepadDriver.cpp
    src/backend/VirtualDisplay.cpp
    src/backend/VirtualDisplayRules.cpp
    src/backend/VirtualDisplayJob.cpp
    src/backend/VirtualDisplayApply.cpp
    src/backend/DriverPackage.cpp
    src/backend/VirtualHidApply.cpp
    # Listed as a source although it is a header: it declares a Q_OBJECT with no
    # .cpp of its own (it is the pure media-engine interface), and AUTOMOC only
    # moc's a header it can see in the target.
    src/streaming/IMediaEngine.h
    src/streaming/RelayBase.cpp
    src/streaming/StreamConfig.cpp
    src/streaming/Session.cpp
    src/streaming/InputWatchdog.cpp
    src/streaming/MoonlightShim.cpp
    src/streaming/NativeMediaEngine.cpp
    # The HID passthrough's hidattach: the page's WebHID collections, read.
    src/streaming/HidCollectionsJson.cpp
    # Its wheels kept between two streams, from one worker to the next.
    src/streaming/HidParkedJson.cpp
    src/streaming/HidParkingTransfer.cpp
    src/streaming/IceMuxClient.cpp
    src/streaming/IceMuxHandles.cpp
    src/streaming/FeedInfo.cpp
    src/streaming/FeedPublisher.cpp
    src/streaming/FeedInputReplay.cpp
    src/streaming/FeedInputUplink.cpp
    src/streaming/FeedSubscriber.cpp
    src/streaming/SharedFeed.cpp
    src/streaming/NativeBench.cpp
    src/streaming/ClipboardBridge.cpp
    src/streaming/ClipboardSensitivity.cpp
    src/streaming/ClipboardShare.cpp
    src/streaming/HostAudioSink.cpp
    # The viewer's microphone, played into this machine's virtual one; its OS
    # backend (MicOutput*.cpp) is chosen below.
    src/streaming/MicUplink.cpp
    src/streaming/StreamRelay.cpp
    src/streaming/DataChannelRelay.cpp
    src/streaming/PacketMarking.cpp
    src/streaming/SctpCounters.cpp
    src/streaming/HostUplinkReader.cpp
    src/streaming/HostUploadCap.cpp
    src/streaming/SctpFlood.cpp
    src/streaming/FrameSender.cpp
    src/streaming/AroadPacer.cpp
    src/streaming/MediaTrackRelay.cpp
    src/streaming/SignalingServer.cpp
    src/streaming/StreamWorkerHost.cpp
    src/streaming/ConsoleSession.cpp
    src/streaming/WorkerService.cpp
    src/streaming/RemoteDesktopReturn.cpp
    src/streaming/RemoteDesktopReturnPolicy.cpp
    src/streaming/worker/StreamWorkerMain.cpp
    src/streaming/worker/CoopSessionResolver.cpp
)

# ── Edition ────────────────────────────────────────────────────────────────
# prod: what a v* tag ships, "MoonlightWeb". dev: every other CI build,
# "MoonlightWebDev" — an installable pre-release that must sit beside a
# production install without touching it, so it differs wherever an operating
# system keys something on a name (firewall rules, TCC grants, services,
# packages) and in its state, ports, introduction server, icons and version.
# See src/common/Edition.h. Local builds default to prod so the binary name the
# scripts and skills launch does not move; they get the DEV look with --dev.
set(MW_EDITION "prod" CACHE STRING "Edition to build: prod (MoonlightWeb) or dev (MoonlightWebDev)")
set_property(CACHE MW_EDITION PROPERTY STRINGS prod dev)
if(MW_EDITION STREQUAL "dev")
    set(MW_APP_NAME "MoonlightWebDev")
    target_compile_definitions(mw-server PRIVATE MW_EDITION_DEV)
elseif(MW_EDITION STREQUAL "prod")
    set(MW_APP_NAME "MoonlightWeb")
else()
    message(FATAL_ERROR "MW_EDITION must be prod or dev (got '${MW_EDITION}')")
endif()
message(STATUS "MW_EDITION: ${MW_EDITION} (${MW_APP_NAME})")

# Ship the binary under the edition's name regardless of the CMake target name.
set_target_properties(mw-server PROPERTIES OUTPUT_NAME ${MW_APP_NAME})

# App Nap suppression during streaming (Objective-C++, macOS only).
if(APPLE)
    target_sources(mw-server PRIVATE src/common/MacActivity.mm)
    # The icon of a launcher found on this Mac, for its card (HostAppImage).
    target_sources(mw-server PRIVATE src/server/HostAppImageMac.mm)
    # A card's new windows onto the virtual display (HostAppLauncher).
    target_sources(mw-server PRIVATE src/server/HostAppLauncherMac.mm)
    target_link_libraries(mw-server PRIVATE "-framework AppKit" "-framework ApplicationServices")
endif()

# ── Click-to-photon flag: the per-platform backends ────────────────────────
# Windows lives in LatencyFlag.cpp itself. macOS and Linux/X11 are separate
# files, added only where they compile; LatencyFlag.cpp falls back to an inert
# stub when neither define is set. See LatencyFlag.h.
if(APPLE)
    target_sources(mw-server PRIVATE src/LatencyFlagMac.mm)
    target_compile_definitions(mw-server PRIVATE MW_LATENCY_FLAG_MAC)
    # CGEventTap + NSWindow, and CATransaction to hand the flag to the window
    # server at once. Foundation/Security are already linked below.
    target_link_libraries(mw-server PRIVATE "-framework AppKit" "-framework ApplicationServices"
                                            "-framework QuartzCore")
elseif(UNIX)
    # Optional, like the native host's own Linux dependencies: without the X11
    # headers CMake still builds — the stub, whose unsupportedReason() names the
    # missing package rather than claiming the machine cannot show a flag.
    find_package(X11)
    if(X11_FOUND)
        target_sources(mw-server PRIVATE src/LatencyFlagX11.cpp)
        target_compile_definitions(mw-server PRIVATE MW_LATENCY_FLAG_X11)
        target_include_directories(mw-server PRIVATE ${X11_INCLUDE_DIR})
        target_link_libraries(mw-server PRIVATE ${X11_LIBRARIES})
        # RandR enumerates monitors and reports a display arriving or leaving;
        # Xshape makes the flag click-through. Both are refinements, not
        # requirements: without RandR the flag covers the whole X screen as one,
        # without Xshape it would swallow a click landing on it.
        if(X11_Xrandr_FOUND)
            target_compile_definitions(mw-server PRIVATE MW_HAVE_XRANDR)
            target_link_libraries(mw-server PRIVATE ${X11_Xrandr_LIB})
            # A card's new X11 windows onto the virtual display, the primary
            # monitor RandR names. Without it they stay where they open.
            target_sources(mw-server PRIVATE src/server/HostAppLauncherX11.cpp)
            target_compile_definitions(mw-server PRIVATE MW_HOST_APP_X11)
        else()
            message(STATUS "LatencyFlag: no libXrandr — the flag will not follow a monitor change")
        endif()
        if(X11_Xshape_FOUND)
            target_compile_definitions(mw-server PRIVATE MW_HAVE_XSHAPE)
            target_link_libraries(mw-server PRIVATE ${X11_Xext_LIB})
        else()
            message(STATUS "LatencyFlag: no Xshape — the flag will not be click-through")
        endif()
    else()
        message(STATUS "LatencyFlag: no X11 headers — click-to-photon will report itself absent")
    endif()
endif()

# ── The viewer's microphone (src/streaming/MicOutput.h) ────────────────────
# Windows plays it into a virtual cable through WASAPI (no dependency); Linux
# into a PipeWire virtual source, libpipewire opened with dlopen — headers only
# here, as for the native host, so a machine without it still starts. Without
# the headers the build carries the stub, which says why.
# The installer's request that the running server quit, and the child the
# self-update starts and never ends (server/QuitServer.h, common/OwnedChild.h).
if(WIN32)
    target_sources(mw-server PRIVATE src/server/QuitServer.cpp src/common/OwnedChild.cpp)
endif()

if(WIN32)
    target_sources(mw-server PRIVATE src/streaming/MicOutputWindows.cpp)
elseif(UNIX AND NOT APPLE)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(MW_MIC_PIPEWIRE QUIET libpipewire-0.3)
    endif()
    if(MW_MIC_PIPEWIRE_FOUND)
        message(STATUS "Microphone: PipeWire ${MW_MIC_PIPEWIRE_VERSION} ON")
        target_sources(mw-server PRIVATE src/streaming/MicOutputPipeWire.cpp)
        target_include_directories(mw-server SYSTEM PRIVATE ${MW_MIC_PIPEWIRE_INCLUDE_DIRS})
        target_compile_options(mw-server PRIVATE ${MW_MIC_PIPEWIRE_CFLAGS_OTHER})
    else()
        message(WARNING "Microphone OFF — install libpipewire-0.3-dev to build it")
        target_sources(mw-server PRIVATE src/streaming/MicOutputNone.cpp)
    endif()
else()
    target_sources(mw-server PRIVATE src/streaming/MicOutputNone.cpp)
endif()

# libopus decodes it. The native host builds the same submodule when it has a
# sound to encode; a build where it does not (no PipeWire headers, the
# container's relay-only image) gets it from here.
if(NOT TARGET opus)
    set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
    set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
    set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
    add_subdirectory(native-host/third_party/opus ${CMAKE_CURRENT_BINARY_DIR}/opus-mic
                     EXCLUDE_FROM_ALL)
    set_target_properties(opus PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
endif()
target_link_libraries(mw-server PRIVATE Opus::opus)
target_include_directories(mw-server SYSTEM PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/native-host/third_party/opus/include)

# Windows release builds run windowless (no console): logs go to a file next to
# the exe (see main.cpp). Debug keeps the console for development. WIN32_EXECUTABLE
# switches to /SUBSYSTEM:WINDOWS, so Qt6::EntryPoint must provide WinMain->main.
if(WIN32)
    set_target_properties(mw-server PROPERTIES WIN32_EXECUTABLE $<CONFIG:Release>)
    if(TARGET Qt6::EntryPoint)
        target_link_libraries(mw-server PRIVATE Qt6::EntryPoint)
    endif()
    # Embed the app icon so Explorer / taskbar / shortcuts show the logo — the
    # blue one for the DEV edition (scripts/make-dev-icons.py).
    enable_language(RC)
    if(MW_EDITION STREQUAL "dev")
        set(MW_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/assets/dev/favicon.ico")
    else()
        set(MW_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/assets/favicon.ico")
    endif()
    configure_file(app_icon.rc.in "${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc" @ONLY)
    target_sources(mw-server PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc")
endif()

target_include_directories(mw-server PRIVATE
    src
    # The native engine's public API. Only NativeMediaEngine includes it; the
    # library itself links nothing from here (see native-host/LICENSE.md).
    native-host/include
    third_party/qmdnsengine/qmdnsengine/src/include
    third_party/qmdnsengine
    third_party/moonlight-common-c/src
    third_party/moonlight-common-c/enet/include
    # usrsctp (built inside libdatachannel): DataChannelRelay reads its
    # retransmission counters.
    third_party/libdatachannel/deps/usrsctp/usrsctplib
    ${CMAKE_CURRENT_BINARY_DIR}/miniupnpc_include
)

target_compile_definitions(mw-server PRIVATE
    RTC_STATIC
    RTC_ENABLE_WEBSOCKET=0
    RTC_ENABLE_MEDIA=1
    MW_HAVE_MINIUPNPC
    MINIUPNP_STATICLIB
    MW_VERSION="${MW_VERSION}"
    PROJECT_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../"
    FRONTEND_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../frontend/"
    CERT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/cert/"
)

# Optional build-time cert embedding (CI/production). Reads env vars only;
# multi-line PEM is passed pre-escaped by the CI. Skipped when unset.
if(DEFINED ENV{MW_CERT_PEM} AND NOT "$ENV{MW_CERT_PEM}" STREQUAL "")
    target_compile_definitions(mw-server PRIVATE MW_CERT_PEM="$ENV{MW_CERT_PEM}")
    message(STATUS "MW_CERT_PEM embedded at build time")
endif()
if(DEFINED ENV{MW_CERT_KEY} AND NOT "$ENV{MW_CERT_KEY}" STREQUAL "")
    target_compile_definitions(mw-server PRIVATE MW_CERT_KEY="$ENV{MW_CERT_KEY}")
    message(STATUS "MW_CERT_KEY embedded at build time")
endif()

# Optional build-time embedding of the project's own service config
# (CI/production), so the distributed binary carries it without shipping a .env
# file. MW_PDNS_TOKEN is no longer a DNS credential: it is the shared API key
# for the update relay and the metrics endpoint, and its presence is how an
# official build is told apart from one someone compiled themselves.
# Values come from CI secrets (env vars at configure time); skipped when unset.
# A runtime env var / local .env still wins — see applyEmbeddedEnvDefaults().
foreach(_mw_var MW_DOMAIN MW_PDNS_TOKEN)
    if(DEFINED ENV{${_mw_var}} AND NOT "$ENV{${_mw_var}}" STREQUAL "")
        target_compile_definitions(mw-server PRIVATE ${_mw_var}="$ENV{${_mw_var}}")
        message(STATUS "${_mw_var} embedded at build time")
    endif()
endforeach()

# MW_LAN_ONLY=1 in the configure environment bakes a LAN-only binary: no
# rendezvous, no STUN, no UPnP, Internet Access refused (src/common/Edition.h).
# For forks developing on their LAN — see CLAUDE-LAN-DEV-SETUP.md. A runtime
# MW_LAN_ONLY (.env included) still wins.
if(DEFINED ENV{MW_LAN_ONLY} AND NOT "$ENV{MW_LAN_ONLY}" STREQUAL "")
    target_compile_definitions(mw-server PRIVATE MW_LAN_ONLY="$ENV{MW_LAN_ONLY}")
    message(STATUS "MW_LAN_ONLY embedded at build time")
endif()

target_link_libraries(mw-server PRIVATE
    Qt6::Core Qt6::Network Qt6::WebSockets Qt6::Widgets
    mw-native-host
    moonlight-common-c
    LibDataChannel::LibDataChannel
    libminiupnpc-static
    qmdnsengine
    OpenSSL::SSL OpenSSL::Crypto
    Threads::Threads
)

# ── Platform-specific link libs ────────────────────────────────────────────
if(WIN32)
    # avrt: MMCSS for the native engine's sender thread (FrameSender).
    # wtsapi32 + userenv: launching the native worker into the console session
    # from the service (ConsoleSession.cpp).
    # taskschd + ole32 + oleaut32: the logon Scheduled Task toggled from the
    # tray and the admin page (Autostart.cpp).
    # setupapi + newdev + cfgmgr32: the virtual display's and the virtual HID's
    # device nodes, created and removed by the --vdisplay-apply and --vhid-apply
    # helpers (VirtualDisplayApply.cpp, VirtualHidApply.cpp).
    # advapi32 + shell32: the LocalSystem launcher service — the SCM and the
    # pipe DACLs (WorkerService.cpp) — and the host-data directories' DACLs
    # (PrivilegedPlace.cpp).
    # wintrust: the update installer's Authenticode check (UpdateApply.cpp).
    target_link_libraries(mw-server PRIVATE ws2_32 winmm Bcrypt Crypt32 iphlpapi Dbghelp avrt
                                            wtsapi32 userenv taskschd ole32 oleaut32
                                            setupapi newdev cfgmgr32 advapi32 shell32 wintrust
                                            # version: the apps' names in Stream audio from
                                            # (AudioApps.cpp, GetFileVersionInfo).
                                            version)
    # The update installer's Authenticode reads (WinVerifyTrust): Windows only.
    target_sources(mw-server PRIVATE src/network/Authenticode.cpp)
    # OpenSSL is linked dynamically (import libs) — ship the DLLs next to the exe.
    file(GLOB _mw_ssl_dlls "${_mw_ssl}/lib/${_mw_ssl_arch}/*-3-${_mw_ssl_arch}.dll")
    foreach(_dll ${_mw_ssl_dlls})
        add_custom_command(TARGET mw-server POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_dll}" "$<TARGET_FILE_DIR:mw-server>")
    endforeach()
elseif(APPLE)
    target_link_libraries(mw-server PRIVATE
        "-framework Security" "-framework CoreFoundation" "-framework Foundation")
else() # Linux / other Unix
    target_link_libraries(mw-server PRIVATE dl)
    # The LAN announcement goes through Avahi on the system bus
    # (MdnsAdvertiser.cpp). Qt's DBus module comes with qtbase on Linux; without
    # it the server still builds, and announces nothing.
    find_package(Qt6 QUIET COMPONENTS DBus)
    if(TARGET Qt6::DBus)
        target_link_libraries(mw-server PRIVATE Qt6::DBus)
        target_compile_definitions(mw-server PRIVATE MW_HAVE_QTDBUS)
    else()
        message(STATUS "mDNS: no Qt DBus module — the server will not announce itself on the LAN")
    endif()
endif()

# ── Linux: the capability launcher ─────────────────────────────────────────
# KMS capture needs CAP_SYS_ADMIN, and a file capability cannot sit on
# MoonlightWeb itself (glibc's secure mode refuses its $ORIGIN rpath — see the
# comment at the top of the source). This tiny C program carries it instead and
# execs MoonlightWeb next to it; the packages point /usr/bin/moonlightweb, the
# .desktop entry and the systemd unit at it, and their postinst runs setcap on
# it. Links libc only, on purpose.
#
# moonlightweb-kms holds CAP_SYS_ADMIN instead of anything else: the kernel
# hands a framebuffer's buffers only to a process with it, and the stream
# worker asks this one for them (native-host/src/capture/linux/
# KmsHelperProtocol.h). Links libc only and talks to the kernel by its own
# ioctls; the packages' postinst sets its capability.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    enable_language(C)
    add_executable(moonlightweb-launch packaging/linux/moonlightweb-launch.c)
    target_compile_options(moonlightweb-launch PRIVATE -Wall -Wextra)
    target_compile_definitions(moonlightweb-launch PRIVATE MW_LAUNCH_TARGET="${MW_APP_NAME}")
    add_executable(moonlightweb-kms packaging/linux/moonlightweb-kms.c)
    target_compile_options(moonlightweb-kms PRIVATE -Wall -Wextra)
endif()

# ── Debug symbols in Release (for crash minidump symbolization) ─────────────
# The crash handler (CrashHandler.cpp) writes a minidump on an unhandled
# exception, but a Release build symbolizes it only if a matching .pdb exists.
# /Zi keeps optimizations while emitting debug info; /DEBUG writes a SEPARATE
# .pdb (not shipped next to the exe) and /OPT:REF,/OPT:ICF restore the size
# folding that /DEBUG would otherwise turn off. Keep the .pdb from CI builds to
# symbolize dumps collected from released binaries.
if(MSVC)
    target_compile_options(mw-server PRIVATE $<$<CONFIG:Release>:/Zi>)
    target_link_options(mw-server PRIVATE $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)
    # main.cpp wires every route into one object file: on arm64 it passes the
    # default section limit of the COFF format, which /bigobj raises.
    target_compile_options(mw-server PRIVATE /bigobj)
endif()

# ── AddressSanitizer (opt-in: -DMW_ASAN=ON) ────────────────────────────────
option(MW_ASAN "Enable AddressSanitizer" OFF)
if(MW_ASAN)
    message(STATUS "AddressSanitizer ENABLED")
    if(MSVC)
        target_compile_options(mw-server PRIVATE /fsanitize=address /Zi)
        # MSVC ASan turns on STL container-overflow annotations, but only mw-server
        # is instrumented — the vendored static libs (qmdnsengine, …) are built
        # without ASan, so their non-annotated std::string/vector clash at link
        # time (LNK2038 annotate_string/vector/optional). Disabling the container
        # annotations keeps every other ASan check (heap/stack/use-after-free)
        # while letting instrumented and non-instrumented TUs link together.
        target_compile_definitions(mw-server PRIVATE
            _DISABLE_STRING_ANNOTATION=1
            _DISABLE_VECTOR_ANNOTATION=1)
    else()
        target_compile_options(mw-server PRIVATE -fsanitize=address -fno-omit-frame-pointer -g)
        target_link_options(mw-server PRIVATE -fsanitize=address)
    endif()
endif()

# ── Cross-platform security tests (ctest) ──────────────────────────────────
# Lightweight runner over the pure-logic security units: ConnectionGuard (per-IP
# anti-DDoS / abuse ban) and the CSRF / DNS-rebinding gates, the latter both in
# isolation and from raw wire bytes. Depends on Qt Core/Network only — no OpenSSL,
# no Windows APIs — so the SAME security logic is verified on Linux, macOS and
# Windows, enforcing parity across platforms. The full Windows-only TNR suite
# (OpenCppCoverage, OpenSSL-dependent units) still lives in tests/tests.pro.
# MW_BUILD_TESTS itself is declared near the top: native-host/ is added before
# this point and gates its own test executable on the same option.
if(MW_BUILD_TESTS)
    enable_testing()
    add_executable(mw-security-tests
        tests/security_main.cpp
        tests/test_connection_guard.cpp
        tests/test_request_guard.cpp
        # Plain HTTP for the listed TVs (#42): who, under which name, which routes.
        tests/test_lan_http.cpp
        tests/test_api_csrf.cpp
        tests/test_share_manager.cpp
        tests/test_multi_session_pin.cpp
        tests/test_stream_pins.cpp
        tests/test_stream_roles.cpp
        tests/test_stream_desk.cpp
        tests/test_start_pin.cpp
        tests/test_join_routes.cpp
        tests/test_join_pin_routes.cpp
        tests/test_multi_session_gate.cpp
        tests/test_encode_gpu_ask.cpp
        tests/test_multi_session_end.cpp
        tests/test_shared_stream.cpp
        tests/test_owner_feed.cpp
        # A subscriber's input on the feed's pipe: read whole, within its
        # ranges and its rights, or its sender closed alone.
        tests/test_feed_input.cpp
        src/streaming/FeedPublisher.cpp
        # A GameStream host's feed: each subscriber's input checked once more
        # and played, what it holds let go of when it goes, the app never ended.
        tests/test_feed_replay.cpp
        src/streaming/FeedInputReplay.cpp
        # Which hosts the guests' feed opens for (the native host and a plain
        # GameStream host), and what its configuration says and keeps out
        # of a worker's arguments.
        tests/test_shared_feed_sunshine.cpp
        tests/test_idle_sweep.cpp
        # The guard on the ViGEmBus install notice: header-only pure logic, so
        # it verifies here without a driver, a network or the native module.
        tests/test_gamepad_driver.cpp
        # The virtual display request an elevated helper acts on: the access
        # rule, the preset-only parser, the task name per edition, the driver
        # settings it writes. Pure Qt Core, verified here on every platform.
        tests/test_virtual_display.cpp
        src/backend/VirtualDisplayRules.cpp
        # The pinned-hash gate in front of SetupAPI, and the HID driver's pins.
        tests/test_driver_package.cpp
        src/backend/DriverPackage.cpp
        # What the elevated update helper accepts to run, and the environment
        # variables every elevated helper drops before Qt reads them.
        tests/test_update_apply.cpp
        src/network/UpdateApplyRules.cpp
        src/network/UpdateChecker.cpp
        # UpdateChecker asks for the address race on its request (AddressRace).
        src/network/AddressRace.cpp
        src/common/InheritedEnvironment.cpp
        # OpenSSL never reads a configuration file: checked in a process of
        # its own (mw-ossl-noconfig-probe, below).
        tests/test_openssl_noconfig.cpp
        src/common/Edition.cpp
        src/server/ConnectionGuard.cpp
        src/server/HttpParser.cpp
        src/server/RequestGuard.cpp
        src/server/LanHttp.cpp
        # What the host's own sockets serve a home-screen icon, which a TV on
        # plain HTTP never gets (test_lan_http.cpp), and the links it names.
        src/server/HomeScreenShell.cpp
        src/server/AppLinks.cpp
        # Session sharing: the link/PIN state machine is pure Qt Core logic on
        # purpose, so the credentials guarding a shareable link are verified on
        # every platform like the rest of the security units.
        src/server/ShareManager.cpp
        # Several devices on one stream (issue #68): the buckets every try at
        # multi_session_pin is held to. Pure Qt Core, like the share links.
        src/server/MultiSessionPin.cpp
        # And the PIN of each stream, when each has its own, with who runs it
        # and the seats and slots it is on.
        src/server/StreamPins.cpp
        src/server/StreamRoles.cpp
        src/server/StreamDesk.cpp
        # The same PIN when a stream starts, and the pass that spares a
        # fallback or a restart of that stream from typing it again.
        src/server/StartPin.cpp
        # And the join route, driven through the router as the server
        # registers it.
        src/server/routes/JoinRoutes.cpp
        # The stream join PIN's admin and command-line routes.
        src/server/routes/JoinPinRoutes.cpp
        # The quitting state its join refuses on (common/QuitSignals.h).
        src/common/QuitSignals.cpp
        # Who may start, stop or join where someone else streams.
        src/server/MultiSessionGate.cpp
        # The GPU a viewer asks for at a start, taken only as one the server
        # offers, and only where no other stream encodes that screen.
        src/server/EncodeGpuAsk.cpp
        src/server/SessionPool.cpp
        src/server/RestRouter.cpp
        src/server/StreamOwner.cpp
        # Which device a seat of its own belongs to: who lists, starts on,
        # reads and quits it (MultiSeat).
        tests/test_seat_claims.cpp
        src/server/SeatClaims.cpp
        # MW-BIND-v1: the fingerprint binding that keeps a relaying introduction
        # server out of the middle of a stream. Pulls OpenSSL in (ECDSA P-256),
        # unlike the units above — worth it: this is the check that decides
        # whether someone can inject input into the host's desktop.
        tests/test_pairing_binding.cpp
        src/common/PairingCrypto.cpp
        src/streaming/SdpFingerprint.cpp
        # The sharing board's proof that it is the browser its session was
        # paired with, before it hands out a guest's way in.
        tests/test_owner_proof.cpp
        src/server/OwnerProof.cpp
        # MW-PIN-v1 and MW-TLS-v1: the PIN proved without being sent and bound to
        # its channel (SPAKE2, RFC 9382's vectors), a TLS key vouched for by the
        # host key. The same reason as MW-BIND: they decide who may pair.
        tests/test_pin_binding.cpp
        src/common/PinBinding.cpp
        src/common/Logger.cpp
        src/common/PrivilegedPlace.cpp
    )
    set_target_properties(mw-security-tests PROPERTIES AUTOMOC ON)
    target_include_directories(mw-security-tests PRIVATE src tests native-host/include)
    # The driver packages the installer bundles, re-hashed against their pins.
    target_compile_definitions(mw-security-tests PRIVATE
        MW_INSTALLER_DRIVERS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/installer/drivers")
    target_link_libraries(mw-security-tests PRIVATE Qt6::Core Qt6::Network OpenSSL::Crypto)
    if(WIN32)
        # DriverPackage.cpp's catalog signer check (CryptQueryObject), and the
        # update helper's Authenticode reads (Authenticode.cpp, WinVerifyTrust).
        target_sources(mw-security-tests PRIVATE src/network/Authenticode.cpp)
        target_link_libraries(mw-security-tests PRIVATE Crypt32 wintrust)
    endif()
    # The process test_openssl_noconfig.cpp starts: OpenSSL started as main()
    # starts it. Built in the same folder as mw-security-tests, with the
    # libcrypto the server ships copied next to it.
    add_executable(mw-ossl-noconfig-probe
        tests/ossl_noconfig_probe.cpp
        src/common/OpensslNoConfig.cpp
    )
    target_include_directories(mw-ossl-noconfig-probe PRIVATE src)
    target_link_libraries(mw-ossl-noconfig-probe PRIVATE OpenSSL::Crypto)
    if(WIN32)
        foreach(_dll ${_mw_ssl_dlls})
            add_custom_command(TARGET mw-ossl-noconfig-probe POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_dll}" "$<TARGET_FILE_DIR:mw-ossl-noconfig-probe>")
        endforeach()
    endif()
    add_dependencies(mw-security-tests mw-ossl-noconfig-probe)
    add_test(NAME security-tnr COMMAND mw-security-tests)
endif()

# ── Install / packaging ────────────────────────────────────────────────────
# Lays out a relocatable bundle: the executable, the frontend served as static
# files (HttpServer falls back to <exedir>/frontend at runtime), and the OpenSSL
# DLLs on Windows. Qt runtime is added per-platform by the deploy tool
# (windeployqt / macdeployqt / linuxdeploy) in the release workflow.
# Every rule here is in the "app" component, and the release workflow installs
# that component alone: the vendored submodules (libdatachannel, miniupnpc,
# ENet) bring install rules of their own, whose headers, static libraries and
# CMake package files would otherwise land in the Windows installer.
install(TARGETS mw-server RUNTIME DESTINATION . COMPONENT app BUNDLE DESTINATION . COMPONENT app)
# Ship only the served assets: dev tooling (node_modules, tests, lint/TS configs,
# internal .claude notes) must never reach user machines — and trips codesign on
# macOS. Top-level dirs are excluded by REGEX so e.g. js/ subtrees stay intact.
# isDevOnly() in StaticFileHandler.cpp holds the same list for a run from the
# source tree: change both together.
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../frontend" DESTINATION . COMPONENT app
    REGEX "/frontend/(\\.claude|node_modules|test|scripts|build|coverage)$" EXCLUDE
    PATTERN ".prettierignore" EXCLUDE
    PATTERN ".prettierrc.json" EXCLUDE
    PATTERN ".tolgeerc.json" EXCLUDE
    PATTERN "eslint.config.js" EXCLUDE
    PATTERN "package.json" EXCLUDE
    PATTERN "package-lock.json" EXCLUDE
    PATTERN "prompt-frontend.md" EXCLUDE
    PATTERN "tsconfig.json" EXCLUDE
    PATTERN "vitest.config.js" EXCLUDE
)
if(WIN32 AND _mw_ssl_prebuilt)
    install(FILES ${_mw_ssl_dlls} DESTINATION . COMPONENT app)
endif()
if(WIN32)
    # "MoonlightWeb Virtual Display": the bundled IddCx driver package (MIT,
    # SignPath-signed; pinned by SHA-256 in src/backend/VirtualDisplay.h) that
    # the installer's elevated helper installs from {app}\drivers\vdd.
    # The helper refuses any file it cannot match against its pinned hash, so an
    # incomplete package has to stop the build here rather than ship an
    # installer whose driver stage fails on the user's machine. x64 only: the
    # package is x64, and Windows on ARM takes a driver package only signed by
    # Microsoft (0x800b0109, 20/10/2026), so ARM64 bundles none and its
    # installer asks nothing about it.
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
        foreach(_mw_vdd_file IN ITEMS MttVDD.inf mttvdd.cat MttVDD.dll)
            if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/installer/drivers/vdd/${_mw_vdd_file}")
                message(FATAL_ERROR "Virtual display driver payload incomplete: "
                                    "installer/drivers/vdd/${_mw_vdd_file} is missing")
            endif()
        endforeach()
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/installer/drivers/vdd" DESTINATION drivers COMPONENT app)
    endif()
    # "MoonlightWeb Virtual HID": the HID passthrough's driver, and the host's
    # own mouse on a host with none, built and signed apart
    # (native-host/drivers/vhid/build.ps1 -Sign Own, our own certificate) and
    # pinned file by file in VirtualHidApply.h. x64 only: Windows on ARM takes
    # a driver package only signed by Microsoft (0x800b0109, 20/10/2026), so
    # there the installer has nothing to set up and the passthrough reports
    # itself unavailable, as on a machine without the driver.
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64"
       AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/installer/drivers/vhid/MoonlightWebVHid.inf")
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/installer/drivers/vhid" DESTINATION drivers COMPONENT app)
    endif()
endif()

set(CPACK_PACKAGE_NAME "moonlightweb")
set(CPACK_PACKAGE_VENDOR "moonlightweb")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Stream your gaming PC to any device with a browser")
# rpm forbids '-' in a version field, and the untagged fallback is the only
# string that can carry one. Same treatment as the git-describe branch above:
# dashes become dots.
string(REPLACE "-" "." _mw_package_version "${MW_VERSION}")
set(CPACK_PACKAGE_VERSION "${_mw_package_version}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "moonlightweb")
if(WIN32)
    set(CPACK_GENERATOR "ZIP")
elseif(APPLE)
    set(CPACK_GENERATOR "DragNDrop;TGZ")
else()
    set(CPACK_GENERATOR "DEB;TGZ")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "moonlightweb")
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
endif()
include(CPack)
