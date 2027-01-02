#include "eco/control.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "eco/log.h"
#include "eco/util.h"

#define MAX_CLIENTS 8

struct client {
	struct client *next;
	struct eco_control *control;
	struct eco_source src;
	size_t len;
	char line[512];
};

struct eco_control {
	struct eco_loop *loop;
	struct eco_net *net;
	const struct eco_identity *ident;
	const struct eco_peers *peers;
	struct eco_source listener;
	struct client *clients;
	size_t client_count;
	struct sockaddr_un addr;
};

static void list_peers(struct eco_control *ctl, FILE *out)
{
	fputs("ok\n", out);
	for (size_t i = 0; i < ctl->peers->count; i++) {
		const struct eco_peer *p = &ctl->peers->list[i];
		char id[2 * ECO_ID_SIZE + 1];

		eco_hex_encode(p->id, sizeof(p->id), id);
		fprintf(out, "%.16s  %-12s  %s\n", id,
			eco_net_connected(ctl->net, p->id) ? "connected" : "offline", p->name);
	}
}

static void forget(struct eco_control *ctl, const char *prefix, FILE *out)
{
	const struct eco_peer *match = NULL;
	size_t len = strlen(prefix);

	if (len < 4) {
		fputs("error: give at least 4 characters of the device ID\n", out);
		return;
	}
	for (size_t i = 0; i < ctl->peers->count; i++) {
		char id[2 * ECO_ID_SIZE + 1];

		eco_hex_encode(ctl->peers->list[i].id, ECO_ID_SIZE, id);
		if (strncmp(id, prefix, len) != 0)
			continue;
		if (match) {
			fputs("error: several devices match; give more of the ID\n", out);
			return;
		}
		match = &ctl->peers->list[i];
	}
	if (!match)
		fputs("error: no such device\n", out);
	else if (eco_net_forget(ctl->net, match->id) < 0)
		fprintf(out, "error: cannot save the change: %s\n", strerror(errno));
	else
		fputs("ok\n", out);
}

static void list_nearby(struct eco_control *ctl, FILE *out)
{
	struct eco_nearby dev;

	eco_net_search(ctl->net);
	fputs("ok\n", out);
	for (size_t i = 0; i < ECO_PEERS_MAX && eco_net_nearby(ctl->net, i, &dev); i++) {
		char id[2 * ECO_ID_SIZE + 1];

		eco_hex_encode(dev.id, sizeof(dev.id), id);
		fprintf(out, "%.16s  %s\n", id, dev.name);
	}
}

/* prefix is what list_nearby() printed. */
static void pair_with(struct eco_control *ctl, const char *prefix, FILE *out)
{
	struct eco_nearby dev;

	for (size_t i = 0; strlen(prefix) >= 16 && eco_net_nearby(ctl->net, i, &dev); i++) {
		char id[2 * ECO_ID_SIZE + 1];

		eco_hex_encode(dev.id, sizeof(dev.id), id);
		if (strncmp(id, prefix, strlen(prefix)) != 0)
			continue;
		if (eco_net_pair_with(ctl->net, dev.id) < 0)
			fputs("error: cannot reach it, or already pairing\n", out);
		else
			fputs("ok\n", out);
		return;
	}
	fputs("error: that device is no longer waiting to pair\n", out);
}

/* "confirm DIGITS NAME" until the person here agrees, then "accepted NAME".
 * Returns false if there is no code to compare. */
static bool print_code(struct eco_control *ctl, bool joining, FILE *out)
{
	const struct eco_conn *conn = eco_net_code(ctl->net, joining);

	if (!conn)
		return false;
	if (conn->code.accepted)
		fprintf(out, "ok\naccepted %s\n", conn->name);
	else
		fprintf(out, "ok\nconfirm %s %s\n", conn->code.digits, conn->name);
	return true;
}

static void run_command(struct eco_control *ctl, char *line, FILE *out)
{
	static const char *const join_names[] = {
		[ECO_JOIN_NONE] = "none", [ECO_JOIN_PENDING] = "pending",
		[ECO_JOIN_OK] = "paired", [ECO_JOIN_FAILED] = "failed",
	};
	char *arg = strchr(line, ' ');

	if (arg)
		*arg++ = '\0';
	if (!strcmp(line, "id") && !arg) {
		char id[2 * ECO_ID_SIZE + 1];

		eco_hex_encode(ctl->ident->id, ECO_ID_SIZE, id);
		fprintf(out, "ok\n%s\n", id);
	} else if (!strcmp(line, "peers") && !arg) {
		list_peers(ctl, out);
	} else if (!strcmp(line, "nearby") && !arg) {
		list_nearby(ctl, out);
	} else if (!strcmp(line, "pair-with") && arg) {
		pair_with(ctl, arg, out);
	} else if (!strcmp(line, "pair-open") && !arg) {
		fputs(eco_net_open_pairing(ctl->net) < 0 ? "error: cannot start pairing\n" : "ok\n",
		      out);
	} else if (!strcmp(line, "pair-cancel") && !arg) {
		eco_net_cancel_pairing(ctl->net);
		fputs("ok\n", out);
	} else if (!strcmp(line, "confirm") && arg && (!strcmp(arg, "yes") || !strcmp(arg, "no"))) {
		fputs(eco_net_confirm(ctl->net, arg[0] == 'y') < 0 ?
		      "error: nothing to confirm\n" : "ok\n", out);
	} else if (!strcmp(line, "pair")) {
		char uri[ECO_URI_MAX];

		if (eco_net_pair(ctl->net, arg, uri, sizeof(uri)) < 0)
			fputs("error: no usable address; give this PC's IP address\n", out);
		else
			fprintf(out, "ok\n%s\n", uri);
	} else if (!strcmp(line, "pair-status") && !arg) {
		bool paired;
		int left = eco_net_pair_status(ctl->net, &paired);

		if (print_code(ctl, false, out))
			return;
		if (left > 0)
			fprintf(out, "ok\nwaiting %d\n", left);
		else
			fprintf(out, "ok\n%s\n", paired ? "paired" : "closed");
	} else if (!strcmp(line, "join") && arg) {
		if (eco_net_join(ctl->net, arg) < 0)
			fputs("error: invalid link, unreachable address, or already pairing\n", out);
		else
			fputs("ok\n", out);
	} else if (!strcmp(line, "join-status") && !arg) {
		if (!print_code(ctl, true, out))
			fprintf(out, "ok\n%s\n", join_names[eco_net_join_status(ctl->net)]);
	} else if (!strcmp(line, "forget") && arg) {
		forget(ctl, arg, out);
	} else {
		fputs("error: unknown command\n", out);
	}
}

