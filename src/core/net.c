#include "eco/net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include "eco/log.h"
#include "eco/plugin.h"
#include "eco/util.h"

#define MAX_CONNS 80u        /* room for every peer plus newcomers */
#define MAX_UNTRUSTED 8u     /* incoming, not yet greeted */
#define GREETING_TIMEOUT 10000
#define PAIR_WINDOW 120000
#define CONFIRM_TIMEOUT 60000 /* for people to compare the code */
#define YIELD_TIME 5000       /* head start for the device that should dial */
#define BACKOFF_MIN 1000
#define BACKOFF_MAX 60000

struct eco_net {
	struct eco_loop *loop;
	const struct eco_config *cfg;
	const struct eco_identity *ident;
	struct eco_peers *peers;
	struct eco_plugin_slot *slots;
	size_t slot_count;
	SSL_CTX *tls;
	struct eco_source listener;
	struct eco_source timer;
	struct eco_conn *conns;
	uint8_t pair_secret[ECO_SECRET_SIZE];
	int64_t pair_until; /* 0: not accepting new devices */
	bool pair_done;     /* the latest link was used */
	struct eco_conn *join_conn; /* never CLOSED */
	enum eco_join_status join;
	size_t join_attempt; /* which address of a nearby device */
	struct eco_conn *code_conn; /* at most one code at a time, never CLOSED */
	struct eco_discovery *disc; /* NULL if turned off */
};

static void end_pairing(struct eco_net *net)
{
	OPENSSL_cleanse(net->pair_secret, sizeof(net->pair_secret));
	net->pair_until = 0;
	if (net->disc)
		eco_discovery_set_pairing(net->disc, false);
}

static bool pairing_open(const struct eco_net *net)
{
	return net->pair_until > eco_now_ms();
}

static bool same_id(const uint8_t *a, const uint8_t *b)
{
	return memcmp(a, b, ECO_ID_SIZE) == 0;
}

/* When two devices dial each other, both keep the connection that the one with
 * the lower ID made. */
static bool we_should_dial(const struct eco_net *net, const uint8_t id[ECO_ID_SIZE])
{
	return memcmp(net->ident->id, id, ECO_ID_SIZE) < 0;
}

static int send_core(struct eco_conn *conn, uint8_t type, const uint8_t *data, size_t len)
{
	struct eco_packet pkt = { .channel = ECO_CHANNEL_CORE, .type = type,
				  .length = (uint32_t)len, .payload = data };

	return eco_conn_send(conn, &pkt);
}

static void send_hello(struct eco_net *net, struct eco_conn *conn)
{
	struct eco_hello msg = { .version = ECO_PROTOCOL_VERSION, .port = net->cfg->port };
	uint8_t buf[ECO_MESSAGE_MAX];

	strcpy(msg.name, net->cfg->name);
	for (size_t i = 0; i < net->slot_count; i++)
		if (net->slots[i].running)
			msg.channels |= UINT32_C(1) << net->slots[i].plugin->channel;
	send_core(conn, ECO_CORE_HELLO, buf, eco_hello_encode(&msg, buf));
}

static bool on_authorize(struct eco_conn *conn, const uint8_t id[ECO_ID_SIZE])
{
	struct eco_net *net = conn->owner;

	if (same_id(id, net->ident->id))
		return false;
	if (conn->outgoing)
		return same_id(id, conn->id) && (conn->pairing || eco_peers_find(net->peers, id));
	if (eco_peers_find(net->peers, id))
		return true;
	conn->provisional = pairing_open(net);
	return conn->provisional;
}

static void on_ready(struct eco_conn *conn)
{
	struct eco_net *net = conn->owner;

	if (conn->by_code) {
		uint8_t buf[ECO_MESSAGE_MAX];

		conn->code.stage = ECO_CODE_STARTED;
		net->code_conn = conn;
		send_core(conn, ECO_CORE_CODE_START, buf, eco_name_encode(net->cfg->name, buf));
		return; /* HELLO follows when both people agree */
	}
	if (conn->pairing) {
		struct eco_pair msg;
		uint8_t buf[ECO_MESSAGE_MAX];

		memcpy(msg.secret, conn->secret, sizeof(msg.secret));
		strcpy(msg.name, net->cfg->name);
		send_core(conn, ECO_CORE_PAIR, buf, eco_pair_encode(&msg, buf));
		OPENSSL_cleanse(&msg, sizeof(msg));
		OPENSSL_cleanse(buf, sizeof(buf));
	}
	/* An unknown device learns nothing about us until it has paired. */
	if (!conn->provisional)
		send_hello(net, conn);
}

