/* Media control and smart audio switching.
 * Placeholder: see the audio milestones in README.md. */
#include "eco/plugin.h"

static enum eco_start_result audio_start(struct eco_ctx *ctx, void **state)
{
	(void)ctx;
	(void)state;
	return ECO_START_UNAVAILABLE;
}

static void audio_stop(void *state)
{
	(void)state;
}

static int audio_on_packet(void *state, struct eco_conn *from, const struct eco_packet *pkt)
{
	(void)state;
	(void)from;
	(void)pkt;
	return -1;
}

const struct eco_plugin eco_plugin_audio = {
	.name = "audio",
	.channel = ECO_CHANNEL_AUDIO,
	.start = audio_start,
	.stop = audio_stop,
	.on_packet = audio_on_packet,
};
