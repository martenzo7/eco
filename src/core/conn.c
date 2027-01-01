#include "eco/conn.h"

#include <errno.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "eco/log.h"
#include "eco/util.h"

#define RX_INITIAL 4096u
#define RX_MAX (ECO_PACKET_HEADER_SIZE + ECO_PACKET_MAX_PAYLOAD)
#define TX_MAX (4u * 1024u * 1024u)
/* Peers that are not trusted yet only ever need tiny packets. */
#define GREETING_MAX 1024u
/* Reads per wakeup, so that one busy peer cannot starve the others. */
#define READ_BUDGET 16

/* Replaces certificate chain checks: only the key counts. TLS itself still
 * proves that the peer holds the matching private key. */
static int verify_peer(X509_STORE_CTX *store, void *unused)
{
	SSL *ssl = X509_STORE_CTX_get_ex_data(store, SSL_get_ex_data_X509_STORE_CTX_idx());
	struct eco_conn *conn = SSL_get_app_data(ssl);
	X509 *cert = X509_STORE_CTX_get0_cert(store);
	uint8_t id[ECO_ID_SIZE];

	(void)unused;
	if (cert && eco_cert_id(cert, id) == 0 && conn->ops->authorize(conn, id)) {
		memcpy(conn->id, id, sizeof(id));
		X509_STORE_CTX_set_error(store, X509_V_OK);
		return 1;
	}
	X509_STORE_CTX_set_error(store, X509_V_ERR_CERT_REJECTED);
	return 0;
}

SSL_CTX *eco_tls_context(const struct eco_identity *ident)
{
	SSL_CTX *tls = SSL_CTX_new(TLS_method());

	if (!tls)
		return NULL;
	if (SSL_CTX_set_min_proto_version(tls, TLS1_3_VERSION) != 1 ||
	    SSL_CTX_use_certificate(tls, ident->cert) != 1 ||
	    SSL_CTX_use_PrivateKey(tls, ident->key) != 1 ||
	    SSL_CTX_set_num_tickets(tls, 0) != 1) {
		SSL_CTX_free(tls);
		return NULL;
	}
	/* A resumed session would skip verify_peer, so never resume. */
	SSL_CTX_set_session_cache_mode(tls, SSL_SESS_CACHE_OFF);
	SSL_CTX_set_options(tls, SSL_OP_NO_TICKET);
	SSL_CTX_set_verify(tls, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);
	SSL_CTX_set_cert_verify_callback(tls, verify_peer, NULL);
	SSL_CTX_set_mode(tls, SSL_MODE_ENABLE_PARTIAL_WRITE |
			      SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
	return tls;
}

static void update_events(struct eco_conn *conn)
{
	uint32_t want = EPOLLIN;

	if (conn->state == ECO_CONN_CLOSED)
		return;
	if (conn->state == ECO_CONN_CONNECTING)
		want = EPOLLOUT;
	else if (conn->tx_len > conn->tx_off || SSL_want_write(conn->ssl))
		want |= EPOLLOUT;
	if (want == conn->events)
		return;
	if (eco_loop_modify(conn->loop, &conn->src, want) < 0)
		eco_conn_close(conn, strerror(errno));
	else
		conn->events = want;
}

/* Handles a failed SSL call. Returns if it only needs to be retried later. */
static void ssl_error(struct eco_conn *conn, int ret, const char *during)
{
	int saved = errno;
	int err = SSL_get_error(conn->ssl, ret);
	unsigned long detail;
	const char *reason = NULL;

	if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE)
		return;
	if (err == SSL_ERROR_ZERO_RETURN) {
		eco_conn_close(conn, "closed by peer");
		return;
	}
	conn->ssl_failed = true;
	detail = ERR_peek_error();
	if (detail)
		reason = ERR_reason_error_string(detail);
	else if (err == SSL_ERROR_SYSCALL && saved)
		reason = strerror(saved);
	eco_conn_close(conn, reason ? reason : during);
}

static void flush(struct eco_conn *conn)
{
	while (conn->state != ECO_CONN_CLOSED && conn->tx_off < conn->tx_len) {
		size_t done = 0;
		int ret;

		ERR_clear_error();
		errno = 0;
		ret = SSL_write_ex(conn->ssl, conn->tx + conn->tx_off,
				   conn->tx_len - conn->tx_off, &done);
		if (ret != 1) {
			ssl_error(conn, ret, "write failed");
			return;
		}
		conn->tx_off += done;
	}
	if (conn->tx_off == conn->tx_len)
		conn->tx_off = conn->tx_len = 0;
}

static void handle_packets(struct eco_conn *conn)
{
	size_t off = 0;

	for (;;) {
		struct eco_packet pkt;
		size_t used = 0;
		enum eco_decode_result res =
			eco_packet_decode(conn->rx + off, conn->rx_len - off, &pkt, &used);

		if (res == ECO_DECODE_INVALID) {
			eco_conn_close(conn, "invalid packet");
			return;
		}
		if (res == ECO_DECODE_NEED_MORE)
			break;
		off += used;
		conn->ops->packet(conn, &pkt);
		if (conn->state == ECO_CONN_CLOSED)
			return;
	}
	conn->rx_len -= off;
	memmove(conn->rx, conn->rx + off, conn->rx_len);
	if (conn->state == ECO_CONN_GREETING && conn->rx_len > GREETING_MAX)
		eco_conn_close(conn, "packet too large before greeting");
}

