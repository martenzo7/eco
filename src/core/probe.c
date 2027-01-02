#include "probe.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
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
#include "eco/message.h"
#include "eco/util.h"

/* "ECO1", type, token; an answer adds ID, TCP port, pairing flag and name.
 * Questions are padded to be longer than any answer, so that forged ones
 * cannot use us to multiply traffic. */
#define MAGIC "ECO1"
#define ASK 1
#define ANSWER 2
#define TOKEN_SIZE 8
#define HEADER_SIZE (4 + 1 + TOKEN_SIZE)
#define ASK_SIZE 128

/* The kernel looks up the hardware address of every address we ask, and keeps
 * about 1000 of those at once for three seconds each. Asking faster would
 * overflow that table and disturb other connections. */
#define STEP_MS 20
#define ASKS_PER_STEP 5 /* 250 per second */

#define SEARCH_MS 3000   /* how long one eco_probe_search() lasts */
#define REPEAT_MS 1000   /* broadcast, and ask known devices again */
#define PAUSE_MS 10000   /* between two sweeps */
#define MAX_SWEEPS 4     /* then only repeat, until the search is restarted */
#define MAX_RANGE 16384u /* addresses per network, closest first */
#define MAX_NETS 4
#define MAX_KNOWN 64

struct net {
	uint32_t self, first, last; /* host byte order */
	uint32_t broadcast;         /* 0: none */
	bool sweep;
};

struct eco_probe {
	struct eco_loop *loop;
	const struct eco_config *cfg;
	uint8_t id[ECO_ID_SIZE];
	eco_answer_fn answer;
	void *data;
	struct eco_source sock;
	struct eco_source timer;
	bool pairing;
	uint8_t token[TOKEN_SIZE];
	int64_t until; /* 0: not searching */
	int64_t repeat;
	int64_t next_sweep;
	int sweeps;
	struct net nets[MAX_NETS];
	size_t net_count;
	size_t current;  /* network being swept; net_count when finished */
	uint32_t offset; /* position in it */
	uint32_t known[MAX_KNOWN]; /* everyone who answered */
	size_t known_count;
};

/* ---- asking ---- */

static int ask(struct eco_probe *probe, uint32_t address)
{
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(probe->cfg->port),
				  .sin_addr.s_addr = htonl(address) };
	uint8_t buf[ASK_SIZE] = MAGIC;

	buf[4] = ASK;
	memcpy(buf + 5, probe->token, TOKEN_SIZE);
	if (sendto(probe->sock.fd, buf, sizeof(buf), 0, (struct sockaddr *)&to, sizeof(to)) >= 0)
		return 0;
	/* Full for the moment; any other error only concerns this address. */
	return errno == ENOBUFS || errno == EAGAIN ? -1 : 0;
}

static bool is_private(uint32_t a)
{
	return a >> 24 == 10 || a >> 20 == 0xac1 || a >> 16 == 0xc0a8 || a >> 16 == 0xa9fe;
}

/* Containers and virtual machines have networks too, but no hardware. */
static bool is_hardware(const char *name)
{
	char path[64];
	int n = snprintf(path, sizeof(path), "/sys/class/net/%s/device", name);

	return n > 0 && (size_t)n < sizeof(path) && access(path, F_OK) == 0;
}

static void list_networks(struct eco_probe *probe)
{
	struct ifaddrs *list, *i;
	struct in_addr only = { 0 };
	bool restricted = probe->cfg->listen[0] != '\0';

	probe->net_count = 0;
	if (restricted)
		inet_pton(AF_INET, probe->cfg->listen, &only);
	if (getifaddrs(&list) < 0)
		return;
	for (i = list; i && probe->net_count < MAX_NETS; i = i->ifa_next) {
		struct net *net = &probe->nets[probe->net_count];
		uint32_t self, mask, low, high;
		bool inside;

		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask ||
		    !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_POINTOPOINT))
			continue;
		self = ntohl(((struct sockaddr_in *)(void *)i->ifa_addr)->sin_addr.s_addr);
		mask = ntohl(((struct sockaddr_in *)(void *)i->ifa_netmask)->sin_addr.s_addr);
		/* All of 127.x.x.x is this PC, and only its first address is listed. */
		inside = (i->ifa_flags & IFF_LOOPBACK) ?
			 restricted && (ntohl(only.s_addr) & mask) == (self & mask) :
			 !restricted || ntohl(only.s_addr) == self;
		if (!inside || mask >= 0xfffffffeu)
			continue;
		if (i->ifa_flags & IFF_LOOPBACK)
			self = ntohl(only.s_addr);
		low = (self & mask) + 1;
		high = (self | ~mask) - 1;
		net->self = self;
		net->first = self - low > MAX_RANGE / 2 ? self - MAX_RANGE / 2 : low;
		net->last = high - self > MAX_RANGE / 2 ? self + MAX_RANGE / 2 : high;
		net->broadcast = (i->ifa_flags & IFF_BROADCAST) ? self | ~mask : 0;
		net->sweep = (i->ifa_flags & IFF_LOOPBACK) ||
			     (is_private(self) && is_hardware(i->ifa_name));
		probe->net_count++;
	}
	freeifaddrs(list);
}

