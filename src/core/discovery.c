#include "eco/discovery.h"

#include <avahi-client/client.h>
#include <avahi-client/lookup.h>
#include <avahi-client/publish.h>
#include <avahi-common/alternative.h>
#include <avahi-common/error.h>
#include <avahi-common/malloc.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "avahi_loop.h"
#include "eco/log.h"
#include "eco/util.h"
#include "probe.h"

#define SERVICE "_eco._tcp"
#define MAX_ENTRIES 128 /* against floods of fake announcements */
#define RETRY_MS 10000
#define ANSWER_MS 5000 /* how long an answer to a probe counts */

/* One announcement, on one interface and IP version; or, if service is NULL,
 * one answer to a probe. */
struct entry {
	struct entry *next;
	struct eco_discovery *disc;
	AvahiIfIndex iface;
	AvahiProtocol proto;
	char *service;
	char *domain;
	AvahiServiceResolver *resolver; /* kept, as it also reports changes */
	int64_t retry;
	int64_t expires; /* answers only */
	bool resolved; /* the rest is valid */
	bool pairing;
	uint8_t id[ECO_ID_SIZE];
	char name[ECO_NAME_MAX + 1];
	char host[ECO_HOST_MAX];
	uint16_t port;
};

struct eco_discovery {
	const struct eco_config *cfg;
	uint8_t id[ECO_ID_SIZE];
	eco_found_fn found;
	void *data;
	AvahiPoll poll;
	AvahiClient *client;
	AvahiEntryGroup *group;
	AvahiServiceBrowser *browser;
	char *service;
	bool pairing;
	bool broken; /* start over at the next tick */
	bool warned;
	int64_t retry;
	struct eco_probe *probe; /* NULL if it cannot be used */
	struct entry *entries;
	size_t count;
};

static void warn(struct eco_discovery *disc, const char *what, int error)
{
	eco_log(disc->warned ? ECO_LOG_DEBUG : ECO_LOG_WARN, "discovery: %s: %s", what,
		avahi_strerror(error));
	disc->warned = true;
}

/* ---- announcing ---- */

/* If we only listen on one address, announce only on its interface. */
static AvahiIfIndex announce_interface(const char *listen)
{
	struct ifaddrs *list, *i;
	AvahiIfIndex found = AVAHI_IF_UNSPEC;
	char host[NI_MAXHOST];

	if (!*listen || getifaddrs(&list) < 0)
		return AVAHI_IF_UNSPEC;
	for (i = list; i && found == AVAHI_IF_UNSPEC; i = i->ifa_next) {
		socklen_t len;

		if (!i->ifa_addr)
			continue;
		if (i->ifa_addr->sa_family == AF_INET)
			len = sizeof(struct sockaddr_in);
		else if (i->ifa_addr->sa_family == AF_INET6)
			len = sizeof(struct sockaddr_in6);
		else
			continue;
		if (getnameinfo(i->ifa_addr, len, host, sizeof(host), NULL, 0, NI_NUMERICHOST) == 0 &&
		    strcmp(host, listen) == 0)
			found = (AvahiIfIndex)if_nametoindex(i->ifa_name);
	}
	freeifaddrs(list);
	return found;
}

static AvahiStringList *make_txt(const struct eco_discovery *disc)
{
	char id[2 * ECO_ID_SIZE + 1];
	AvahiStringList *txt;

	eco_hex_encode(disc->id, sizeof(disc->id), id);
	txt = avahi_string_list_add_pair(NULL, "id", id);
	if (disc->pairing) {
		txt = avahi_string_list_add_pair(txt, "pair", "1");
		txt = avahi_string_list_add_pair(txt, "name", disc->cfg->name);
	}
	return txt;
}

static void on_group(AvahiEntryGroup *group, AvahiEntryGroupState state, void *data);

