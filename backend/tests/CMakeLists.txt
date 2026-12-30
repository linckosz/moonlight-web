# ============================================================================
# MoonlightWeb — Backend TNR (non-regression) unit tests.
#
# Standalone CMake project (replaces the old tests.pro): builds a console runner
# over the in-scope, deterministic logic units, linked against their REAL
# dependencies (no fragile stubs). Kept separate from the main backend build so
# it stays fast — it pulls only Qt Core/Network + OpenSSL, not the full WebRTC /
# UPnP / mDNS dependency tree.
#
# Build + run standalone (from an MSVC x64 environment):
#   cmake -S backend/tests -B backend/tests/build -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build backend/tests/build
#   backend/tests/build/run_tests.exe
#
# run_coverage.bat wraps this under OpenCppCoverage to enforce the 70% gate.
#
# NOTE: the legacy test_upnpclient.cpp (separate main, needs a LAN gateway) is
# intentionally not part of this runner.
# ============================================================================
cmake_minimum_required(VERSION 3.21)
project(moonlightweb-tests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(_src ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ── OpenSSL (InputCrypto / AuthManager) ─────────────────────────────────────
# Windows: prebuilt under ../libs/windows (committed). Linux/macOS: system pkg.
if(WIN32)
    set(_ssl "${_src}/libs/windows")
    set(OPENSSL_ROOT_DIR     "${_ssl}")
    set(OPENSSL_INCLUDE_DIR  "${_ssl}/include/x64" CACHE PATH "" FORCE)
    set(OPENSSL_SSL_LIBRARY    "${_ssl}/lib/x64/libssl.lib"    CACHE FILEPATH "" FORCE)
    set(OPENSSL_CRYPTO_LIBRARY "${_ssl}/lib/x64/libcrypto.lib" CACHE FILEPATH "" FORCE)
    # FindOpenSSL sets the two variables above from its own search, kept in
    # the cache: pinned to the same import libraries, as the server does.
    foreach(_cfg RELEASE DEBUG)
        set(LIB_EAY_${_cfg} "${OPENSSL_CRYPTO_LIBRARY}" CACHE FILEPATH "" FORCE)
        set(SSL_EAY_${_cfg} "${OPENSSL_SSL_LIBRARY}" CACHE FILEPATH "" FORCE)
    endforeach()
elseif(APPLE)
    foreach(_brew /opt/homebrew/opt/openssl@3 /usr/local/opt/openssl@3)
        if(EXISTS "${_brew}")
            set(OPENSSL_ROOT_DIR "${_brew}")
            break()
        endif()
    endforeach()
endif()
find_package(OpenSSL 1.1 REQUIRED)

# ── Qt 6 ────────────────────────────────────────────────────────────────────
find_package(Qt6 REQUIRED COMPONENTS Core Gui Network WebSockets)
set(CMAKE_AUTOMOC ON)

# ── Test runner ─────────────────────────────────────────────────────────────
add_executable(run_tests
    # Test sources
    main.cpp
    test_input_encoder.cpp
    test_hid_collections_json.cpp
    test_hid_parked_json.cpp
    test_stream_config.cpp
    test_input_crypto.cpp
    test_rest_router.cpp
    test_app_settings.cpp
    test_router_switches.cpp
    test_server_restart.cpp
    test_launcher_detect.cpp
    test_host_app_image.cpp
    test_log_archive.cpp
    test_auth_manager.cpp
    test_connection_guard.cpp
    test_static_files.cpp
    test_home_screen_shell.cpp
    test_http_parser.cpp
    test_request_guard.cpp
    test_api_csrf.cpp
    test_session_pool.cpp
    test_loopback_key.cpp
    test_host_backend_writes.cpp
    test_host_writes.cpp
    test_host_cert_check.cpp
    test_port_fallback.cpp
    test_host_persistence.cpp
    test_rendezvous_id.cpp
    test_rendezvous_line.cpp
    test_address_race.cpp
    test_relay_start.cpp
    test_wolf_seat_pairing.cpp
    test_nv_pairing_signature.cpp
    test_backend_probe.cpp
    test_close_when_done_nam.cpp
    test_viewer_notices.cpp
    test_host_translator.cpp
    test_host_os_probe.cpp
    test_host_address_input.cpp
    test_send_backlog.cpp
    test_relay_frame_log.cpp
    test_ice_priority.cpp
    test_ice_credentials.cpp
    test_ice_udp_drop.cpp
    test_net_classify.cpp
    test_outer_lan_copy.cpp
    test_link_addresses.cpp
    test_audio_path_log.cpp
    test_packet_marking.cpp
    test_send_pacer.cpp
    test_mwsr_zone_block.cpp
    test_link_loss.cpp
    test_annexb_filler.cpp
    test_annexb_nal.cpp
    test_mdns_self.cpp
    test_link_freeze_log.cpp
    test_host_uplink.cpp
    test_host_upload_cap.cpp
    test_guest_profile.cpp
    test_reference_repairs.cpp
    test_rxbuf_section.cpp
    test_capture_key.cpp
    test_signaling_wait.cpp
    test_dual_support.cpp
    test_stream_ends.cpp
    test_relay_graph_watch.cpp
    test_display_away_answer.cpp
    test_host_lag_tracker.cpp
    test_tunnel_frame.cpp
    test_tunnel_peer_policy.cpp
    test_internet_access_off.cpp
    test_tunnel_diag.cpp
    test_app_links.cpp
    test_app_manifest.cpp
    test_wolf_coop.cpp
    test_start_choice.cpp
    test_relaunch_script.cpp
    test_client_unique_id.cpp
    test_controller_offset.cpp
    test_multiseat.cpp
    test_session_metrics.cpp
    test_stream_path.cpp
    test_error_reports.cpp
    test_feedback.cpp
    test_us_scancode.cpp
    test_input_watchdog.cpp
    test_clipboard_sensitivity.cpp
    test_clipboard_share.cpp
    test_input_pen.cpp
    test_input_touch.cpp
    test_keyboard_layout.cpp
    test_native_capabilities_json.cpp
    test_edition.cpp
    test_detached_process.cpp
    # A child of the server gets its standard channels and nothing else.
    test_child_stdio.cpp
    test_autostart_entry.cpp
    test_launch_env.cpp
    test_kms_helper_protocol.cpp
    test_remote_desktop_return.cpp
    test_mdns_advertiser.cpp
    test_router_port_core.cpp
    test_router_sweep.cpp
    test_router_holes.cpp
    test_socket_tables.cpp
    test_port_identity.cpp
    test_ice_mux_core.cpp
    test_ice_mux_sockets.cpp
    test_ice_mux_tcp_core.cpp
    test_ice_mux_tcp.cpp
    test_ice_mux_ports.cpp
    test_shared_ports_reach.cpp
    test_tcp443_guard.cpp
    test_tcp443_probe.cpp
    test_stun_client.cpp
    test_tcp443_demand.cpp
    test_allowed_ports.cpp
    test_mux_refuse.cpp
    test_bind_refusal.cpp
    test_ice_mux_handles.cpp
    test_owner_account.cpp
    test_logger_rotation.cpp
    test_privileged_place.cpp
    test_control_channel.cpp
    test_feed_ipc.cpp
    test_feed_uplink.cpp
    test_cert_manager.cpp
    test_update_checker.cpp
    test_mic_uplink.cpp
    test_phone_pairing.cpp
    test_pair_request_routes.cpp
    test_auth_status_route.cpp
    test_encode_gpu_options.cpp
    test_host_key_route.cpp
    test_launch_gate.cpp
    test_pairing_chain.cpp
    test_local_channel.cpp
    test_svcfind.cpp
    test_host_key_vault.cpp
    test_owner_handoff.cpp
    test_owner_link_wait.cpp
    test_owner_link_open.cpp
    test_local_request.cpp
    test_quit_server.cpp
    test_quit_signals.cpp
    test_session_end.cpp
    test_ending_event.cpp
    test_router_quit.cpp
    test_lan_http.cpp
    test_lan_http_pairing.cpp
    test_connection_history.cpp
    test_lan_http_routes.cpp
    test_input_policy.cpp
    test_takeover_notice.cpp
    # In-scope production units (+ their real deps)
    # The router-port allocation policy, behind its gateway seam: the rules
    # that keep two MoonlightWeb hosts on one LAN out of each other's holes.
    ${_src}/src/network/RouterPortCore.cpp
    # What this host wrote on the router, and what it may take back of it.
    ${_src}/src/network/RouterHoles.cpp
    # Whether something on this machine listens on a port, from the system's tables.
    ${_src}/src/network/SocketTables.cpp
    # Whose ports an instance walks, and what the bench key for a DEV one comes to.
    ${_src}/src/network/PortIdentity.cpp
    # Which stream worker a datagram on a shared UDP port goes to.
    ${_src}/src/network/IceMuxCore.cpp
    ${_src}/src/network/IceMux.cpp
    # How far the shared ports reach: the STUN question and the verdict.
    ${_src}/src/network/SharedPortsReach.cpp
    # TCP on the shared ports: the connections the server takes for a stream.
    ${_src}/src/network/IceMuxTcpCore.cpp
    ${_src}/src/network/IceMuxTcp.cpp
    # Which ports the streams share, and which the router forwards.
    ${_src}/src/network/IceMuxPorts.cpp
    # TCP 443 on the router: when the host asks for it, and what it takes back.
    ${_src}/src/network/Tcp443Guard.cpp
    # ...only while a browser needs it.
    ${_src}/src/network/Tcp443Demand.cpp
    # The owner's list of the ports the router may forward (issue #82).
    ${_src}/src/network/AllowedPorts.cpp
    # ...and what it learns by dialling, on the loopback.
    ${_src}/src/network/Tcp443Probe.cpp
    # What a public IP detection that failed says about itself.
    ${_src}/src/network/StunClient.cpp
    # A worker above the server takes the shared sockets out of it.
    ${_src}/src/streaming/IceMuxHandles.cpp
    # The account an installation was made by, as its installer recorded it.
    ${_src}/src/common/OwnerAccount.cpp
    # Which MoonlightWeb this is: the names, ports and version a DEV build
    # must answer to so it can sit beside a production install.
    ${_src}/src/common/Edition.cpp
    # What the tray says about who watches this screen (A137): held notices,
    # the red dot, the recent viewers. QtCore only, without the tray itself.
    ${_src}/src/ViewerNotices.cpp
    # Its words in the desktop's language: the catalog and what it may hold.
    ${_src}/src/HostTranslator.cpp
    # The rules of "a session left by Remote Desktop goes back to the screen".
    ${_src}/src/streaming/RemoteDesktopReturnPolicy.cpp
    ${_src}/src/network/MdnsAdvertiser.cpp
    # The probe result as it crosses from the console session to the service.
    # Capabilities.cpp is the engine's plain-C++ enum/lookup file: no Windows
    # header, no D3D, so it comes along on any platform.
    ${_src}/src/backend/streambackend/NativeCapabilitiesJson.cpp
    ${_src}/native-host/src/core/Capabilities.cpp
    ${_src}/src/streaming/InputEncoder.cpp
    # The input dead-man switch, exercised against a fake wire.
    ${_src}/src/streaming/InputWatchdog.cpp
    # The marks that keep a host copy off the browser (password managers).
    ${_src}/src/streaming/ClipboardSensitivity.cpp
    # Whose session has the host clipboard, over a scripted one.
    ${_src}/src/streaming/ClipboardBridge.cpp
    ${_src}/src/streaming/ClipboardShare.cpp
    # The adapter a stream leaves by and its counter: read-only system calls.
    ${_src}/src/streaming/HostUplinkReader.cpp
    # An invited player's picture (issue #67): pure, from the join request.
    ${_src}/src/server/GuestProfile.cpp
    # The bench's cap on the host's other uploads: its scripts, built and read.
    ${_src}/src/streaming/HostUploadCap.cpp
    ${_src}/src/common/ChildStdio.cpp
    # The HID passthrough's hidattach, read and rebuilt into a descriptor.
    ${_src}/src/streaming/HidCollectionsJson.cpp
    # Its wheels kept between two streams, as they travel between processes.
    ${_src}/src/streaming/HidParkedJson.cpp
    ${_src}/native-host/src/input/HidDescriptor.cpp
    ${_src}/src/streaming/StreamConfig.cpp
    ${_src}/src/streaming/InputCrypto.cpp
    ${_src}/src/server/RestRouter.cpp
    ${_src}/src/server/AppSettings.cpp
    ${_src}/src/server/InternetAccessOff.cpp
    ${_src}/src/server/AuthManager.cpp
    # A device paired from the QR code it shows: the book of its requests, and
    # its routes, driven without the server around them.
    ${_src}/src/server/PhonePairing.cpp
    ${_src}/src/server/routes/PairRequestRoutes.cpp
    ${_src}/src/server/HouseLink.cpp
    # What a browser may do here, asked before and after a PIN: the route, driven
    # the same way.
    ${_src}/src/server/routes/AuthStatusRoute.cpp
    # Whether the stream join PIN is asked of the caller (StartPin::waivedFor),
    # and the tries it is held to.
    ${_src}/src/server/StartPin.cpp
    ${_src}/src/server/MultiSessionPin.cpp
    # The browser on the host machine spending the key of its owner's link: the
    # route, driven the same way.
    ${_src}/src/server/routes/HostKeyRoute.cpp
    # A stream started or ended only by the browser its session was paired
    # with: the guards main.cpp wraps its routes in, and their proofs.
    ${_src}/src/server/routes/LaunchGate.cpp
    ${_src}/src/server/OwnerProof.cpp
    # The keys those links carry: made on demand, good once, kept in memory.
    ${_src}/src/server/HostKeyVault.cpp
    # The nonce a browser is given for them, traded on its loopback connection.
    ${_src}/src/server/OwnerHandoff.cpp
    # The local self-signed cert: its key outlives a restart (clients pin it).
    ${_src}/src/server/CertManager.cpp
    ${_src}/src/server/ConnectionGuard.cpp
    ${_src}/src/server/StaticFileHandler.cpp
    ${_src}/src/server/HomeScreenShell.cpp
    # Links straight to one app (issue #63): the store and its routes.
    ${_src}/src/server/AppLinks.cpp
    ${_src}/src/server/routes/AppLinkRoutes.cpp
    ${_src}/src/server/HttpParser.cpp
    ${_src}/src/server/RequestGuard.cpp
    ${_src}/src/server/LanHttp.cpp
    ${_src}/src/server/LanHttpPairing.cpp
    ${_src}/src/server/ConnectionHistory.cpp
    ${_src}/src/server/routes/LanHttpRoutes.cpp
    ${_src}/src/server/SessionPool.cpp
    # A server restarting itself, and the box applied by a restart (UI443).
    ${_src}/src/server/ServerRestart.cpp
    ${_src}/src/server/SharedPortsRestart.cpp
    # Who started a stream, as the server knows it (issue #68).
    ${_src}/src/server/StreamOwner.cpp
    # The single-tab control channel: the port it lands on when its own is taken.
    ${_src}/src/server/ControlChannel.cpp
    # The channel to the other programs of this install: its wire, and both of
    # its ends against each other.
    ${_src}/src/server/LocalChannel.cpp
    # What a script of this machine may ask through it, and what it is shown.
    ${_src}/src/server/LocalRequest.cpp
    # A stop by signal quits as the quit route does (Unix).
    ${_src}/src/common/QuitSignals.cpp
    # The end of the Windows session quits as the quit route does.
    ${_src}/src/common/SessionEnd.cpp
    # A restart told by the worker service, to a server no WM_ENDSESSION reaches.
    ${_src}/src/common/EndingEvent.cpp
    ${_src}/src/common/ServiceEnding.cpp
    ${_src}/src/common/LoopbackKey.cpp
    ${_src}/src/common/RendezvousId.cpp
    # The host's line to the introduction server, against a local stand-in:
    # how fast it comes back when the line fails under it.
    ${_src}/src/network/RendezvousClient.cpp
    # Which of the server's addresses the line opens on: the race behind it,
    # with legs the test answers by hand.
    ${_src}/src/network/AddressRace.cpp
    # The update check: how often a client may have it look afresh.
    ${_src}/src/network/UpdateChecker.cpp
    # The session location lookup: the request it sends, built and never sent.
    ${_src}/src/network/GeoIpService.cpp
    # Host persistence: the restart path for a paired host (issue #9).
    ${_src}/src/backend/NvComputer.cpp
    ${_src}/src/backend/HostCertCheck.cpp
    ${_src}/src/backend/NvHTTP.cpp
    # Backend detection: what a host runs, worked out rather than asked for.
    ${_src}/src/backend/streambackend/BackendProbe.cpp
    # And which OS it runs, which decides whether scroll has to be quantized.
    ${_src}/src/backend/streambackend/HostOsProbe.cpp
    # Wolf's control API: the wire shapes native co-op depends on. The selection
    # rules themselves are header-only (WolfCoop.h), so nothing else comes in.
    ${_src}/src/backend/WolfApiClient.cpp
    # A browser's first launch on Wolf: the seat's pairing, through the real backend.
    ${_src}/src/backend/NvPairingManager.cpp
    ${_src}/src/backend/PairingChain.cpp
    ${_src}/src/backend/streambackend/GameStreamBackend.cpp
    ${_src}/src/backend/streambackend/WolfBackend.cpp
    # MultiSeat's control API: how a seat reads off the wire, and whether it can
    # be streamed. Both are pure enough to test without the service.
    ${_src}/src/backend/MultiSeatApiClient.cpp
    ${_src}/src/backend/IdentityManager.cpp
    # AppSettings and AuthManager both reach into MW-BIND-v1 now: the host
    # identity key, and the pairing key bound to a session.
    ${_src}/src/common/PairingCrypto.cpp
    # MW-TLS-v1 and MW-PIN-v1, through their very routes (test_auth_manager.cpp).
    ${_src}/src/common/PinBinding.cpp
    ${_src}/src/server/routes/PinProofRoutes.cpp
    # The session census: what leaves the machine, and what must not.
    ${_src}/src/network/SessionMetrics.cpp
    # The guests' shared feed: the pipe between the feed worker and theirs.
    ${_src}/src/streaming/FeedInfo.cpp
    ${_src}/src/streaming/FeedPublisher.cpp
    ${_src}/src/streaming/FeedSubscriber.cpp
    # A GameStream host's guest: its input up the feed's pipe.
    ${_src}/src/streaming/FeedInputUplink.cpp
    ${_src}/src/common/Logger.cpp
    # Where a process with more rights than its user writes its own files.
    ${_src}/src/common/PrivilegedPlace.cpp
    # The "Download logs" archive: which files go in, and the .zip they go in.
    ${_src}/src/common/ZipWriter.cpp
    ${_src}/src/server/LogArchive.cpp
    ${_src}/src/server/LogScrubber.cpp
    # What moonlightweb-client.log gets of a page's console.
    ${_src}/src/server/ClientLogLines.cpp
    # The error reports: what is kept, when it leaves, what it carries.
    ${_src}/src/server/ErrorReports.cpp
    ${_src}/src/server/routes/ErrorRoutes.cpp
    ${_src}/src/server/Feedback.cpp
    ${_src}/src/server/routes/FeedbackRoutes.cpp
    # The native host's apps: the launchers found on a PC, and their cards' images.
    ${_src}/src/server/LauncherDetect.cpp
    ${_src}/src/server/HostAppImage.cpp
    # The viewer's microphone itself, refused under a running stream (issue
    # #69): played into a fake device the test gives it, decoded by libopus.
    # MicOutputNone only stands for makeOutput(), which the test never calls.
    ${_src}/src/streaming/MicUplink.cpp
    ${_src}/src/streaming/MicOutputNone.cpp
)

target_include_directories(run_tests PRIVATE
    ${_src}/src
    ${CMAKE_CURRENT_SOURCE_DIR}
    # Limelight.h (header-only macros used by StreamConfig).
    ${_src}/third_party/moonlight-common-c/src
    # The native host's US keyboard table. Header-only and free of windows.h,
    # so the layout the injector converts through can be checked on any
    # platform — the rest of that engine cannot come along for the ride.
    ${_src}/native-host/src
    # The engine's public Capabilities.h, for the JSON round trip above.
    ${_src}/native-host/include
)

# Silence production qDebug() noise; keep qInfo()/qCritical() (test output).
target_compile_definitions(run_tests PRIVATE QT_NO_DEBUG_OUTPUT)
# CertManager's public-cert search paths, as in the server build. The tests only
# exercise the local cert, which lives in the runner's AppData.
target_compile_definitions(run_tests PRIVATE
    FRONTEND_DIR="${_src}/../frontend/"
    CERT_DIR="${_src}/cert/"
)

target_link_libraries(run_tests PRIVATE
    Qt6::Core Qt6::Gui Qt6::Network Qt6::WebSockets
    OpenSSL::SSL OpenSSL::Crypto
)

# libopus, for MicUplink: the same submodule and options as the server build.
# Static, as the server builds it: libjuice, added further down, declares
# BUILD_SHARED_LIBS ON in the cache, and libopus follows that flag. Without this,
# a second configure of the same folder builds opus.dll under opus-mic, which is
# not next to the runner, and run_tests no longer starts.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
if(NOT TARGET opus)
    set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
    set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
    set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
    add_subdirectory(${_src}/native-host/third_party/opus ${CMAKE_BINARY_DIR}/opus-mic
                     EXCLUDE_FROM_ALL)
endif()
target_link_libraries(run_tests PRIVATE Opus::opus)
target_include_directories(run_tests SYSTEM PRIVATE ${_src}/native-host/third_party/opus/include)

if(WIN32)
    # The installer's request that the running server quit (the verb's pieces,
    # against a server of the runner's own), and the self-update's child.
    target_sources(run_tests PRIVATE
        ${_src}/src/server/QuitServer.cpp
        ${_src}/src/common/OwnedChild.cpp)
    target_link_libraries(run_tests PRIVATE ws2_32 winmm Bcrypt Crypt32 iphlpapi shell32 ole32)
    # Emit PDB debug info even in release so OpenCppCoverage can map line coverage.
    target_compile_options(run_tests PRIVATE /Zi)
    target_link_options(run_tests PRIVATE /DEBUG)
    # Ship the OpenSSL runtime DLLs next to the runner (needed at launch).
    file(GLOB _ssl_dlls "${_ssl}/lib/x64/*-3-x64.dll")
    foreach(_dll ${_ssl_dlls})
        add_custom_command(TARGET run_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_dll}" "$<TARGET_FILE_DIR:run_tests>")
    endforeach()
elseif(UNIX AND NOT APPLE)
    target_link_libraries(run_tests PRIVATE pthread dl)
endif()

# The package's launcher, built to start this runner: a native worker is started
# through it, and the sockets the streams share have to cross it as they cross a
# plain start (test_ice_mux_handles.cpp). Next to the runner, under its name.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(run_tests-launch ${_src}/packaging/linux/moonlightweb-launch.c)
    target_compile_options(run_tests-launch PRIVATE -Wall -Wextra)
    target_compile_definitions(run_tests-launch PRIVATE MW_LAUNCH_TARGET="run_tests")
    set_target_properties(run_tests-launch PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:run_tests>")
    add_dependencies(run_tests run_tests-launch)
endif()

# ── Passive ICE-TCP and shared sockets: our patches on libjuice ────────────
# A runner of its own, in C against libjuice itself: the patches live in the
# library, below anything run_tests links. The backend's configure applies them
# to the submodule; a test tree configured alone applies them the same way
# (once, left alone when they already are). The shared sockets rewrite lines
# of the passive TCP: when that patch reverses, the passive one is in as well.
# docs/design/ice-tcp-passive.md
find_package(Git REQUIRED)
set(_juice ${_src}/third_party/libdatachannel/deps/libjuice)
set(_juice_patches ${_src}/third_party/patches)
foreach(_juice_patch libjuice-ice-tcp-passive.patch libjuice-udp-long-datagram.patch
                     libjuice-ice-mux.patch libjuice-no-inherit.patch libjuice-random.patch)
    set(_juice_proofs ${_juice_patch})
    if(_juice_patch STREQUAL "libjuice-ice-tcp-passive.patch")
        list(APPEND _juice_proofs libjuice-ice-mux.patch)
    endif()
    set(_juice_in FALSE)
    foreach(_juice_proof IN LISTS _juice_proofs)
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_juice}" apply --reverse --check
                                "${_juice_patches}/${_juice_proof}"
                        RESULT_VARIABLE _juice_patched OUTPUT_QUIET ERROR_QUIET)
        if(_juice_patched EQUAL 0)
            set(_juice_in TRUE)
        endif()
    endforeach()
    if(NOT _juice_in)
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_juice}" apply
                                "${_juice_patches}/${_juice_patch}"
                        RESULT_VARIABLE _juice_failed ERROR_VARIABLE _juice_why)
        if(NOT _juice_failed EQUAL 0)
            message(FATAL_ERROR "${_juice_patch} does not apply: ${_juice_why}"
                                "Either the submodule moved (refresh the patch), or this tree "
                                "holds an earlier version of one of our patches. For the "
                                "second, put the submodule's files back and configure again. "
                                "This drops every change made in that folder; a file one of "
                                "our patches added stays there as untracked and must be "
                                "deleted too:\n"
                                "  git -C \"${_juice}\" checkout -- .\n"
                                "  git -C \"${_juice}\" status --short")
        endif()
    endif()
endforeach()
set(NO_SERVER ON CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
add_subdirectory(${_juice} ${CMAKE_BINARY_DIR}/libjuice EXCLUDE_FROM_ALL)

add_executable(run_juice_tests test_ice_tcp_passive.c test_ice_mux.c test_juice_random.c)
# The hook that lets test_juice_random.c make the random source fail: in this build of the
# library alone, never in the server's.
target_compile_definitions(juice-static PRIVATE JUICE_TEST_RANDOM_FAIL)
target_compile_definitions(run_juice_tests PRIVATE JUICE_TEST_RANDOM_FAIL)
# Its private headers: the test writes STUN messages with the library's own code.
target_include_directories(run_juice_tests PRIVATE ${_juice}/src ${_juice}/include/juice)
target_link_libraries(run_juice_tests PRIVATE juice-static)

enable_testing()
add_test(NAME backend-tnr COMMAND run_tests)
add_test(NAME ice-tcp-passive COMMAND run_juice_tests)