/* Saves a device that has just been accepted. */
static bool trust(struct eco_net *net, struct eco_conn *conn, const char *name)
{
	/* An address with an interface number (%) is only valid until a reboot. */
	bool keep = conn->outgoing && !strchr(conn->host, '%');

	if (eco_peers_add(net->peers, conn->id, name, keep ? conn->host : NULL, conn->port) < 0) {
		eco_log(ECO_LOG_ERROR, "cannot save the new device: %s", strerror(errno));
		eco_conn_close(conn, "pairing failed");
		return false;
	}
	eco_log(ECO_LOG_INFO, "paired with %s", name);
	return true;
}

static void on_pair(struct eco_net *net, struct eco_conn *conn, const struct eco_packet *pkt)
{
	struct eco_pair msg;
	bool valid;

	if (conn->outgoing || conn->state != ECO_CONN_GREETING ||
	    eco_pair_decode(&msg, pkt->payload, pkt->length) < 0) {
		eco_conn_close(conn, "unexpected pairing message");
		return;
	}
	valid = pairing_open(net) &&
		CRYPTO_memcmp(msg.secret, net->pair_secret, sizeof(msg.secret)) == 0;
	OPENSSL_cleanse(msg.secret, sizeof(msg.secret));
	if (valid)
		end_pairing(net); /* each link works once */
	if (!conn->provisional) { /* already trusted, and already greeted */
		net->pair_done = net->pair_done || valid;
		return;
	}
	if (!valid) {
		eco_log(ECO_LOG_WARN, "refused a device with a wrong or expired pairing link");
		eco_conn_close(conn, "pairing refused");
		return;
	}
	if (!trust(net, conn, msg.name))
		return;
	conn->provisional = false;
	net->pair_done = true;
	send_hello(net, conn);
}

/* ---- pairing by code ---- */

static void finish_code(struct eco_net *net, struct eco_conn *conn)
{
	if (!conn->code.accepted || !conn->code.peer_accepted || !trust(net, conn, conn->name))
		return;
	conn->code.stage = ECO_CODE_DONE;
	conn->provisional = false;
	conn->pairing = false;
	conn->deadline = eco_now_ms() + GREETING_TIMEOUT;
	net->code_conn = NULL;
	if (conn->outgoing) {
		net->join_conn = NULL;
		net->join = ECO_JOIN_OK;
	} else {
		end_pairing(net);
		net->pair_done = true;
	}
	send_hello(net, conn);
}

/* Works out the digits once both random numbers are known. */
static bool code_ready(struct eco_net *net, struct eco_conn *conn, const uint8_t *peer_nonce)
{
	const uint8_t *us = net->ident->id, *them = conn->id;
	struct eco_code *code = &conn->code;
	int rc = conn->outgoing ?
		eco_code_digits(them, us, peer_nonce, code->nonce, code->digits) :
		eco_code_digits(us, them, code->nonce, peer_nonce, code->digits);

	if (rc < 0)
		return false;
	code->stage = ECO_CODE_READY;
	conn->deadline = eco_now_ms() + CONFIRM_TIMEOUT;
	return true;
}

