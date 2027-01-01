/* Universal clipboard.
 * Placeholder: see the clipboard milestones in README.md. */
#include "eco/plugin.h"

static enum eco_start_result clipboard_start(struct eco_ctx *ctx, void **state)
{
	(void)ctx;
	(void)state;
	return ECO_START_UNAVAILABLE;
}

static void clipboard_stop(void *state)
{
	(void)state;
}

static int clipboard_on_packet(void *state, struct eco_conn *from, const struct eco_packet *pkt)
{
	(void)state;
	(void)from;
	(void)pkt;
	return -1;
}

const struct eco_plugin eco_plugin_clipboard = {
	.name = "clipboard",
	.channel = ECO_CHANNEL_CLIPBOARD,
	.start = clipboard_start,
	.stop = clipboard_stop,
	.on_packet = clipboard_on_packet,
};
