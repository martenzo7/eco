/* The menus. Every action is a request to ecod, like the commands; this file
 * only asks what to do and shows the result. The look follows enc. */
#include "tui.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "client.h"
#include "eco/message.h"
#include "eco/peers.h"
#include "term.h"

#define REFRESH_MS 1000
#define ID_LEN 16 /* digits that "peers" shows; enough to name a device */

static char reply[REPLY_SIZE];

static char message[200]; /* the result of the last action, on the home menu */
static color message_color;

__attribute__((format(printf, 2, 3)))
static void say(color c, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(message, sizeof(message), fmt, ap);
	va_end(ap);
	message_color = c;
}

static int is_back(int key)
{
	return key == 'q' || key == KEY_ESC || key == KEY_BACKSPACE ||
	       key == KEY_CLOSED || key == 3; /* Ctrl+C */
}

/* ---- paired devices ---- */

struct device {
	char id[ID_LEN + 1];
	int online;
	char name[ECO_NAME_MAX + 1];
};

static struct device devices[ECO_PEERS_MAX];
static int device_count;

/* Asks ecod for the list. Returns -1 with the reason in reply. */
static int load_devices(void)
{
	char *save = NULL;

	device_count = 0;
	if (request("peers", NULL, reply) < 0)
		return -1;
	for (char *l = strtok_r(reply, "\n", &save); l && device_count < ECO_PEERS_MAX;
	     l = strtok_r(NULL, "\n", &save)) {
		struct device *d = &devices[device_count];
		char status[16];
		int name = 0;

		if (sscanf(l, "%16s %15s %n", d->id, status, &name) != 2 || name == 0)
			continue;
		d->online = !strcmp(status, "connected");
		snprintf(d->name, sizeof(d->name), "%s", l + name);
		device_count++;
	}
	return 0;
}

static int find_device(const char *id)
{
	for (int i = 0; i < device_count; i++)
		if (!strcmp(devices[i].id, id))
			return i;
	return -1;
}

static void draw_status(int online)
{
	draw_text(online ? C_GOOD : C_DIM, online ? "connected" : "offline");
}

/* One device. Returns -1 if the terminal is gone. */
static int show_device(const char *id)
{
	struct device d = { 0 };
	int sure = 0;

	for (;;) {
		int i, key;

		if (load_devices() < 0 || (i = find_device(id)) < 0)
			return 0; /* the list explains it */
		d = devices[i];

		draw_begin();
		draw_line();
		draw_data(C_ACCENT, d.name, TERM_WIDTH);
		draw_line();
		draw_line();
		draw_rule();
		draw_line();
		draw_text(C_DIM, "  status  ");
		draw_status(d.online);
		draw_line();
		draw_text(C_DIM, "  ID      ");
		draw_data(C_TEXT, d.id, ID_LEN);
		draw_text(C_DIM, "...");
		draw_line();
		draw_rule();
		draw_line();
		if (sure)
			draw_text(C_BAD, "  Forget this device?   y yes   any other key no");
		else
			draw_text(C_DIM, "  f forget   q back");
		draw_show();

		key = term_key(REFRESH_MS);
		if (key == KEY_CLOSED)
			return -1;
		if (key == KEY_NONE || key == KEY_RESIZE)
			continue;
		if (sure && key == 'y') {
			if (request("forget", id, reply) < 0)
				say(C_BAD, "Not forgotten: %s", reply);
			else
				say(C_GOOD, "Forgot %s.", d.name);
			return 0;
		}
		if (sure)
			sure = 0;
		else if (key == 'f')
			sure = 1;
		else if (is_back(key))
			return 0;
	}
}

