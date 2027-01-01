#ifndef ECO_CONN_H
#define ECO_CONN_H

#include <openssl/ssl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "eco/code.h"
#include "eco/identity.h"
#include "eco/loop.h"
#include "eco/message.h"
#include "eco/packet.h"

/* One TLS connection. This layer moves packets; net.c decides who may connect
 * and what the packets mean. */

enum eco_conn_state {
	ECO_CONN_CONNECTING, /* TCP connect in progress */
	ECO_CONN_HANDSHAKE,  /* TLS handshake in progress */
	ECO_CONN_GREETING,   /* encrypted, waiting for the peer's HELLO */
	ECO_CONN_OPEN,       /* both sides accepted each other */
	ECO_CONN_CLOSED,     /* socket gone, waiting to be freed */
};

struct eco_conn;

struct eco_conn_ops {
	/* Decides whether to accept the peer during the handshake. */
	bool (*authorize)(struct eco_conn *conn, const uint8_t id[ECO_ID_SIZE]);
	void (*ready)(struct eco_conn *conn); /* entered GREETING */
	void (*packet)(struct eco_conn *conn, const struct eco_packet *pkt);
	void (*closed)(struct eco_conn *conn, enum eco_conn_state last);
};

enum eco_code_stage {
	ECO_CODE_NONE,
	ECO_CODE_STARTED,  /* joiner sent START, or accepter sent COMMIT */
	ECO_CODE_ANSWERED, /* joiner sent NONCE */
	ECO_CODE_READY,    /* digits are valid, waiting for both people */
	ECO_CODE_DONE,
};

/* Pairing by code, driven by net.c. */
struct eco_code {
	enum eco_code_stage stage;
	uint8_t nonce[ECO_NONCE_SIZE];      /* ours */
	uint8_t commitment[ECO_NONCE_SIZE]; /* joiner: what the other side sent */
	char digits[ECO_CODE_DIGITS + 1];
	bool accepted;      /* confirmed here */
	bool peer_accepted; /* confirmed there */
};

struct eco_conn {
	struct eco_conn *next; /* for the owner's list */
	const struct eco_conn_ops *ops;
	void *owner;
	struct eco_loop *loop;
	struct eco_source src;
	uint32_t events;
	SSL *ssl;
	bool ssl_failed;
	enum eco_conn_state state;

	bool outgoing;
	bool pairing;     /* outgoing: pair using the secret below, or a code */
	bool by_code;
	bool provisional; /* incoming: unknown peer that must send PAIR */
	uint8_t id[ECO_ID_SIZE]; /* outgoing: the only peer we accept */
	uint8_t secret[ECO_SECRET_SIZE];
	char host[ECO_HOST_MAX];
	uint16_t port;
	char name[ECO_NAME_MAX + 1];
	uint32_t channels;
	struct eco_code code;

	int64_t created;
	int64_t deadline; /* must be OPEN by then */
	int64_t last_rx;
	int64_t last_ping;

	uint8_t *rx;
	size_t rx_len, rx_cap;
	uint8_t *tx;
	size_t tx_off, tx_len, tx_cap;
};

/* Builds the TLS settings shared by every connection, or returns NULL. */
SSL_CTX *eco_tls_context(const struct eco_identity *ident);

/* Takes over the non-blocking socket fd, and closes it on failure. An outgoing
 * connection starts in CONNECTING, an incoming one in HANDSHAKE. */
struct eco_conn *eco_conn_new(struct eco_loop *loop, SSL_CTX *tls, int fd,
			      bool outgoing, const struct eco_conn_ops *ops,
			      void *owner);

/* Closes the socket at once. The struct stays valid until eco_conn_free(), so
 * this is safe to call from any callback. */
void eco_conn_close(struct eco_conn *conn, const char *reason);

/* Only for CLOSED connections, and never from a connection callback. */
void eco_conn_free(struct eco_conn *conn);

/* Queues a packet. Returns 0, or -1 if the connection is not ready or its
 * queue is full. */
int eco_conn_send(struct eco_conn *conn, const struct eco_packet *pkt);

#endif
