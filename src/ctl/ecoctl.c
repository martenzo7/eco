/* Command line client for ecod. Without arguments it opens the menus. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "client.h"
#include "eco/message.h"
#include "tui.h"

static const char usage[] =
	"Usage: ecoctl [COMMAND]\n"
	"  (no command)   open the menus\n"
	"  peers          list paired devices\n"
	"  nearby         list devices that are waiting to pair (use the menus to pair)\n"
	"  pair [ADDRESS] print a pairing link, valid once for two minutes\n"
	"  join LINK      pair with the device that printed LINK (- reads it from stdin)\n"
	"  forget ID      unpair a device; the start of its ID is enough\n"
	"  id             print this device's ID\n"
	"\n"
	"ecod is started in the background if it is not running.\n"
	"To show a QR code: ecoctl pair | qrencode -t ansiutf8\n";

static char reply[REPLY_SIZE];

static int fail(const char *text)
{
	fprintf(stderr, "ecoctl: %s\n", text);
	return EXIT_FAILURE;
}

/* The note goes to stderr, so that scripts can still use the output. */
static int start_daemon(void)
{
	int rc = ensure_daemon(reply);

	if (rc < 0)
		fail(reply);
	else if (rc > 0)
		fputs("ecoctl: started ecod in the background\n", stderr);
	return rc < 0 ? -1 : 0;
}

static int join(const char *link)
{
	const struct timespec wait = { .tv_nsec = 200 * 1000 * 1000 };
	char line[ECO_URI_MAX + 2];

	if (!strcmp(link, "-")) {
		if (!fgets(line, sizeof(line), stdin))
			return fail("no link given");
		line[strcspn(line, "\r\n")] = '\0';
		link = line;
	}
	if (start_daemon() < 0)
		return EXIT_FAILURE;
	if (request("join", link, reply) < 0)
		return fail(reply);
	/* The daemon gives up by itself after ten seconds. */
	do {
		nanosleep(&wait, NULL);
		if (request("join-status", NULL, reply) < 0)
			return fail(reply);
	} while (!strcmp(reply, "pending\n"));
	if (strcmp(reply, "paired\n") != 0)
		return fail(JOIN_FAILED);
	puts("paired");
	return EXIT_SUCCESS;
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "";
	const char *arg = argc > 2 ? argv[2] : NULL;

	if (argc == 1 && tui_possible())
		return tui_run();
	if (argc == 2 && (!strcmp(cmd, "-h") || !strcmp(cmd, "--help"))) {
		fputs(usage, stdout);
		return EXIT_SUCCESS;
	}
	if (argc == 3 && !strcmp(cmd, "join"))
		return join(arg);
	if ((argc == 2 && (!strcmp(cmd, "peers") || !strcmp(cmd, "nearby") ||
			   !strcmp(cmd, "id") || !strcmp(cmd, "pair"))) ||
	    (argc == 3 && (!strcmp(cmd, "pair") || !strcmp(cmd, "forget")))) {
		if (start_daemon() < 0)
			return EXIT_FAILURE;
		if (request(cmd, arg, reply) < 0)
			return fail(reply);
		fputs(reply, stdout);
		return EXIT_SUCCESS;
	}
	fputs(usage, stderr);
	return EXIT_FAILURE;
}