/* The next address to ask: one above ours, one below, two above... */
static bool next_target(struct eco_probe *probe, uint32_t *address)
{
	while (probe->current < probe->net_count) {
		const struct net *net = &probe->nets[probe->current];
		uint32_t up = net->last - net->self, down = net->self - net->first;
		uint32_t most = up > down ? up : down;

		while (net->sweep && probe->offset / 2 < most) {
			uint32_t distance = probe->offset / 2 + 1;
			bool above = probe->offset++ % 2 == 0;

			if (distance > (above ? up : down))
				continue;
			*address = above ? net->self + distance : net->self - distance;
			return true;
		}
		probe->current++;
		probe->offset = 0;
	}
	return false;
}

static void set_timer(struct eco_probe *probe, bool on)
{
	struct itimerspec when = { 0 };

	if (on)
		when.it_value.tv_nsec = when.it_interval.tv_nsec = STEP_MS * 1000000L;
	timerfd_settime(probe->timer.fd, 0, &when, NULL);
}

static void on_step(int fd, uint32_t events, void *data)
{
	struct eco_probe *probe = data;
	int64_t now = eco_now_ms();
	uint64_t count;

	(void)events;
	if (read(fd, &count, sizeof(count)) < 0)
		return;
	if (now >= probe->until) {
		probe->until = 0;
		set_timer(probe, false);
		return;
	}
	if (now >= probe->repeat) {
		probe->repeat = now + REPEAT_MS;
		for (size_t i = 0; i < probe->net_count; i++)
			if (probe->nets[i].broadcast)
				ask(probe, probe->nets[i].broadcast);
		for (size_t i = 0; i < probe->known_count; i++)
			ask(probe, probe->known[i]);
	}
	if (probe->current == probe->net_count) { /* between two sweeps */
		if (now < probe->next_sweep || probe->sweeps == MAX_SWEEPS)
			return;
		list_networks(probe);
		probe->current = 0;
		probe->offset = 0;
		probe->sweeps++;
	}
	for (int i = 0; i < ASKS_PER_STEP; i++) {
		size_t current = probe->current;
		uint32_t offset = probe->offset, address;

		if (!next_target(probe, &address)) {
			probe->next_sweep = now + PAUSE_MS;
			return;
		}
		if (ask(probe, address) < 0) { /* try this one again later */
			probe->current = current;
			probe->offset = offset;
			return;
		}
	}
}

void eco_probe_search(struct eco_probe *probe)
{
	int64_t now = eco_now_ms();
	bool running = probe->until != 0;

	probe->until = now + SEARCH_MS;
	if (running || RAND_bytes(probe->token, sizeof(probe->token)) != 1)
		return;
	list_networks(probe);
	probe->current = probe->net_count;
	probe->offset = 0;
	probe->sweeps = 0;
	probe->repeat = 0;
	/* next_sweep stays, so that reopening the menu does not flood. */
	set_timer(probe, true);
}

/* ---- answering ---- */

static void send_answer(struct eco_probe *probe, const uint8_t *token,
			const struct sockaddr_in *to)
{
	uint8_t buf[HEADER_SIZE + ECO_ID_SIZE + 3 + 1 + ECO_NAME_MAX] = MAGIC;
	size_t n = HEADER_SIZE;

	_Static_assert(sizeof(buf) <= ASK_SIZE, "answers must not be longer than questions");
	buf[4] = ANSWER;
	memcpy(buf + 5, token, TOKEN_SIZE);
	memcpy(buf + n, probe->id, ECO_ID_SIZE);
	n += ECO_ID_SIZE;
	buf[n++] = (uint8_t)(probe->cfg->port >> 8);
	buf[n++] = (uint8_t)probe->cfg->port;
	buf[n++] = probe->pairing;
	n += eco_name_encode(probe->pairing ? probe->cfg->name : "", buf + n);
	sendto(probe->sock.fd, buf, n, 0, (const struct sockaddr *)to, sizeof(*to));
}

