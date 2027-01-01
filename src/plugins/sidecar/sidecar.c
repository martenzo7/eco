/* Tablet as a second monitor.
 * Placeholder: see the sidecar milestones in README.md. */
#include "eco/plugin.h"

static enum eco_start_result sidecar_start(struct eco_ctx *ctx, void **state)
{
	(void)ctx;
	(void)state;
	return ECO_START_UNAVAILABLE;
}

static void sidecar_stop(void *state)
{
	(void)state;
}

static int sidecar_on_packet(void *state, struct eco_conn *from, const struct eco_packet *pkt)
{
	(void)state;
	(void)from;
	(void)pkt;
	return -1;
}

const struct eco_plugin eco_plugin_sidecar = {
	.name = "sidecar",
	.channel = ECO_CHANNEL_SIDECAR,
	.start = sidecar_start,
	.stop = sidecar_stop,
	.on_packet = sidecar_on_packet,
};
