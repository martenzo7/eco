#ifndef ECO_CONFIG_H
#define ECO_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#include "eco/message.h"

struct eco_config {
	char name[ECO_NAME_MAX + 1]; /* shown to peers; default: hostname */
	char listen[ECO_HOST_MAX];   /* numeric address; empty: every interface */
	uint16_t port;
	bool discovery;              /* announce and find devices nearby */
	bool clipboard;              /* share the clipboard */
	int64_t ping_interval;       /* ms of silence before a ping */
	int64_t ping_timeout;        /* ms of silence before giving up */
};

void eco_config_defaults(struct eco_config *cfg);

/* Reads "key = value" lines; # starts a comment line. Times are in seconds.
 * A missing file is fine unless required. Returns 0, or -1 after logging. */
int eco_config_load(struct eco_config *cfg, const char *path, int required);

#endif
