#include "eco/plugin.h"

#include "eco/log.h"

size_t eco_plugins_start(struct eco_plugin_slot *slots, size_t count,
			 struct eco_ctx *ctx)
{
	size_t running = 0;

	for (size_t i = 0; i < count; i++) {
		struct eco_plugin_slot *slot = &slots[i];

		slot->state = NULL;
		slot->running = false;
		switch (slot->plugin->start(ctx, &slot->state)) {
		case ECO_START_OK:
			slot->running = true;
			running++;
			eco_log(ECO_LOG_INFO, "%s: started", slot->plugin->name);
			break;
		case ECO_START_UNAVAILABLE:
			eco_log(ECO_LOG_INFO, "%s: unavailable", slot->plugin->name);
			break;
		case ECO_START_FAILED:
			eco_log(ECO_LOG_ERROR, "%s: failed to start", slot->plugin->name);
			break;
		}
	}
	return running;
}

void eco_plugins_stop(struct eco_plugin_slot *slots, size_t count)
{
	while (count-- > 0) {
		struct eco_plugin_slot *slot = &slots[count];

		if (!slot->running)
			continue;
		slot->running = false;
		slot->plugin->stop(slot->state);
		slot->state = NULL;
	}
}

void eco_plugins_connected(struct eco_plugin_slot *slots, size_t count, struct eco_conn *conn)
{
	for (size_t i = 0; i < count; i++) {
		const struct eco_plugin *plugin = slots[i].plugin;

		if (slots[i].running && plugin->on_connect && conn->state == ECO_CONN_OPEN &&
		    (conn->channels >> plugin->channel & 1))
			plugin->on_connect(slots[i].state, conn);
	}
}

int eco_plugins_dispatch(struct eco_plugin_slot *slots, size_t count,
			 struct eco_conn *from, const struct eco_packet *pkt)
{
	for (size_t i = 0; i < count; i++) {
		if (slots[i].running && slots[i].plugin->channel == pkt->channel)
			return slots[i].plugin->on_packet(slots[i].state, from, pkt);
	}
	return -1;
}
