#include "x11.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <xcb/xcb.h>
#include <xcb/xfixes.h>

#include "eco/log.h"

/* X11 has no stored clipboard. The program that copied something owns the
 * "selection", and others ask it for the contents, in a format of their
 * choice. The answer arrives as a property on the window of the one asking. */

enum {
	A_CLIPBOARD,
	A_TARGETS,
	A_INCR,
	A_UTF8,
	A_UTF8_MIME,
	A_TEXT_MIME,
	A_SECRET,
	A_ECO_TARGETS,
	A_ECO_TEXT,
	ATOM_COUNT
};

static const char *const atom_names[ATOM_COUNT] = {
	[A_CLIPBOARD] = "CLIPBOARD",
	[A_TARGETS] = "TARGETS",
	[A_INCR] = "INCR",
	[A_UTF8] = "UTF8_STRING",
	[A_UTF8_MIME] = "text/plain;charset=utf-8",
	[A_TEXT_MIME] = "text/plain",
	[A_SECRET] = "x-kde-passwordManagerHint", /* not only KDE: also KeePassXC etc. */
	[A_ECO_TARGETS] = "ECO_TARGETS",
	[A_ECO_TEXT] = "ECO_TEXT",
};

enum stage {
	IDLE,
	WAIT_TARGETS, /* asked which formats there are */
	WAIT_TEXT,    /* asked for the text */
	WAIT_PARTS,   /* long text arrives in pieces */
};

struct x11_clip {
	struct eco_loop *loop;
	struct eco_source src;
	xcb_connection_t *x;
	xcb_window_t window;
	xcb_atom_t atoms[ATOM_COUNT];
	uint8_t xfixes_event;
	size_t max;
	x11_copied_fn copied;
	void *data;

	/* what we offer, if we own the clipboard */
	char *own;
	size_t own_len;
	unsigned claims; /* times we took it that the server has not reported */

	/* what we are fetching */
	enum stage stage;
	xcb_timestamp_t time; /* of the request, to recognise late answers */
	char *parts;
	size_t parts_len;
};

static void wipe(char **text, size_t *len)
{
	if (*text)
		explicit_bzero(*text, *len);
	free(*text);
	*text = NULL;
	*len = 0;
}

static void stop_fetching(struct x11_clip *c)
{
	wipe(&c->parts, &c->parts_len);
	c->stage = IDLE;
}

/* ---- fetching what others copied ---- */

static void request(struct x11_clip *c, int target, int property, enum stage next)
{
	xcb_delete_property(c->x, c->window, c->atoms[property]);
	xcb_convert_selection(c->x, c->window, c->atoms[A_CLIPBOARD], c->atoms[target],
			      c->atoms[property], c->time);
	c->stage = next;
}

/* Takes a property off our window. Returns NULL if missing or too long. */
static xcb_get_property_reply_t *take(struct x11_clip *c, int property)
{
	xcb_get_property_reply_t *reply = xcb_get_property_reply(c->x,
		xcb_get_property(c->x, 1, c->window, c->atoms[property], XCB_ATOM_ANY, 0,
				 (uint32_t)(c->max / 4 + 1)), NULL);

	if (reply && reply->bytes_after > 0) { /* then it was not deleted */
		xcb_delete_property(c->x, c->window, c->atoms[property]);
		eco_log(ECO_LOG_INFO, "clipboard: the copied text is too long to share");
		free(reply);
		return NULL;
	}
	return reply;
}

static void deliver(struct x11_clip *c, const void *text, size_t len)
{
	if (len > c->max)
		eco_log(ECO_LOG_INFO, "clipboard: the copied text is too long to share");
	else if (len > 0)
		c->copied(c->data, text, len);
	stop_fetching(c);
}

static void on_owner(struct x11_clip *c, const xcb_xfixes_selection_notify_event_t *e)
{
	if (e->selection != c->atoms[A_CLIPBOARD])
		return;
	if (e->owner == c->window) {
		if (c->claims > 0)
			c->claims--;
		return;
	}
	/* We have taken the clipboard since then, so this is out of date. */
	if (c->claims > 0)
		return;
	stop_fetching(c);
	if (e->owner == XCB_NONE)
		return;
	c->time = e->timestamp;
	request(c, A_TARGETS, A_ECO_TARGETS, WAIT_TARGETS);
}

static void on_targets(struct x11_clip *c)
{
	xcb_get_property_reply_t *reply = take(c, A_ECO_TARGETS);
	bool text = false, secret = false;

	if (reply && reply->format == 32) {
		const xcb_atom_t *list = xcb_get_property_value(reply);
		int count = xcb_get_property_value_length(reply) / 4;

		for (int i = 0; i < count; i++) {
			text = text || list[i] == c->atoms[A_UTF8];
			secret = secret || list[i] == c->atoms[A_SECRET];
		}
	}
	free(reply);
	if (secret)
		eco_log(ECO_LOG_DEBUG, "clipboard: not sharing a password");
	if (text && !secret)
		request(c, A_UTF8, A_ECO_TEXT, WAIT_TEXT);
	else
		stop_fetching(c);
}

