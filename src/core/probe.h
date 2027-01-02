#ifndef ECO_PROBE_H
#define ECO_PROBE_H

#include <stdbool.h>
#include <stdint.h>

#include "eco/config.h"
#include "eco/identity.h"
#include "eco/loop.h"

/* Finds devices on networks that block mDNS, by asking addresses directly
 * over UDP. Every device answers; only a person looking for one makes it ask.
 * Like mDNS, answers are not trusted. */
struct eco_probe;

struct eco_probe_answer {
	uint8_t id[ECO_ID_SIZE];
	char host[ECO_HOST_MAX];
	uint16_t port;
	bool pairing;
	char name[ECO_NAME_MAX + 1]; /* only while pairing */
};

typedef void (*eco_answer_fn)(void *data, const struct eco_probe_answer *answer);

/* Returns NULL after logging. */
struct eco_probe *eco_probe_new(struct eco_loop *loop, const struct eco_config *cfg,
				const uint8_t id[ECO_ID_SIZE], eco_answer_fn answer, void *data);
void eco_probe_free(struct eco_probe *probe);
void eco_probe_set_pairing(struct eco_probe *probe, bool pairing);

/* Searches for the next few seconds. Call again and again to continue. */
void eco_probe_search(struct eco_probe *probe);

#endif
