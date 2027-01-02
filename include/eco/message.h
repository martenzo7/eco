#ifndef ECO_MESSAGE_H
#define ECO_MESSAGE_H

#include <stddef.h>
#include <stdint.h>

#include "eco/identity.h"

/* Messages on the core channel and the pairing link. See docs/protocol.md. */
#define ECO_PROTOCOL_VERSION 1
#define ECO_NAME_MAX 64
#define ECO_SECRET_SIZE 16
#define ECO_HOST_MAX 64
#define ECO_URI_MAX 256
#define ECO_MESSAGE_MAX (32 + ECO_NAME_MAX + 8)

enum eco_core_type {
	ECO_CORE_HELLO = 1,
	ECO_CORE_PING = 2,
	ECO_CORE_PONG = 3,
	ECO_CORE_PAIR = 4,
	/* Pairing by comparing a code, in this order; see eco/code.h. */
	ECO_CORE_CODE_START = 5,
	ECO_CORE_CODE_COMMIT = 6,
	ECO_CORE_CODE_NONCE = 7,
	ECO_CORE_CODE_REVEAL = 8,
	ECO_CORE_CODE_ACCEPT = 9,
};

struct eco_hello {
	uint8_t version;
	char name[ECO_NAME_MAX + 1];
	uint32_t channels; /* bit n set: the sender has channel n running */
	uint16_t port;     /* where the sender listens; 0: unknown */
};

struct eco_pair {
	uint8_t secret[ECO_SECRET_SIZE];
	char name[ECO_NAME_MAX + 1];
};

struct eco_pair_uri {
	char host[ECO_HOST_MAX]; /* numeric IPv4 or IPv6 address */
	uint16_t port;
	uint8_t id[ECO_ID_SIZE];
	uint8_t secret[ECO_SECRET_SIZE];
};

/* Encoders return the size written; buf needs ECO_MESSAGE_MAX bytes. */
size_t eco_hello_encode(const struct eco_hello *msg, uint8_t *buf);
size_t eco_pair_encode(const struct eco_pair *msg, uint8_t *buf);

/* A name by itself. Decoding returns the bytes used, or 0 if malformed. */
size_t eco_name_encode(const char *name, uint8_t *buf);
size_t eco_name_decode(char name[ECO_NAME_MAX + 1], const uint8_t *buf, size_t len);

/* Decoders return 0 or -1, and clean up the name. Extra bytes at the end are
 * ignored, so that later versions can add fields. */
int eco_hello_decode(struct eco_hello *msg, const uint8_t *buf, size_t len);
int eco_pair_decode(struct eco_pair *msg, const uint8_t *buf, size_t len);

int eco_pair_uri_format(const struct eco_pair_uri *uri, char *out, size_t cap);
int eco_pair_uri_parse(struct eco_pair_uri *uri, const char *text);

#endif