static void announce(struct eco_discovery *disc, AvahiClient *client)
{
	AvahiStringList *txt = make_txt(disc);
	AvahiIfIndex iface = announce_interface(disc->cfg->listen);
	int err;

	if (!disc->group)
		disc->group = avahi_entry_group_new(client, on_group, disc);
	if (!disc->group) {
		warn(disc, "cannot announce", avahi_client_errno(client));
		avahi_string_list_free(txt);
		return;
	}
	if (avahi_entry_group_is_empty(disc->group)) {
		err = avahi_entry_group_add_service_strlst(
			disc->group, iface, AVAHI_PROTO_UNSPEC, 0, disc->service, SERVICE,
			NULL, NULL, disc->cfg->port, txt);
		if (err >= 0)
			err = avahi_entry_group_commit(disc->group);
	} else {
		err = avahi_entry_group_update_service_txt_strlst(
			disc->group, iface, AVAHI_PROTO_UNSPEC, 0, disc->service, SERVICE,
			NULL, txt);
	}
	avahi_string_list_free(txt);
	if (err < 0)
		warn(disc, "cannot announce", err);
}

static void on_group(AvahiEntryGroup *group, AvahiEntryGroupState state, void *data)
{
	struct eco_discovery *disc = data;

	disc->group = group; /* can run before avahi_entry_group_new returns */
	if (state == AVAHI_ENTRY_GROUP_COLLISION) {
		char *other = avahi_alternative_service_name(disc->service);

		if (!other)
			return;
		avahi_free(disc->service);
		disc->service = other;
		avahi_entry_group_reset(group);
		announce(disc, avahi_entry_group_get_client(group));
	} else if (state == AVAHI_ENTRY_GROUP_FAILURE) {
		warn(disc, "cannot announce",
		     avahi_client_errno(avahi_entry_group_get_client(group)));
	}
}

/* ---- finding ---- */

static bool get_txt(AvahiStringList *txt, const char *key, char *out, size_t cap)
{
	AvahiStringList *item = avahi_string_list_find(txt, key);
	char *value = NULL;
	size_t size = 0;
	bool ok;

	if (!item || avahi_string_list_get_pair(item, NULL, &value, &size) < 0 || !value)
		return false;
	ok = size < cap && !memchr(value, '\0', size);
	if (ok) {
		memcpy(out, value, size);
		out[size] = '\0';
	}
	avahi_free(value);
	return ok;
}

static void on_resolved(AvahiServiceResolver *resolver, AvahiIfIndex iface, AvahiProtocol proto,
			AvahiResolverEvent event, const char *service, const char *type,
			const char *domain, const char *host_name, const AvahiAddress *addr,
			uint16_t port, AvahiStringList *txt, AvahiLookupResultFlags flags,
			void *data)
{
	struct entry *e = data;
	struct eco_discovery *disc = e->disc;
	char id[2 * ECO_ID_SIZE + 1], flag[2], address[AVAHI_ADDRESS_STR_MAX];

	(void)proto;
	(void)service;
	(void)type;
	(void)domain;
	(void)host_name;
	(void)flags;
	e->resolved = false;
	if (event != AVAHI_RESOLVER_FOUND) {
		avahi_service_resolver_free(resolver);
		e->resolver = NULL;
		e->retry = eco_now_ms() + RETRY_MS;
		return;
	}
	if (port == 0 || !get_txt(txt, "id", id, sizeof(id)) ||
	    eco_hex_decode(id, e->id, sizeof(e->id)) < 0 ||
	    memcmp(e->id, disc->id, sizeof(e->id)) == 0)
		return;
	avahi_address_snprint(address, sizeof(address), addr);
	/* Link-local IPv6 addresses only mean something with an interface. */
	if (addr->proto == AVAHI_PROTO_INET6 && strncasecmp(address, "fe80:", 5) == 0)
		snprintf(e->host, sizeof(e->host), "%s%%%d", address, iface);
	else
		snprintf(e->host, sizeof(e->host), "%s", address);
	e->port = port;
	e->pairing = get_txt(txt, "pair", flag, sizeof(flag)) && flag[0] == '1' &&
		     get_txt(txt, "name", e->name, sizeof(e->name));
	if (e->pairing)
		eco_clean_name(e->name);
	e->resolved = true;
	disc->found(disc->data, e->id);
}

static void resolve(struct entry *e, AvahiClient *client)
{
	e->resolver = avahi_service_resolver_new(client, e->iface, e->proto, e->service, SERVICE,
						 e->domain, e->proto, 0, on_resolved, e);
	if (!e->resolver)
		e->retry = eco_now_ms() + RETRY_MS;
}

