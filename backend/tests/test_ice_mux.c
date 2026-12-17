/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Shared sockets, our patch on libjuice (third_party/patches/
 * libjuice-ice-mux.patch): an agent that sends on UDP sockets another process
 * holds and reads, and gets its own datagrams on a feed socket. Here the holder
 * is a thread of the test. It reads two sockets, the two ports every agent is
 * reached on, and hands each datagram to the agent it is for: a Binding request
 * by the ufrag it names, the rest by the address it comes from. A peer with a
 * socket of its own stands for the browser. Everything binds 127.0.0.1 (no
 * firewall prompt). Part of run_juice_tests, whose main() is in
 * test_ice_tcp_passive.c.
 */
#include "juice/juice.h"

#include "addr.h"
#include "agent.h"
#include "conn_poll.h"
#include "ice.h"
#include "socket.h"
#include "stun.h"
#include "thread.h"
#include "timestamp.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static void sleep_ms(int ms) { Sleep(ms); }
#else
#include <fcntl.h>
#include <unistd.h>
static void sleep_ms(int ms) { usleep(ms * 1000); }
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

#define PORTS 2
#define HOSTS_MAX 2
#define ROUTES_MAX 64
#define DATAGRAM_MAX 4096
#define PASSWORD "pw0123456789012345678901"

// ── The holder: what the main process is to its stream workers ──────────────

enum { NOBODY = -1, EVERYBODY = -2 };

typedef struct holder {
	socket_t port_sock[PORTS];
	uint16_t port[PORTS];
	socket_t out; // every feed is written from this one
	int hosts;
	socket_t feed[HOSTS_MAX];
	struct sockaddr_in feed_addr[HOSTS_MAX];
	const char *ufrag[HOSTS_MAX];
	int routes;
	struct {
		struct sockaddr_in src;
		int via;
		int host;
	} route[ROUTES_MAX];
	uint64_t clock;
	atomic(int) blocked[PORTS]; // nothing gets in through this port
	atomic(int) seen[PORTS];    // datagrams read on it
	atomic(int) strangers;      // datagrams that were for no agent
	atomic(int) stop;
	thread_t thread;
} holder_t;

static socket_t udp_loopback(uint16_t *port, struct sockaddr_in *name) {
	socket_t sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(0x7F000001);
	socklen_t len = sizeof(sin);
	if (bind(sock, (struct sockaddr *)&sin, sizeof(sin)) != 0 ||
	    getsockname(sock, (struct sockaddr *)&sin, &len) != 0) {
		closesocket(sock);
		return INVALID_SOCKET;
	}
	ctl_t nbio = 1;
	ioctlsocket(sock, FIONBIO, &nbio);
	if (port)
		*port = ntohs(sin.sin_port);
	if (name)
		*name = sin;
	return sock;
}

static int holder_known(const holder_t *h, const struct sockaddr_in *src, int via) {
	for (int i = 0; i < h->routes; ++i)
		if (h->route[i].via == via && h->route[i].src.sin_port == src->sin_port &&
		    h->route[i].src.sin_addr.s_addr == src->sin_addr.s_addr)
			return h->route[i].host;
	return NOBODY;
}

// Whose datagram this is. A Binding request names its agent, and teaches where that agent's peer
// talks from; an answer to a check the agent sent first comes from an address not yet known, and
// goes to all of them: only the one that sent the check knows its transaction.
static int holder_route(holder_t *h, char *data, size_t size, const struct sockaddr_in *src,
                        int via) {
	int known = holder_known(h, src, via);
	if (!is_stun_datagram(data, size))
		return known;

	stun_message_t msg;
	if (stun_read(data, size, &msg) < 0)
		return NOBODY;
	if (msg.msg_class != STUN_CLASS_REQUEST)
		return known != NOBODY ? known : EVERYBODY;

	for (int host = 0; host < h->hosts; ++host) {
		size_t n = strlen(h->ufrag[host]);
		if (strncmp(msg.credentials.username, h->ufrag[host], n) != 0 ||
		    msg.credentials.username[n] != ':')
			continue;
		if (known == NOBODY && h->routes < ROUTES_MAX) {
			h->route[h->routes].src = *src;
			h->route[h->routes].via = via;
			h->route[h->routes].host = host;
			++h->routes;
		}
		return host;
	}
	return NOBODY;
}

static void holder_hand(holder_t *h, int host, const char *datagram, size_t size) {
	sendto(h->out, datagram, (int)size, 0, (const struct sockaddr *)&h->feed_addr[host],
	       sizeof(h->feed_addr[host]));
}

static void holder_read(holder_t *h, int via) {
	for (int left = 64; left > 0; --left) {
		char buffer[JUICE_FEED_HEADER_SIZE + DATAGRAM_MAX];
		char *data = buffer + JUICE_FEED_HEADER_SIZE;
		struct sockaddr_in src;
		socklen_t src_len = sizeof(src);
		int len = recvfrom(h->port_sock[via], data, DATAGRAM_MAX, 0, (struct sockaddr *)&src,
		                   &src_len);
		if (len <= 0)
			return;

		atomic_store(&h->seen[via], atomic_load(&h->seen[via]) + 1);
		if (atomic_load(&h->blocked[via]))
			continue;

		int host = holder_route(h, data, (size_t)len, &src, via);
		if (host == NOBODY) {
			atomic_store(&h->strangers, atomic_load(&h->strangers) + 1);
			continue;
		}

		juice_feed_write_header(buffer, JUICE_FEED_HEADER_SIZE, 4, &src.sin_addr,
		                        ntohs(src.sin_port), 0, via, ++h->clock);
		size_t size = JUICE_FEED_HEADER_SIZE + (size_t)len;
		if (host == EVERYBODY) {
			for (int i = 0; i < h->hosts; ++i)
				holder_hand(h, i, buffer, size);
		} else {
			holder_hand(h, host, buffer, size);
		}
	}
}

static thread_return_t THREAD_CALL holder_run(void *arg) {
	holder_t *h = arg;
	while (!atomic_load(&h->stop)) {
		struct pollfd pfds[PORTS];
		for (int via = 0; via < PORTS; ++via) {
			pfds[via].fd = h->port_sock[via];
			pfds[via].events = POLLIN;
			pfds[via].revents = 0;
		}
		if (poll(pfds, PORTS, 20) <= 0)
			continue;
		for (int via = 0; via < PORTS; ++via)
			if (pfds[via].revents & POLLIN)
				holder_read(h, via);
	}
	return (thread_return_t)0;
}

// The ports, and a feed for each agent named by its ufrag, connected to the socket the holder
// writes them from: nothing else can put a datagram in.
static bool holder_start(holder_t *h, const char *ufrag_a, const char *ufrag_b) {
	memset(h, 0, sizeof(*h));
	// Every socket field named invalid first, ahead of anything that can fail:
	// holder_stop_started() closes only what was opened
	h->out = INVALID_SOCKET;
	for (int via = 0; via < PORTS; ++via)
		h->port_sock[via] = INVALID_SOCKET;
	for (int host = 0; host < HOSTS_MAX; ++host)
		h->feed[host] = INVALID_SOCKET;
	struct sockaddr_in out_addr;
	h->out = udp_loopback(NULL, &out_addr);
	bool ok = h->out != INVALID_SOCKET;
	for (int via = 0; via < PORTS; ++via) {
		h->port_sock[via] = udp_loopback(&h->port[via], NULL);
		ok = ok && h->port_sock[via] != INVALID_SOCKET;
	}
	const char *ufrags[HOSTS_MAX] = {ufrag_a, ufrag_b};
	for (int host = 0; host < HOSTS_MAX && ufrags[host]; ++host) {
		h->ufrag[host] = ufrags[host];
		h->feed[host] = udp_loopback(NULL, &h->feed_addr[host]);
		ok = ok && h->feed[host] != INVALID_SOCKET &&
		     connect(h->feed[host], (struct sockaddr *)&out_addr, sizeof(out_addr)) == 0;
		++h->hosts;
	}
	return ok && thread_init(&h->thread, holder_run, h) == 0;
}

// What a holder_start() that failed opened: holder_start() names every socket field invalid
// first, ahead of anything that can fail, and starts the thread last.
static void holder_stop_started(holder_t *h) {
	if (h->out != INVALID_SOCKET)
		closesocket(h->out);
	for (int via = 0; via < PORTS; ++via)
		if (h->port_sock[via] != INVALID_SOCKET)
			closesocket(h->port_sock[via]);
	for (int host = 0; host < HOSTS_MAX; ++host)
		if (h->feed[host] != INVALID_SOCKET)
			closesocket(h->feed[host]);
	memset(h, 0, sizeof(*h));
}

static void holder_stop(holder_t *h) {
	atomic_store(&h->stop, 1);
	thread_join(h->thread, NULL);
	closesocket(h->out);
	for (int via = 0; via < PORTS; ++via)
		closesocket(h->port_sock[via]);
	for (int host = 0; host < h->hosts; ++host)
		closesocket(h->feed[host]);
}

// ── Agents ──────────────────────────────────────────────────────────────────

typedef struct end {
	juice_agent_t *agent;
	struct end *peer; // its candidates go there, if set
	mutex_t lock;     // over what the connections thread writes below
	int received;
	char data[64];
	bool passive_only; // of its candidates, the peer is told the passive TCP ones alone
	int told_port;     // above 0: ...and under this port instead of their own; -1: as they are
	atomic(int) tcp_port; // the port of the passive TCP candidate it gave (told_port not 0)
} end_t;

// The candidate with another port: "a=candidate:<foundation> <component> <transport> <priority>
// <address> <port> typ ...". The port it had goes to `was`.
static bool candidate_with_port(const char *sdp, int port, char *out, size_t size, int *was) {
	const char *p = sdp;
	for (int field = 0; field < 5; ++field) {
		p = strchr(p, ' ');
		if (!p)
			return false;
		++p;
	}
	const char *rest = strchr(p, ' ');
	if (!rest)
		return false;
	*was = atoi(p);
	const int n = snprintf(out, size, "%.*s%d%s", (int)(p - sdp), sdp, port, rest);
	return n > 0 && (size_t)n < size;
}

