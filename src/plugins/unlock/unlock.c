/* Unlock the PC from a paired phone.
 * Placeholder: see the unlock milestones in README.md. */
#include "eco/plugin.h"

static enum eco_start_result unlock_start(struct eco_ctx *ctx, void **state)
{
	(void)ctx;
	(void)state;
	return ECO_START_UNAVAILABLE;
}

static void unlock_stop(void *state)
{
	(void)state;
}

static int unlock_on_packet(void *state, struct eco_conn *from, const struct eco_packet *pkt)
{
	(void)state;
	(void)from;
	(void)pkt;
	return -1;
}

const struct eco_plugin eco_plugin_unlock = {
	.name = "unlock",
	.channel = ECO_CHANNEL_UNLOCK,
	.start = unlock_start,
	.stop = unlock_stop,
	.on_packet = unlock_on_packet,
};
