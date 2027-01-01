/* Phone screen mirroring and control.
 * Placeholder: see the mirror milestones in README.md. */
#include "eco/plugin.h"

static enum eco_start_result mirror_start(struct eco_ctx *ctx, void **state)
{
	(void)ctx;
	(void)state;
	return ECO_START_UNAVAILABLE;
}

static void mirror_stop(void *state)
{
	(void)state;
}

static int mirror_on_packet(void *state, struct eco_conn *from, const struct eco_packet *pkt)
{
	(void)state;
	(void)from;
	(void)pkt;
	return -1;
}

const struct eco_plugin eco_plugin_mirror = {
	.name = "mirror",
	.channel = ECO_CHANNEL_MIRROR,
	.start = mirror_start,
	.stop = mirror_stop,
	.on_packet = mirror_on_packet,
};