static void do_devices(void)
{
	char current[ID_LEN + 1] = ""; /* follows the device if the list changes */
	int selected = 0;

	for (;;) {
		int ok = load_devices() == 0;
		int found = find_device(current);
		int rows = draw_rows();
		int fit = rows > 10 ? rows - 9 : 1;
		int first, key;

		if (found >= 0)
			selected = found;
		if (selected >= device_count)
			selected = device_count > 0 ? device_count - 1 : 0;
		if (device_count > 0)
			strcpy(current, devices[selected].id);
		first = selected >= fit ? selected - fit + 1 : 0;

		draw_begin();
		draw_line();
		draw_text(C_ACCENT, "Devices");
		draw_line();
		draw_line();
		draw_rule();
		if (!ok || device_count == 0) {
			draw_line();
			draw_text(ok ? C_DIM : C_BAD, "  ");
			draw_data(ok ? C_DIM : C_BAD,
				  ok ? "Nothing paired yet. Go back and choose Pair." : reply,
				  TERM_WIDTH - 2);
		}
		for (int i = first; i < device_count && i < first + fit; i++) {
			color c = i == selected ? C_SELECTED : C_TEXT;

			draw_line();
			draw_text(c, i == selected ? "> " : "  ");
			draw_cell(c, devices[i].name, 44);
			draw_text(C_DIM, "  ");
			draw_status(devices[i].online);
		}
		draw_line();
		draw_rule();
		draw_line();
		draw_text(C_DIM, "  up/down move   enter open   q back");
		draw_line();
		if (message[0]) {
			draw_text(message_color, "  ");
			draw_data(message_color, message, TERM_WIDTH - 4);
		}
		draw_show();

		key = term_key(REFRESH_MS);
		if (key == KEY_NONE || key == KEY_RESIZE)
			continue;
		message[0] = '\0';
		if (is_back(key))
			return;
		if (device_count == 0)
			continue;
		if ((key == KEY_UP || key == 'k') && selected > 0)
			selected--;
		else if ((key == KEY_DOWN || key == 'j') && selected < device_count - 1)
			selected++;
		strcpy(current, devices[selected].id);
		if (key == KEY_ENTER && show_device(current) < 0)
			return;
	}
}

/* ---- questions ---- */

/* Reads one line on a plain screen, without surrounding spaces. Returns -1 if
 * the user pressed Esc, typed q, or the terminal is gone. */
static int ask(const char *question, char *buf, size_t size)
{
	size_t len = 0, skip;

	fputs(question, stdout);
	fflush(stdout);
	for (;;) {
		char c;
		ssize_t n = read(STDIN_FILENO, &c, 1);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0 || c == 27)
			return -1;
		if (c == '\n')
			break;
		if (len + 1 < size)
			buf[len++] = c; /* a cut link is refused by ecod */
	}
	while (len > 0 && (buf[len - 1] == ' ' || buf[len - 1] == '\r'))
		len--;
	buf[len] = '\0';
	skip = strspn(buf, " ");
	memmove(buf, buf + skip, len - skip + 1);
	return strcmp(buf, "q") == 0 ? -1 : 0;
}

/* ---- pairing ---- */

/* What a pairing screen shows while it waits. extra: the link, or NULL. */
typedef void (*intro_fn)(const char *extra);

static void intro_open(const char *link)
{
	if (!link) {
		fputs("  On the other device, choose \"Find a nearby device\".\n"
		      "  This one shows up there by itself.\n\n"
		      "  It does not show up? Press l for a link instead.\n\n", stdout);
		return;
	}
	/* The link starts at the left edge and is never broken up, so that
	 * selecting it copies exactly the link. */
	printf("  On the other device, choose \"Join with a link\" and paste this:\n"
	       "\n%s\n\n"
	       "  Keep it private: whoever has it first gets paired.\n\n", link);
}

static void intro_join(const char *extra)
{
	(void)extra;
}

static void show_code(const char *digits, const char *name)
{
	printf("  Pairing with %s\n\n"
	       "      %.3s %s\n\n"
	       "  Does the other device show the same number?\n\n"
	       "  y yes, the same   n no, or nothing there\n", name, digits, digits + 3);
}

/* Shows a pairing until it ends. status is the ecod request that reports on
 * it. Returns 1 if the user asked for a link, otherwise 0. */
