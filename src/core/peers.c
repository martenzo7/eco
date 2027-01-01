#include "eco/peers.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "eco/log.h"

/* One peer per line: id host port name. The host is "-" if unknown, and the
 * name comes last because it may contain spaces. */
#define LINE_MAX_LEN (2 * ECO_ID_SIZE + ECO_HOST_MAX + ECO_NAME_MAX + 16)
#define FILE_MAX_LEN (ECO_PEERS_MAX * LINE_MAX_LEN + 1)

static int parse_line(struct eco_peer *peer, char *line)
{
	char *save = NULL;
	char *id = strtok_r(line, " ", &save);
	char *host = strtok_r(NULL, " ", &save);
	char *port = strtok_r(NULL, " ", &save);
	char *name = save;
	long n;

	if (!id || !host || !port || !name || !*name)
		return -1;
	memset(peer, 0, sizeof(*peer));
	if (eco_hex_decode(id, peer->id, sizeof(peer->id)) < 0 ||
	    strlen(host) >= sizeof(peer->host) || strlen(name) >= sizeof(peer->name) ||
	    eco_parse_long(port, 0, 65535, &n) < 0)
		return -1;
	if (strcmp(host, "-") != 0)
		strcpy(peer->host, host);
	peer->port = (uint16_t)n;
	strcpy(peer->name, name);
	eco_clean_name(peer->name);
	return 0;
}

int eco_peers_load(struct eco_peers *peers, const char *path)
{
	char *buf, *save = NULL;
	int ret = -1;

	memset(peers, 0, sizeof(*peers));
	if (strlen(path) >= sizeof(peers->path))
		return -1;
	strcpy(peers->path, path);

	buf = malloc(FILE_MAX_LEN);
	if (!buf)
		return -1;
	if (eco_read_file(path, buf, FILE_MAX_LEN) < 0) {
		if (errno == ENOENT)
			ret = 0;
		else
			eco_log(ECO_LOG_ERROR, "%s: %s", path, strerror(errno));
		goto out;
	}
	for (char *l = strtok_r(buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
		struct eco_peer peer;

		if (peers->count == ECO_PEERS_MAX || parse_line(&peer, l) < 0 ||
		    eco_peers_find(peers, peer.id)) {
			eco_log(ECO_LOG_ERROR, "%s: entry %zu is invalid", path, peers->count + 1);
			goto out;
		}
		peers->list[peers->count++] = peer;
	}
	ret = 0;
out:
	free(buf);
	return ret;
}

static int save(const struct eco_peers *peers)
{
	char *buf = malloc(FILE_MAX_LEN);
	size_t len = 0;
	int ret;

	if (!buf)
		return -1;
	for (size_t i = 0; i < peers->count; i++) {
		const struct eco_peer *p = &peers->list[i];
		char id[2 * ECO_ID_SIZE + 1];
		int n;

		eco_hex_encode(p->id, sizeof(p->id), id);
		n = snprintf(buf + len, FILE_MAX_LEN - len, "%s %s %u %s\n", id,
			     p->host[0] ? p->host : "-", p->port, p->name);
		if (n < 0 || (size_t)n >= FILE_MAX_LEN - len) {
			free(buf);
			errno = EOVERFLOW;
			return -1;
		}
		len += (size_t)n;
	}
	ret = eco_write_file(peers->path, buf, len);
	free(buf);
	return ret;
}

struct eco_peer *eco_peers_find(struct eco_peers *peers, const uint8_t id[ECO_ID_SIZE])
{
	for (size_t i = 0; i < peers->count; i++)
		if (!memcmp(peers->list[i].id, id, ECO_ID_SIZE))
			return &peers->list[i];
	return NULL;
}

int eco_peers_add(struct eco_peers *peers, const uint8_t id[ECO_ID_SIZE],
		  const char *name, const char *host, uint16_t port)
{
	struct eco_peer *peer = eco_peers_find(peers, id);
	struct eco_peer old = { 0 };
	size_t old_count = peers->count;

	if (strlen(name) > ECO_NAME_MAX || (host && strlen(host) >= ECO_HOST_MAX)) {
		errno = EINVAL;
		return -1;
	}
	if (peer) {
		old = *peer;
	} else {
		if (peers->count == ECO_PEERS_MAX) {
			errno = ENOSPC;
			return -1;
		}
		peer = &peers->list[peers->count++];
		memset(peer, 0, sizeof(*peer));
		memcpy(peer->id, id, ECO_ID_SIZE);
	}
	/* The caller may pass the strings of this very peer. */
	memmove(peer->name, name, strlen(name) + 1);
	eco_clean_name(peer->name);
	if (host) {
		memmove(peer->host, host, strlen(host) + 1);
		peer->port = port;
	}
	if (save(peers) < 0) {
		*peer = old;
		peers->count = old_count;
		return -1;
	}
	return 0;
}

int eco_peers_remove(struct eco_peers *peers, const uint8_t id[ECO_ID_SIZE])
{
	struct eco_peer *peer = eco_peers_find(peers, id);
	struct eco_peer old, *last;

	if (!peer) {
		errno = ENOENT;
		return -1;
	}
	old = *peer;
	last = &peers->list[--peers->count];
	*peer = *last;
	if (save(peers) < 0) {
		*peer = old; /* *last is still intact beyond count */
		peers->count++;
		return -1;
	}
	return 0;
}
