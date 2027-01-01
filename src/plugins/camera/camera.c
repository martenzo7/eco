/* Phone camera as a Linux webcam.
 * Placeholder: see the camera milestones in README.md. */
#include "eco/plugin.h"

static enum eco_start_result camera_start(struct eco_ctx *ctx, void **state)
{
	(void)ctx;
	(void)state;
	return ECO_START_UNAVAILABLE;
}

static void camera_stop(void *state)
{
	(void)state;
}

static int camera_on_packet(void *state, struct eco_conn *from, const struct eco_packet *pkt)
{
	(void)state;
	(void)from;
	(void)pkt;
	return -1;
}

const struct eco_plugin eco_plugin_camera = {
	.name = "camera",
	.channel = ECO_CHANNEL_CAMERA,
	.start = camera_start,
	.stop = camera_stop,
	.on_packet = camera_on_packet,
};