static void read_answer(struct eco_probe *probe, const uint8_t *buf, size_t len,
			const struct sockaddr_in *from)
{
	struct eco_probe_answer answer = { 0 };
	uint32_t address = ntohl(from->sin_addr.s_addr);
	size_t i;

	if (!probe->until || len < ECO_ID_SIZE + 3)
		return;
	memcpy(answer.id, buf, ECO_ID_SIZE);
	buf += ECO_ID_SIZE;
	answer.port = (uint16_t)(buf[0] << 8 | buf[1]);
	answer.pairing = buf[2] == 1;
	if (answer.port == 0 || memcmp(answer.id, probe->id, ECO_ID_SIZE) == 0 ||
	    !eco_name_decode(answer.name, buf + 3, len - ECO_ID_SIZE - 3) ||
	    !inet_ntop(AF_INET, &from->sin_addr, answer.host, sizeof(answer.host)))
		return;
	for (i = 0; i < probe->known_count && probe->known[i] != address; i++)
		;
	if (i == probe->known_count && i < MAX_KNOWN)
		probe->known[probe->known_count++] = address;
	probe->answer(probe->data, &answer);
}

static void on_packet(int fd, uint32_t events, void *data)
{
	struct eco_probe *probe = data;
	struct sockaddr_in from;
	socklen_t from_len = sizeof(from);
	uint8_t buf[256];
	ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);

	(void)events;
	if (n < HEADER_SIZE || memcmp(buf, MAGIC, 4) != 0)
		return;
	if (buf[4] == ASK && n >= ASK_SIZE)
		send_answer(probe, buf + 5, &from);
	else if (buf[4] == ANSWER && CRYPTO_memcmp(buf + 5, probe->token, TOKEN_SIZE) == 0)
		read_answer(probe, buf + HEADER_SIZE, (size_t)n - HEADER_SIZE, &from);
}

void eco_probe_set_pairing(struct eco_probe *probe, bool pairing)
{
	probe->pairing = pairing;
}

struct eco_probe *eco_probe_new(struct eco_loop *loop, const struct eco_config *cfg,
				const uint8_t id[ECO_ID_SIZE], eco_answer_fn answer, void *data)
{
	struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(cfg->port) };
	struct eco_probe *probe;
	int on = 1;

	if (cfg->listen[0] && inet_pton(AF_INET, cfg->listen, &addr.sin_addr) != 1)
		return NULL; /* IPv6 networks are far too big to go through */
	probe = calloc(1, sizeof(*probe));
	if (!probe)
		return NULL;
	probe->loop = loop;
	probe->cfg = cfg;
	memcpy(probe->id, id, ECO_ID_SIZE);
	probe->answer = answer;
	probe->data = data;
	probe->sock = (struct eco_source){
		.fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0),
		.fn = on_packet, .data = probe,
	};
	probe->timer = (struct eco_source){
		.fd = timerfd_create(CLOCK_BOOTTIME, TFD_NONBLOCK | TFD_CLOEXEC),
		.fn = on_step, .data = probe,
	};
	if (probe->sock.fd < 0 || probe->timer.fd < 0 ||
	    setsockopt(probe->sock.fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on)) < 0 ||
	    bind(probe->sock.fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
	    eco_loop_add(loop, &probe->sock, EPOLLIN) < 0 ||
	    eco_loop_add(loop, &probe->timer, EPOLLIN) < 0) {
		eco_log(ECO_LOG_WARN, "discovery: cannot use UDP port %u: %s", cfg->port,
			strerror(errno));
		eco_probe_free(probe);
		return NULL;
	}
	return probe;
}

void eco_probe_free(struct eco_probe *probe)
{
	if (!probe)
		return;
	/* Closing also removes them from the loop. */
	if (probe->sock.fd >= 0)
		close(probe->sock.fd);
	if (probe->timer.fd >= 0)
		close(probe->timer.fd);
	free(probe);
}
