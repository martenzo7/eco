#ifndef ECO_PACKET_H
#define ECO_PACKET_H

#include <stddef.h>
#include <stdint.h>

/* Wire format: see docs/protocol.md. */
#define ECO_PACKET_HEADER_SIZE 8u
#define ECO_PACKET_MAX_PAYLOAD (1024u * 1024u)

/* Channel numbers are part of the protocol: never renumber them. */
enum eco_channel {
	ECO_CHANNEL_CORE = 0,
	ECO_CHANNEL_CLIPBOARD = 1,
	ECO_CHANNEL_AUDIO = 2,
	ECO_CHANNEL_CAMERA = 3,
	ECO_CHANNEL_MIRROR = 4,
	ECO_CHANNEL_SIDECAR = 5,
	ECO_CHANNEL_UNLOCK = 6,
};

struct eco_packet {
	uint8_t channel;
	uint8_t type; /* meaning is defined by the channel */
	uint32_t length;
	const uint8_t *payload; /* borrowed, not owned */
};

enum eco_decode_result {
	ECO_DECODE_OK,
	ECO_DECODE_NEED_MORE,
	ECO_DECODE_INVALID, /* close the connection */
};

/* Decodes one packet from the start of buf. On OK, *consumed is its full size
 * and pkt->payload points into buf. Otherwise the outputs are untouched. */
enum eco_decode_result eco_packet_decode(const uint8_t *buf, size_t len,
					 struct eco_packet *pkt,
					 size_t *consumed);

/* Returns bytes written, or 0 if the payload is too big or buf too small. */
size_t eco_packet_encode(const struct eco_packet *pkt, uint8_t *buf, size_t cap);

#endif
