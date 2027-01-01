/* Two connections over a socket pair: large packets in both directions. */
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "check.h"
#include "eco/conn.h"
#include "eco/util.h"

#define COUNT 3
#define SIZE ECO_PACKET_MAX_PAYLOAD

struct side {
	struct eco_loop *loop;
	int received;
	int *finished;
};

static uint8_t data[SIZE];

static bool authorize(struct eco_conn *conn, const uint8_t id[ECO_ID_SIZE])
{
	return !conn->outgoing || !memcmp(conn->id, id, ECO_ID_SIZE);
}

static void ready(struct eco_conn *conn)
{
	struct eco_packet pkt = { .channel = 1, .length = SIZE, .payload = data };

	conn->state = ECO_CONN_OPEN;
	for (uint8_t i = 0; i < COUNT; i++) {
		pkt.type = i;
		CHECK(eco_conn_send(conn, &pkt) == 0);
	}
	/* More than the socket takes at once, so the rest must be queued, and
	 * the queue must refuse to grow for ever. */
	CHECK(conn->tx_len > conn->tx_off);
	while (eco_conn_send(conn, &pkt) == 0)
		CHECK(conn->tx_len <= 4u * 1024u * 1024u);
	CHECK(conn->state == ECO_CONN_OPEN);
}

static void packet(struct eco_conn *conn, const struct eco_packet *pkt)
{
	struct side *side = conn->owner;

	CHECK(pkt->length == SIZE && !memcmp(pkt->payload, data, SIZE));
	if (side->received < COUNT)
		CHECK(pkt->type == side->received);
	if (++side->received == COUNT && ++*side->finished == 2)
		eco_loop_quit(side->loop);
}

static void closed(struct eco_conn *conn, enum eco_conn_state last)
{
	(void)conn;
	(void)last;
}

int main(void)
{
	static const struct eco_conn_ops ops = { authorize, ready, packet, closed };
	char dir[] = "/tmp/eco-test-XXXXXX";
	char path[ECO_PATH_MAX];
	struct eco_identity ident;
	struct eco_loop *loop = eco_loop_new();
	int finished = 0;
	struct side sa = { loop, 0, &finished }, sb = { loop, 0, &finished };
	struct eco_conn *a, *b;
	SSL_CTX *tls;
	int fds[2];

	for (size_t i = 0; i < SIZE; i++)
		data[i] = (uint8_t)(i * 7 + i / 251);
	CHECK(loop && mkdtemp(dir) && eco_path(path, sizeof(path), dir, "key") == 0);
	CHECK(eco_identity_load(&ident, path) == 0);
	CHECK((tls = eco_tls_context(&ident)) != NULL);
	CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fds) == 0);
	a = eco_conn_new(loop, tls, fds[0], true, &ops, &sa);
	b = eco_conn_new(loop, tls, fds[1], false, &ops, &sb);
	CHECK(a && b);
	memcpy(a->id, ident.id, sizeof(a->id));

	alarm(30); /* a lost wakeup would hang here */
	CHECK(eco_loop_run(loop) == 0 && finished == 2);

	eco_conn_close(a, "done");
	eco_conn_close(a, "twice is fine");
	eco_conn_close(b, "done");
	eco_conn_free(a);
	eco_conn_free(b);
	SSL_CTX_free(tls);
	eco_identity_free(&ident);
	eco_loop_free(loop);
	unlink(path);
	rmdir(dir);
	return 0;
}