static void receive(struct eco_conn *conn)
{
	int budget = READ_BUDGET;

	/* SSL_pending data is invisible to epoll, so it must be drained. */
	while (conn->state != ECO_CONN_CLOSED &&
	       (budget-- > 0 || SSL_pending(conn->ssl) > 0)) {
		size_t got = 0;
		int ret;

		if (conn->rx_len == conn->rx_cap) {
			size_t cap = conn->rx_cap ? conn->rx_cap * 2 : RX_INITIAL;
			uint8_t *rx;

			if (cap > RX_MAX)
				cap = RX_MAX;
			rx = realloc(conn->rx, cap);
			if (!rx) {
				eco_conn_close(conn, "out of memory");
				return;
			}
			conn->rx = rx;
			conn->rx_cap = cap;
		}
		ERR_clear_error();
		errno = 0;
		ret = SSL_read_ex(conn->ssl, conn->rx + conn->rx_len,
				  conn->rx_cap - conn->rx_len, &got);
		if (ret != 1) {
			ssl_error(conn, ret, "connection lost");
			return;
		}
		conn->rx_len += got;
		conn->last_rx = eco_now_ms();
		handle_packets(conn);
	}
}

static void handshake(struct eco_conn *conn)
{
	int ret;

	ERR_clear_error();
	errno = 0;
	ret = SSL_do_handshake(conn->ssl);
	if (ret != 1) {
		ssl_error(conn, ret, "handshake failed");
		return;
	}
	conn->state = ECO_CONN_GREETING;
	conn->last_rx = eco_now_ms();
	conn->ops->ready(conn);
}

static void on_io(int fd, uint32_t events, void *data)
{
	struct eco_conn *conn = data;

	(void)events; /* errors show up in the calls below */
	if (conn->state == ECO_CONN_CONNECTING) {
		int err = 0;
		socklen_t len = sizeof(err);

		if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0)
			err = errno;
		if (err) {
			eco_conn_close(conn, strerror(err));
			return;
		}
		conn->state = ECO_CONN_HANDSHAKE;
	}
	if (conn->state == ECO_CONN_HANDSHAKE)
		handshake(conn);
	if (conn->state == ECO_CONN_GREETING || conn->state == ECO_CONN_OPEN) {
		flush(conn);
		receive(conn);
	}
	update_events(conn);
}

struct eco_conn *eco_conn_new(struct eco_loop *loop, SSL_CTX *tls, int fd,
			      bool outgoing, const struct eco_conn_ops *ops,
			      void *owner)
{
	struct eco_conn *conn = calloc(1, sizeof(*conn));

	if (!conn)
		goto fail;
	conn->ops = ops;
	conn->owner = owner;
	conn->loop = loop;
	conn->outgoing = outgoing;
	conn->state = outgoing ? ECO_CONN_CONNECTING : ECO_CONN_HANDSHAKE;
	conn->events = outgoing ? EPOLLOUT : EPOLLIN;
	conn->src = (struct eco_source){ .fd = fd, .fn = on_io, .data = conn };
	conn->created = conn->last_rx = eco_now_ms();
	conn->ssl = SSL_new(tls);
	if (!conn->ssl || SSL_set_fd(conn->ssl, fd) != 1)
		goto fail;
	SSL_set_app_data(conn->ssl, conn);
	if (outgoing)
		SSL_set_connect_state(conn->ssl);
	else
		SSL_set_accept_state(conn->ssl);
	if (eco_loop_add(loop, &conn->src, conn->events) < 0)
		goto fail;
	return conn;
fail:
	if (conn)
		SSL_free(conn->ssl);
	free(conn);
	close(fd);
	return NULL;
}

void eco_conn_close(struct eco_conn *conn, const char *reason)
{
	enum eco_conn_state last = conn->state;
	char id[9] = "unknown";

	if (last == ECO_CONN_CLOSED)
		return;
	if (last >= ECO_CONN_GREETING || conn->outgoing)
		eco_hex_encode(conn->id, 4, id);
	eco_log(last == ECO_CONN_OPEN ? ECO_LOG_INFO : ECO_LOG_DEBUG,
		"connection with %s closed: %s", id, reason);

	if (!conn->ssl_failed && SSL_is_init_finished(conn->ssl)) {
		ERR_clear_error();
		SSL_shutdown(conn->ssl); /* best effort goodbye */
	}
	eco_loop_remove(conn->loop, &conn->src);
	close(conn->src.fd);
	conn->src.fd = -1;
	conn->state = ECO_CONN_CLOSED;
	conn->ops->closed(conn, last);
}

void eco_conn_free(struct eco_conn *conn)
{
	SSL_free(conn->ssl);
	free(conn->rx);
	free(conn->tx);
	OPENSSL_cleanse(conn->secret, sizeof(conn->secret));
	free(conn);
}

int eco_conn_send(struct eco_conn *conn, const struct eco_packet *pkt)
{
	size_t need = ECO_PACKET_HEADER_SIZE + (size_t)pkt->length;

	if ((conn->state != ECO_CONN_GREETING && conn->state != ECO_CONN_OPEN) ||
	    pkt->length > ECO_PACKET_MAX_PAYLOAD)
		return -1;
	if (conn->tx_off > 0) {
		conn->tx_len -= conn->tx_off;
		memmove(conn->tx, conn->tx + conn->tx_off, conn->tx_len);
		conn->tx_off = 0;
	}
	if (need > TX_MAX - conn->tx_len)
		return -1;
	if (conn->tx_len + need > conn->tx_cap) {
		size_t cap = conn->tx_cap ? conn->tx_cap : 1024;
		uint8_t *tx;

		while (cap < conn->tx_len + need)
			cap *= 2;
		tx = realloc(conn->tx, cap);
		if (!tx)
			return -1;
		conn->tx = tx;
		conn->tx_cap = cap;
	}
	conn->tx_len += eco_packet_encode(pkt, conn->tx + conn->tx_len,
					  conn->tx_cap - conn->tx_len);
	flush(conn);
	update_events(conn);
	return conn->state == ECO_CONN_CLOSED ? -1 : 0;
}
