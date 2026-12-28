/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * Standalone entry for the cross-platform security TNR (ctest). Runs only the
 * pure-logic security units that depend on Qt Core/Network alone (no OpenSSL,
 * no Windows APIs), so the same anti-abuse logic is verified on Linux, macOS
 * and Windows — guaranteeing security parity across platforms. The full
 * Windows-only suite (with coverage) is driven separately by tests/main.cpp.
 */
#include "test_framework.h"

#include <QCoreApplication>
#include <QStandardPaths>
#include <cstdlib>

TestStats g_stats;

void run_connection_guard_tests();
void run_request_guard_tests();
void run_lan_http_tests();
void run_api_csrf_tests();
void run_share_manager_tests();
void run_multi_session_pin_tests();
void run_stream_pins_tests();
void run_stream_roles_tests();
void run_stream_desk_tests();
void run_start_pin_tests();
void run_join_routes_tests();
void run_join_pin_routes_tests();
void run_multi_session_gate_tests();
void run_encode_gpu_ask_tests();
void run_multi_session_end_tests();
void run_shared_stream_tests();
void run_owner_feed_tests();
void run_feed_input_tests();
void run_feed_replay_tests();
void run_shared_feed_sunshine_tests();
void run_idle_sweep_tests();
void run_seat_claims_tests();
void run_pairing_binding_tests();
void run_owner_proof_tests();
void run_pin_binding_tests();
void run_gamepad_driver_tests();
void run_virtual_display_tests();
void run_driver_package_tests();
void run_update_apply_tests();
void run_openssl_noconfig_tests();

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // ShareManager persists its state under AppDataLocation. Test mode moves
    // that to a throwaway directory so a test run never touches (or wipes) the
    // share state of a real install on the developer's machine.
    QStandardPaths::setTestModeEnabled(true);

    run_connection_guard_tests();
    run_request_guard_tests();
    run_lan_http_tests();
    run_api_csrf_tests();
    run_share_manager_tests();
    run_multi_session_pin_tests();
    run_stream_pins_tests();
    run_stream_roles_tests();
    run_stream_desk_tests();
    run_start_pin_tests();
    run_join_routes_tests();
    run_join_pin_routes_tests();
    run_multi_session_gate_tests();
    run_encode_gpu_ask_tests();
    run_multi_session_end_tests();
    run_shared_stream_tests();
    run_owner_feed_tests();
    run_feed_input_tests();
    run_feed_replay_tests();
    run_shared_feed_sunshine_tests();
    run_idle_sweep_tests();
    run_seat_claims_tests();
    run_pairing_binding_tests();
    run_owner_proof_tests();
    run_pin_binding_tests();
    run_gamepad_driver_tests();
    run_virtual_display_tests();
    run_driver_package_tests();
    run_update_apply_tests();
    run_openssl_noconfig_tests();

    const int total = g_stats.passed + g_stats.failed;
    std::fprintf(stderr, "\n========================================\n");
    std::fprintf(stderr, "Security TNR: %d/%d checks passed, %d failed\n", g_stats.passed, total,
                 g_stats.failed);
    std::fprintf(stderr, "========================================\n");

    const int rc = g_stats.failed == 0 ? 0 : 1;
    std::fflush(stderr);
    std::_Exit(rc);
}