/* Handles one step; false means that the device broke the rules. */
static bool code_step(struct eco_net *net, struct eco_conn *conn, const struct eco_packet *pkt)
{
	struct eco_code *code = &conn->code;
	uint8_t buf[ECO_MESSAGE_MAX], check[ECO_NONCE_SIZE];

	if (conn->state != ECO_CONN_GREETING)
		return false;
	switch (pkt->type) {
	case ECO_CORE_CODE_START:
		if (conn->outgoing || code->stage != ECO_CODE_NONE || !pairing_open(net) ||
		    net->code_conn || !eco_name_decode(conn->name, pkt->payload, pkt->length) ||
		    RAND_bytes(code->nonce, sizeof(code->nonce)) != 1 ||
		    eco_code_commit(net->ident->id, conn->id, code->nonce, buf) < 0)
			return false;
		/* It may be a device we know that has forgotten us: then it has
		 * to be confirmed again like any other. */
		conn->provisional = true;
		code->stage = ECO_CODE_STARTED;
		net->code_conn = conn;
		send_core(conn, ECO_CORE_CODE_COMMIT, buf,
			  ECO_NONCE_SIZE + eco_name_encode(net->cfg->name, buf + ECO_NONCE_SIZE));
		return true;
	case ECO_CORE_CODE_COMMIT:
		if (!conn->outgoing || code->stage != ECO_CODE_STARTED ||
		    pkt->length < ECO_NONCE_SIZE ||
		    !eco_name_decode(conn->name, pkt->payload + ECO_NONCE_SIZE,
				     pkt->length - ECO_NONCE_SIZE) ||
		    RAND_bytes(code->nonce, sizeof(code->nonce)) != 1)
			return false;
		memcpy(code->commitment, pkt->payload, ECO_NONCE_SIZE);
		code->stage = ECO_CODE_ANSWERED;
		send_core(conn, ECO_CORE_CODE_NONCE, code->nonce, ECO_NONCE_SIZE);
		return true;
	case ECO_CORE_CODE_NONCE:
		if (conn->outgoing || code->stage != ECO_CODE_STARTED ||
		    pkt->length != ECO_NONCE_SIZE || !code_ready(net, conn, pkt->payload))
			return false;
		send_core(conn, ECO_CORE_CODE_REVEAL, code->nonce, ECO_NONCE_SIZE);
		return true;
	case ECO_CORE_CODE_REVEAL:
		return conn->outgoing && code->stage == ECO_CODE_ANSWERED &&
		       pkt->length == ECO_NONCE_SIZE &&
		       eco_code_commit(conn->id, net->ident->id, pkt->payload, check) == 0 &&
		       CRYPTO_memcmp(check, code->commitment, sizeof(check)) == 0 &&
		       code_ready(net, conn, pkt->payload);
	case ECO_CORE_CODE_ACCEPT:
		if (code->stage != ECO_CODE_READY)
			return false;
		code->peer_accepted = true;
		finish_code(net, conn);
		return true;
	default:
		return false;
	}
}

/* The numeric address at the other end of a socket. */
static int peer_address(int fd, char host[ECO_HOST_MAX])
{
	struct sockaddr_storage addr;
	socklen_t len = sizeof(addr);

	if (getpeername(fd, (struct sockaddr *)&addr, &len) < 0 ||
	    getnameinfo((struct sockaddr *)&addr, len, host, ECO_HOST_MAX, NULL, 0,
			NI_NUMERICHOST) != 0)
		return -1;
	/* IPv4 on our IPv6 socket looks like ::ffff:192.0.2.1. */
	if (strncmp(host, "::ffff:", 7) == 0 && strchr(host, '.'))
		memmove(host, host + 7, strlen(host + 7) + 1);
	return 0;
}

static void on_hello(struct eco_net *net, struct eco_conn *conn, const struct eco_packet *pkt)
{
	struct eco_hello msg;
	struct eco_peer *peer;

	/* A device that still knows us greets before it sees that we are
	 * pairing again. It repeats this after the code is confirmed. */
	if (conn->by_code && conn->code.stage != ECO_CODE_DONE)
		return;
	if (conn->state != ECO_CONN_GREETING || conn->provisional ||
	    eco_hello_decode(&msg, pkt->payload, pkt->length) < 0) {
		eco_conn_close(conn, "unexpected greeting");
		return;
	}
	if (msg.version != ECO_PROTOCOL_VERSION) {
		eco_log(ECO_LOG_WARN, "%s uses protocol %u, this is %u", msg.name,
			msg.version, ECO_PROTOCOL_VERSION);
		eco_conn_close(conn, "incompatible version");
		return;
	}
	if (conn->pairing) {
		if (!trust(net, conn, msg.name))
			return;
		if (net->join_conn == conn) {
			net->join_conn = NULL;
			net->join = ECO_JOIN_OK;
		}
	}
	peer = eco_peers_find(net->peers, conn->id);
	if (!peer) { /* forgotten since the handshake */
		eco_conn_close(conn, "no longer trusted");
		return;
	}
	peer->backoff = 0;
	peer->next_dial = 0;
	peer->attempt = 0;
	/* Remember where it is, also if it dialed us: then either side can find
	 * the other again after one of them moved, even without discovery. */
	if (!conn->outgoing) {
		conn->port = msg.port;
		if (!msg.port || peer_address(conn->src.fd, conn->host) < 0)
			strcpy(conn->host, "%"); /* unknown, do not save */
	}
	if (!strchr(conn->host, '%') &&
	    (strcmp(peer->host, conn->host) != 0 || peer->port != conn->port) &&
	    eco_peers_add(net->peers, conn->id, peer->name, conn->host, conn->port) < 0)
		eco_log(ECO_LOG_WARN, "cannot save a new address: %s", strerror(errno));
	strcpy(conn->name, msg.name);
	conn->channels = msg.channels;
	conn->state = ECO_CONN_OPEN;

	for (struct eco_conn *c = net->conns; c; c = c->next) {
		if (c == conn || c->state != ECO_CONN_OPEN || !same_id(c->id, conn->id))
			continue;
		/* Both dialed at the same moment: agree on which one stays. */
		if (c->outgoing != conn->outgoing && conn->created - c->created < YIELD_TIME &&
		    conn->outgoing != we_should_dial(net, conn->id)) {
			eco_conn_close(conn, "already connected");
			return;
		}
		/* Otherwise the newest wins: the old one is usually a dead link
		 * left behind by a network change. */
		eco_conn_close(c, "replaced by a newer connection");
	}
	eco_log(ECO_LOG_INFO, "%s connected", conn->name);
	eco_plugins_connected(net->slots, net->slot_count, conn);
}

