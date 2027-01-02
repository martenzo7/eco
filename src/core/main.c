#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include "eco/config.h"
#include "eco/control.h"
#include "eco/identity.h"
#include "eco/log.h"
#include "eco/loop.h"
#include "eco/net.h"
#include "eco/peers.h"
#include "eco/plugin.h"
#include "eco/util.h"

#define ECO_VERSION "0.1.0"

static void on_signal(int fd, uint32_t events, void *data)
{
	struct signalfd_siginfo info;

	(void)events;
	if (read(fd, &info, sizeof(info)) != (ssize_t)sizeof(info))
		return;
	eco_log(ECO_LOG_INFO, "signal %u, shutting down", info.ssi_signo);
	eco_loop_quit(data);
}

/* Two daemons sharing one identity would fight over every connection. */
static int lock_data_dir(const char *dir)
{
	char path[ECO_PATH_MAX];
	int fd;

	if (eco_path(path, sizeof(path), dir, "lock") < 0)
		return -1;
	fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) < 0) {
		int err = errno;

		close(fd);
		errno = err;
		return -1;
	}
	return fd;
}

static int load_config(struct eco_config *cfg, const char *path)
{
	char dir[ECO_PATH_MAX], file[ECO_PATH_MAX];

	eco_config_defaults(cfg);
	if (path)
		return eco_config_load(cfg, path, 1);
	if (eco_config_dir(dir, sizeof(dir)) < 0 ||
	    eco_path(file, sizeof(file), dir, "config") < 0) {
		eco_log(ECO_LOG_ERROR, "cannot locate the configuration directory");
		return -1;
	}
	return eco_config_load(cfg, file, 0);
}

static int load_state(struct eco_identity *ident, struct eco_peers *peers, int *lock)
{
	char dir[ECO_PATH_MAX], path[ECO_PATH_MAX];

	if (eco_data_dir(dir, sizeof(dir)) < 0) {
		eco_log(ECO_LOG_ERROR, "data directory: %s", strerror(errno));
		return -1;
	}
	*lock = lock_data_dir(dir);
	if (*lock < 0) {
		eco_log(ECO_LOG_ERROR, "%s: %s", dir,
			errno == EWOULDBLOCK ? "already in use by another ecod" : strerror(errno));
		return -1;
	}
	if (eco_path(path, sizeof(path), dir, "identity.key") < 0 ||
	    eco_identity_load(ident, path) < 0)
		return -1;
	if (eco_path(path, sizeof(path), dir, "peers") < 0)
		return -1;
	return eco_peers_load(peers, path);
}

static int run(const char *config_path)
{
	static struct eco_peers peers; /* large */
	struct eco_config cfg;
	struct eco_identity ident = { 0 };
	struct eco_ctx ctx = { 0 };
	struct eco_plugin_slot *slots = NULL;
	struct eco_control *control = NULL;
	struct eco_source sig = { .fd = -1, .fn = on_signal };
	size_t count = eco_builtin_plugin_count;
	size_t running;
	sigset_t mask;
	int lock = -1;
	int ret = EXIT_FAILURE;

	if (load_config(&cfg, config_path) < 0 || load_state(&ident, &peers, &lock) < 0)
		goto out;

	signal(SIGPIPE, SIG_IGN); /* OpenSSL writes to sockets with write() */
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

	ctx.net = eco_net_new(ctx.loop, &cfg, &ident, &peers, slots, count);
	if (!ctx.net) {
		eco_log(ECO_LOG_ERROR, "cannot set up TLS");
		goto out;
	}
	ctx.cfg = &cfg;
	ctx.id = ident.id;
	/* Plugins first, so that the greeting lists the right channels. */
	running = eco_plugins_start(slots, count, &ctx);
	control = eco_control_new(ctx.loop, ctx.net, &ident, &peers);
	if (!control || eco_net_start(ctx.net) < 0)
		goto out;
	eco_log(ECO_LOG_INFO, "ready as \"%s\", %zu of %zu plugins running",
		cfg.name, running, count);

	if (eco_loop_run(ctx.loop) == 0)
		ret = EXIT_SUCCESS;
	else
		eco_log(ECO_LOG_ERROR, "event loop: %s", strerror(errno));
	goto out;

fail:
	eco_log(ECO_LOG_ERROR, "startup: %s", strerror(errno));
out:
	eco_control_free(control);
	if (slots)
		eco_plugins_stop(slots, count);
	eco_net_free(ctx.net);
	if (sig.fd >= 0)
		close(sig.fd);
	free(slots);
	eco_loop_free(ctx.loop);
	eco_identity_free(&ident);
	if (lock >= 0)
		close(lock);
	return ret;
}

static void usage(FILE *out)
{
	fputs("Usage: ecod [options]\n"
	      "  -c, --config FILE   use this file instead of ~/.config/eco/config\n"
	      "  -l, --list-plugins  list built-in plugins and exit\n"
	      "  -v, --verbose       log debug messages\n"
	      "  -V, --version       print the version and exit\n"
	      "  -h, --help          show this help\n", out);
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{ "config", required_argument, NULL, 'c' },
		{ "list-plugins", no_argument, NULL, 'l' },
		{ "verbose", no_argument, NULL, 'v' },
		{ "version", no_argument, NULL, 'V' },
		{ "help", no_argument, NULL, 'h' },
		{ 0 },
	};
	const char *config = NULL;
	int c;

	while ((c = getopt_long(argc, argv, "c:lvVh", opts, NULL)) != -1) {
		switch (c) {
		case 'c':
			config = optarg;
			break;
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
	return run(config);
}