static void on_text(struct x11_clip *c)
{
	xcb_get_property_reply_t *reply = take(c, A_ECO_TEXT);

	if (!reply) {
		stop_fetching(c);
	} else if (reply->type == c->atoms[A_INCR]) {
		c->stage = WAIT_PARTS; /* deleting the property starts it */
	} else if (reply->format == 8) {
		deliver(c, xcb_get_property_value(reply),
			(size_t)xcb_get_property_value_length(reply));
	} else {
		stop_fetching(c);
	}
	free(reply);
}

static void on_part(struct x11_clip *c)
{
	xcb_get_property_reply_t *reply = take(c, A_ECO_TEXT);
	size_t len = reply && reply->format == 8 ?
		     (size_t)xcb_get_property_value_length(reply) : 0;
	char *parts;

	if (!reply) {
		stop_fetching(c);
	} else if (len == 0) { /* an empty part marks the end */
		deliver(c, c->parts, c->parts_len);
	} else if (len > c->max - c->parts_len) {
		deliver(c, NULL, c->max + 1); /* reports that it is too long */
	} else {
		parts = realloc(c->parts, c->parts_len + len);
		if (parts) {
			memcpy(parts + c->parts_len, xcb_get_property_value(reply), len);
			c->parts = parts;
			c->parts_len += len;
		} else {
			stop_fetching(c);
		}
	}
	free(reply);
}

static void on_answer(struct x11_clip *c, const xcb_selection_notify_event_t *e)
{
	if (e->requestor != c->window || e->time != c->time)
		return;
	if (e->property == XCB_NONE)
		stop_fetching(c);
	else if (c->stage == WAIT_TARGETS && e->target == c->atoms[A_TARGETS])
		on_targets(c);
	else if (c->stage == WAIT_TEXT && e->target == c->atoms[A_UTF8])
		on_text(c);
}

/* ---- answering others ---- */

static void on_request(struct x11_clip *c, const xcb_selection_request_event_t *e)
{
	/* Old programs leave the property out and expect the target's name. */
	xcb_atom_t property = e->property != XCB_NONE ? e->property : e->target;
	xcb_selection_notify_event_t answer = {
		.response_type = XCB_SELECTION_NOTIFY,
		.time = e->time,
		.requestor = e->requestor,
		.selection = e->selection,
		.target = e->target,
		.property = property,
	};
	const xcb_atom_t targets[] = { c->atoms[A_TARGETS], c->atoms[A_UTF8],
				       c->atoms[A_UTF8_MIME], c->atoms[A_TEXT_MIME] };
	/* Current servers take 16 MiB at once, so parts are not needed here. */
	bool fits = c->own_len / 4 + 64 < xcb_get_maximum_request_length(c->x);
	char event[32] = { 0 }; /* X11 always sends 32 bytes */

	if (c->own && e->selection == c->atoms[A_CLIPBOARD] && e->target == targets[0])
		xcb_change_property(c->x, XCB_PROP_MODE_REPLACE, e->requestor, property,
				    XCB_ATOM_ATOM, 32, sizeof(targets) / sizeof(targets[0]), targets);
	else if (c->own && e->selection == c->atoms[A_CLIPBOARD] && fits &&
		 (e->target == targets[1] || e->target == targets[2] || e->target == targets[3]))
		xcb_change_property(c->x, XCB_PROP_MODE_REPLACE, e->requestor, property,
				    e->target, 8, (uint32_t)c->own_len, c->own);
	else
		answer.property = XCB_NONE;
	memcpy(event, &answer, sizeof(answer));
	xcb_send_event(c->x, 0, e->requestor, XCB_EVENT_MASK_NO_EVENT, event);
}

/* ---- events ---- */

static void handle(struct x11_clip *c, const xcb_generic_event_t *event)
{
	uint8_t type = event->response_type & 0x7f; /* without the "sent" bit */

	if (type == c->xfixes_event + XCB_XFIXES_SELECTION_NOTIFY) {
		on_owner(c, (const void *)event);
	} else if (type == XCB_SELECTION_NOTIFY) {
		on_answer(c, (const void *)event);
	} else if (type == XCB_SELECTION_REQUEST) {
		on_request(c, (const void *)event);
	} else if (type == XCB_SELECTION_CLEAR) {
		const xcb_selection_clear_event_t *e = (const void *)event;

		/* While a claim is open, this is about an earlier text. */
		if (e->selection == c->atoms[A_CLIPBOARD] && c->claims == 0)
			wipe(&c->own, &c->own_len);
	} else if (type == XCB_PROPERTY_NOTIFY) {
		const xcb_property_notify_event_t *e = (const void *)event;

		if (c->stage == WAIT_PARTS && e->atom == c->atoms[A_ECO_TEXT] &&
		    e->state == XCB_PROPERTY_NEW_VALUE)
			on_part(c);
	}
	/* Errors arrive here as well. They concern windows that have closed in
	 * the meantime, so there is nothing to do. */
}