static void on_packet(struct eco_conn *conn, const struct eco_packet *pkt)
{
	struct eco_net *net = conn->owner;

	if (pkt->channel == ECO_CHANNEL_CORE && pkt->type == ECO_CORE_PAIR) {
		on_pair(net, conn, pkt);
		return;
	}
	if (pkt->channel == ECO_CHANNEL_CORE && pkt->type == ECO_CORE_HELLO) {
		on_hello(net, conn, pkt);
		return;
	}
	if (pkt->channel == ECO_CHANNEL_CORE && pkt->type >= ECO_CORE_CODE_START &&
	    pkt->type <= ECO_CORE_CODE_ACCEPT) {
		if (!code_step(net, conn, pkt))
			eco_conn_close(conn, "pairing refused");
		return;
	}
	if (conn->state != ECO_CONN_OPEN) {
		eco_conn_close(conn, "expected a greeting");
		return;
	}
	if (pkt->channel == ECO_CHANNEL_CORE) {
		/* Unknown types are ignored, so later versions can add some. */
		if (pkt->type == ECO_CORE_PING && send_core(conn, ECO_CORE_PONG, NULL, 0) < 0)
			eco_conn_close(conn, "cannot answer ping");
		return;
	}
	for (size_t i = 0; i < net->slot_count; i++) {
		const struct eco_plugin_slot *slot = &net->slots[i];

		if (!slot->running || slot->plugin->channel != pkt->channel)
			continue;
		if (eco_plugins_dispatch(net->slots, net->slot_count, conn, pkt) < 0)
			eco_conn_close(conn, "malformed plugin message");
		return;
	}
	eco_log(ECO_LOG_DEBUG, "ignored a packet for channel %u", pkt->channel);
}

static bool join_next_address(struct eco_net *net, const uint8_t id[ECO_ID_SIZE]);

static void on_closed(struct eco_conn *conn, enum eco_conn_state last)
{
	struct eco_net *net = conn->owner;
	struct eco_peer *peer;
	uint8_t jitter = 0;

	if (net->join_conn == conn) {
		net->join_conn = NULL;
		/* A device can have addresses that we cannot reach. */
		if (!conn->by_code || last != ECO_CONN_CONNECTING ||
		    !join_next_address(net, conn->id))
			net->join = ECO_JOIN_FAILED;
	}
	if (net->code_conn == conn)
		net->code_conn = NULL;
	peer = eco_peers_find(net->peers, conn->id);
	if (!peer)
		return;
	if (last == ECO_CONN_OPEN)
		peer->offline_since = eco_now_ms();
	if (!conn->outgoing)
		return;
	if (last == ECO_CONN_OPEN || peer->backoff == 0)
		peer->backoff = BACKOFF_MIN;
	else if (peer->backoff < BACKOFF_MAX / 2)
		peer->backoff *= 2;
	else
		peer->backoff = BACKOFF_MAX;
	/* Up to 25% extra, so that two peers do not retry in lockstep. */
	RAND_bytes(&jitter, 1);
	peer->next_dial = eco_now_ms() + peer->backoff + peer->backoff * jitter / 1024;
}

