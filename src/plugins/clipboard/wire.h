#ifndef ECO_CLIPBOARD_WIRE_H
#define ECO_CLIPBOARD_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "eco/identity.h"
#include "eco/packet.h"

/* Messages on the clipboard channel. Both start with a version: a counter of
 * 8 bytes, then the ID of the device where the text was copied. */
enum clip_type {
	CLIP_STATE = 1, /* the version that the sender has */
	CLIP_TEXT = 2,  /* followed by UTF-8 text */
};

#define CLIP_HEADER_SIZE (8 + ECO_ID_SIZE)
#define CLIP_TEXT_MAX (ECO_PACKET_MAX_PAYLOAD - CLIP_HEADER_SIZE)

/* Every copy counts one higher than the newest one known. If two devices copy
 * at the same moment, the ID decides, so that everyone picks the same one. */
struct clip_version {
	uint64_t counter; /* 0: nothing copied yet */
	uint8_t origin[ECO_ID_SIZE];
};

int clip_compare(const struct clip_version *a, const struct clip_version *b);
void clip_encode(const struct clip_version *version, uint8_t out[CLIP_HEADER_SIZE]);

/* Checks a whole message. *text points into the payload. Returns 0 or -1. */
int clip_decode(const struct eco_packet *pkt, struct clip_version *version,
		const char **text, size_t *len);

/* True for valid UTF-8 without zero bytes. */
bool clip_valid_text(const char *text, size_t len);

#endif