static void disconnect(struct x11_clip *c)
{
	if (!c->x)
		return;
	eco_loop_remove(c->loop, &c->src);
	xcb_disconnect(c->x);
	c->x = NULL;
	stop_fetching(c);
	wipe(&c->own, &c->own_len);
}

static void process(struct x11_clip *c)
{
	xcb_generic_event_t *event;

	while ((event = xcb_poll_for_event(c->x))) {
		handle(c, event);
		free(event);
	}
	xcb_flush(c->x);
	if (xcb_connection_has_error(c->x)) {
		eco_log(ECO_LOG_WARN, "clipboard: the display has closed");
		disconnect(c);
	}
}

static void on_io(int fd, uint32_t events, void *data)
{
	(void)fd;
	(void)events;
	process(data);
}

void x11_clip_set(struct x11_clip *c, const char *text, size_t len)
{
	char *copy;

	if (!c->x || !(copy = malloc(len)))
		return;
	memcpy(copy, text, len);
	stop_fetching(c);
	wipe(&c->own, &c->own_len);
	c->own = copy;
	c->own_len = len;
	c->claims++;
	xcb_set_selection_owner(c->x, c->window, c->atoms[A_CLIPBOARD], XCB_CURRENT_TIME);
	/* Sending can also read events, and epoll would not report those. */
	xcb_flush(c->x);
	process(c);
}

static bool set_up(struct x11_clip *c, int screen_number)
{
	xcb_screen_iterator_t screens = xcb_setup_roots_iterator(xcb_get_setup(c->x));
	const uint32_t events = XCB_EVENT_MASK_PROPERTY_CHANGE;
	const xcb_query_extension_reply_t *xfixes;
	xcb_xfixes_query_version_reply_t *version;
	xcb_intern_atom_cookie_t cookies[ATOM_COUNT];
	bool ok = true;

	while (screen_number-- > 0 && screens.rem > 1)
		xcb_screen_next(&screens);
	xfixes = xcb_get_extension_data(c->x, &xcb_xfixes_id);
	if (!screens.rem || !xfixes || !xfixes->present)
		return false;
	c->xfixes_event = xfixes->first_event;
	version = xcb_xfixes_query_version_reply(c->x, xcb_xfixes_query_version(c->x, 1, 0), NULL);
	if (!version) /* the extension must be told a version before use */
		return false;
	free(version);

	for (int i = 0; i < ATOM_COUNT; i++)
		cookies[i] = xcb_intern_atom(c->x, 0, (uint16_t)strlen(atom_names[i]), atom_names[i]);
	for (int i = 0; i < ATOM_COUNT; i++) {
		xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(c->x, cookies[i], NULL);

		ok = ok && reply;
		c->atoms[i] = reply ? reply->atom : XCB_NONE;
		free(reply);
	}
	c->window = xcb_generate_id(c->x);
	xcb_create_window(c->x, 0, c->window, screens.data->root, 0, 0, 1, 1, 0,
			  XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK,
			  &events);
	xcb_xfixes_select_selection_input(c->x, c->window, c->atoms[A_CLIPBOARD],
					  XCB_XFIXES_SELECTION_EVENT_MASK_SET_SELECTION_OWNER);
	return ok && xcb_flush(c->x) > 0;
}

struct x11_clip *x11_clip_new(struct eco_loop *loop, size_t max, x11_copied_fn copied,
			      void *data)
{
	struct x11_clip *c = calloc(1, sizeof(*c));
	int screen = 0;

	if (!c)
		return NULL;
	c->loop = loop;
	c->max = max;
	c->copied = copied;
	c->data = data;
	c->x = xcb_connect(NULL, &screen);
	c->src = (struct eco_source){ .fd = xcb_get_file_descriptor(c->x), .fn = on_io, .data = c };
	if (xcb_connection_has_error(c->x) || !set_up(c, screen) ||
	    eco_loop_add(loop, &c->src, EPOLLIN) < 0) {
		xcb_disconnect(c->x);
		free(c);
		return NULL;
	}
	return c;
}

void x11_clip_free(struct x11_clip *c)
{
	if (!c)
		return;
	disconnect(c);
	free(c);
}