static void on_candidate(juice_agent_t *agent, const char *sdp, void *user_ptr) {
	(void)agent;
	end_t *end = user_ptr;
	const bool passive = strstr(sdp, "tcptype passive") != NULL;
	if (end->passive_only && !passive)
		return;
	char told[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
	if (passive && end->told_port != 0) {
		int own = 0;
		if (!candidate_with_port(sdp, end->told_port, told, sizeof(told), &own))
			return;
		atomic_store(&end->tcp_port, own);
		if (end->told_port > 0)
			sdp = told;
	}
	if (end->peer)
		juice_add_remote_candidate(end->peer->agent, sdp);
}

static void on_recv(juice_agent_t *agent, const char *data, size_t size, void *user_ptr) {
	(void)agent;
	end_t *end = user_ptr;
	size_t n = size < sizeof(end->data) - 1 ? size : sizeof(end->data) - 1;
	mutex_lock(&end->lock);
	memcpy(end->data, data, n);
	end->data[n] = '\0';
	++end->received;
	mutex_unlock(&end->lock);
}

// Whether `count` datagrams came, the last one `text` (NULL: whatever it was), within `ms`
static bool got(end_t *end, int count, const char *text, int ms) {
	for (int t = 0;; t += 20) {
		mutex_lock(&end->lock);
		const bool yes = end->received == count && (!text || strcmp(end->data, text) == 0);
		const bool late = end->received > count;
		mutex_unlock(&end->lock);
		if (yes || late || t >= ms)
			return yes;
		sleep_ms(20);
	}
}

// Both in test_ice_tcp_passive.c: a port free here in TCP and in UDP, and how many times
// libjuice said a passive listener could not bind its TCP port
uint16_t free_port(socket_t *held);
int juice_tests_passive_bind_refused(void);

static juice_agent_t *make_agent_at(end_t *end, const char *bind, uint16_t port) {
	juice_config_t config;
	memset(&config, 0, sizeof(config));
	config.concurrency_mode = JUICE_CONCURRENCY_MODE_POLL;
	config.bind_address = bind;
	config.local_port_range_begin = port;
	config.local_port_range_end = port;
	config.cb_candidate = on_candidate;
	config.cb_recv = on_recv;
	config.user_ptr = end;
	mutex_init(&end->lock, 0);
	end->agent = juice_create(&config);
	return end->agent;
}

static juice_agent_t *make_agent(end_t *end, const char *bind) {
	return make_agent_at(end, bind, 0);
}

static void destroy_agent(end_t *end) {
	juice_destroy(end->agent);
	mutex_destroy(&end->lock);
}

static juice_shared_sockets_t shared_of(const holder_t *h, int host) {
	juice_shared_sockets_t shared;
	memset(&shared, 0, sizeof(shared));
	shared.feed = (uintptr_t)h->feed[host];
	for (int via = 0; via < PORTS; ++via)
		shared.send[via] = (uintptr_t)h->port_sock[via];
	shared.send_count = PORTS;
	return shared;
}

// The host, on the holder's ports, makes the offer and so leads the checks, as the product's
// does. `announced`: the peer's candidates travel to it; without, it learns the peer from the
// checks alone, as it does of a browser whose candidates it cannot resolve.
static void connect_pair(holder_t *h, int index, end_t *host, end_t *peer, bool announced) {
	memset(host, 0, sizeof(*host));
	memset(peer, 0, sizeof(*peer));
	make_agent(host, NULL);
	make_agent(peer, "127.0.0.1");
	host->peer = peer;
	peer->peer = announced ? host : NULL;

	juice_set_local_ice_attributes(host->agent, h->ufrag[index], PASSWORD);
	juice_shared_sockets_t shared = shared_of(h, index);
	CHECK(juice_set_shared_sockets(host->agent, &shared) == JUICE_ERR_SUCCESS);

	char sdp[JUICE_MAX_SDP_STRING_LEN];
	juice_get_local_description(host->agent, sdp, sizeof(sdp));
	juice_set_remote_description(peer->agent, sdp);
	juice_get_local_description(peer->agent, sdp, sizeof(sdp));
	juice_set_remote_description(host->agent, sdp);

	CHECK(juice_gather_candidates(host->agent) == 0);
	juice_gather_candidates(peer->agent);
}

static bool wait_state(juice_agent_t *agent, juice_state_t state, int ms) {
	for (int t = 0; t < ms; t += 20) {
		if (juice_get_state(agent) == state)
			return true;
		sleep_ms(20);
	}
	return juice_get_state(agent) == state;
}

// The port of the local side of the selected pair: which shared socket the session runs on.
static int selected_local_port(juice_agent_t *agent) {
	char local[JUICE_MAX_ADDRESS_STRING_LEN], remote[JUICE_MAX_ADDRESS_STRING_LEN];
	if (juice_get_selected_addresses(agent, local, sizeof(local), remote, sizeof(remote)) != 0)
		return -1;
	const char *colon = strrchr(local, ':');
	return colon ? atoi(colon + 1) : -1;
}

static void exchange(end_t *host, end_t *peer, const char *to_host, const char *to_peer) {
	CHECK(juice_send(peer->agent, to_host, strlen(to_host)) == 0);
	CHECK(juice_send(host->agent, to_peer, strlen(to_peer)) == 0);
	CHECK(got(host, 1, to_host, 2000));
	CHECK(got(peer, 1, to_peer, 2000));
}

// ── Tests ───────────────────────────────────────────────────────────────────

static atomic(int) timestamps;
static atomic(int) timestamp_zero;

static void on_timestamp(uint64_t timestamp) {
	atomic_store(&timestamps, atomic_load(&timestamps) + 1);
	if (timestamp == 0)
		atomic_store(&timestamp_zero, 1);
}

static void test_header(void) {
	printf("The header of a feed datagram reads back, and a wrong one is refused\n");
	char buffer[JUICE_FEED_HEADER_SIZE + 4];
	addr_record_t src;
	uint64_t timestamp = 0;

	const uint8_t v4[4] = {203, 0, 113, 7};
	CHECK(juice_feed_write_header(buffer, sizeof(buffer), 4, v4, 48550, 0, 1,
	                              0x0102030405060708ull) == JUICE_FEED_HEADER_SIZE);
	memset(&src, 0xAA, sizeof(src));
	CHECK(conn_poll_feed_read_header(buffer, sizeof(buffer), 2, &src, &timestamp) ==
	      JUICE_FEED_HEADER_SIZE);
	const struct sockaddr_in *sin = (const struct sockaddr_in *)&src.addr;
	CHECK(src.addr.ss_family == AF_INET && src.len == sizeof(struct sockaddr_in));
	CHECK(ntohs(sin->sin_port) == 48550 && memcmp(&sin->sin_addr, v4, 4) == 0);
	CHECK(src.via == 1 && src.socktype == SOCK_DGRAM);
	CHECK(timestamp == 0x0102030405060708ull);

	uint8_t v6[16] = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x2a};
	CHECK(juice_feed_write_header(buffer, sizeof(buffer), 6, v6, 3478, 5, 0, 0) ==
	      JUICE_FEED_HEADER_SIZE);
	CHECK(conn_poll_feed_read_header(buffer, sizeof(buffer), 2, &src, NULL) ==
	      JUICE_FEED_HEADER_SIZE);
	const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)&src.addr;
	CHECK(src.addr.ss_family == AF_INET6 && src.len == sizeof(struct sockaddr_in6));
	CHECK(ntohs(sin6->sin6_port) == 3478 && memcmp(&sin6->sin6_addr, v6, 16) == 0);
	CHECK(sin6->sin6_scope_id == 5 && src.via == 0);

	// An IPv4 peer of a dual-stack socket is the IPv4 address, as recvfrom()'s is made
	uint8_t mapped[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 203, 0, 113, 7};
	juice_feed_write_header(buffer, sizeof(buffer), 6, mapped, 3478, 0, 0, 0);
	CHECK(conn_poll_feed_read_header(buffer, sizeof(buffer), 2, &src, NULL) ==
	      JUICE_FEED_HEADER_SIZE);
	CHECK(src.addr.ss_family == AF_INET && memcmp(&sin->sin_addr, v4, 4) == 0);

	// Refused: too short, another version, no such family, a socket the agent does not have
	juice_feed_write_header(buffer, sizeof(buffer), 4, v4, 48550, 0, 1, 0);
	CHECK(conn_poll_feed_read_header(buffer, JUICE_FEED_HEADER_SIZE - 1, 2, &src, NULL) == -1);
	CHECK(conn_poll_feed_read_header(buffer, sizeof(buffer), 1, &src, NULL) == -1);
	buffer[0] = JUICE_FEED_VERSION + 1;
	CHECK(conn_poll_feed_read_header(buffer, sizeof(buffer), 2, &src, NULL) == -1);
	buffer[0] = JUICE_FEED_VERSION;
	buffer[2] = 5;
	CHECK(conn_poll_feed_read_header(buffer, sizeof(buffer), 2, &src, NULL) == -1);

	CHECK(juice_feed_write_header(buffer, JUICE_FEED_HEADER_SIZE - 1, 4, v4, 1, 0, 0, 0) == -1);
	CHECK(juice_feed_write_header(buffer, sizeof(buffer), 5, v4, 1, 0, 0, 0) == -1);
	CHECK(juice_feed_write_header(buffer, sizeof(buffer), 4, v4, 1, 0, JUICE_SHARED_SOCKETS_MAX,
	                              0) == -1);
	CHECK(juice_feed_write_header(buffer, sizeof(buffer), 4, NULL, 1, 0, 0, 0) == -1);
}

static void test_via_is_part_of_an_address(void) {
	printf("An address heard on another shared socket is another address, less preferred\n");
	addr_record_t a, b;
	memset(&a, 0, sizeof(a));
	struct sockaddr_in *sin = (struct sockaddr_in *)&a.addr;
	sin->sin_family = AF_INET;
	sin->sin_port = htons(50000);
	sin->sin_addr.s_addr = htonl(0x7F000001);
	a.len = sizeof(*sin);
	a.socktype = SOCK_DGRAM;
	b = a;
	CHECK(addr_record_is_equal(&a, &b, true));
	b.via = 1;
	CHECK(!addr_record_is_equal(&a, &b, true));

	// What a browser sends for a peer-reflexive candidate, here through the second socket:
	// under any candidate through the first one (the least is server-reflexive), above TCP
	const uint32_t prflx = ice_compute_priority(ICE_CANDIDATE_TYPE_PEER_REFLEXIVE, AF_INET, 1, 0,
	                                            ICE_CANDIDATE_TRANSPORT_UDP);
	const uint32_t srflx = ice_compute_priority(ICE_CANDIDATE_TYPE_SERVER_REFLEXIVE, AF_INET, 1,
	                                            4095, ICE_CANDIDATE_TRANSPORT_UDP);
	const uint32_t tcp = ice_compute_priority(ICE_CANDIDATE_TYPE_HOST, AF_INET6, 1, 0,
	                                          ICE_CANDIDATE_TRANSPORT_TCP_TYPE_ACTIVE);
	CHECK(ice_penalize_priority_via(prflx, 0) == prflx);
	CHECK(ice_penalize_priority_via(prflx, 1) < srflx);
	CHECK(ice_penalize_priority_via(prflx, 1) > tcp);
	CHECK(ice_penalize_priority_via(0x05000000u, 1) == 0); // never below zero
}

static void test_refused_sockets(void) {
	printf("Sockets that are not what they must be are refused, and so is another mode\n");
	holder_t h;
	CHECK(holder_start(&h, "hostAAAA", NULL));

	end_t e = {0};
	juice_config_t config;
	memset(&config, 0, sizeof(config));
	config.concurrency_mode = JUICE_CONCURRENCY_MODE_THREAD;
	juice_agent_t *threaded = juice_create(&config);
	juice_shared_sockets_t shared = shared_of(&h, 0);
	CHECK(juice_set_shared_sockets(threaded, &shared) == JUICE_ERR_INVALID);
	juice_destroy(threaded);

	make_agent(&e, NULL);
	CHECK(juice_set_shared_sockets(NULL, &shared) == JUICE_ERR_INVALID);
	CHECK(juice_set_shared_sockets(e.agent, NULL) == JUICE_ERR_INVALID);
	shared.send_count = 0;
	CHECK(juice_set_shared_sockets(e.agent, &shared) == JUICE_ERR_INVALID);
	shared.send_count = JUICE_SHARED_SOCKETS_MAX + 1;
	CHECK(juice_set_shared_sockets(e.agent, &shared) == JUICE_ERR_INVALID);

	// A stream socket for a feed
	socket_t stream = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	shared = shared_of(&h, 0);
	shared.feed = (uintptr_t)stream;
	CHECK(juice_set_shared_sockets(e.agent, &shared) == JUICE_ERR_SUCCESS);
	CHECK(juice_gather_candidates(e.agent) != 0);
	destroy_agent(&e);

	// A socket bound to nothing to send on
	socket_t unbound = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	make_agent(&e, NULL);
	shared = shared_of(&h, 0);
	shared.send[1] = (uintptr_t)unbound;
	CHECK(juice_set_shared_sockets(e.agent, &shared) == JUICE_ERR_SUCCESS);
	CHECK(juice_gather_candidates(e.agent) != 0);
	destroy_agent(&e);

	// Too late once it gathers
	make_agent(&e, NULL);
	shared = shared_of(&h, 0);
	CHECK(juice_set_shared_sockets(e.agent, &shared) == JUICE_ERR_SUCCESS);
	CHECK(juice_gather_candidates(e.agent) == 0);
	CHECK(juice_set_shared_sockets(e.agent, &shared) == JUICE_ERR_FAILED);
	destroy_agent(&e);

	closesocket(stream);
	closesocket(unbound);
	holder_stop(&h);
}

