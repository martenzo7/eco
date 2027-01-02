#ifndef ECO_DISCOVERY_H
#define ECO_DISCOVERY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "eco/config.h"
#include "eco/identity.h"
#include "eco/loop.h"

/* Announces this device on the local network and finds others, with mDNS
 * through the Avahi service. Many shared Wi-Fi networks block that, so a
 * search also asks the addresses of the network directly (probe.h).
 *
 * Anyone on the network can announce anything. What is found here only says
 * where to try: trust comes from the TLS handshake and the pairing code. */
struct eco_discovery;

/* A device that is open for pairing. The name is not verified. */
struct eco_nearby {
	uint8_t id[ECO_ID_SIZE];
	char name[ECO_NAME_MAX + 1];
};

/* Called when a device appears or its address changes. */
typedef void (*eco_found_fn)(void *data, const uint8_t id[ECO_ID_SIZE]);

/* Works, or keeps trying, even if Avahi is not running. NULL: no memory. */
struct eco_discovery *eco_discovery_new(struct eco_loop *loop, const struct eco_config *cfg,
					const uint8_t id[ECO_ID_SIZE], eco_found_fn found,
					void *data);
void eco_discovery_free(struct eco_discovery *disc);

/* Call about once a second: reconnects to Avahi and repeats failed lookups. */
void eco_discovery_tick(struct eco_discovery *disc);

/* Looks harder for the next few seconds. Call again and again while a person
 * is waiting for the result. */
void eco_discovery_search(struct eco_discovery *disc);

/* While pairing, the device name is announced too. */
void eco_discovery_set_pairing(struct eco_discovery *disc, bool pairing);

/* The index-th address of a device, IPv4 first. False if there is none. */
bool eco_discovery_address(const struct eco_discovery *disc, const uint8_t id[ECO_ID_SIZE],
			   size_t index, char host[ECO_HOST_MAX], uint16_t *port);

/* The index-th device that is open for pairing. False if there is none. */
bool eco_discovery_nearby(const struct eco_discovery *disc, size_t index,
			  struct eco_nearby *out);

#endif
