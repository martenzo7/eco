#ifndef ECO_NET_H
#define ECO_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "eco/config.h"
#include "eco/conn.h"
#include "eco/discovery.h"
#include "eco/peers.h"

struct eco_plugin_slot;
struct eco_net;

enum eco_join_status { ECO_JOIN_NONE, ECO_JOIN_PENDING, ECO_JOIN_OK, ECO_JOIN_FAILED };

/* Everything passed in must outlive the returned object. */
struct eco_net *eco_net_new(struct eco_loop *loop, const struct eco_config *cfg,
			    const struct eco_identity *ident, struct eco_peers *peers,
			    struct eco_plugin_slot *slots, size_t slot_count);
/* Starts listening and dialing. Returns 0, or -1 after logging. */
int eco_net_start(struct eco_net *net);
void eco_net_free(struct eco_net *net);

/* For plugins: sends to every connected peer that runs pkt->channel, other than
 * except (may be NULL).
 * Returns how many accepted it. Use eco_conn_send() to answer one peer. */
size_t eco_net_broadcast(struct eco_net *net, const struct eco_packet *pkt,
			 const struct eco_conn *except);

/* Opens a two-minute window in which one new device may pair, and announces it
 * nearby. Returns 0 or -1. */
int eco_net_open_pairing(struct eco_net *net);
/* Ends any pairing in progress, in both directions. */
void eco_net_cancel_pairing(struct eco_net *net);
/* Looks for devices harder; repeat it while a person is waiting. */
void eco_net_search(struct eco_net *net);
/* The index-th device nearby that is open for pairing. */
bool eco_net_nearby(const struct eco_net *net, size_t index, struct eco_nearby *out);
/* Starts pairing with one of those. The result arrives later. */
int eco_net_pair_with(struct eco_net *net, const uint8_t id[ECO_ID_SIZE]);

/* The code to compare, in the given direction (joining: we chose the device).
 * Returns NULL if there is none at the moment. */
const struct eco_conn *eco_net_code(const struct eco_net *net, bool joining);
/* The answer of the person here. Returns -1 if there is nothing to confirm. */
int eco_net_confirm(struct eco_net *net, bool same);

/* Opens the same window, and writes a link that works without discovery. host may be NULL to detect this PC's address. */
int eco_net_pair(struct eco_net *net, const char *host, char *uri, size_t cap);
/* Seconds left in that window, or 0 if it is closed. *paired tells whether a
 * device used the latest link. */
int eco_net_pair_status(const struct eco_net *net, bool *paired);
/* Pairs with the device that made the link. The result arrives later. */
int eco_net_join(struct eco_net *net, const char *uri);
enum eco_join_status eco_net_join_status(const struct eco_net *net);
/* Forgets a peer and disconnects it. Returns 0, or -1 with errno set. */
int eco_net_forget(struct eco_net *net, const uint8_t id[ECO_ID_SIZE]);
bool eco_net_connected(const struct eco_net *net, const uint8_t id[ECO_ID_SIZE]);

#endif
