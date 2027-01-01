#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include "eco/log.h"
#include "eco/loop.h"
#include "eco/plugin.h"

#define ECO_VERSION "0.0.1"

static void on_signal(int fd, uint32_t events, void *data)
{
	struct signalfd_siginfo info;

	(void)events;
	if (read(fd, &info, sizeof(info)) != (ssize_t)sizeof(info))
		return;
	eco_log(ECO_LOG_INFO, "signal %u, shutting down", info.ssi_signo);
	eco_loop_quit(data);
}

static int run(void)
{
	struct eco_ctx ctx = { 0 };
	struct eco_plugin_slot *slots = NULL;
	struct eco_source sig = { .fd = -1, .fn = on_signal };
	size_t count = eco_builtin_plugin_count;
	size_t running;
	sigset_t mask;
	int ret = EXIT_FAILURE;

	sigemptyset(&mask);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGTERM);
	if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0)
		goto fail;

	ctx.loop = eco_loop_new();
	slots = calloc(count, sizeof(*slots));
	sig.fd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
	if (!ctx.loop || !slots || sig.fd < 0)
		goto fail;
	sig.data = ctx.loop;
	if (eco_loop_add(ctx.loop, &sig, EPOLLIN) < 0)
		goto fail;

	for (size_t i = 0; i < count; i++)
		slots[i].plugin = eco_builtin_plugins[i];
	running = eco_plugins_start(slots, count, &ctx);
	eco_log(ECO_LOG_INFO, "ready, %zu of %zu plugins running", running, count);

	if (eco_loop_run(ctx.loop) == 0)
		ret = EXIT_SUCCESS;
	else
		eco_log(ECO_LOG_ERROR, "event loop: %s", strerror(errno));
	eco_plugins_stop(slots, count);
	goto out;

fail:
	eco_log(ECO_LOG_ERROR, "startup: %s", strerror(errno));
out:
	if (sig.fd >= 0)
		close(sig.fd);
	free(slots);
	eco_loop_free(ctx.loop);
	return ret;
}

static void usage(FILE *out)
{
	fputs("Usage: ecod [options]\n"
	      "  -l, --list-plugins  list built-in plugins and exit\n"
	      "  -v, --verbose       log debug messages\n"
	      "  -V, --version       print the version and exit\n"
	      "  -h, --help          show this help\n", out);
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{ "list-plugins", no_argument, NULL, 'l' },
		{ "verbose", no_argument, NULL, 'v' },
		{ "version", no_argument, NULL, 'V' },
		{ "help", no_argument, NULL, 'h' },
		{ 0 },
	};
	int c;

	while ((c = getopt_long(argc, argv, "lvVh", opts, NULL)) != -1) {
		switch (c) {
		case 'l':
			for (size_t i = 0; i < eco_builtin_plugin_count; i++)
				puts(eco_builtin_plugins[i]->name);
			return EXIT_SUCCESS;
		case 'v':
			eco_log_set_level(ECO_LOG_DEBUG);
			break;
		case 'V':
			puts("ecod " ECO_VERSION);
			return EXIT_SUCCESS;
		case 'h':
			usage(stdout);
			return EXIT_SUCCESS;
		default:
			usage(stderr);
			return EXIT_FAILURE;
		}
	}
	if (optind < argc) {
		usage(stderr);
		return EXIT_FAILURE;
	}
	return run();
}