static void entry_free(struct entry *e)
{
	if (e->resolver)
		avahi_service_resolver_free(e->resolver);
	free(e->service);
	free(e->domain);
	free(e);
}

static void on_browse(AvahiServiceBrowser *browser, AvahiIfIndex iface, AvahiProtocol proto,
		      AvahiBrowserEvent event, const char *service, const char *type,
		      const char *domain, AvahiLookupResultFlags flags, void *data)
{
	struct eco_discovery *disc = data;
	AvahiClient *client = avahi_service_browser_get_client(browser);
	struct entry **link = &disc->entries;
	struct entry *e;

	(void)type;
	(void)flags;
	if (event == AVAHI_BROWSER_FAILURE) {
		warn(disc, "cannot search", avahi_client_errno(client));
		disc->broken = true;
		return;
	}
	if (event != AVAHI_BROWSER_NEW && event != AVAHI_BROWSER_REMOVE)
		return;
	while ((e = *link) && (!e->service || e->iface != iface || e->proto != proto ||
			       strcmp(e->service, service) || strcmp(e->domain, domain)))
		link = &e->next;
	if (event == AVAHI_BROWSER_REMOVE) {
		if (e) {
			*link = e->next;
			disc->count--;
			entry_free(e);
		}
		return;
	}
	if (e || disc->count >= MAX_ENTRIES || !(e = calloc(1, sizeof(*e))))
		return;
	e->disc = disc;
	e->iface = iface;
	e->proto = proto;
	e->service = strdup(service);
	e->domain = strdup(domain);
	if (!e->service || !e->domain) {
		entry_free(e);
		return;
	}
	e->next = disc->entries;
	disc->entries = e;
	disc->count++;
	resolve(e, client);
}

static void on_answer(void *data, const struct eco_probe_answer *answer)
{
	struct eco_discovery *disc = data;
	struct entry *e = disc->entries;
	bool changed;

	while (e && (e->service || memcmp(e->id, answer->id, ECO_ID_SIZE) != 0 ||
		     strcmp(e->host, answer->host) != 0))
		e = e->next;
	changed = !e || e->port != answer->port;
	if (!e) {
		if (disc->count >= MAX_ENTRIES || !(e = calloc(1, sizeof(*e))))
			return;
		e->disc = disc;
		e->next = disc->entries;
		disc->entries = e;
		disc->count++;
	}
	memcpy(e->id, answer->id, ECO_ID_SIZE);
	strcpy(e->host, answer->host);
	strcpy(e->name, answer->name);
	e->port = answer->port;
	e->pairing = answer->pairing;
	e->resolved = true;
	e->expires = eco_now_ms() + ANSWER_MS;
	if (changed)
		disc->found(disc->data, e->id);
}

/* Removes what came from Avahi, or the answers that are too old. */
static void drop_entries(struct eco_discovery *disc, bool from_avahi, int64_t now)
{
	struct entry **link = &disc->entries;

	while (*link) {
		struct entry *e = *link;

		if (from_avahi ? !e->service : e->service || now < e->expires) {
			link = &e->next;
			continue;
		}
		*link = e->next;
		disc->count--;
		entry_free(e);
	}
}

/* ---- connection to Avahi ---- */

static void on_client(AvahiClient *client, AvahiClientState state, void *data)
{
	struct eco_discovery *disc = data;

	switch (state) {
	case AVAHI_CLIENT_S_RUNNING:
		announce(disc, client);
		if (!disc->browser)
			disc->browser = avahi_service_browser_new(client, AVAHI_IF_UNSPEC,
								  AVAHI_PROTO_UNSPEC, SERVICE, NULL,
								  0, on_browse, disc);
		if (!disc->browser) {
			warn(disc, "cannot search", avahi_client_errno(client));
			disc->broken = true;
		}
		break;
	case AVAHI_CLIENT_S_REGISTERING: /* the host name is changing */
	case AVAHI_CLIENT_S_COLLISION:
		if (disc->group)
			avahi_entry_group_reset(disc->group);
		break;
	case AVAHI_CLIENT_FAILURE: /* e.g. Avahi was restarted */
		warn(disc, "lost Avahi", avahi_client_errno(client));
		disc->broken = true;
		break;
	case AVAHI_CLIENT_CONNECTING:
		break;
	}
}