static void test_both_ports(bool announced) {
	printf("Both ports open, the peer %s: the session runs on the first\n",
	       announced ? "announced" : "learnt from its checks");
	holder_t h;
	CHECK(holder_start(&h, "hostAAAA", NULL));
	atomic_store(&timestamps, 0);
	atomic_store(&timestamp_zero, 0);
	juice_set_feed_timestamp_handler(on_timestamp);

	// What the feed drops, and goes on: datagrams no header fits, a header with no datagram
	// behind it, and a datagram larger than any the agent reads
	char junk[JUICE_FEED_HEADER_SIZE + DATAGRAM_MAX + 1000];
	memset(junk, 0x5A, sizeof(junk));
	holder_hand(&h, 0, junk, 7);
	holder_hand(&h, 0, junk, sizeof(junk));
	const uint8_t nowhere[4] = {192, 0, 2, 1};
	juice_feed_write_header(junk, sizeof(junk), 4, nowhere, 9, 0, 0, 1);
	holder_hand(&h, 0, junk, JUICE_FEED_HEADER_SIZE);
	holder_hand(&h, 0, junk, sizeof(junk));

	end_t host, peer;
	connect_pair(&h, 0, &host, &peer, announced);
	CHECK(wait_state(host.agent, JUICE_STATE_COMPLETED, 10000));
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	CHECK(selected_local_port(host.agent) == h.port[0]);
	exchange(&host, &peer, "from the browser", "from the host");

	// The feed delivered every datagram with the holder's timestamp
	CHECK(atomic_load(&timestamps) > 0 && !atomic_load(&timestamp_zero));
	juice_set_feed_timestamp_handler(NULL);

	// A datagram that has a class arrives, and its class is left on no shared socket: agents
	// of other processes send there too (the class itself is read back further down, in
	// test_class_per_datagram())
	CHECK(juice_send_diffserv(host.agent, "ef", 2, 0xB8) == 0);
	CHECK(got(&peer, 2, "ef", 2000));
	int tos[PORTS];
	for (int via = 0; via < PORTS; ++via) {
		socklen_t tos_len = sizeof(tos[via]);
		tos[via] = -1;
		getsockopt(h.port_sock[via], IPPROTO_IP, IP_TOS, (char *)&tos[via], &tos_len);
	}
	CHECK(tos[0] == 0 && tos[1] == 0);

	// The agent never reads the shared sockets: every datagram that comes in on a port is the
	// holder's to read, here 100 on each from a stranger
	socket_t stranger = udp_loopback(NULL, NULL);
	const int before = atomic_load(&h.strangers);
	for (int i = 0; i < 100; ++i) {
		for (int via = 0; via < PORTS; ++via) {
			struct sockaddr_in to;
			memset(&to, 0, sizeof(to));
			to.sin_family = AF_INET;
			to.sin_addr.s_addr = htonl(0x7F000001);
			to.sin_port = htons(h.port[via]);
			const char rtp_like[12] = {(char)0x80, 96};
			sendto(stranger, rtp_like, sizeof(rtp_like), 0, (struct sockaddr *)&to, sizeof(to));
		}
		if (i % 10 == 9)
			sleep_ms(2);
	}
	for (int t = 0; t < 2000 && atomic_load(&h.strangers) - before < 200; t += 20)
		sleep_ms(20);
	CHECK(atomic_load(&h.strangers) - before == 200);
	CHECK(juice_get_state(host.agent) == JUICE_STATE_COMPLETED);
	closesocket(stranger);

	destroy_agent(&host);
	destroy_agent(&peer);

	// Borrowed: the agent is gone, the sockets are not
	struct sockaddr_in to;
	memset(&to, 0, sizeof(to));
	to.sin_family = AF_INET;
	to.sin_addr.s_addr = htonl(0x7F000001);
	to.sin_port = htons(h.port[1]);
	for (int via = 0; via < PORTS; ++via)
		CHECK(sendto(h.port_sock[via], "x", 1, 0, (struct sockaddr *)&to, sizeof(to)) == 1);
	int type = 0;
	socklen_t type_len = sizeof(type);
	CHECK(getsockopt(h.feed[0], SOL_SOCKET, SO_TYPE, (char *)&type, &type_len) == 0);
	holder_stop(&h);
}

static void test_one_port_blocked(int blocked, bool announced) {
	printf("The %s port lets nothing in, the peer %s: the session runs on the other\n",
	       blocked == 0 ? "first" : "second", announced ? "announced" : "learnt from its checks");
	holder_t h;
	CHECK(holder_start(&h, "hostAAAA", NULL));
	atomic_store(&h.blocked[blocked], 1);

	end_t host, peer;
	connect_pair(&h, 0, &host, &peer, announced);
	// On the second port the host first waits for the pair it prefers: its nomination timeout
	CHECK(wait_state(host.agent, JUICE_STATE_COMPLETED, 15000));
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	CHECK(selected_local_port(host.agent) == h.port[1 - blocked]);
	for (int t = 0; t < 2000 && !atomic_load(&h.seen[blocked]); t += 20)
		sleep_ms(20);
	CHECK(atomic_load(&h.seen[blocked]) > 0); // the peer did try it
	exchange(&host, &peer, "from the browser", "from the host");

	destroy_agent(&host);
	destroy_agent(&peer);
	holder_stop(&h);
}

static void test_first_port_late(void) {
	printf("The first port only answers later: the session moves to it before it settles\n");
	holder_t h;
	CHECK(holder_start(&h, "hostAAAA", NULL));
	atomic_store(&h.blocked[0], 1);

	// The peer is learnt from its checks, so nothing is left to check once the second port
	// answers: the host must still wait before it nominates that pair
	end_t host, peer;
	connect_pair(&h, 0, &host, &peer, false);
	CHECK(wait_state(host.agent, JUICE_STATE_CONNECTED, 5000));
	CHECK(selected_local_port(host.agent) == h.port[1]);
	exchange(&host, &peer, "on the second port", "from the host");

	atomic_store(&h.blocked[0], 0);
	CHECK(wait_state(host.agent, JUICE_STATE_COMPLETED, 10000));
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	CHECK(selected_local_port(host.agent) == h.port[0]);
	CHECK(juice_send(peer.agent, "on the first port", 17) == 0);
	CHECK(got(&host, 2, "on the first port", 2000));

	destroy_agent(&host);
	destroy_agent(&peer);
	holder_stop(&h);
}

static void test_two_hosts(void) {
	printf("Two agents on the same two ports, each with its peer\n");
	holder_t h;
	CHECK(holder_start(&h, "hostAAAA", "hostBBBB"));

	end_t host_a, peer_a, host_b, peer_b;
	connect_pair(&h, 0, &host_a, &peer_a, true);
	connect_pair(&h, 1, &host_b, &peer_b, false);
	CHECK(wait_state(host_a.agent, JUICE_STATE_COMPLETED, 10000));
	CHECK(wait_state(host_b.agent, JUICE_STATE_COMPLETED, 10000));
	CHECK(wait_state(peer_a.agent, JUICE_STATE_COMPLETED, 5000));
	CHECK(wait_state(peer_b.agent, JUICE_STATE_COMPLETED, 5000));
	CHECK(selected_local_port(host_a.agent) == h.port[0]);
	CHECK(selected_local_port(host_b.agent) == h.port[0]);

	// Each got its own peer's datagram, and only that one
	exchange(&host_a, &peer_a, "to the first host", "from the first host");
	exchange(&host_b, &peer_b, "to the second host", "from the second host");
	sleep_ms(200);
	CHECK(got(&host_a, 1, NULL, 0) && got(&host_b, 1, NULL, 0));

	// One ends; the other goes on
	destroy_agent(&host_a);
	destroy_agent(&peer_a);
	CHECK(juice_send(peer_b.agent, "again", 5) == 0);
	CHECK(got(&host_b, 2, "again", 2000));

	destroy_agent(&host_b);
	destroy_agent(&peer_b);
	holder_stop(&h);
}

// ── The class of a datagram ─────────────────────────────────────────────────
//
// Agents of several processes send on one shared socket, each datagram with a
// class of its own (conn_poll_send_shared()). The receivers here ask for the
// class of what they get, so each one is read back: what the send returned is
// not taken for it.

#ifdef _WIN32
#include <mswsock.h>
#define E_INVAL WSAEINVAL
#define E_NOPROTOOPT WSAENOPROTOOPT
#define E_OPNOTSUPP WSAEOPNOTSUPP
#define E_NOBUFS WSAENOBUFS
#define E_UNREACH WSAEHOSTUNREACH
#else
#define E_INVAL EINVAL
#define E_NOPROTOOPT ENOPROTOOPT
#define E_OPNOTSUPP EOPNOTSUPP
#define E_NOBUFS ENOBUFS
#define E_UNREACH EHOSTUNREACH
#endif

enum { CLASS_NOTHING = -1, CLASS_UNSAID = -2 };

// The class of the next datagram on `sock`: CLASS_NOTHING when none comes,
// CLASS_UNSAID when it comes without one.
static int read_class(socket_t sock, bool v6) {
	fd_set readable;
	FD_ZERO(&readable);
	FD_SET(sock, &readable);
	struct timeval wait = {2, 0};
	if (select((int)sock + 1, &readable, NULL, NULL, &wait) <= 0)
		return CLASS_NOTHING;
	char data[64];
	union {
#ifdef _WIN32
		WSACMSGHDR header;
#else
		struct cmsghdr header;
#endif
		char space[256];
	} control;
	memset(&control, 0, sizeof(control));
#ifdef _WIN32
	GUID id = WSAID_WSARECVMSG;
	LPFN_WSARECVMSG recv_msg = NULL;
	DWORD got = 0;
	if (WSAIoctl(sock, SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof(id), &recv_msg,
	             sizeof(recv_msg), &got, NULL, NULL) != 0 ||
	    !recv_msg)
		return CLASS_NOTHING;
	struct sockaddr_storage from;
	WSABUF buf;
	buf.buf = data;
	buf.len = (ULONG)sizeof(data);
	WSAMSG msg;
	memset(&msg, 0, sizeof(msg));
	msg.name = (LPSOCKADDR)&from;
	msg.namelen = (INT)sizeof(from);
	msg.lpBuffers = &buf;
	msg.dwBufferCount = 1;
	msg.Control.buf = control.space;
	msg.Control.len = (ULONG)sizeof(control.space);
	if (recv_msg(sock, &msg, &got, NULL, NULL) != 0)
		return CLASS_NOTHING;
	for (WSACMSGHDR *c = WSA_CMSG_FIRSTHDR(&msg); c; c = WSA_CMSG_NXTHDR(&msg, c)) {
		bool mine = v6 ? c->cmsg_level == IPPROTO_IPV6 && c->cmsg_type == IPV6_TCLASS
		               : c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_TOS;
		if (!mine)
			continue;
		int value = 0;
		size_t len = c->cmsg_len - WSA_CMSG_LEN(0);
		memcpy(&value, WSA_CMSG_DATA(c), len < sizeof(value) ? len : sizeof(value));
		return value & 0xFF;
	}
#else
	struct iovec iov = {data, sizeof(data)};
	struct msghdr msg;
	memset(&msg, 0, sizeof(msg));
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = control.space;
	msg.msg_controllen = sizeof(control.space);
	if (recvmsg(sock, &msg, 0) < 0)
		return CLASS_NOTHING;
	for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
		bool mine = v6 ? c->cmsg_level == IPPROTO_IPV6 && c->cmsg_type == IPV6_TCLASS
		               : c->cmsg_level == IPPROTO_IP &&
		                     (c->cmsg_type == IP_TOS || c->cmsg_type == IP_RECVTOS);
		if (!mine)
			continue;
		// One byte for IPv4 on Linux and macOS, an int for IPv6
		int value = 0;
		size_t len = c->cmsg_len - CMSG_LEN(0);
		if (len >= sizeof(int))
			memcpy(&value, CMSG_DATA(c), sizeof(int));
		else
			value = *(const unsigned char *)CMSG_DATA(c);
		return value & 0xFF;
	}
#endif
	return CLASS_UNSAID;
}

// A receiver on the loopback of one family that asks for the class of what
// it gets, and how an agent names it. INVALID_SOCKET when the family is not
// there.
static socket_t class_receiver(bool v6, addr_record_t *dst) {
	socket_t sock = socket(v6 ? AF_INET6 : AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (sock == INVALID_SOCKET)
		return INVALID_SOCKET;
	memset(dst, 0, sizeof(*dst));
	dst->socktype = SOCK_DGRAM;
	int on = 1;
	if (v6) {
		struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)&dst->addr;
		sin6->sin6_family = AF_INET6;
		sin6->sin6_addr.s6_addr[15] = 1;
		dst->len = sizeof(*sin6);
		setsockopt(sock, IPPROTO_IPV6, IPV6_RECVTCLASS, (const char *)&on, sizeof(on));
	} else {
		struct sockaddr_in *sin = (struct sockaddr_in *)&dst->addr;
		sin->sin_family = AF_INET;
		sin->sin_addr.s_addr = htonl(0x7F000001);
		dst->len = sizeof(*sin);
		setsockopt(sock, IPPROTO_IP, IP_RECVTOS, (const char *)&on, sizeof(on));
	}
	if (bind(sock, (struct sockaddr *)&dst->addr, dst->len) != 0 ||
	    getsockname(sock, (struct sockaddr *)&dst->addr, &dst->len) != 0) {
		closesocket(sock);
		return INVALID_SOCKET;
	}
	return sock;
}