static const struct eco_conn_ops conn_ops = {
	.authorize = on_authorize,
	.ready = on_ready,
	.packet = on_packet,
	.closed = on_closed,
};

/* The host must be numeric: a DNS lookup would block the loop. */
static struct addrinfo *resolve(const char *host, uint16_t port, int flags)
{
	struct addrinfo hints = { .ai_flags = AI_NUMERICHOST | AI_NUMERICSERV | flags,
				  .ai_socktype = SOCK_STREAM };
	struct addrinfo *res = NULL;
	char service[6];

	snprintf(service, sizeof(service), "%u", port);
	return getaddrinfo(host, service, &hints, &res) == 0 ? res : NULL;
}

static struct eco_conn *dial(struct eco_net *net, const uint8_t id[ECO_ID_SIZE],
			     const char *host, uint16_t port)
{
	struct addrinfo *ai = resolve(host, port, 0);
	struct eco_conn *conn;
	int one = 1;
	int fd;

	if (!ai)
		return NULL;
	fd = socket(ai->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd >= 0 && net->cfg->listen[0]) { /* stay on the chosen address */
		struct addrinfo *from = resolve(net->cfg->listen, 0, 0);

		if (from && from->ai_family == ai->ai_family &&
		    bind(fd, from->ai_addr, from->ai_addrlen) < 0)
			eco_log(ECO_LOG_DEBUG, "cannot dial from %s: %s", net->cfg->listen,
				strerror(errno));
		if (from)
			freeaddrinfo(from);
	}
	if (fd >= 0 && connect(fd, ai->ai_addr, ai->ai_addrlen) < 0 && errno != EINPROGRESS) {
		close(fd);
		fd = -1;
	}
	freeaddrinfo(ai);
	if (fd < 0)
		return NULL;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	conn = eco_conn_new(net->loop, net->tls, fd, true, &conn_ops, net);
	if (!conn)
		return NULL;
	memcpy(conn->id, id, ECO_ID_SIZE);
	strcpy(conn->host, host);
	conn->port = port;
	conn->deadline = conn->created + GREETING_TIMEOUT;
	conn->next = net->conns;
	net->conns = conn;
	return conn;
}

static bool join_next_address(struct eco_net *net, const uint8_t id[ECO_ID_SIZE])
{
	char host[ECO_HOST_MAX];
	uint16_t port;

	while (net->disc &&
	       eco_discovery_address(net->disc, id, net->join_attempt, host, &port)) {
		struct eco_conn *conn = dial(net, id, host, port);

		net->join_attempt++;
		if (!conn)
			continue;
		conn->pairing = true;
		conn->by_code = true;
		net->join_conn = conn;
		net->join = ECO_JOIN_PENDING;
		return true;
	}
	return false;
}

static void on_accept(int fd, uint32_t events, void *data)
{
	struct eco_net *net = data;
	struct eco_conn *conn;
	size_t total = 0, untrusted = 0;
	int one = 1;
	int sock = accept4(fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);

	(void)events;
	if (sock < 0)
		return;
	for (conn = net->conns; conn; conn = conn->next) {
		if (conn->state == ECO_CONN_CLOSED)
			continue;
		total++;
		if (!conn->outgoing && conn->state != ECO_CONN_OPEN)
			untrusted++;
	}
	if (total >= MAX_CONNS || untrusted >= MAX_UNTRUSTED) {
		close(sock);
		return;
	}
	setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	conn = eco_conn_new(net->loop, net->tls, sock, false, &conn_ops, net);
	if (!conn)
		return;
	conn->deadline = conn->created + GREETING_TIMEOUT;
	conn->next = net->conns;
	net->conns = conn;
}

static void check_conn(struct eco_net *net, struct eco_conn *conn, int64_t now)
{
	int64_t idle = now - conn->last_rx;

	if (conn->state == ECO_CONN_CLOSED)
		return;
	if (conn->state != ECO_CONN_OPEN) {
		if (now >= conn->deadline)
			eco_conn_close(conn, "timed out while connecting");
		return;
	}
	if (idle >= net->cfg->ping_timeout) {
		eco_conn_close(conn, "peer stopped responding");
	} else if (idle >= net->cfg->ping_interval &&
		   now - conn->last_ping >= net->cfg->ping_interval) {
		conn->last_ping = now;
		send_core(conn, ECO_CORE_PING, NULL, 0);
	}
}