static void client_free(struct client *client)
{
	struct eco_control *ctl = client->control;
	struct client **link = &ctl->clients;

	while (*link != client)
		link = &(*link)->next;
	*link = client->next;
	ctl->client_count--;
	eco_loop_remove(ctl->loop, &client->src);
	close(client->src.fd);
	free(client);
}

static void on_client(int fd, uint32_t events, void *data)
{
	struct client *client = data;
	ssize_t n = recv(fd, client->line + client->len,
			 sizeof(client->line) - 1 - client->len, MSG_DONTWAIT);
	char *reply = NULL;
	size_t reply_len = 0;
	char *end;
	FILE *out;

	(void)events;
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return;
	if (n <= 0)
		goto done;
	client->len += (size_t)n;
	client->line[client->len] = '\0';
	end = strchr(client->line, '\n');
	if (!end) {
		if (client->len == sizeof(client->line) - 1)
			goto done;
		return;
	}
	*end = '\0';
	out = open_memstream(&reply, &reply_len);
	if (!out)
		goto done;
	run_command(client->control, client->line, out);
	/* Replies are a few KiB at most, so they fit in the socket buffer. */
	if (fclose(out) == 0 && send(fd, reply, reply_len, MSG_NOSIGNAL | MSG_DONTWAIT) < 0)
		eco_log(ECO_LOG_DEBUG, "control reply: %s", strerror(errno));
	free(reply);
done:
	client_free(client);
}

static void on_connect(int fd, uint32_t events, void *data)
{
	struct eco_control *ctl = data;
	struct client *client;
	struct ucred cred;
	socklen_t len = sizeof(cred);
	int sock = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);

	(void)events;
	if (sock < 0)
		return;
	if (ctl->client_count >= MAX_CLIENTS ||
	    getsockopt(sock, SOL_SOCKET, SO_PEERCRED, &cred, &len) < 0 ||
	    cred.uid != geteuid() || !(client = calloc(1, sizeof(*client)))) {
		close(sock);
		return;
	}
	client->control = ctl;
	client->src = (struct eco_source){ .fd = sock, .fn = on_client, .data = client };
	if (eco_loop_add(ctl->loop, &client->src, EPOLLIN) < 0) {
		close(sock);
		free(client);
		return;
	}
	client->next = ctl->clients;
	ctl->clients = client;
	ctl->client_count++;
}

struct eco_control *eco_control_new(struct eco_loop *loop, struct eco_net *net,
				    const struct eco_identity *ident,
				    const struct eco_peers *peers)
{
	struct eco_control *ctl = calloc(1, sizeof(*ctl));
	char dir[ECO_PATH_MAX];
	int fd = -1;

	if (!ctl)
		return NULL;
	ctl->loop = loop;
	ctl->net = net;
	ctl->ident = ident;
	ctl->peers = peers;
	ctl->addr.sun_family = AF_UNIX;
	if (eco_runtime_dir(dir, sizeof(dir)) < 0) {
		eco_log(ECO_LOG_ERROR, "XDG_RUNTIME_DIR is not usable: %s", strerror(errno));
		goto fail;
	}
	if (eco_path(ctl->addr.sun_path, sizeof(ctl->addr.sun_path), dir, ECO_CONTROL_SOCKET) < 0)
		goto fail_log;
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0)
		goto fail_log;
	unlink(ctl->addr.sun_path); /* left over from a crash: main holds the lock */
	if (bind(fd, (struct sockaddr *)&ctl->addr, sizeof(ctl->addr)) < 0 || listen(fd, 8) < 0)
		goto fail_log;
	ctl->listener = (struct eco_source){ .fd = fd, .fn = on_connect, .data = ctl };
	if (eco_loop_add(loop, &ctl->listener, EPOLLIN) < 0)
		goto fail_log;
	return ctl;
fail_log:
	eco_log(ECO_LOG_ERROR, "control socket: %s", strerror(errno));
fail:
	if (fd >= 0)
		close(fd);
	free(ctl);
	return NULL;
}

void eco_control_free(struct eco_control *ctl)
{
	if (!ctl)
		return;
	while (ctl->clients)
		client_free(ctl->clients);
	close(ctl->listener.fd);
	unlink(ctl->addr.sun_path);
	free(ctl);
}
