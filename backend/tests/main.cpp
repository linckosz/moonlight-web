/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * Backend unit-test runner. Aggregates the per-unit suites and exits non-zero
 * if any check fails, so it can gate CI / PR validation. Run under coverage via
 * tests/run_coverage.bat (OpenCppCoverage).
 */
#include "test_framework.h"

#include "common/PrivilegedPlace.h"

#include <QCoreApplication>
#include <cstdlib>
#include <cstring>

TestStats g_stats;

void run_input_encoder_tests();
void run_stream_config_tests();
void run_input_crypto_tests();
void run_rest_router_tests();
void run_app_settings_tests();
void run_router_switches_tests();
void run_server_restart_tests();
void run_launcher_detect_tests();
void run_host_app_image_tests();
void run_log_archive_tests();
void run_auth_manager_tests();
void run_connection_guard_tests();
void run_static_files_tests();
void run_home_screen_shell_tests();
void run_app_links_tests();
void run_http_parser_tests();
void run_request_guard_tests();
void run_api_csrf_tests();
void run_session_pool_tests();
void run_loopback_key_tests();
void run_host_backend_writes_tests();
void run_host_writes_tests();
void run_host_cert_check_tests();
void run_port_fallback_tests();
void run_host_persistence_tests();
void run_rendezvous_id_tests();
void run_rendezvous_line_tests();
void run_address_race_tests();
void run_relay_start_tests();
void run_wolf_seat_pairing_tests();
void run_pairing_chain_tests();
void run_nv_pairing_signature_tests();
void run_backend_probe_tests();
void run_close_when_done_nam_tests();
void run_viewer_notices_tests();
void run_host_translator_tests();
void run_host_os_probe_tests();
void run_host_address_input_tests();
void run_arp_table_tests();
void run_host_watch_tests();
void run_send_backlog_tests();
void run_relay_frame_log_tests();
void run_ice_priority_tests();
void run_ice_credentials_tests();
void run_ice_udp_drop_tests();
void run_net_classify_tests();
void run_outer_lan_copy_tests();
void run_link_addresses_tests();
void run_audio_path_log_tests();
void run_packet_marking_tests();
void run_send_pacer_tests();
void run_mwsr_zone_block_tests();
void run_link_loss_tests();
void run_annexb_filler_tests();
void run_annexb_nal_tests();
void run_mdns_self_tests();
void run_link_freeze_log_tests();
void run_host_uplink_tests();
void run_host_upload_cap_tests();
void run_guest_profile_tests();
void run_reference_repairs_tests();
void run_rxbuf_section_tests();
void run_capture_key_tests();
void run_signaling_wait_tests();
void run_dual_support_tests();
void run_stream_ends_tests();
void run_relay_graph_watch_tests();
void run_display_away_answer_tests();
void run_host_lag_tracker_tests();
void run_tunnel_frame_tests();
void run_tunnel_peer_policy_tests();
void run_internet_access_off_tests();
void run_tunnel_diag_tests();
void run_app_manifest_tests();
void run_wolf_coop_tests();
void run_start_choice_tests();
void run_relaunch_script_tests();
void run_client_unique_id_tests();
void run_controller_offset_tests();
void run_multiseat_tests();
void run_session_metrics_tests();
void run_stream_path_tests();
void run_error_reports_tests();
void run_feedback_tests();
void run_us_scancode_tests();
void run_input_watchdog_tests();
void run_clipboard_sensitivity_tests();
void run_input_pen_tests();
void run_input_touch_tests();
void run_hid_collections_json_tests();
void run_hid_parked_json_tests();
void run_keyboard_layout_tests();
void run_native_capabilities_json_tests();
void run_edition_tests();
void run_detached_process_tests();
void run_child_stdio_tests();
int run_child_stdio_probe(int argc, char** argv);
void run_autostart_entry_tests();
void run_launch_env_tests();
void run_kms_helper_protocol_tests();
void run_remote_desktop_return_tests();
void run_ice_mux_core_tests();
void run_ice_mux_socket_tests();
void run_ice_mux_tcp_core_tests();
void run_ice_mux_tcp_tests();
void run_ice_mux_ports_tests();
void run_shared_ports_reach_tests();
void run_tcp443_guard_tests();
void run_tcp443_probe_tests();
void run_stun_client_tests();
void run_tcp443_demand_tests();
void run_allowed_ports_tests();
void run_mux_refuse_tests();
void run_bind_refusal_tests();
void run_ice_mux_handles_tests();
int run_ice_mux_adopt_child(int argc, char** argv);
int run_ice_mux_connection_child(int argc, char** argv);
int run_ice_mux_inherit_child(int argc, char** argv);
int run_ice_mux_started_child(int argc, char** argv);
int run_ice_mux_holds_child(int argc, char** argv);
void run_owner_account_tests();
void run_mdns_advertiser_tests();
void run_router_port_core_tests();
void run_router_sweep_tests();
void run_router_holes_tests();
void run_socket_tables_tests();
void run_port_identity_tests();
void run_logger_rotation_tests();
void run_privileged_place_tests();
void run_control_channel_tests();
void run_feed_ipc_tests();
void run_feed_uplink_tests();
void run_cert_manager_tests();
void run_update_checker_tests();
void run_mic_uplink_tests();
void run_phone_pairing_tests();
void run_pair_request_routes_tests();
void run_auth_status_route_tests();
void run_encode_gpu_options_tests();
void run_host_key_route_tests();
void run_launch_gate_tests();
void run_local_channel_tests();
void run_svcfind_tests();
void run_host_key_vault_tests();
void run_owner_handoff_tests();
void run_owner_link_wait_tests();
void run_owner_link_open_tests();
void run_local_request_tests();
void run_quit_server_tests();
void run_router_quit_tests();
void run_quit_signals_tests();
int run_quit_signals_child(int argc, char** argv);
void run_session_end_tests();
int run_session_end_child(int argc, char** argv);
void run_ending_event_tests();
int run_quit_server_child(int argc, char** argv);
int run_owned_child_sleep(int argc, char** argv);
int run_restart_linger_child(int argc, char** argv);
void run_lan_http_tests();
void run_lan_http_pairing_tests();
void run_connection_history_tests();
void run_lan_http_routes_tests();
void run_input_policy_tests();
void run_takeover_notice_tests();