static void test_class_per_datagram(void) {
	printf("ice-mux: a datagram of a shared socket carries its own class\n");
	// What turns the class off for a socket, and what does not
	CHECK(conn_poll_class_refused(E_INVAL));
	CHECK(conn_poll_class_refused(E_NOPROTOOPT));
	CHECK(conn_poll_class_refused(E_OPNOTSUPP));
	CHECK(!conn_poll_class_refused(SEWOULDBLOCK));
	CHECK(!conn_poll_class_refused(SEAGAIN));
	CHECK(!conn_poll_class_refused(SEMSGSIZE));
	CHECK(!conn_poll_class_refused(E_NOBUFS));
	CHECK(!conn_poll_class_refused(E_UNREACH));
	CHECK(!conn_poll_class_refused(0));

	// The shared socket, as the holder binds it: IPv6, IPv4 too
	socket_t shared = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
	int off = 0;
	setsockopt(shared, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off, sizeof(off));
	struct sockaddr_in6 any;
	memset(&any, 0, sizeof(any));
	any.sin6_family = AF_INET6;
	CHECK(shared != INVALID_SOCKET &&
	      bind(shared, (struct sockaddr *)&any, sizeof(any)) == 0);

	static char big[70000]; // more than a datagram holds
	for (int family = 4; family <= 6; family += 2) {
		const bool v6 = family == 6;
		addr_record_t dst;
		socket_t receiver = class_receiver(v6, &dst);
		if (receiver == INVALID_SOCKET) {
			printf("  (no IPv%d loopback here: not tried)\n", family);
			continue;
		}
		printf("  to an IPv%d peer\n", family);
		// Two agents, each with its own memory of the socket
		int mine = 0, theirs = 0;
		CHECK(conn_poll_send_shared(shared, 0, AF_INET6, &mine, "p", 1, &dst, 0) == 1);
		CHECK(read_class(receiver, v6) == 0);
		CHECK(conn_poll_send_shared(shared, 0, AF_INET6, &mine, "e", 1, &dst, 0xB8) == 1);
		const int first = read_class(receiver, v6);
		// Never another class than the one asked: at worst none
		CHECK(first == 0xB8 || first == 0);
		if (mine < 0 || first != 0xB8) {
			printf("  (this system %s a class for one datagram: the rest is not tried)\n",
			       mine < 0 ? "refuses" : "ignores");
			closesocket(receiver);
			continue;
		}
		// The other agent's class is its own, and each keeps its own after
		CHECK(conn_poll_send_shared(shared, 0, AF_INET6, &theirs, "v", 1, &dst, 0x88) == 1);
		CHECK(read_class(receiver, v6) == 0x88);
		CHECK(conn_poll_send_shared(shared, 0, AF_INET6, &mine, "e", 1, &dst, 0xB8) == 1);
		CHECK(read_class(receiver, v6) == 0xB8);
		// A datagram without a class has none, whatever went before it
		CHECK(conn_poll_send_shared(shared, 0, AF_INET6, &theirs, "p", 1, &dst, 0) == 1);
		CHECK(read_class(receiver, v6) == 0);
		CHECK(conn_poll_send_shared(shared, 0, AF_INET6, &mine, "b", 1, &dst, 0x28) == 1);
		CHECK(read_class(receiver, v6) == 0x28);
		// The class is one byte
		CHECK(conn_poll_send_shared(shared, 0, AF_INET6, &mine, "e", 1, &dst, 0x1B8) == 1);
		CHECK(read_class(receiver, v6) == 0xB8);
		CHECK(conn_poll_send_shared(shared, 0, AF_INET6, &mine, "p", 1, &dst, 0x100) == 1);
		CHECK(read_class(receiver, v6) == 0);
		// A datagram's own error is not the system's refusal: the class stays on
		const int ret = conn_poll_send_shared(shared, 0, AF_INET6, &mine, big, sizeof(big), &dst, 0xB8);
		const int err = sockerrno;
		CHECK(ret < 0);
		CHECK(!conn_poll_class_refused(err));
		CHECK(mine == 0 && theirs == 0);
		CHECK(conn_poll_send_shared(shared, 0, AF_INET6, &mine, "e", 1, &dst, 0xB8) == 1);
		CHECK(read_class(receiver, v6) == 0xB8);
		// Once the system has refused, no class is asked on that socket
		int refused = -1;
		CHECK(conn_poll_send_shared(shared, 0, AF_INET6, &refused, "e", 1, &dst, 0xB8) == 1);
		CHECK(read_class(receiver, v6) == 0);
		CHECK(refused == -1);
		closesocket(receiver);
	}
	// The family is the holder's to say, once. When it said none the socket is asked for each
	// datagram, and the datagram goes the same way.
	{
		addr_record_t dst;
		socket_t receiver = class_receiver(false, &dst);
		if (receiver != INVALID_SOCKET) {
			int unsaid = 0;
			CHECK(conn_poll_send_shared(shared, 0, 0, &unsaid, "e", 1, &dst, 0xB8) == 1);
			const int got = read_class(receiver, false);
			CHECK(got == 0xB8 || got == 0);
			CHECK(conn_poll_send_shared(shared, 0, 0, &unsaid, "p", 1, &dst, 0) == 1);
			CHECK(read_class(receiver, false) == 0);
			closesocket(receiver);
		}
	}
	// A shared socket of IPv4 alone: the class is IPv4's, and nothing is mapped
	{
		socket_t four = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		struct sockaddr_in any4;
		memset(&any4, 0, sizeof(any4));
		any4.sin_family = AF_INET;
		addr_record_t dst;
		socket_t receiver = class_receiver(false, &dst);
		if (four != INVALID_SOCKET && receiver != INVALID_SOCKET &&
		    bind(four, (struct sockaddr *)&any4, sizeof(any4)) == 0) {
			int state = 0;
			CHECK(conn_poll_send_shared(four, 0, AF_INET, &state, "e", 1, &dst, 0xB8) == 1);
			const int got = read_class(receiver, false);
			CHECK(got == 0xB8 || got == 0);
			CHECK(conn_poll_send_shared(four, 0, AF_INET, &state, "p", 1, &dst, 0) == 1);
			CHECK(read_class(receiver, false) == 0);
			// Not said: read from the socket, the same
			state = 0;
			CHECK(conn_poll_send_shared(four, 0, 0, &state, "v", 1, &dst, 0x88) == 1);
			const int again = read_class(receiver, false);
			CHECK(again == 0x88 || again == 0);
		}
		if (four != INVALID_SOCKET)
			closesocket(four);
		if (receiver != INVALID_SOCKET)
			closesocket(receiver);
	}
	// The socket's own class was never set: the next agent finds none
	int value = -1;
	socklen_t len = sizeof(value);
	if (getsockopt(shared, IPPROTO_IPV6, IPV6_TCLASS, (char *)&value, &len) == 0)
		CHECK(value == 0);
	value = -1;
	len = sizeof(value);
	if (getsockopt(shared, IPPROTO_IP, IP_TOS, (char *)&value, &len) == 0)
		CHECK(value == 0);
	closesocket(shared);
}

// ── TCP on the shared ports ─────────────────────────────────────────────────

// What stands for the server here: it listens in TCP on the first shared port, reads the first
// frame of each connection and not a byte more, and offers the connection to the agent.
typedef struct front {
	socket_t listener;
	juice_agent_t *agent;
	atomic(int) spoil;   // the frame is offered with one byte changed
	atomic(int) taken;   // offers the agent took: the socket is its own
	atomic(int) refused; // offers it did not take: the socket stayed ours
	atomic(int) held;    // nothing is accepted for now: what is dialled waits at the listener
	atomic(int) patient; // an offer the agent has no room for is made again, for a while
	atomic(int) forge;    // the frame's signature changed, its fingerprint made again
	atomic(int) forged;   // frames so changed
	atomic(int) misroute; // offered to `other` instead, whoever the frame is for
	juice_agent_t *other;
	char last[1024]; // the last frame offered to `agent` (set before `taken` or `refused` moves)
	int last_len;
	atomic(int) stop;
	thread_t thread;
} front_t;

// The test's own CRC-32 (IEEE, reflected), for STUN's FINGERPRINT: CRC-32 of the message up to
// the attribute, XOR 0x5354554E (RFC 8489 14.7). Nothing of it is in libjuice's build.
static uint32_t test_crc32(const unsigned char *data, size_t size) {
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < size; ++i) {
		crc ^= data[i];
		for (int bit = 0; bit < 8; ++bit)
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
	}
	return ~crc;
}

// The frame's MESSAGE-INTEGRITY changed (one byte of its HMAC), and its FINGERPRINT made again
// over the changed message: a check every byte of which a parser takes, the signature alone
// not fitting the password. False when the frame has not both attributes, in that order.
static bool forge_integrity(unsigned char *frame, int size) {
	if (size < 20)
		return false;
	int integrity = -1;
	for (int at = 20; at + 4 <= size;) {
		const int type = (frame[at] << 8) | frame[at + 1];
		const int length = (frame[at + 2] << 8) | frame[at + 3];
		if (at + 4 + length > size)
			return false;
		if (type == 0x0008 && length == 20)
			integrity = at + 4;
		if (type == 0x8028 && length == 4) {
			if (integrity < 0)
				return false;
			frame[integrity] ^= 0x55;
			const uint32_t fingerprint = test_crc32(frame, (size_t)at) ^ 0x5354554Eu;
			frame[at + 4] = (unsigned char)(fingerprint >> 24);
			frame[at + 5] = (unsigned char)(fingerprint >> 16);
			frame[at + 6] = (unsigned char)(fingerprint >> 8);
			frame[at + 7] = (unsigned char)fingerprint;
			return true;
		}
		at += 4 + ((length + 3) & ~3);
	}
	return false;
}

static bool read_all(socket_t sock, char *buffer, int size) {
	for (int have = 0; have < size;) {
		fd_set set;
		FD_ZERO(&set);
		FD_SET(sock, &set);
		struct timeval tv = {2, 0};
		if (select((int)sock + 1, &set, NULL, NULL, &tv) <= 0)
			return false;
		int len = recv(sock, buffer + have, size - have, 0);
		if (len <= 0)
			return false;
		have += len;
	}
	return true;
}

static thread_return_t THREAD_CALL front_run(void *arg) {
	front_t *f = arg;
	while (!atomic_load(&f->stop)) {
		fd_set set;
		FD_ZERO(&set);
		FD_SET(f->listener, &set);
		struct timeval tv = {0, 20000};
		if (select((int)f->listener + 1, &set, NULL, NULL, &tv) <= 0)
			continue;
		if (atomic_load(&f->held)) {
			sleep_ms(5);
			continue;
		}
		socket_t sock = accept(f->listener, NULL, NULL);
		if (sock == INVALID_SOCKET)
			continue;

		char frame[1024];
		uint16_t header = 0;
		if (!read_all(sock, (char *)&header, 2) || ntohs(header) < 20 ||
		    ntohs(header) > sizeof(frame) || !read_all(sock, frame, ntohs(header))) {
			closesocket(sock);
			continue;
		}
		if (atomic_load(&f->spoil))
			frame[10] ^= 0x55; // in the transaction: the check's own signature no longer fits
		if (atomic_load(&f->forge) && forge_integrity((unsigned char *)frame, ntohs(header)))
			atomic_store(&f->forged, atomic_load(&f->forged) + 1);
		juice_agent_t *to = atomic_load(&f->misroute) ? f->other : f->agent;
		if (to == f->agent) {
			memcpy(f->last, frame, ntohs(header));
			f->last_len = ntohs(header);
		}
		int result = JUICE_ERR_FAILED;
		for (int attempt = 0; attempt < (atomic_load(&f->patient) ? 400 : 1); ++attempt) {
			result = juice_tcp_passive_offer(to, (uintptr_t)sock, frame, ntohs(header));
			if (result != JUICE_ERR_FAILED || atomic_load(&f->stop))
				break;
			sleep_ms(5);
		}
		if (result == JUICE_ERR_SUCCESS) {
			atomic_store(&f->taken, atomic_load(&f->taken) + 1);
		} else {
			atomic_store(&f->refused, atomic_load(&f->refused) + 1);
			closesocket(sock);
		}
	}
	return (thread_return_t)0;
}