static bool has_conn(const struct eco_net *net, const uint8_t id[ECO_ID_SIZE])
{
	for (const struct eco_conn *c = net->conns; c; c = c->next)
		if (c->state != ECO_CONN_CLOSED && same_id(c->id, id))
			return true;
	return false;
}

/* Goes through the addresses found nearby, then the last one that worked, and
 * starts again. */
static bool next_address(const struct eco_net *net, struct eco_peer *peer,
			 char host[ECO_HOST_MAX], uint16_t *port)
{
	if (net->disc && eco_discovery_address(net->disc, peer->id, peer->attempt, host, port)) {
		peer->attempt++;
		return true;
	}
	peer->attempt = 0;
	if (peer->host[0]) {
		strcpy(host, peer->host);
		*port = peer->port;
		return true;
	}
	return net->disc && eco_discovery_address(net->disc, peer->id, 0, host, port);
}

static void dial_peers(struct eco_net *net, int64_t now)
{
	for (size_t i = 0; i < net->peers->count; i++) {
		struct eco_peer *peer = &net->peers->list[i];
		char host[ECO_HOST_MAX];
		uint16_t port;

		if (now < peer->next_dial || has_conn(net, peer->id))
			continue;
		/* Both usually know where the other is, so let only one of the
		 * two dial at first. */
		if (!we_should_dial(net, peer->id) && now - peer->offline_since < YIELD_TIME)
			continue;
		if (next_address(net, peer, host, &port) && !dial(net, peer->id, host, port))
			peer->next_dial = now + BACKOFF_MIN * 5; /* e.g. no network */
	}
}

/* A paired device appeared or moved: do not wait for the next retry. */
static void on_found(void *data, const uint8_t id[ECO_ID_SIZE])
{
	struct eco_net *net = data;
	struct eco_peer *peer = eco_peers_find(net->peers, id);

	if (!peer)
		return;
	peer->next_dial = 0;
	peer->attempt = 0;
}

static void free_closed(struct eco_net *net)
{
	struct eco_conn **link = &net->conns;

	while (*link) {
		struct eco_conn *conn = *link;

		if (conn->state != ECO_CONN_CLOSED) {
			link = &conn->next;
			continue;
		}
		*link = conn->next;
		eco_conn_free(conn);
	}
}

/* Once a second. Also the only place where connections are freed while
 * running, which is what makes eco_conn_close() safe everywhere else. */
static void on_tick(int fd, uint32_t events, void *data)
{
	struct eco_net *net = data;
	uint64_t expirations;
	int64_t now = eco_now_ms();

	(void)events;
	if (read(fd, &expirations, sizeof(expirations)) < 0)
		return;
	for (struct eco_conn *c = net->conns; c; c = c->next)
		check_conn(net, c, now);
	free_closed(net);
	if (net->pair_until && !pairing_open(net)) {
		end_pairing(net);
		eco_log(ECO_LOG_INFO, "nobody paired in time");
	}
	if (net->disc)
		eco_discovery_tick(net->disc);
	dial_peers(net, now);
}

struct eco_net *eco_net_new(struct eco_loop *loop, const struct eco_config *cfg,
			    const struct eco_identity *ident, struct eco_peers *peers,
			    struct eco_plugin_slot *slots, size_t slot_count)
{
	struct eco_net *net = calloc(1, sizeof(*net));

	if (!net)
		return NULL;
	net->loop = loop;
	net->cfg = cfg;
	net->ident = ident;
	net->peers = peers;
	net->slots = slots;
	net->slot_count = slot_count;
	net->listener.fd = net->timer.fd = -1;
	net->tls = eco_tls_context(ident);
	if (!net->tls) {
		free(net);
		return NULL;
	}
	return net;
}

static int listen_on(const char *host, uint16_t port)
{
	struct addrinfo *ai = resolve(host, port, AI_PASSIVE);
	int on = 1, off = 0;
	int fd;

	if (!ai) {
		errno = EINVAL;
		return -1;
	}
	fd = socket(ai->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd >= 0) {
		setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
		if (ai->ai_family == AF_INET6) /* "::" also takes IPv4 */
			setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
		if (bind(fd, ai->ai_addr, ai->ai_addrlen) < 0 || listen(fd, 16) < 0) {
			int err = errno;

			close(fd);
			fd = -1;
			errno = err;
		}
	}
	freeaddrinfo(ai);
	return fd;
}