int main(int argc, char** argv)
{
    // The second process of the ChildStdio test: it reads what it holds as
    // its very first act, says it, and ends. Not a run of the suite.
    if (argc > 1 && std::strcmp(argv[1], "--child-stdio-probe") == 0)
        return run_child_stdio_probe(argc, argv);
    // As the package's launcher starts a native worker: that mode first,
    // then what the second process is to do (test_ice_mux_handles.cpp).
    if (argc > 2 && std::strcmp(argv[1], "--stream-worker") == 0) {
        ++argv;
        --argc;
    }
    // The second process of the IceMuxHandles test, started by the test
    // itself: it takes one socket out of the first and ends. Not a run of the
    // suite.
    if (argc > 1 && std::strcmp(argv[1], "--adopt-socket") == 0)
        return run_ice_mux_adopt_child(argc, argv);
    // Another: it gets one TCP connection from the first, as a worker does,
    // and answers on it.
    if (argc > 1 && std::strcmp(argv[1], "--takes-connection") == 0)
        return run_ice_mux_connection_child(argc, argv);
    // Another: started with what can be inherited, it says whether it got a socket.
    if (argc > 1 && std::strcmp(argv[1], "--inherited-socket") == 0)
        return run_ice_mux_inherit_child(argc, argv);
    // Outside Windows: a worker as its server starts it, and a process that
    // says whether it holds a socket.
    if (argc > 1 && std::strcmp(argv[1], "--started-with-sockets") == 0)
        return run_ice_mux_started_child(argc, argv);
    if (argc > 1 && std::strcmp(argv[1], "--holds-socket") == 0)
        return run_ice_mux_holds_child(argc, argv);
    // The verb's test (test_quit_server.cpp): a server of the runner's own,
    // and a child that sleeps then ends with a code.
    if (argc > 1 && std::strcmp(argv[1], "--quit-server-child") == 0)
        return run_quit_server_child(argc, argv);
    // The restart's test (test_server_restart.cpp): a process of this image
    // that lives a moment.
    if (argc > 1 && std::strcmp(argv[1], "--restart-linger") == 0)
        return run_restart_linger_child(argc, argv);
    if (argc > 1 && std::strcmp(argv[1], "--owned-child-sleep") == 0)
        return run_owned_child_sleep(argc, argv);
    // The signals' test (test_quit_signals.cpp): the handler as the server installs it.
    if (argc > 1 && std::strcmp(argv[1], "--signal-child") == 0)
        return run_quit_signals_child(argc, argv);
    // The end of the Windows session (test_session_end.cpp): the window as the
    // server makes it, told by the test itself.
    if (argc > 1 && std::strcmp(argv[1], "--session-end-child") == 0)
        return run_session_end_child(argc, argv);

    QCoreApplication app(argc, argv);
    // Keep app data hermetic-ish for any path the units resolve internally.
    QCoreApplication::setApplicationName("mw-server-tests");
    QCoreApplication::setOrganizationName("moonlightweb");
    // The suite runs as a process with its user's own rights, whatever account
    // runs it: a CI runner is elevated, and the units would then keep their
    // logs out of the temporary directories the tests give them
    // (common/PrivilegedPlace.h). The tests of PrivilegedPlace stand in for a
    // privileged process themselves, and put this back when they are done.
    mw::place::setForTests(QString(), {}, /*privileged=*/false);

    run_input_encoder_tests();
    run_stream_config_tests();
    run_input_crypto_tests();
    run_rest_router_tests();
    run_app_settings_tests();
    run_router_switches_tests();
    run_server_restart_tests();
    run_launcher_detect_tests();
    run_host_app_image_tests();
    run_log_archive_tests();
    run_auth_manager_tests();
    run_connection_guard_tests();
    run_static_files_tests();
    run_home_screen_shell_tests();
    run_app_links_tests();
    run_http_parser_tests();
    run_request_guard_tests();
    run_api_csrf_tests();
    run_session_pool_tests();
    run_loopback_key_tests();
    run_host_backend_writes_tests();
    run_host_writes_tests();
    run_host_cert_check_tests();
    run_port_fallback_tests();
    run_host_persistence_tests();
    run_rendezvous_id_tests();
    run_rendezvous_line_tests();
    run_address_race_tests();
    run_relay_start_tests();
    run_wolf_seat_pairing_tests();
    run_pairing_chain_tests();
    run_nv_pairing_signature_tests();
    run_backend_probe_tests();
    run_close_when_done_nam_tests();
    run_viewer_notices_tests();
    run_host_translator_tests();
    run_host_os_probe_tests();
    run_host_address_input_tests();
    run_arp_table_tests();
    run_host_watch_tests();
    run_send_backlog_tests();
    run_relay_frame_log_tests();
    run_ice_priority_tests();
    run_ice_credentials_tests();
    run_ice_udp_drop_tests();
    run_net_classify_tests();
    run_outer_lan_copy_tests();
    run_link_addresses_tests();
    run_audio_path_log_tests();
    run_packet_marking_tests();
    run_send_pacer_tests();
    run_mwsr_zone_block_tests();
    run_link_loss_tests();
    run_annexb_filler_tests();
    run_annexb_nal_tests();
    run_mdns_self_tests();
    run_link_freeze_log_tests();
    run_host_uplink_tests();
    run_host_upload_cap_tests();
    run_guest_profile_tests();
    run_reference_repairs_tests();
    run_rxbuf_section_tests();
    run_capture_key_tests();
    run_signaling_wait_tests();
    run_dual_support_tests();
    run_stream_ends_tests();
    run_relay_graph_watch_tests();
    run_display_away_answer_tests();
    run_host_lag_tracker_tests();
    run_tunnel_frame_tests();
    run_tunnel_peer_policy_tests();
    run_internet_access_off_tests();
    run_tunnel_diag_tests();
    run_app_manifest_tests();
    run_wolf_coop_tests();
    run_start_choice_tests();
    run_relaunch_script_tests();
    run_client_unique_id_tests();
    run_controller_offset_tests();
    run_multiseat_tests();
    run_session_metrics_tests();
    run_stream_path_tests();
    run_error_reports_tests();
    run_feedback_tests();
    run_us_scancode_tests();
    run_input_watchdog_tests();
    run_clipboard_sensitivity_tests();
    run_input_pen_tests();
    run_input_touch_tests();
    run_hid_collections_json_tests();
    run_hid_parked_json_tests();
    run_keyboard_layout_tests();
    run_native_capabilities_json_tests();
    run_edition_tests();
    run_detached_process_tests();
    run_child_stdio_tests();
    run_autostart_entry_tests();
    run_launch_env_tests();
    run_kms_helper_protocol_tests();
    run_remote_desktop_return_tests();
    run_ice_mux_core_tests();
    run_ice_mux_socket_tests();
    run_ice_mux_tcp_core_tests();
    run_ice_mux_tcp_tests();
    run_ice_mux_ports_tests();
    run_shared_ports_reach_tests();
    run_tcp443_guard_tests();
    run_tcp443_probe_tests();
    run_stun_client_tests();
    run_tcp443_demand_tests();
    run_allowed_ports_tests();
    run_mux_refuse_tests();
    run_bind_refusal_tests();
    run_ice_mux_handles_tests();
    run_owner_account_tests();
    run_mdns_advertiser_tests();
    run_router_port_core_tests();
    run_router_sweep_tests();
    run_router_holes_tests();
    run_socket_tables_tests();
    run_port_identity_tests();
    run_control_channel_tests();
    run_feed_ipc_tests();
    run_feed_uplink_tests();
    run_cert_manager_tests();
    run_update_checker_tests();
    run_mic_uplink_tests();
    run_phone_pairing_tests();
    run_pair_request_routes_tests();
    run_auth_status_route_tests();
    run_encode_gpu_options_tests();
    run_host_key_route_tests();
    run_launch_gate_tests();
    run_local_channel_tests();
    run_svcfind_tests();
    run_host_key_vault_tests();
    run_owner_handoff_tests();
    run_owner_link_wait_tests();
    run_owner_link_open_tests();
    run_local_request_tests();
    run_quit_server_tests();
    run_router_quit_tests();
    run_quit_signals_tests();
    run_session_end_tests();
    run_ending_event_tests();
    run_lan_http_tests();
    run_lan_http_pairing_tests();
    run_connection_history_tests();
    run_lan_http_routes_tests();
    run_input_policy_tests();
    run_takeover_notice_tests();
    // Last, both: they repoint the Logger singleton at their own temp files.
    run_privileged_place_tests();
    run_logger_rotation_tests();

    const int total = g_stats.passed + g_stats.failed;
    std::fprintf(stderr, "\n========================================\n");
    std::fprintf(stderr, "Backend TNR: %d/%d checks passed, %d failed\n", g_stats.passed, total,
                 g_stats.failed);
    std::fprintf(stderr, "========================================\n");

    // Exit via _Exit so the process return code is the test result and is not
    // clobbered by a crash in global/Qt/OpenSSL teardown after main() returns.
    const int rc = g_stats.failed == 0 ? 0 : 1;
    std::fflush(stderr);
    std::_Exit(rc);
}