static socket_t tcp_loopback_listener(uint16_t port) {
	socket_t sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(0x7F000001);
	sin.sin_port = htons(port);
	if (bind(sock, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(sock, 8) != 0) {
		closesocket(sock);
		return INVALID_SOCKET;
	}
	return sock;
}

static socket_t tcp_loopback_dial(socket_t listener) {
	struct sockaddr_in sin;
	socklen_t len = sizeof(sin);
	socket_t sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (getsockname(listener, (struct sockaddr *)&sin, &len) != 0 ||
	    connect(sock, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		closesocket(sock);
		return INVALID_SOCKET;
	}
	return sock;
}

static int port_of(socket_t sock) {
	struct sockaddr_in sin;
	socklen_t len = sizeof(sin);
	if (getsockname(sock, (struct sockaddr *)&sin, &len) != 0)
		return 0;
	return ntohs(sin.sin_port);
}

// The holder with nothing getting in by UDP, and the front on its port `via` (a second host,
// `ufrag_b`, if not NULL). A port the system gave in UDP may be refused in TCP (Windows keeps
// whole blocks for one protocol): another is drawn then.
// The holder's ports are numbers the system picked for UDP; the listener needs the same number in
// TCP. A system may keep whole blocks of numbers from TCP alone (Windows with Hyper-V or WSL
// reserves blocks of a hundred, `netsh int ipv4 show excludedportrange protocol=tcp`), and hands
// out UDP numbers nearly in sequence: the ports are picked again until one is free in TCP too.
// Which step failed, if one did, is said.
#define TCP_ONLY_ATTEMPTS 300
static bool tcp_only_start_at(holder_t *h, front_t *f, int via_listened, const char *ufrag_b) {
	memset(f, 0, sizeof(*f));
	int holder_failures = 0;
	for (int attempt = 0; attempt < TCP_ONLY_ATTEMPTS; ++attempt) {
		if (!holder_start(h, "hostAAAA", ufrag_b)) {
			++holder_failures;
			holder_stop_started(h);
			continue;
		}
		for (int via = 0; via < PORTS; ++via)
			atomic_store(&h->blocked[via], 1);
		f->listener = tcp_loopback_listener(h->port[via_listened]);
		if (f->listener != INVALID_SOCKET) {
			if (attempt > 0)
				printf("  (setup: a TCP listener on a UDP port's number after %d attempt(s), "
				       "%d of them with the holder's sockets refused)\n",
				       attempt + 1, holder_failures);
			return true;
		}
		holder_stop(h);
	}
	printf("  SETUP: no TCP listener on a UDP port's number in %d attempts (%d with the holder's "
	       "sockets refused, %d with the TCP bind refused)\n",
	       TCP_ONLY_ATTEMPTS, holder_failures, TCP_ONLY_ATTEMPTS - holder_failures);
	return false;
}

static bool tcp_only_start(holder_t *h, front_t *f) { return tcp_only_start_at(h, f, 0, NULL); }

static void tcp_only_stop(holder_t *h, front_t *f) {
	atomic_store(&f->stop, 1);
	thread_join(f->thread, NULL);
	closesocket(f->listener);
	holder_stop(h);
}

// The host `index` on the holder's ports, told TCP is accepted for it; the peer hears of its
// passive TCP candidates alone and dials them, under `told_port` instead of their own if above
// 0 (the server's copy on the router's 443, which leads to another of the shared ports). The
// front is started for it, unless `start_front` is false (the caller starts it).
static void connect_tcp_pair_at(holder_t *h, front_t *f, end_t *host, end_t *peer, bool told,
                                int index, int told_port, bool start_front) {
	memset(host, 0, sizeof(*host));
	memset(peer, 0, sizeof(*peer));
	make_agent(host, NULL);
	make_agent(peer, "127.0.0.1");
	host->peer = peer;
	host->passive_only = true;
	host->told_port = told_port;
	juice_set_ice_tcp_mode(host->agent, JUICE_ICE_TCP_MODE_ACTIVE_PASSIVE);
	juice_set_ice_tcp_mode(peer->agent, JUICE_ICE_TCP_MODE_ACTIVE);

	juice_set_local_ice_attributes(host->agent, h->ufrag[index], PASSWORD);
	juice_shared_sockets_t shared = shared_of(h, index);
	shared.tcp = told;
	CHECK(juice_set_shared_sockets(host->agent, &shared) == JUICE_ERR_SUCCESS);
	if (start_front) {
		f->agent = host->agent;
		CHECK(thread_init(&f->thread, front_run, f) == 0);
	}

	char sdp[JUICE_MAX_SDP_STRING_LEN];
	juice_get_local_description(host->agent, sdp, sizeof(sdp));
	juice_set_remote_description(peer->agent, sdp);
	juice_get_local_description(peer->agent, sdp, sizeof(sdp));
	juice_set_remote_description(host->agent, sdp);

	CHECK(juice_gather_candidates(host->agent) == 0);
	juice_gather_candidates(peer->agent);
}

static void connect_tcp_pair(holder_t *h, front_t *f, end_t *host, end_t *peer, bool told) {
	connect_tcp_pair_at(h, f, host, peer, told, 0, 0, true);
}

static bool reached(atomic(int) *counter, int count, int ms) {
	for (int t = 0; t < ms; t += 20) {
		if (atomic_load(counter) >= count)
			return true;
		sleep_ms(20);
	}
	return atomic_load(counter) >= count;
}

static void test_tcp_offered(void) {
	printf("TCP on a shared port: accepted by who holds the port, admitted by the agent's gate\n");
	holder_t h;
	front_t front;
	CHECK(tcp_only_start(&h, &front));
	end_t host, peer;
	connect_tcp_pair(&h, &front, &host, &peer, true);
	CHECK(wait_state(host.agent, JUICE_STATE_COMPLETED, 10000));
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	CHECK(atomic_load(&front.taken) >= 1);
	CHECK(atomic_load(&front.refused) == 0);

	// The session runs on the connection that was offered, on the shared port's number
	char local[JUICE_MAX_CANDIDATE_SDP_STRING_LEN], remote[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
	CHECK(juice_get_selected_candidates(host.agent, local, sizeof(local), remote,
	                                    sizeof(remote)) == 0);
	CHECK(strstr(local, "tcptype passive") != NULL);
	CHECK(strstr(remote, "TCP") != NULL || strstr(remote, "tcp") != NULL);
	CHECK(selected_local_port(host.agent) == h.port[0]);
	exchange(&host, &peer, "to the host, over tcp", "to the peer, over tcp");

	// The checks are over: what is offered now is not taken, and stays the caller's to close
	const int before = atomic_load(&front.refused);
	socket_t late = tcp_loopback_dial(front.listener);
	CHECK(late != INVALID_SOCKET);
	char junk[2 + 20];
	memset(junk, 0, sizeof(junk));
	junk[1] = 20;
	CHECK(send(late, junk, sizeof(junk), 0) == (int)sizeof(junk));
	CHECK(reached(&front.refused, before + 1, 3000));
	closesocket(late);
	// ...and the session is none the worse for it
	CHECK(juice_send(peer.agent, "still there", 11) == 0);
	CHECK(got(&host, 2, "still there", 2000));

	destroy_agent(&host);
	destroy_agent(&peer);
	tcp_only_stop(&h, &front);
}

static void test_tcp_offer_gate(void) {
	printf("TCP on a shared port: a frame that is not the peer's own check opens nothing\n");
	holder_t h;
	front_t front;
	CHECK(tcp_only_start(&h, &front));
	atomic_store(&front.spoil, 1);
	end_t host, peer;
	connect_tcp_pair(&h, &front, &host, &peer, true);
	// Offered, taken into the list, and closed at the gate: the agent goes on checking
	CHECK(reached(&front.taken, 1, 5000));
	sleep_ms(1500);
	CHECK(juice_get_state(host.agent) == JUICE_STATE_CONNECTING);
	CHECK(juice_get_state(peer.agent) != JUICE_STATE_COMPLETED);
	destroy_agent(&host);
	destroy_agent(&peer);
	tcp_only_stop(&h, &front);
}

static void test_tcp_offer_refusals(void) {
	printf("TCP on a shared port: what is no connection, or comes with no window, is refused\n");
	holder_t h;
	front_t front;
	CHECK(tcp_only_start(&h, &front));
	// Not told that TCP is accepted for it: the agent offers no passive candidate, and takes
	// nothing. The front is not started dialled: the peer has nothing to dial.
	end_t host, peer;
	connect_tcp_pair(&h, &front, &host, &peer, false);

	socket_t dialled = tcp_loopback_dial(front.listener);
	CHECK(dialled != INVALID_SOCKET);
	char frame[64];
	memset(frame, 0, sizeof(frame));
	// No window for it
	CHECK(juice_tcp_passive_offer(host.agent, (uintptr_t)dialled, frame, 20) == JUICE_ERR_FAILED);
	// A frame no first frame can be
	CHECK(juice_tcp_passive_offer(host.agent, (uintptr_t)dialled, frame, 19) == JUICE_ERR_INVALID);
	CHECK(juice_tcp_passive_offer(host.agent, (uintptr_t)dialled, frame, 1025) ==
	      JUICE_ERR_INVALID);
	CHECK(juice_tcp_passive_offer(host.agent, (uintptr_t)dialled, NULL, 20) == JUICE_ERR_INVALID);
	CHECK(juice_tcp_passive_offer(NULL, (uintptr_t)dialled, frame, 20) == JUICE_ERR_INVALID);
	// A listener, a datagram socket, no socket at all
	CHECK(juice_tcp_passive_offer(host.agent, (uintptr_t)front.listener, frame, 20) ==
	      JUICE_ERR_INVALID);
	CHECK(juice_tcp_passive_offer(host.agent, (uintptr_t)h.port_sock[0], frame, 20) ==
	      JUICE_ERR_INVALID);
	CHECK(juice_tcp_passive_offer(host.agent, (uintptr_t)INVALID_SOCKET, frame, 20) ==
	      JUICE_ERR_INVALID);
	// Refused, each of them, the socket is still the caller's and still works
	CHECK(send(dialled, frame, 4, 0) == 4);
	closesocket(dialled);

	CHECK(atomic_load(&front.taken) == 0);
	destroy_agent(&host);
	destroy_agent(&peer);
	tcp_only_stop(&h, &front);
}

// A thread that offers the agent connections nobody dialled for it, one after the other, as a
// server gone wrong would: from another thread than the agent's own, which is the one that
// places, admits and closes.
typedef struct crowd {
	juice_agent_t *agent;
	bool apart; // it dials from another address of this machine than the agent's peer does
	atomic(int) taken;
	atomic(int) refused;
	atomic(int) stop;
	thread_t thread;
} crowd_t;

// A connection to the loopback's `port` from 127.0.0.2: another source than a peer on 127.0.0.1,
// as the places of the waiting list are counted. INVALID_SOCKET where this machine has no such
// address, or nobody listens.
static socket_t tcp_dial_from_apart(int port) {
	struct sockaddr_in from, to;
	memset(&from, 0, sizeof(from));
	from.sin_family = AF_INET;
	from.sin_addr.s_addr = htonl(0x7F000002);
	memset(&to, 0, sizeof(to));
	to.sin_family = AF_INET;
	to.sin_addr.s_addr = htonl(0x7F000001);
	to.sin_port = htons((uint16_t)port);
	socket_t sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock == INVALID_SOCKET)
		return INVALID_SOCKET;
	if (bind(sock, (struct sockaddr *)&from, sizeof(from)) != 0 ||
	    connect(sock, (struct sockaddr *)&to, sizeof(to)) != 0) {
		closesocket(sock);
		return INVALID_SOCKET;
	}
	return sock;
}

static thread_return_t THREAD_CALL crowd_run(void *arg) {
	crowd_t *c = arg;
	socket_t listener = tcp_loopback_listener(0);
	char frame[64];
	memset(frame, 0x5A, sizeof(frame));
	while (listener != INVALID_SOCKET && !atomic_load(&c->stop)) {
		socket_t dialled =
		    c->apart ? tcp_dial_from_apart(port_of(listener)) : tcp_loopback_dial(listener);
		socket_t accepted =
		    dialled != INVALID_SOCKET ? accept(listener, NULL, NULL) : INVALID_SOCKET;
		if (accepted != INVALID_SOCKET) {
			if (juice_tcp_passive_offer(c->agent, (uintptr_t)accepted, frame, sizeof(frame)) ==
			    JUICE_ERR_SUCCESS) {
				atomic_store(&c->taken, atomic_load(&c->taken) + 1);
			} else {
				atomic_store(&c->refused, atomic_load(&c->refused) + 1);
				closesocket(accepted);
			}
		}
		if (dialled != INVALID_SOCKET)
			closesocket(dialled);
		sleep_ms(1);
	}
	if (listener != INVALID_SOCKET)
		closesocket(listener);
	return (thread_return_t)0;
}

#ifndef _WIN32
// How many descriptors this process holds: what all this must leave as it found it
static int open_descriptors(void) {
	int count = 0;
	for (int fd = 0; fd < 1024; ++fd)
		if (fcntl(fd, F_GETFD) != -1)
			++count;
	return count;
}
#endif

static void test_tcp_offers_from_another_thread(void) {
	printf("TCP on a shared port: offered from two threads at once, and the peer still gets in\n");
#ifndef _WIN32
	const int before = open_descriptors();
#endif
	holder_t h;
	front_t front;
	CHECK(tcp_only_start(&h, &front));
	atomic_store(&front.patient, 1);
	atomic_store(&front.held, 1); // the peer's own connection waits until the crowd is at it
	end_t host, peer;
	connect_tcp_pair(&h, &front, &host, &peer, true);

	crowd_t crowd;
	memset(&crowd, 0, sizeof(crowd));
	crowd.agent = host.agent;
	CHECK(thread_init(&crowd.thread, crowd_run, &crowd) == 0);
	CHECK(reached(&crowd.taken, 20, 5000));
	atomic_store(&front.held, 0);

	CHECK(wait_state(host.agent, JUICE_STATE_COMPLETED, 15000));
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	CHECK(atomic_load(&front.taken) >= 1);
	exchange(&host, &peer, "through the crowd, in", "through the crowd, out");

	// The crowd goes on after the checks: each of its offers is refused now, and stays its own
	const int refused = atomic_load(&crowd.refused);
	CHECK(reached(&crowd.refused, refused + 20, 5000));
	atomic_store(&crowd.stop, 1);
	thread_join(crowd.thread, NULL);
	CHECK(juice_send(peer.agent, "still there", 11) == 0);
	CHECK(got(&host, 2, "still there", 2000));

	destroy_agent(&host);
	destroy_agent(&peer);
	tcp_only_stop(&h, &front);
#ifndef _WIN32
	// Taken and closed at the gate, or refused and closed by who offered: none is left
	CHECK(open_descriptors() == before);
#endif
}

// ── TCP for an agent that listens itself ────────────────────────────────────

// A host that listens itself, as the entry link's agent does: its own UDP port, and its own TCP
// listener on that port's number. Nothing of it is on a shared socket. The peer hears of its
// passive TCP candidate alone and dials it. With `through` set, the peer is told that candidate
// under the port the front listens on, as when a router leads another port to this process: the
// connection is then accepted by the front and offered. With `peer_waits`, the peer does not
// start: the caller gathers its candidates when it is to dial.
static void connect_listening_pair(front_t *through, end_t *host, end_t *peer, bool peer_waits) {
	memset(host, 0, sizeof(*host));
	memset(peer, 0, sizeof(*peer));
	// Its listener takes the number of its UDP socket: one free in TCP too (free_port)
	make_agent_at(host, "127.0.0.1", free_port(NULL));
	make_agent(peer, "127.0.0.1");
	host->peer = peer;
	host->passive_only = true;
	// Its own port is noted either way: told under its own number when nothing stands in front
	host->told_port = through ? port_of(through->listener) : -1;
	juice_set_ice_tcp_mode(host->agent, JUICE_ICE_TCP_MODE_ACTIVE_PASSIVE);
	juice_set_ice_tcp_mode(peer->agent, JUICE_ICE_TCP_MODE_ACTIVE);
	if (through) {
		through->agent = host->agent;
		CHECK(thread_init(&through->thread, front_run, through) == 0);
	}

	char sdp[JUICE_MAX_SDP_STRING_LEN];
	juice_get_local_description(host->agent, sdp, sizeof(sdp));
	juice_set_remote_description(peer->agent, sdp);
	juice_get_local_description(peer->agent, sdp, sizeof(sdp));
	juice_set_remote_description(host->agent, sdp);

	CHECK(juice_gather_candidates(host->agent) == 0);
	if (!peer_waits)
		juice_gather_candidates(peer->agent);
}

// The port of the passive candidate the host gave, waited for; when none came, how many times
// libjuice said a passive listener could not bind its TCP port is printed
static int own_passive_port(end_t *host) {
	for (int t = 0; t < 5000 && atomic_load(&host->tcp_port) == 0; t += 10)
		sleep_ms(10);
	const int own = atomic_load(&host->tcp_port);
	if (own == 0)
		printf("  (no passive candidate from the host: %d \"cannot bind\" line(s) from "
		       "libjuice so far)\n",
		       juice_tests_passive_bind_refused());
	return own;
}

static void test_tcp_offered_to_a_listener(void) {
	printf("TCP for an agent that listens itself: a connection accepted elsewhere for it is "
	       "offered, and admitted by its gate\n");
	front_t front;
	memset(&front, 0, sizeof(front));
	front.listener = tcp_loopback_listener(0);
	CHECK(front.listener != INVALID_SOCKET);
	end_t host, peer;
	connect_listening_pair(&front, &host, &peer, false);
	CHECK(wait_state(host.agent, JUICE_STATE_COMPLETED, 10000));
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	CHECK(atomic_load(&front.taken) >= 1);
	CHECK(atomic_load(&front.refused) == 0);

	// The session runs on the connection that was offered: on the front's port, not on the
	// agent's own, where nobody dialled
	const int own = own_passive_port(&host);
	CHECK(own != 0 && own != port_of(front.listener));
	char local[JUICE_MAX_CANDIDATE_SDP_STRING_LEN], remote[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
	CHECK(juice_get_selected_candidates(host.agent, local, sizeof(local), remote,
	                                    sizeof(remote)) == 0);
	CHECK(strstr(local, "tcptype passive") != NULL);
	CHECK(selected_local_port(host.agent) == port_of(front.listener));
	exchange(&host, &peer, "to the host, by the other port", "to the peer, by the other port");

	// The checks are over, and its own listener closed with them: what is offered now is not
	// taken, and stays the caller's to close
	const int before = atomic_load(&front.refused);
	socket_t late = tcp_loopback_dial(front.listener);
	CHECK(late != INVALID_SOCKET);
	char junk[2 + 20];
	memset(junk, 0, sizeof(junk));
	junk[1] = 20;
	CHECK(send(late, junk, sizeof(junk), 0) == (int)sizeof(junk));
	CHECK(reached(&front.refused, before + 1, 3000));
	closesocket(late);
	CHECK(juice_send(peer.agent, "still there", 11) == 0);
	CHECK(got(&host, 2, "still there", 2000));

	destroy_agent(&host);
	destroy_agent(&peer);
	atomic_store(&front.stop, 1);
	thread_join(front.thread, NULL);
	closesocket(front.listener);
}

// How long `agent` took from connected to completed, in milliseconds, as seen from here (from
// the first look that found it connected or past it); -1 when it did not complete within `ms`.
static int ms_connected_to_completed(juice_agent_t *agent, int ms) {
	const timestamp_t start = current_timestamp();
	timestamp_t connected = 0;
	while (current_timestamp() - start < ms) {
		const juice_state_t state = juice_get_state(agent);
		if (!connected && (state == JUICE_STATE_CONNECTED || state == JUICE_STATE_COMPLETED))
			connected = current_timestamp();
		if (state == JUICE_STATE_COMPLETED)
			return (int)(current_timestamp() - connected);
		if (state == JUICE_STATE_FAILED)
			return -1;
		sleep_ms(2);
	}
	return -1;
}

// The UDP candidates `from` has gathered, told to `to`: how many
static int tell_udp_candidates(end_t *from, end_t *to) {
	char sdp[JUICE_MAX_SDP_STRING_LEN];
	if (juice_get_local_description(from->agent, sdp, sizeof(sdp)) != 0)
		return 0;
	int told = 0;
	for (char *line = strstr(sdp, "a=candidate:"); line; line = strstr(line + 1, "a=candidate:")) {
		char candidate[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
		const size_t length = strcspn(line, "\r\n");
		if (length >= sizeof(candidate))
			continue;
		memcpy(candidate, line, length);
		candidate[length] = '\0';
		if (strstr(candidate, " UDP ") && juice_add_remote_candidate(to->agent, candidate) == 0)
			++told;
	}
	return told;
}

static void test_tcp_grace(void) {
	printf("TCP on the shared ports and nothing over UDP: the TCP pair is nominated after the "
	       "grace, not at once\n");
	holder_t h;
	front_t front;
	CHECK(tcp_only_start(&h, &front));
	end_t host, peer;
	connect_tcp_pair(&h, &front, &host, &peer, true);
	// No UDP pair at all: unpatched, the host would nominate the TCP pair as soon as it is valid
	const int waited = ms_connected_to_completed(host.agent, 15000);
	printf("  (connected to completed: %d ms)\n", waited);
	CHECK(waited >= NOMINATION_TIMEOUT - 500);
	CHECK(waited >= 0 && waited < NOMINATION_TIMEOUT + 3000);
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	char local[JUICE_MAX_CANDIDATE_SDP_STRING_LEN], remote[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
	CHECK(juice_get_selected_candidates(host.agent, local, sizeof(local), remote,
	                                    sizeof(remote)) == 0);
	CHECK(strstr(local, "tcptype passive") != NULL);
	exchange(&host, &peer, "to the host, after the grace", "to the peer, after the grace");

	destroy_agent(&host);
	destroy_agent(&peer);
	tcp_only_stop(&h, &front);
}

static void test_tcp_no_grace_off_the_shared_ports(void) {
	printf("TCP for an agent that listens itself, off the shared ports: its pair is nominated as "
	       "before, with no grace\n");
	end_t host, peer;
	connect_listening_pair(NULL, &host, &peer, false);
	const int waited = ms_connected_to_completed(host.agent, 10000);
	printf("  (connected to completed: %d ms)\n", waited);
	CHECK(waited >= 0 && waited < NOMINATION_TIMEOUT / 2);
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	char local[JUICE_MAX_CANDIDATE_SDP_STRING_LEN], remote[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
	CHECK(juice_get_selected_candidates(host.agent, local, sizeof(local), remote,
	                                    sizeof(remote)) == 0);
	CHECK(strstr(local, "tcptype passive") != NULL);

	destroy_agent(&host);
	destroy_agent(&peer);
}

static void test_tcp_grace_udp_goes_ahead(void) {
	printf("TCP on the shared ports connects first, then UDP answers within the grace: the UDP "
	       "pair is the one nominated\n");
	holder_t h;
	front_t front;
	CHECK(tcp_only_start(&h, &front));
	end_t host, peer;
	connect_tcp_pair(&h, &front, &host, &peer, true);
	CHECK(wait_state(host.agent, JUICE_STATE_CONNECTED, 10000));
	CHECK(juice_get_state(host.agent) == JUICE_STATE_CONNECTED); // the grace runs
	// UDP gets through from now on, and the host hears of the peer's UDP candidates
	for (int via = 0; via < PORTS; ++via)
		atomic_store(&h.blocked[via], 0);
	CHECK(tell_udp_candidates(&peer, &host) > 0);
	CHECK(wait_state(host.agent, JUICE_STATE_COMPLETED, 10000));
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	char local[JUICE_MAX_CANDIDATE_SDP_STRING_LEN], remote[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
	CHECK(juice_get_selected_candidates(host.agent, local, sizeof(local), remote,
	                                    sizeof(remote)) == 0);
	CHECK(strstr(local, "tcptype") == NULL);
	CHECK(selected_local_port(host.agent) == h.port[0]);
	exchange(&host, &peer, "to the host, over udp", "to the peer, over udp");

	destroy_agent(&host);
	destroy_agent(&peer);
	tcp_only_stop(&h, &front);
}

// Strangers at the agent's own listener: each dials it, sends a frame that is no check of its
// peer's, and leaves.
typedef struct knockers {
	atomic(int) port; // 0: not known yet
	atomic(int) dialled;
	atomic(int) stop;
	thread_t thread;
} knockers_t;

static thread_return_t THREAD_CALL knockers_run(void *arg) {
	knockers_t *k = arg;
	char frame[2 + 64];
	memset(frame, 0x5A, sizeof(frame));
	frame[0] = 0;
	frame[1] = 64;
	while (!atomic_load(&k->stop)) {
		const int port = atomic_load(&k->port);
		if (port == 0) {
			sleep_ms(1);
			continue;
		}
		// Refused once the checks are over and the listener closed: the same to them
		socket_t sock = tcp_dial_from_apart(port);
		if (sock != INVALID_SOCKET) {
			(void)send(sock, frame, sizeof(frame), 0);
			atomic_store(&k->dialled, atomic_load(&k->dialled) + 1);
			closesocket(sock);
		}
		sleep_ms(1);
	}
	return (thread_return_t)0;
}

// The agent's own listener and what is offered to it, both at once and both full of strangers,
// each on a thread of its own, while its peer comes in: by its own listener, or (`offered`) by
// the front. Both end in the same waiting list, which the agent's thread alone touches. The
// strangers come from another address than the peer: one source's connections give way to each
// other, by design, and a peer among strangers of its own address is another matter.
static void test_tcp_listener_and_offers_at_once(bool offered) {
	printf("TCP for an agent that listens itself: dialled and offered to at once by strangers, "
	       "its peer gets in by %s\n",
	       offered ? "the other port" : "its own listener");
	front_t front;
	memset(&front, 0, sizeof(front));
	front.listener = tcp_loopback_listener(0);
	CHECK(front.listener != INVALID_SOCKET);
	socket_t apart = tcp_dial_from_apart(port_of(front.listener));
	if (apart == INVALID_SOCKET) {
		printf("  (skipped: this machine has no second loopback address to dial from)\n");
		closesocket(front.listener);
		return;
	}
	closesocket(apart);
	closesocket(front.listener); // with what was just dialled waiting in it
#ifndef _WIN32
	const int before = open_descriptors();
#endif
	front.listener = tcp_loopback_listener(0);
	CHECK(front.listener != INVALID_SOCKET);
	atomic_store(&front.patient, 1);
	atomic_store(&front.held, 1); // nothing is accepted there until the strangers are at it
	end_t host, peer;
	// By its own listener, the peer starts only once the strangers are at it; by the front, it
	// dials at once and waits there
	connect_listening_pair(offered ? &front : NULL, &host, &peer, !offered);

	crowd_t crowd;
	memset(&crowd, 0, sizeof(crowd));
	crowd.agent = host.agent;
	crowd.apart = true;
	CHECK(thread_init(&crowd.thread, crowd_run, &crowd) == 0);
	knockers_t knock;
	memset(&knock, 0, sizeof(knock));
	CHECK(thread_init(&knock.thread, knockers_run, &knock) == 0);
	// Its own port, as its candidate gave it
	const int own = own_passive_port(&host);
	CHECK(own != 0);
	atomic_store(&knock.port, own);
	CHECK(reached(&crowd.taken, 20, 5000));
	CHECK(reached(&knock.dialled, 20, 5000));
	if (offered)
		atomic_store(&front.held, 0);
	else
		juice_gather_candidates(peer.agent);
	CHECK(wait_state(host.agent, JUICE_STATE_COMPLETED, 15000));
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	if (offered)
		CHECK(atomic_load(&front.taken) >= 1);
	CHECK(selected_local_port(host.agent) == (offered ? port_of(front.listener) : own));
	exchange(&host, &peer, "through the strangers, in", "through the strangers, out");

	// They go on after the checks: each offer is refused now and stays its own, each dial
	// finds no listener
	const int refused = atomic_load(&crowd.refused);
	CHECK(reached(&crowd.refused, refused + 20, 5000));
	atomic_store(&crowd.stop, 1);
	atomic_store(&knock.stop, 1);
	thread_join(crowd.thread, NULL);
	thread_join(knock.thread, NULL);
	CHECK(juice_send(peer.agent, "still there", 11) == 0);
	CHECK(got(&host, 2, "still there", 2000));

	destroy_agent(&host);
	destroy_agent(&peer);
	if (offered) {
		atomic_store(&front.stop, 1);
		thread_join(front.thread, NULL);
	}
	closesocket(front.listener);
#ifndef _WIN32
	// Taken and closed at the gate, refused and closed by who offered, or closed by who
	// dialled: none is left
	CHECK(open_descriptors() == before);
#endif
}

// The router's TCP 443 leads to the block's port, the second shared one, while the agent offers
// its passive TCP candidate on its first shared port alone (a conferencing port, when the host
// holds one): the peer dials the copy, on the second port, where the server's listener takes
// the connection and offers it to the agent.
static void test_tcp_offered_on_another_port(void) {
	printf("TCP on a shared port: dialled on another shared port than the candidate's, as by 443\n");
	holder_t h;
	front_t front;
	CHECK(tcp_only_start_at(&h, &front, 1, NULL));
	end_t host, peer;
	connect_tcp_pair_at(&h, &front, &host, &peer, true, 0, h.port[1], true);
	CHECK(wait_state(host.agent, JUICE_STATE_COMPLETED, 10000));
	CHECK(wait_state(peer.agent, JUICE_STATE_COMPLETED, 5000));
	// The candidate the agent gave was on its first port; the connection came in on the second
	CHECK(atomic_load(&host.tcp_port) == h.port[0]);
	CHECK(atomic_load(&front.taken) >= 1);
	CHECK(atomic_load(&front.refused) == 0);
	char local[JUICE_MAX_CANDIDATE_SDP_STRING_LEN], remote[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
	CHECK(juice_get_selected_candidates(host.agent, local, sizeof(local), remote,
	                                    sizeof(remote)) == 0);
	CHECK(strstr(local, "tcptype passive") != NULL);
	CHECK(selected_local_port(host.agent) == h.port[1]);
	exchange(&host, &peer, "to the host, by the other port", "to the peer, by the other port");
	destroy_agent(&host);
	destroy_agent(&peer);
	tcp_only_stop(&h, &front);
}

// The same way in, a check changed on its way (one byte of its transaction): its FINGERPRINT no
// longer fits, it is closed at the agent's gate, and nothing of it reaches the agent's user.
static void test_tcp_offer_gate_on_another_port(void) {
	printf("TCP on another shared port: a check changed on its way, its fingerprint no longer "
	       "fitting, opens nothing\n");
	holder_t h;
	front_t front;
	CHECK(tcp_only_start_at(&h, &front, 1, NULL));
	atomic_store(&front.spoil, 1);
	end_t host, peer;
	connect_tcp_pair_at(&h, &front, &host, &peer, true, 0, h.port[1], true);
	CHECK(reached(&front.taken, 1, 5000));
	sleep_ms(1500);
	CHECK(juice_get_state(host.agent) != JUICE_STATE_COMPLETED);
	CHECK(juice_get_state(host.agent) != JUICE_STATE_CONNECTED);
	CHECK(juice_get_state(peer.agent) != JUICE_STATE_COMPLETED);
	CHECK(juice_send(peer.agent, "let in?", 7) != 0 || !got(&host, 1, NULL, 500));
	CHECK(got(&host, 0, NULL, 0));
	destroy_agent(&host);
	destroy_agent(&peer);
	tcp_only_stop(&h, &front);
}

// The same way in, a check that every parser takes: the peer's own fragment, a FINGERPRINT that
// fits, a MESSAGE-INTEGRITY that does not fit the agent's password. Closed at the agent's gate
// by the signature ("STUN integrity check failed"), and nothing of it reaches the agent's user.
static void test_tcp_offer_integrity_on_another_port(void) {
	printf("TCP on another shared port: a check whose signature does not fit the password, its "
	       "fingerprint made again, opens nothing\n");
	holder_t h;
	front_t front;
	CHECK(tcp_only_start_at(&h, &front, 1, NULL));
	atomic_store(&front.forge, 1);
	end_t host, peer;
	connect_tcp_pair_at(&h, &front, &host, &peer, true, 0, h.port[1], true);
	CHECK(reached(&front.taken, 1, 5000));
	CHECK(atomic_load(&front.forged) >= 1);
	sleep_ms(1500);
	CHECK(juice_get_state(host.agent) != JUICE_STATE_COMPLETED);
	CHECK(juice_get_state(host.agent) != JUICE_STATE_CONNECTED);
	CHECK(juice_get_state(peer.agent) != JUICE_STATE_COMPLETED);
	CHECK(got(&host, 0, NULL, 0));
	destroy_agent(&host);
	destroy_agent(&peer);
	tcp_only_stop(&h, &front);
}

// Two hosts on the same shared ports. B's session runs by the second port. Then B's own first
// check, sent again on a new connection to that port, is offered to A, whose checks still run:
// A's gate never lets it in (the fragment and the signature are B's), and B goes on.
static void test_tcp_other_agents_check(void) {
	printf("TCP on another shared port: another agent's check is never let in\n");
	holder_t h;
	front_t front;
	CHECK(tcp_only_start_at(&h, &front, 1, "hostBBBB"));
	end_t a, pa, b, pb;
	// A: its peer dials A's candidate as it is, on the first port, where nothing listens in TCP
	connect_tcp_pair_at(&h, &front, &a, &pa, true, 0, -1, false);
	// B: its peer dials the second port, the front's
	connect_tcp_pair_at(&h, &front, &b, &pb, true, 1, h.port[1], false);
	front.agent = b.agent;
	front.other = a.agent;
	CHECK(thread_init(&front.thread, front_run, &front) == 0);
	CHECK(wait_state(b.agent, JUICE_STATE_COMPLETED, 10000));
	CHECK(wait_state(pb.agent, JUICE_STATE_COMPLETED, 5000));
	CHECK(reached(&front.taken, 1, 1000));
	exchange(&b, &pb, "to B", "to B's peer");

	// B's first check again, on a new connection, offered to A
	char frame[sizeof(front.last)];
	const int len = front.last_len;
	CHECK(len >= 20 && len <= (int)sizeof(frame));
	memcpy(frame, front.last, len);
	atomic_store(&front.misroute, 1);
	const int offered = atomic_load(&front.taken) + atomic_load(&front.refused);
	socket_t sock = tcp_loopback_dial(front.listener);
	CHECK(sock != INVALID_SOCKET);
	uint16_t header = htons((uint16_t)len);
	CHECK(send(sock, (const char *)&header, 2, 0) == 2);
	CHECK(send(sock, frame, len, 0) == len);
	for (int t = 0; t < 3000 && atomic_load(&front.taken) + atomic_load(&front.refused) == offered;
	     t += 20)
		sleep_ms(20);
	CHECK(atomic_load(&front.taken) + atomic_load(&front.refused) == offered + 1);
	sleep_ms(1000);
	// Never A's: no session, nothing given to its user
	CHECK(juice_get_state(a.agent) != JUICE_STATE_COMPLETED);
	CHECK(juice_get_state(a.agent) != JUICE_STATE_CONNECTED);
	CHECK(got(&a, 0, NULL, 0));
	closesocket(sock);
	// ...and B is none the worse for it
	CHECK(juice_get_state(b.agent) == JUICE_STATE_COMPLETED);
	CHECK(juice_send(pb.agent, "B still there", 13) == 0);
	CHECK(got(&b, 2, "B still there", 2000));

	destroy_agent(&a);
	destroy_agent(&pa);
	destroy_agent(&b);
	destroy_agent(&pb);
	tcp_only_stop(&h, &front);
}

// ── A reflexive address for each shared port (MUXSRFLX) ─────────────────────

// A STUN server on the loopback. It answers each Binding request with an outside address of its
// own making, 198.51.100.7 at the request's source port plus one: each shared port gets an
// address of its own, as behind a router that maps them apart. How it answers:
enum {
	STUN_STRAIGHT,  // to the request's source, from its own socket
	STUN_CROSSED,   // to the other shared port, from its own socket
	STUN_ELSEWHERE, // to the request's source, from another socket of the test
};

typedef struct stun_fake {
	socket_t sock;
	uint16_t port;
	socket_t other;
	uint16_t shared_port[PORTS]; // the holder's, for STUN_CROSSED
	int mode;
	atomic(int) answers;
	atomic(int) source_count; // distinct source ports the requests came from
	uint16_t sources[8];
	atomic(int) stop;
	thread_t thread;
} stun_fake_t;

static thread_return_t THREAD_CALL stun_fake_run(void *arg) {
	stun_fake_t *f = arg;
	while (!atomic_load(&f->stop)) {
		struct pollfd pfd;
		pfd.fd = f->sock;
		pfd.events = POLLIN;
		pfd.revents = 0;
		if (poll(&pfd, 1, 20) <= 0)
			continue;
		char buffer[DATAGRAM_MAX];
		struct sockaddr_in src;
		socklen_t src_len = sizeof(src);
		int len = recvfrom(f->sock, buffer, sizeof(buffer), 0, (struct sockaddr *)&src, &src_len);
		if (len <= 0)
			continue;
		stun_message_t msg;
		if (!is_stun_datagram(buffer, (size_t)len) || stun_read(buffer, (size_t)len, &msg) < 0 ||
		    msg.msg_class != STUN_CLASS_REQUEST || msg.msg_method != STUN_METHOD_BINDING)
			continue;

		const uint16_t from = ntohs(src.sin_port);
		int known = atomic_load(&f->source_count);
		bool seen = false;
		for (int i = 0; i < known; ++i)
			seen = seen || f->sources[i] == from;
		if (!seen && known < 8) {
			f->sources[known] = from;
			atomic_store(&f->source_count, known + 1);
		}

		stun_message_t answer;
		memset(&answer, 0, sizeof(answer));
		answer.msg_class = STUN_CLASS_RESP_SUCCESS;
		answer.msg_method = STUN_METHOD_BINDING;
		memcpy(answer.transaction_id, msg.transaction_id, STUN_TRANSACTION_ID_SIZE);
		struct sockaddr_in *mapped = (struct sockaddr_in *)&answer.mapped.addr;
		mapped->sin_family = AF_INET;
		mapped->sin_addr.s_addr = htonl(0xC6336407); // 198.51.100.7, documentation
		mapped->sin_port = htons((uint16_t)(from + 1));
		answer.mapped.len = sizeof(*mapped);
		answer.mapped.socktype = SOCK_DGRAM;
		char out[DATAGRAM_MAX];
		int size = stun_write(out, sizeof(out), &answer, NULL);
		if (size <= 0)
			continue;

		struct sockaddr_in to = src;
		socket_t by = f->sock;
		if (f->mode == STUN_CROSSED)
			to.sin_port = htons(from == f->shared_port[0] ? f->shared_port[1] : f->shared_port[0]);
		else if (f->mode == STUN_ELSEWHERE)
			by = f->other;
		if (sendto(by, out, size, 0, (const struct sockaddr *)&to, sizeof(to)) == size)
			atomic_store(&f->answers, atomic_load(&f->answers) + 1);
	}
	return (thread_return_t)0;
}

static bool stun_fake_start(stun_fake_t *f, const holder_t *h, int mode) {
	memset(f, 0, sizeof(*f));
	f->mode = mode;
	f->sock = udp_loopback(&f->port, NULL);
	f->other = udp_loopback(NULL, NULL);
	if (h)
		for (int via = 0; via < PORTS; ++via)
			f->shared_port[via] = h->port[via];
	return f->sock != INVALID_SOCKET && f->other != INVALID_SOCKET &&
	       thread_init(&f->thread, stun_fake_run, f) == 0;
}

static void stun_fake_stop(stun_fake_t *f) {
	atomic_store(&f->stop, 1);
	thread_join(f->thread, NULL);
	closesocket(f->sock);
	closesocket(f->other);
}

// The server reflexive candidates an agent gave: their ports, in the order given
typedef struct reflexive {
	mutex_t lock;
	int count;
	int port[8];
} reflexive_t;

static void on_reflexive(juice_agent_t *agent, const char *sdp, void *user_ptr) {
	(void)agent;
	reflexive_t *r = user_ptr;
	if (!strstr(sdp, "typ srflx"))
		return;
	int port = 0;
	char unused[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
	if (!candidate_with_port(sdp, 0, unused, sizeof(unused), &port))
		return;
	mutex_lock(&r->lock);
	if (r->count < 8)
		r->port[r->count] = port;
	++r->count;
	mutex_unlock(&r->lock);
}

static int reflexive_count(reflexive_t *r) {
	mutex_lock(&r->lock);
	const int count = r->count;
	mutex_unlock(&r->lock);
	return count;
}

static bool reflexive_has(reflexive_t *r, int port) {
	mutex_lock(&r->lock);
	bool yes = false;
	for (int i = 0; i < r->count && i < 8; ++i)
		yes = yes || r->port[i] == port;
	mutex_unlock(&r->lock);
	return yes;
}

static bool reached_count(reflexive_t *r, int count, int ms) {
	for (int t = 0; t < ms && reflexive_count(r) < count; t += 20)
		sleep_ms(20);
	return reflexive_count(r) >= count;
}

// An agent that asks the fake server; on the holder's shared sockets when `h` is given, on a
// socket of its own otherwise
static juice_agent_t *stun_agent(reflexive_t *r, const stun_fake_t *f, holder_t *h) {
	memset(r, 0, sizeof(*r));
	mutex_init(&r->lock, 0);
	juice_config_t config;
	memset(&config, 0, sizeof(config));
	config.concurrency_mode = JUICE_CONCURRENCY_MODE_POLL;
	config.bind_address = h ? NULL : "127.0.0.1";
	config.stun_server_host = "127.0.0.1";
	config.stun_server_port = f->port;
	config.cb_candidate = on_reflexive;
	config.user_ptr = r;
	juice_agent_t *agent = juice_create(&config);
	if (agent && h) {
		juice_set_local_ice_attributes(agent, h->ufrag[0], PASSWORD);
		juice_shared_sockets_t shared = shared_of(h, 0);
		CHECK(juice_set_shared_sockets(agent, &shared) == JUICE_ERR_SUCCESS);
	}
	return agent;
}

static void test_reflexive_per_shared_port(void) {
	printf("STUN through each shared port: one server reflexive address per port, each from the "
	       "answer to its own request\n");
	holder_t h;
	CHECK(holder_start(&h, "hostSSSS", NULL));
	stun_fake_t f;
	CHECK(stun_fake_start(&f, &h, STUN_STRAIGHT));
	reflexive_t r;
	juice_agent_t *agent = stun_agent(&r, &f, &h);
	CHECK(agent != NULL);
	CHECK(agent_stun_sockets(agent) == PORTS);
	CHECK(juice_gather_candidates(agent) == 0);
	CHECK(reached_count(&r, 2, 5000));
	CHECK(reflexive_count(&r) == 2);
	CHECK(reflexive_has(&r, h.port[0] + 1));
	CHECK(reflexive_has(&r, h.port[1] + 1));
	// The requests left by both shared ports, and by nothing else
	CHECK(atomic_load(&f.source_count) == 2);
	CHECK((f.sources[0] == h.port[0] && f.sources[1] == h.port[1]) ||
	      (f.sources[0] == h.port[1] && f.sources[1] == h.port[0]));
	juice_destroy(agent);
	mutex_destroy(&r.lock);
	stun_fake_stop(&f);
	holder_stop(&h);
}

static void test_reflexive_answer_taken_only_where_asked(int mode) {
	printf("STUN through the shared ports: an answer %s is not taken\n",
	       mode == STUN_CROSSED ? "heard on the other shared port"
	                            : "with the right transaction from another address");
	holder_t h;
	CHECK(holder_start(&h, "hostSSSS", NULL));
	stun_fake_t f;
	CHECK(stun_fake_start(&f, &h, mode));
	reflexive_t r;
	juice_agent_t *agent = stun_agent(&r, &f, &h);
	CHECK(agent != NULL);
	CHECK(juice_gather_candidates(agent) == 0);
	for (int t = 0; t < 3000 && atomic_load(&f.answers) < 2; t += 20)
		sleep_ms(20);
	CHECK(atomic_load(&f.answers) >= 2);
	sleep_ms(500);
	CHECK(reflexive_count(&r) == 0);
	juice_destroy(agent);
	mutex_destroy(&r.lock);
	stun_fake_stop(&f);
	holder_stop(&h);
}

static void test_reflexive_on_its_own_socket(void) {
	printf("STUN on a socket of its own: one request, one server reflexive address\n");
	stun_fake_t f;
	CHECK(stun_fake_start(&f, NULL, STUN_STRAIGHT));
	reflexive_t r;
	juice_agent_t *agent = stun_agent(&r, &f, NULL);
	CHECK(agent != NULL);
	CHECK(agent_stun_sockets(agent) == 1);
	CHECK(juice_gather_candidates(agent) == 0);
	CHECK(reached_count(&r, 1, 5000));
	sleep_ms(500);
	CHECK(reflexive_count(&r) == 1);
	CHECK(atomic_load(&f.source_count) == 1);
	CHECK(reflexive_has(&r, f.sources[0] + 1));
	juice_destroy(agent);
	mutex_destroy(&r.lock);
	stun_fake_stop(&f);
}

static void test_reflexive_room(void) {
	printf("STUN through the shared ports: the first two only, with room for their entries and "
	       "their candidates\n");
	CHECK(MAX_STUN_ENTRIES_COUNT >=
	      MAX_CANDIDATE_PAIRS_COUNT + MAX_SERVER_ENTRIES_COUNT * AGENT_STUN_SHARED_SOCKETS_MAX);
	holder_t h;
	CHECK(holder_start(&h, "hostSSSS", NULL));
	for (int count = 1; count <= JUICE_SHARED_SOCKETS_MAX; ++count) {
		juice_config_t config;
		memset(&config, 0, sizeof(config));
		config.concurrency_mode = JUICE_CONCURRENCY_MODE_POLL;
		juice_agent_t *agent = juice_create(&config);
		juice_shared_sockets_t shared = shared_of(&h, 0);
		for (int via = PORTS; via < count; ++via)
			shared.send[via] = shared.send[via % PORTS];
		shared.send_count = count;
		CHECK(juice_set_shared_sockets(agent, &shared) == JUICE_ERR_SUCCESS);
		CHECK(agent_stun_sockets(agent) == (count < AGENT_STUN_SHARED_SOCKETS_MAX
		                                        ? count
		                                        : AGENT_STUN_SHARED_SOCKETS_MAX));
		juice_destroy(agent);
	}
	holder_stop(&h);
	// One server reflexive candidate per record and socket is set aside for the passive TCP ones
	CHECK(agent_tcp_passive_room_with(9, 0, 1) == agent_tcp_passive_room(9, 0));
	CHECK(agent_tcp_passive_room_with(9, 0, 0) == agent_tcp_passive_room(9, 0));
	CHECK(agent_tcp_passive_room_with(9, 0, 2) ==
	      agent_tcp_passive_room(9, 0) - MAX_STUN_SERVER_RECORDS_COUNT);
	CHECK(agent_tcp_passive_room_with(9, 0, 4) == agent_tcp_passive_room_with(9, 0, 2));
	CHECK(agent_tcp_passive_room_with(40, 0, 2) == 0);
}

int ice_mux_tests(void) {
	test_header();
	test_via_is_part_of_an_address();
	test_refused_sockets();
	test_both_ports(true);
	test_both_ports(false);
	test_one_port_blocked(0, true);
	test_one_port_blocked(0, false);
	test_one_port_blocked(1, true);
	test_first_port_late();
	test_two_hosts();
	test_class_per_datagram();
	test_tcp_offered();
	test_tcp_offer_gate();
	test_tcp_offered_on_another_port();
	test_tcp_offer_gate_on_another_port();
	test_tcp_offer_integrity_on_another_port();
	test_tcp_other_agents_check();
	test_tcp_offer_refusals();
	test_tcp_offers_from_another_thread();
	test_tcp_offered_to_a_listener();
	test_tcp_listener_and_offers_at_once(false);
	test_tcp_listener_and_offers_at_once(true);
	test_tcp_grace();
	test_tcp_no_grace_off_the_shared_ports();
	test_tcp_grace_udp_goes_ahead();
	test_reflexive_per_shared_port();
	test_reflexive_answer_taken_only_where_asked(STUN_CROSSED);
	test_reflexive_answer_taken_only_where_asked(STUN_ELSEWHERE);
	test_reflexive_on_its_own_socket();
	test_reflexive_room();
	return failures;
}