int eco_net_start(struct eco_net *net)
{
	const struct itimerspec second = { .it_interval.tv_sec = 1, .it_value.tv_nsec = 1 };
	const char *host = net->cfg->listen;
	int fd;

	if (*host) {
		fd = listen_on(host, net->cfg->port);
	} else {
		fd = listen_on("::", net->cfg->port);
		if (fd < 0 && errno != EADDRINUSE) /* IPv6 may be disabled */
			fd = listen_on("0.0.0.0", net->cfg->port);
	}
	if (fd < 0) {
		eco_log(ECO_LOG_ERROR, "cannot listen on %s port %u: %s",
			*host ? host : "any address", net->cfg->port, strerror(errno));
		return -1;
	}
	net->listener = (struct eco_source){ .fd = fd, .fn = on_accept, .data = net };
	net->timer = (struct eco_source){
		.fd = timerfd_create(CLOCK_BOOTTIME, TFD_NONBLOCK | TFD_CLOEXEC),
		.fn = on_tick, .data = net,
	};
	if (net->timer.fd < 0 || timerfd_settime(net->timer.fd, 0, &second, NULL) < 0 ||
	    eco_loop_add(net->loop, &net->listener, EPOLLIN) < 0 ||
	    eco_loop_add(net->loop, &net->timer, EPOLLIN) < 0) {
		eco_log(ECO_LOG_ERROR, "cannot start networking: %s", strerror(errno));
		return -1;
	}
	for (size_t i = 0; i < net->peers->count; i++)
		net->peers->list[i].offline_since = eco_now_ms();
	if (net->cfg->discovery) {
		net->disc = eco_discovery_new(net->loop, net->cfg, net->ident->id, on_found, net);
		if (!net->disc)
			eco_log(ECO_LOG_WARN, "cannot start discovery");
	}
	eco_log(ECO_LOG_INFO, "listening on port %u", net->cfg->port);
	return 0;
}

void eco_net_free(struct eco_net *net)
{
	if (!net)
		return;
	eco_discovery_free(net->disc);
	net->disc = NULL;
	for (struct eco_conn *c = net->conns; c; c = c->next)
		eco_conn_close(c, "shutting down");
	free_closed(net);
	if (net->listener.fd >= 0)
		close(net->listener.fd);
	if (net->timer.fd >= 0)
		close(net->timer.fd);
	end_pairing(net);
	SSL_CTX_free(net->tls);
	free(net);
}

size_t eco_net_broadcast(struct eco_net *net, const struct eco_packet *pkt,
			 const struct eco_conn *except)
{
	size_t sent = 0;

	if (pkt->channel >= 32)
		return 0;
	for (struct eco_conn *c = net->conns; c; c = c->next)
		if (c != except && c->state == ECO_CONN_OPEN && (c->channels >> pkt->channel & 1) &&
		    eco_conn_send(c, pkt) == 0)
			sent++;
	return sent;
}

/* The address used to reach the default route. Connecting a UDP socket only
 * looks up the route; nothing is sent (192.0.2.1 is a documentation address). */
static int local_address(char *out, socklen_t cap)
{
	struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(9) };
	socklen_t len = sizeof(addr);
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	int ok;

	if (fd < 0)
		return -1;
	inet_pton(AF_INET, "192.0.2.1", &addr.sin_addr);
	ok = connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 &&
	     getsockname(fd, (struct sockaddr *)&addr, &len) == 0 &&
	     inet_ntop(AF_INET, &addr.sin_addr, out, cap);
	close(fd);
	return ok ? 0 : -1;
}

int eco_net_open_pairing(struct eco_net *net)
{
	if (RAND_bytes(net->pair_secret, sizeof(net->pair_secret)) != 1)
		return -1;
	net->pair_until = eco_now_ms() + PAIR_WINDOW;
	net->pair_done = false;
	if (net->disc)
		eco_discovery_set_pairing(net->disc, true);
	eco_log(ECO_LOG_INFO, "waiting two minutes for a device to pair");
	return 0;
}

void eco_net_cancel_pairing(struct eco_net *net)
{
	if (net->code_conn)
		eco_conn_close(net->code_conn, "pairing cancelled");
	if (net->join_conn) {
		struct eco_conn *conn = net->join_conn;

		conn->by_code = false; /* do not try its next address */
		eco_conn_close(conn, "pairing cancelled");
	}
	end_pairing(net);
}

