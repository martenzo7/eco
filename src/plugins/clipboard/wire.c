#include "wire.h"

#include <string.h>

/* Counting this far by copying is impossible, and it leaves room to go on. */
#define COUNTER_MAX (UINT64_C(1) << 62)

int clip_compare(const struct clip_version *a, const struct clip_version *b)
{
	if (a->counter != b->counter)
		return a->counter < b->counter ? -1 : 1;
	return memcmp(a->origin, b->origin, ECO_ID_SIZE);
}

void clip_encode(const struct clip_version *version, uint8_t out[CLIP_HEADER_SIZE])
{
	for (int i = 0; i < 8; i++)
		out[i] = (uint8_t)(version->counter >> (56 - 8 * i));
	memcpy(out + 8, version->origin, ECO_ID_SIZE);
}

int clip_decode(const struct eco_packet *pkt, struct clip_version *version,
		const char **text, size_t *len)
{
	if (pkt->length < CLIP_HEADER_SIZE)
		return -1;
	version->counter = 0;
	for (int i = 0; i < 8; i++)
		version->counter = version->counter << 8 | pkt->payload[i];
	memcpy(version->origin, pkt->payload + 8, ECO_ID_SIZE);
	*text = (const char *)pkt->payload + CLIP_HEADER_SIZE;
	*len = pkt->length - CLIP_HEADER_SIZE;
	if (version->counter > COUNTER_MAX)
		return -1;
	if (pkt->type == CLIP_STATE)
		return 0;
	return pkt->type == CLIP_TEXT && version->counter > 0 && *len > 0 &&
	       clip_valid_text(*text, *len) ? 0 : -1;
}

bool clip_valid_text(const char *text, size_t len)
{
	const unsigned char *p = (const unsigned char *)text, *end = p + len;

	while (p < end) {
		uint32_t c = *p++;
		uint32_t least;
		int more;

		if (c == 0)
			return false;
		if (c < 0x80)
			continue;
		if (c >= 0xc2 && c < 0xe0) {
			more = 1, least = 0x80, c &= 0x1f;
		} else if (c >= 0xe0 && c < 0xf0) {
			more = 2, least = 0x800, c &= 0x0f;
		} else if (c >= 0xf0 && c < 0xf5) {
			more = 3, least = 0x10000, c &= 0x07;
		} else {
			return false;
		}
		if (end - p < more)
			return false;
		while (more-- > 0) {
			if ((*p & 0xc0) != 0x80)
				return false;
			c = c << 6 | (*p++ & 0x3f);
		}
		if (c < least || c > 0x10ffff || (c >= 0xd800 && c < 0xe000))
			return false;
	}
	return true;
}
