#ifndef ECO_PLUGIN_H
#define ECO_PLUGIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "eco/conn.h"
#include "eco/loop.h"
#include "eco/net.h"
#include "eco/packet.h"

/* Services the core offers to plugins. */
struct eco_ctx {
	struct eco_loop *loop;
	struct eco_net *net; /* for eco_net_broadcast() */
	const struct eco_config *cfg;
	const uint8_t *id; /* of this device, ECO_ID_SIZE bytes */
};

enum eco_start_result {
	ECO_START_OK,
	ECO_START_UNAVAILABLE, /* not supported here; the daemon carries on */
	ECO_START_FAILED,      /* real error; the daemon carries on without it */
};

struct eco_plugin {
	const char *name;
	uint8_t channel;
	/* On OK, *state is passed to the other callbacks. On any other result
	 * the plugin must have released everything itself. */
	enum eco_start_result (*start)(struct eco_ctx *ctx, void **state);
	void (*stop)(void *state);
	/* Payloads come from a remote device: validate everything.
	 * Answer with eco_conn_send(from, ...), but do not keep the pointer.
	 * Return 0, or -1 if the packet was malformed, which disconnects. */
	int (*on_packet)(void *state, struct eco_conn *from, const struct eco_packet *pkt);
	/* A device that runs this plugin as well has connected. May be NULL. */
	void (*on_connect)(void *state, struct eco_conn *conn);
};

/* One per plugin, filled in by the host. */
struct eco_plugin_slot {
	const struct eco_plugin *plugin;
	void *state;
	bool running;
};

/* Built-in plugins, compiled into the daemon. */
extern const struct eco_plugin *const eco_builtin_plugins[];
extern const size_t eco_builtin_plugin_count;

/* Returns how many plugins are running. */
size_t eco_plugins_start(struct eco_plugin_slot *slots, size_t count,
			 struct eco_ctx *ctx);
void eco_plugins_stop(struct eco_plugin_slot *slots, size_t count);

void eco_plugins_connected(struct eco_plugin_slot *slots, size_t count, struct eco_conn *conn);

/* Returns the plugin's result, or -1 if no running plugin owns the channel. */
int eco_plugins_dispatch(struct eco_plugin_slot *slots, size_t count,
			 struct eco_conn *from, const struct eco_packet *pkt);

#endif