static int follow_pairing(const char *heading, const char *status, intro_fn intro,
			  const char *extra)
{
	static const char spin[] = "|/-\\";
	char shown = 0; /* first letter of the state on the screen */

	for (int i = 0;; i++) {
		char digits[8], answer[16] = "";
		int left = 0, name = 0, key;

		if (request(status, NULL, reply) < 0) {
			say(C_BAD, "%s", reply);
			return 0;
		}
		reply[strcspn(reply, "\n")] = '\0';
		if (!strcmp(reply, "paired")) {
			say(C_GOOD, "Paired. See Devices.");
			return 0;
		}
		if (!strcmp(reply, "closed")) {
			say(C_BAD, "Nobody paired in time. Choose Pair to try again.");
			return 0;
		}
		if (!strcmp(reply, "failed") || !strcmp(reply, "none")) {
			say(C_BAD, extra ? "Link expired, or device not reachable." :
				   shown == 'c' || shown == 'a' ? "The other device did not confirm." :
				   "Could not connect to that device.");
			return 0;
		}

		if (reply[0] != shown) {
			int stopped = (shown == 'c' || shown == 'a') && reply[0] == 'w';

			shown = reply[0];
			term_watch(heading);
			if (shown == 'c' && sscanf(reply, "confirm %7s %n", digits, &name) == 1)
				show_code(digits, reply + name);
			else if (shown != 'a')
				intro(extra);
			if (stopped)
				fputs("  The other device stopped. It can try again.\n\n", stdout);
		}
		if (shown == 'w' && sscanf(reply, "waiting %d", &left) == 1)
			printf("\r  Waiting for it... %d:%02d   q back\033[K", left / 60, left % 60);
		else if (shown == 'a')
			printf("\r  %c  Waiting for the other device to confirm...   q cancel\033[K",
			       spin[i % 4]);
		else if (shown == 'p')
			printf("\r  %c  Connecting...   q cancel\033[K", spin[i % 4]);
		fflush(stdout);

		key = term_key(200);
		if (key == KEY_NONE)
			continue;
		if (key == KEY_RESIZE)
			shown = 0; /* draw again */
		else if (shown == 'c' && key == 'y')
			strcpy(answer, "yes");
		else if (shown == 'c' && (key == 'n' || is_back(key)))
			strcpy(answer, "no");
		else if (shown == 'w' && !extra && key == 'l')
			return 1;
		else if (is_back(key)) {
			/* A link that was copied may still be on its way. */
			if (shown == 'w' && extra) {
				say(C_TEXT, "The link still works until it expires.");
				return 0;
			}
			request("pair-cancel", NULL, reply);
			say(C_TEXT, "Cancelled.");
			return 0;
		}
		if (answer[0] && request("confirm", answer, reply) == 0 && answer[0] == 'n') {
			say(C_TEXT, "Not paired: the numbers were not confirmed.");
			return 0;
		}
	}
}

/* Gets a link from ecod, and asks for an address if it cannot find one. */
static int make_link(char *link, size_t size)
{
	if (request("pair", NULL, reply) < 0) {
		char address[ECO_HOST_MAX];
		int rc;

		term_plain("Pair with a link");
		printf("  %s\n\n", reply);
		rc = ask("  This PC's IP address (Esc: cancel): ", address, sizeof(address));
		if (rc < 0 || !address[0]) {
			say(C_TEXT, "Cancelled.");
			return -1;
		}
		if (request("pair", address, reply) < 0) {
			say(C_BAD, "Not pairing: %s", reply);
			return -1;
		}
	}
	reply[strcspn(reply, "\n")] = '\0';
	snprintf(link, size, "%.*s", (int)size - 1, reply);
	return 0;
}

static void do_pair(void)
{
	static const char heading[] = "Pair a new device";
	char link[ECO_URI_MAX + 2];

	if (request("pair-open", NULL, reply) < 0) {
		say(C_BAD, "%s", reply);
		return;
	}
	if (follow_pairing(heading, "pair-status", intro_open, NULL) &&
	    make_link(link, sizeof(link)) == 0) {
		follow_pairing(heading, "pair-status", intro_open, link);
		explicit_bzero(link, sizeof(link));
	}
	term_raw();
}