void eco_net_search(struct eco_net *net)
{
	if (net->disc)
		eco_discovery_search(net->disc);
}

bool eco_net_nearby(const struct eco_net *net, size_t index, struct eco_nearby *out)
{
	return net->disc && eco_discovery_nearby(net->disc, index, out);
}

int eco_net_pair_with(struct eco_net *net, const uint8_t id[ECO_ID_SIZE])
{
	uint8_t copy[ECO_ID_SIZE];

	if (net->join == ECO_JOIN_PENDING || net->code_conn || same_id(id, net->ident->id))
		return -1;
	memcpy(copy, id, sizeof(copy));
	net->join_attempt = 0;
	return join_next_address(net, copy) ? 0 : -1;
}

const struct eco_conn *eco_net_code(const struct eco_net *net, bool joining)
{
	const struct eco_conn *conn = net->code_conn;

	return conn && conn->outgoing == joining && conn->code.stage == ECO_CODE_READY ? conn : NULL;
}

int eco_net_confirm(struct eco_net *net, bool same)
{
	struct eco_conn *conn = net->code_conn;

	if (!conn || conn->code.stage != ECO_CODE_READY || conn->code.accepted)
		return -1;
	if (!same) {
		eco_log(ECO_LOG_WARN, "the pairing codes were different");
		eco_net_cancel_pairing(net);
		return 0;
	}
	conn->code.accepted = true;
	if (send_core(conn, ECO_CORE_CODE_ACCEPT, NULL, 0) == 0)
		finish_code(net, conn);
	return 0;
}

int eco_net_pair(struct eco_net *net, const char *host, char *uri, size_t cap)
{
	struct eco_pair_uri link = { .port = net->cfg->port };
	struct addrinfo *ai;
	int ret = -1;

	if (host) {
		if (strlen(host) >= sizeof(link.host))
			return -1;
		strcpy(link.host, host);
	} else if (local_address(link.host, sizeof(link.host)) < 0) {
		return -1;
	}
	ai = resolve(link.host, link.port, 0);
	if (!ai)
		return -1;
	freeaddrinfo(ai);
	memcpy(link.id, net->ident->id, sizeof(link.id));
	if (eco_net_open_pairing(net) == 0) {
		memcpy(link.secret, net->pair_secret, sizeof(link.secret));
		ret = eco_pair_uri_format(&link, uri, cap);
	}
	OPENSSL_cleanse(&link, sizeof(link));
	return ret;
}

int eco_net_pair_status(const struct eco_net *net, bool *paired)
{
	*paired = net->pair_done;
	return pairing_open(net) ? (int)((net->pair_until - eco_now_ms() + 999) / 1000) : 0;
}

int eco_net_join(struct eco_net *net, const char *uri)
{
	struct eco_pair_uri link;
	struct eco_conn *conn;

	if (net->join == ECO_JOIN_PENDING || eco_pair_uri_parse(&link, uri) < 0 ||
	    same_id(link.id, net->ident->id))
		return -1;
	conn = dial(net, link.id, link.host, link.port);
	if (conn) {
		conn->pairing = true;
		memcpy(conn->secret, link.secret, sizeof(link.secret));
		net->join_conn = conn;
		net->join = ECO_JOIN_PENDING;
	}
	OPENSSL_cleanse(&link, sizeof(link));
	return conn ? 0 : -1;
}

enum eco_join_status eco_net_join_status(const struct eco_net *net)
{
	return net->join;
}

int eco_net_forget(struct eco_net *net, const uint8_t id[ECO_ID_SIZE])
{
	uint8_t copy[ECO_ID_SIZE]; /* id may point into the list being changed */

	memcpy(copy, id, sizeof(copy));
	if (eco_peers_remove(net->peers, copy) < 0)
		return -1;
	/* Trust is only checked in the handshake, so end live links too. */
	for (struct eco_conn *c = net->conns; c; c = c->next)
		if (c->state != ECO_CONN_CLOSED && same_id(c->id, copy))
			eco_conn_close(c, "device forgotten");
	return 0;
}

bool eco_net_connected(const struct eco_net *net, const uint8_t id[ECO_ID_SIZE])
{
	for (const struct eco_conn *c = net->conns; c; c = c->next)
		if (c->state == ECO_CONN_OPEN && same_id(c->id, id))
			return true;
	return false;
}
