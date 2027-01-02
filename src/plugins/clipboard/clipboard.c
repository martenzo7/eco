/* Universal clipboard: all connected devices hold the text that was copied
 * last, on any of them.
 *
 * Every device passes a newer text on to its other devices, so this also works
 * if they are not all paired with each other. Versions (wire.h) stop a text
 * from going around in circles. */
#include <stdlib.h>
#include <string.h>

#include "eco/log.h"
#include "eco/plugin.h"
#include "wire.h"
#include "x11.h"

struct clipboard {
	struct eco_ctx *ctx;
	struct x11_clip *x11;
	struct clip_version version;
	char *text; /* the shared text; NULL: none yet */
	size_t len;
};

static void forget(struct clipboard *cb)
{
	if (cb->text)
		explicit_bzero(cb->text, cb->len);
	free(cb->text);
	cb->text = NULL;
	cb->len = 0;
}

static int keep(struct clipboard *cb, const struct clip_version *version, const char *text,
		size_t len)
{
	char *copy = malloc(len);

	if (!copy)
		return -1;
	memcpy(copy, text, len);
	forget(cb);
	cb->text = copy;
	cb->len = len;
	cb->version = *version;
	return 0;
}

/* Sends our text to one device, or to all but one. */
static void share(struct clipboard *cb, struct eco_conn *to, const struct eco_conn *except)
{
	struct eco_packet pkt = { .channel = ECO_CHANNEL_CLIPBOARD, .type = CLIP_TEXT,
				  .length = (uint32_t)(CLIP_HEADER_SIZE + cb->len) };
	uint8_t *buf = malloc(pkt.length);
	size_t sent;

	if (!buf)
		return;
	clip_encode(&cb->version, buf);
	memcpy(buf + CLIP_HEADER_SIZE, cb->text, cb->len);
	pkt.payload = buf;
	if (to)
		sent = eco_conn_send(to, &pkt) == 0;
	else
		sent = eco_net_broadcast(cb->ctx->net, &pkt, except);
	if (sent > 0)
		eco_log(ECO_LOG_DEBUG, "clipboard: sent %zu bytes to %zu devices", cb->len, sent);
	explicit_bzero(buf, pkt.length);
	free(buf);
}

/* Something was copied on this device. */
static void on_copied(void *data, const char *text, size_t len)
{
	struct clipboard *cb = data;
	struct clip_version next = { .counter = cb->version.counter + 1 };

	/* Clipboard managers copy everything again, also what we put there. */
	if (cb->text && cb->len == len && memcmp(cb->text, text, len) == 0)
		return;
	if (!clip_valid_text(text, len))
		return;
	memcpy(next.origin, cb->ctx->id, ECO_ID_SIZE);
	if (keep(cb, &next, text, len) == 0)
		share(cb, NULL, NULL);
}

static int clipboard_on_packet(void *state, struct eco_conn *from, const struct eco_packet *pkt)
{
	struct clipboard *cb = state;
	struct clip_version version;
	const char *text;
	size_t len;
	int order;

	if (clip_decode(pkt, &version, &text, &len) < 0)
		return -1;
	order = clip_compare(&version, &cb->version);
	if (pkt->type == CLIP_STATE) {
		if (order < 0 && cb->text)
			share(cb, from, NULL); /* it missed something */
		return 0;
	}
	if (order <= 0 || keep(cb, &version, text, len) < 0)
		return 0;
	eco_log(ECO_LOG_DEBUG, "clipboard: received %zu bytes", len);
	x11_clip_set(cb->x11, cb->text, cb->len);
	share(cb, NULL, from);
	return 0;
}

/* Both sides say what they have, and the one with the newer text sends it. */
static void clipboard_on_connect(void *state, struct eco_conn *conn)
{
	struct clipboard *cb = state;
	uint8_t buf[CLIP_HEADER_SIZE];
	struct eco_packet pkt = { .channel = ECO_CHANNEL_CLIPBOARD, .type = CLIP_STATE,
				  .length = sizeof(buf), .payload = buf };

	clip_encode(&cb->version, buf);
	eco_conn_send(conn, &pkt);
}

static enum eco_start_result clipboard_start(struct eco_ctx *ctx, void **state)
{
	struct clipboard *cb;

	if (!ctx->cfg->clipboard) {
		eco_log(ECO_LOG_INFO, "clipboard: turned off in the configuration");
		return ECO_START_UNAVAILABLE;
	}
	cb = calloc(1, sizeof(*cb));
	if (!cb)
		return ECO_START_FAILED;
	cb->ctx = ctx;
	cb->x11 = x11_clip_new(ctx->loop, CLIP_TEXT_MAX, on_copied, cb);
	if (!cb->x11) {
		eco_log(ECO_LOG_INFO, "clipboard: cannot use an X11 display (DISPLAY)");
		free(cb);
		return ECO_START_UNAVAILABLE;
	}
	*state = cb;
	return ECO_START_OK;
}

static void clipboard_stop(void *state)
{
	struct clipboard *cb = state;

	x11_clip_free(cb->x11);
	forget(cb);
	free(cb);
}

const struct eco_plugin eco_plugin_clipboard = {
	.name = "clipboard",
	.channel = ECO_CHANNEL_CLIPBOARD,
	.start = clipboard_start,
	.stop = clipboard_stop,
	.on_packet = clipboard_on_packet,
	.on_connect = clipboard_on_connect,
};