static void do_find(void)
{
	static struct {
		char id[ID_LEN + 1];
		char name[ECO_NAME_MAX + 1];
	} found[ECO_PEERS_MAX];
	char current[ID_LEN + 1] = "";
	int selected = 0;

	for (;;) {
		int ok = request("nearby", NULL, reply) == 0;
		int rows = draw_rows(), fit = rows > 10 ? rows - 9 : 1;
		int n = 0, first, key;
		char *save = NULL;

		for (char *l = ok ? strtok_r(reply, "\n", &save) : NULL; l && n < ECO_PEERS_MAX;
		     l = strtok_r(NULL, "\n", &save)) {
			if (strlen(l) <= ID_LEN + 2)
				continue;
			snprintf(found[n].id, sizeof(found[n].id), "%.*s", ID_LEN, l);
			snprintf(found[n].name, sizeof(found[n].name), "%s", l + ID_LEN + 2);
			if (!strcmp(found[n].id, current))
				selected = n;
			n++;
		}
		if (selected >= n)
			selected = n > 0 ? n - 1 : 0;
		if (n > 0) /* stay on this device when others appear */
			strcpy(current, found[selected].id);
		first = selected >= fit ? selected - fit + 1 : 0;

		draw_begin();
		draw_line();
		draw_text(C_ACCENT, "Find a nearby device");
		draw_line();
		draw_line();
		draw_rule();
		if (!ok) {
			draw_line();
			draw_text(C_BAD, "  ");
			draw_data(C_BAD, reply, TERM_WIDTH - 2);
		} else if (n == 0) {
			draw_line();
			draw_text(C_DIM, "  Looking... On the other device, open ecoctl and choose");
			draw_line();
			draw_text(C_DIM, "  \"Pair a new device\". Both must be on the same network.");
			draw_line();
			draw_text(C_DIM, "  A big network can take up to a minute.");
		}
		for (int i = first; i < n && i < first + fit; i++) {
			color c = i == selected ? C_SELECTED : C_TEXT;

			draw_line();
			draw_text(c, i == selected ? "> " : "  ");
			draw_cell(c, found[i].name, 40);
			draw_text(C_DIM, "  ");
			draw_data(C_DIM, found[i].id, ID_LEN);
		}
		draw_line();
		draw_rule();
		draw_line();
		draw_text(C_DIM, "  up/down move   enter pair   q back");
		draw_show();

		key = term_key(REFRESH_MS / 2);
		if (key == KEY_NONE || key == KEY_RESIZE)
			continue;
		if (is_back(key))
			return;
		if (n == 0)
			continue;
		if ((key == KEY_UP || key == 'k') && selected > 0)
			selected--;
		else if ((key == KEY_DOWN || key == 'j') && selected < n - 1)
			selected++;
		strcpy(current, found[selected].id);
		if (key != KEY_ENTER)
			continue;
		if (request("pair-with", current, reply) < 0)
			say(C_BAD, "Not paired: %s", reply);
		else
			follow_pairing("Find a nearby device", "join-status", intro_join, NULL);
		term_raw();
		return;
	}
}

static void do_join(void)
{
	static const char heading[] = "Join with a link";
	char link[ECO_URI_MAX + 64];
	int rc;

	term_plain(heading);
	fputs("  On the other device, choose \"Pair a new device\" and press l.\n"
	      "  Paste its link here and press Enter (Esc: cancel).\n\n", stdout);
	rc = ask("  Link: ", link, sizeof(link));
	if (rc < 0 || !link[0])
		say(C_TEXT, "Cancelled.");
	else if (request("join", link, reply) < 0)
		say(C_BAD, "Not joined: %s", reply);
	else
		follow_pairing(heading, "join-status", intro_join, link);
	explicit_bzero(link, sizeof(link));
	term_raw();
}

static void do_id(void)
{
	char id[2 * ECO_ID_SIZE + 1];
	int key;

	if (request("id", NULL, reply) < 0) {
		say(C_BAD, "%s", reply);
		return;
	}
	snprintf(id, sizeof(id), "%.*s", (int)sizeof(id) - 1, reply);
	do {
		term_watch("This device");
		printf("  Its ID, which other devices use to recognise it:\n\n%s\n\n"
		       "  q back", id);
		fflush(stdout);
		do
			key = term_key(-1);
		while (key != KEY_RESIZE && key != KEY_ENTER && !is_back(key));
	} while (key == KEY_RESIZE);
	term_raw();
}

