#ifndef ECO_PEERS_H
#define ECO_PEERS_H

#include <stddef.h>
#include <stdint.h>

#include "eco/message.h"
#include "eco/util.h"

#define ECO_PEERS_MAX 64

struct eco_peer {
	uint8_t id[ECO_ID_SIZE];
	char name[ECO_NAME_MAX + 1];
	/* Where to dial, or an empty host if this peer dials us. */
	char host[ECO_HOST_MAX];
	uint16_t port;
	/* Reconnect state, not saved. */
	int64_t next_dial;
	int64_t backoff;
	int64_t offline_since;
	size_t attempt; /* which of its addresses to try next */
};

/* The trusted devices, saved to disk on every change. */
struct eco_peers {
	char path[ECO_PATH_MAX];
	struct eco_peer list[ECO_PEERS_MAX];
	size_t count;
};

/* A missing file means no peers; a malformed one is an error. */
int eco_peers_load(struct eco_peers *peers, const char *path);
struct eco_peer *eco_peers_find(struct eco_peers *peers, const uint8_t id[ECO_ID_SIZE]);

/* Adds or updates a peer. A NULL host keeps any address already known.
 * On failure the list is unchanged. Both return 0, or -1 with errno set. */
int eco_peers_add(struct eco_peers *peers, const uint8_t id[ECO_ID_SIZE],
		  const char *name, const char *host, uint16_t port);
int eco_peers_remove(struct eco_peers *peers, const uint8_t id[ECO_ID_SIZE]);

#endif
