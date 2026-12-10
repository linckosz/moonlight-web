/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * libjuice's random source, our patch (third_party/patches/libjuice-random.patch): the bytes
 * come from the system alone. No agent is made without a working source, and an agent that
 * runs when the source fails goes to FAILED and sends nothing more. The library is built with
 * JUICE_TEST_RANDOM_FAIL for this runner only, which lets the test make the source fail.
 */
#include "juice/juice.h"

#include "random.h"
#include "socket.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static void rest_ms(int ms) { Sleep(ms); }
#else
#include <sys/time.h>
#include <unistd.h>
static void rest_ms(int ms) { usleep(ms * 1000); }
#endif

static int failures = 0;
#define CHECK(cond)                                                                                \
	do {                                                                                           \
		if (cond) {                                                                                \
			printf("  ok   %s\n", #cond);                                                          \
		} else {                                                                                   \
			printf("  FAIL %s (line %d)\n", #cond, __LINE__);                                      \
			++failures;                                                                            \
		}                                                                                          \
	} while (0)

static juice_agent_t *new_agent(void) {
	juice_config_t config;
	memset(&config, 0, sizeof(config));
	config.concurrency_mode = JUICE_CONCURRENCY_MODE_POLL;
	config.bind_address = "127.0.0.1";
	return juice_create(&config);
}

// The value of "a=<key>:" in an SDP, or "" when it is not there.
static void sdp_value(const char *sdp, const char *key, char *out, size_t size) {
	out[0] = '\0';
	const char *at = strstr(sdp, key);
	if (!at)
		return;
	at += strlen(key);
	size_t n = 0;
	while (at[n] && at[n] != '\r' && at[n] != '\n' && n + 1 < size)
		++n;
	memcpy(out, at, n);
	out[n] = '\0';
}

static void timeout_ms(socket_t sock, int ms) {
#ifdef _WIN32
	DWORD tv = (DWORD)ms;
#else
	struct timeval tv;
	tv.tv_sec = ms / 1000;
	tv.tv_usec = (ms % 1000) * 1000;
#endif
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
}

// One datagram within the socket's timeout: its length, or -1.
static int one_datagram(socket_t sock) {
	char buffer[2048];
	return (int)recv(sock, buffer, sizeof(buffer), 0);
}

static void test_draws_are_distinct(void) {
	printf("Each draw of the source is new: 10000 strings, 1000 agents' credentials\n");
	CHECK(juice_random_check() == 0);
	CHECK(!juice_random_failed());

	enum { STRINGS = 10000, LENGTH = 24 };
	char(*strings)[LENGTH + 1] = calloc(STRINGS, LENGTH + 1);
	for (int i = 0; i < STRINGS; ++i)
		juice_random_str64(strings[i], LENGTH + 1);
	int same = 0;
	for (int i = 0; i < STRINGS; ++i)
		for (int j = i + 1; j < STRINGS; ++j)
			same += strcmp(strings[i], strings[j]) == 0;
	CHECK(same == 0);
	CHECK(strlen(strings[0]) == LENGTH);
	free(strings);

	enum { AGENTS = 1000, FIELD = 300 };
	char(*credentials)[FIELD] = calloc(AGENTS, FIELD);
	int made = 0;
	for (int i = 0; i < AGENTS; ++i) {
		juice_agent_t *agent = new_agent();
		if (!agent)
			continue;
		char sdp[JUICE_MAX_SDP_STRING_LEN];
		char ufrag[128], pwd[128];
		if (juice_get_local_description(agent, sdp, sizeof(sdp)) == 0) {
			sdp_value(sdp, "a=ice-ufrag:", ufrag, sizeof(ufrag));
			sdp_value(sdp, "a=ice-pwd:", pwd, sizeof(pwd));
			if (ufrag[0] && pwd[0]) {
				snprintf(credentials[made], FIELD, "%s:%s", ufrag, pwd);
				++made;
			}
		}
		juice_destroy(agent);
	}
	CHECK(made == AGENTS);
	same = 0;
	for (int i = 0; i < made; ++i)
		for (int j = i + 1; j < made; ++j)
			same += strcmp(credentials[i], credentials[j]) == 0;
	CHECK(same == 0);
	free(credentials);
}

static void test_no_agent_without_a_source(void) {
	printf("Without a working source no agent is made\n");
	juice_random_test_fail(1);
	CHECK(new_agent() == NULL);
	CHECK(juice_random_failed());
	CHECK(juice_random_check() == -1);
	unsigned char bytes[16];
	memset(bytes, 0xAA, sizeof(bytes));
	juice_random(bytes, sizeof(bytes));
	bool zeroed = true;
	for (size_t i = 0; i < sizeof(bytes); ++i)
		zeroed = zeroed && bytes[i] == 0;
	CHECK(zeroed);
	juice_random_test_reset();
	CHECK(juice_random_check() == 0);
	juice_agent_t *agent = new_agent();
	CHECK(agent != NULL);
	if (agent)
		juice_destroy(agent);
}

static void test_running_agent_stops(void) {
	printf("An agent running when the source fails goes to FAILED and sends nothing more\n");
	juice_random_test_reset();
	socket_t peer = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(0x7F000001);
	socklen_t sin_len = sizeof(sin);
	CHECK(bind(peer, (struct sockaddr *)&sin, sizeof(sin)) == 0);
	CHECK(getsockname(peer, (struct sockaddr *)&sin, &sin_len) == 0);

	juice_agent_t *agent = new_agent();
	CHECK(agent != NULL);
	if (!agent) {
		closesocket(peer);
		return;
	}
	// A peer that never answers: the agent keeps sending its checks to it.
	char sdp[512];
	snprintf(sdp, sizeof(sdp),
	         "a=ice-ufrag:peer\r\na=ice-pwd:pw01234567890123456789\r\n"
	         "a=candidate:1 1 UDP 2122317823 127.0.0.1 %d typ host\r\n",
	         (int)ntohs(sin.sin_port));
	juice_set_remote_description(agent, sdp);
	CHECK(juice_gather_candidates(agent) == 0);
	timeout_ms(peer, 3000);
	CHECK(one_datagram(peer) > 0);

	juice_random_test_fail(1);
	CHECK(juice_random_check() == -1); // the source fails for the whole process from here
	bool failed = false;
	for (int t = 0; t < 3000 && !failed; t += 50) {
		failed = juice_get_state(agent) == JUICE_STATE_FAILED;
		if (!failed)
			rest_ms(50);
	}
	CHECK(failed);
	// What was in flight before the failure; then nothing.
	timeout_ms(peer, 200);
	for (int n = 0; n < 50 && one_datagram(peer) > 0; ++n) {
	}
	timeout_ms(peer, 1500);
	CHECK(one_datagram(peer) < 0);
	CHECK(juice_send(agent, "x", 1) < 0);

	juice_destroy(agent);
	closesocket(peer);
	juice_random_test_reset();
}

int juice_random_tests(void) { // called by test_ice_tcp_passive.c's main
	failures = 0;
	test_draws_are_distinct();
	test_no_agent_without_a_source();
	test_running_agent_stops();
	return failures;
}