/* ---- home ---- */

static void draw_logo(void)
{
	static const char *const art[] = {
		"     .--------------.",
		"     |              |   .----.      ___  _________",
		"     |              |   |    |     / _ \\/ ___/ __ \\",
		"     |         o - -|- -|- o |    /  __/ /__/ /_/ /",
		"     |              |   |    |    \\___/\\___/\\____/",
		"     '--------------'   |    |",
		"         __|  |__       | __ |    your devices, together",
		"        '--------'      '----'",
	};

	for (int i = 0; i < 8; i++) {
		draw_line();
		draw_art(i, art[i]);
	}
}

/* Returns 0 if ecod can be used. */
static int start_daemon(void)
{
	int rc = ensure_daemon(reply);

	if (rc < 0)
		say(C_BAD, "%s", reply);
	else if (rc > 0)
		say(C_GOOD, "Started ecod in the background.");
	return rc < 0 ? -1 : 0;
}

/* A line about ecod, or the result of the last action. */
static void draw_home_status(void)
{
	int ok = load_devices() == 0, online = 0;
	char text[64];

	draw_line();
	if (message[0]) {
		draw_text(message_color, "  ");
		draw_data(message_color, message, TERM_WIDTH - 4);
		return;
	}
	if (!ok) {
		draw_text(C_BAD, "  ecod is not running. Choose anything to start it.");
		return;
	}
	for (int i = 0; i < device_count; i++)
		online += devices[i].online;
	snprintf(text, sizeof(text), "  %d of %d paired devices connected", online, device_count);
	draw_text(online ? C_GOOD : C_DIM, device_count ? text : "  No paired devices yet.");
}

int tui_possible(void)
{
	const char *term = getenv("TERM");

	return isatty(STDIN_FILENO) && isatty(STDOUT_FILENO) && term && strcmp(term, "dumb") != 0;
}

int tui_run(void)
{
	static const struct {
		const char *name, *hint;
		void (*run)(void);
	} items[] = {
		{ "Devices", "see who is connected", do_devices },
		{ "Pair a new device", "let another device find this", do_pair },
		{ "Find a nearby device", "that is waiting to pair", do_find },
		{ "Join with a link", "if it does not show up", do_join },
		{ "This device", "show its ID", do_id },
		{ "Quit", "", NULL },
	};
	const int count = sizeof(items) / sizeof(items[0]);
	int selected = 0;

	start_daemon(); /* the home menu shows how it went */
	if (term_start() != 0) {
		perror("ecoctl: terminal");
		return EXIT_FAILURE;
	}
	for (;;) {
		int key;

		draw_begin();
		if (draw_rows() >= count + 15) {
			draw_logo();
		} else {
			draw_line();
			draw_text(C_ACCENT, "eco");
		}
		draw_line();
		draw_line();
		draw_rule();
		for (int i = 0; i < count; i++) {
			char row[TERM_WIDTH + 1];

			draw_line();
			snprintf(row, sizeof(row), "  %-24s", items[i].name);
			draw_text(i == selected ? C_SELECTED : C_TEXT, row);
			draw_text(C_DIM, "  ");
			draw_text(C_DIM, items[i].hint);
		}
		draw_line();
		draw_rule();
		draw_line();
		draw_text(C_DIM, "  up/down move   enter choose   q quit");
		draw_home_status();
		draw_show();

		key = term_key(REFRESH_MS);
		if (key == KEY_NONE || key == KEY_RESIZE)
			continue;
		message[0] = '\0';
		if (key == KEY_UP || key == 'k')
			selected = selected > 0 ? selected - 1 : count - 1;
		else if (key == KEY_DOWN || key == 'j')
			selected = selected < count - 1 ? selected + 1 : 0;
		else if (key == KEY_ENTER && items[selected].run) {
			if (start_daemon() == 0)
				items[selected].run();
		} else if (key == KEY_ENTER || is_back(key)) {
			break;
		}
	}
	term_stop();
	return EXIT_SUCCESS;
}