static void disconnect(struct eco_discovery *disc)
{
	drop_entries(disc, true, 0);
	if (disc->client)
		avahi_client_free(disc->client); /* with its group and browser */
	disc->client = NULL;
	disc->group = NULL;
	disc->browser = NULL;
	disc->broken = false;
}

static void connect_avahi(struct eco_discovery *disc)
{
	int err = 0;

	/* NO_FAIL waits for the service if it is not running yet. */
	disc->client = avahi_client_new(&disc->poll, AVAHI_CLIENT_NO_FAIL, on_client, disc, &err);
	if (!disc->client) {
		disconnect(disc);
		warn(disc, "no connection to Avahi", err);
	}
	disc->retry = eco_now_ms() + RETRY_MS;
}

struct eco_discovery *eco_discovery_new(struct eco_loop *loop, const struct eco_config *cfg,
					const uint8_t id[ECO_ID_SIZE], eco_found_fn found,
					void *data)
{
	struct eco_discovery *disc = calloc(1, sizeof(*disc));
	char hex[17];

	if (!disc)
		return NULL;
	disc->cfg = cfg;
	disc->found = found;
	disc->data = data;
	memcpy(disc->id, id, ECO_ID_SIZE);
	eco_hex_encode(id, 8, hex);
	disc->service = avahi_strdup_printf("eco-%s", hex);
	if (!disc->service) {
		free(disc);
		return NULL;
	}
	eco_avahi_loop_init(&disc->poll, loop);
	connect_avahi(disc);
	disc->probe = eco_probe_new(loop, cfg, id, on_answer, disc);
	return disc;
}

void eco_discovery_free(struct eco_discovery *disc)
{
	if (!disc)
		return;
	disconnect(disc);
	drop_entries(disc, false, INT64_MAX);
	eco_probe_free(disc->probe);
	avahi_free(disc->service);
	free(disc);
}

void eco_discovery_tick(struct eco_discovery *disc)
{
	int64_t now = eco_now_ms();

	drop_entries(disc, false, now);
	if (disc->broken)
		disconnect(disc);
	if (!disc->client) {
		if (now >= disc->retry)
			connect_avahi(disc);
		return;
	}
	for (struct entry *e = disc->entries; e; e = e->next)
		if (e->service && !e->resolver && now >= e->retry)
			resolve(e, disc->client);
}

void eco_discovery_search(struct eco_discovery *disc)
{
	if (disc->probe)
		eco_probe_search(disc->probe);
}

void eco_discovery_set_pairing(struct eco_discovery *disc, bool pairing)
{
	if (disc->pairing == pairing)
		return;
	disc->pairing = pairing;
	if (disc->probe)
		eco_probe_set_pairing(disc->probe, pairing);
	if (disc->client && !disc->broken &&
	    avahi_client_get_state(disc->client) == AVAHI_CLIENT_S_RUNNING)
		announce(disc, disc->client);
}

bool eco_discovery_address(const struct eco_discovery *disc, const uint8_t id[ECO_ID_SIZE],
			   size_t index, char host[ECO_HOST_MAX], uint16_t *port)
{
	for (int v6 = 0; v6 < 2; v6++) {
		for (const struct entry *e = disc->entries; e; e = e->next) {
			if (!e->resolved || memcmp(e->id, id, ECO_ID_SIZE) != 0 ||
			    (strchr(e->host, ':') != NULL) != v6 || index-- > 0)
				continue;
			strcpy(host, e->host);
			*port = e->port;
			return true;
		}
	}
	return false;
}

bool eco_discovery_nearby(const struct eco_discovery *disc, size_t index, struct eco_nearby *out)
{
	for (const struct entry *e = disc->entries; e; e = e->next) {
		const struct entry *dup = disc->entries;

		if (!e->resolved || !e->pairing)
			continue;
		/* The same device shows up once per interface and IP version. */
		while (dup != e && !(dup->resolved && dup->pairing &&
				     memcmp(dup->id, e->id, ECO_ID_SIZE) == 0))
			dup = dup->next;
		if (dup != e || index-- > 0)
			continue;
		memcpy(out->id, e->id, ECO_ID_SIZE);
		strcpy(out->name, e->name);
		return true;
	}
	return false;
}
