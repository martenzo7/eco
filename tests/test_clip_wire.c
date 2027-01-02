#include <string.h>

#include "../src/plugins/clipboard/wire.h"
#include "check.h"

static bool valid(const char *s)
{
	return clip_valid_text(s, strlen(s));
}

static int decode(uint8_t type, const uint8_t *buf, size_t len)
{
	struct eco_packet pkt = { .channel = ECO_CHANNEL_CLIPBOARD, .type = type,
				  .length = (uint32_t)len, .payload = buf };
	struct clip_version version;
	const char *text;
	size_t text_len;
	int ret = clip_decode(&pkt, &version, &text, &text_len);

	if (ret == 0)
		CHECK(text == (const char *)buf + CLIP_HEADER_SIZE &&
		      text_len == len - CLIP_HEADER_SIZE);
	return ret;
}

int main(void)
{
	struct clip_version a = { .counter = 0x0102030405060708, .origin = { 1 } }, b = a;
	uint8_t buf[CLIP_HEADER_SIZE + 4];

	CHECK(clip_compare(&a, &b) == 0);
	b.origin[31] = 1;
	CHECK(clip_compare(&a, &b) < 0 && clip_compare(&b, &a) > 0);
	a.counter++;
	CHECK(clip_compare(&a, &b) > 0);

	CHECK(valid("plain\n\ttext") && valid("caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80"));
	CHECK(!clip_valid_text("a\0b", 3));
	CHECK(!valid("\xc3") && !valid("\xc0\xaf") && !valid("\xe0\x80\xaf"));
	CHECK(!valid("\xed\xa0\x80") && !valid("\xf4\x90\x80\x80") && !valid("\x80"));

	clip_encode(&a, buf);
	memcpy(buf + CLIP_HEADER_SIZE, "text", 4);
	CHECK(buf[0] == 1 && buf[7] == 9);
	CHECK(decode(CLIP_TEXT, buf, sizeof(buf)) == 0);
	CHECK(decode(CLIP_STATE, buf, CLIP_HEADER_SIZE) == 0);
	CHECK(decode(CLIP_TEXT, buf, CLIP_HEADER_SIZE) == -1); /* empty */
	CHECK(decode(3, buf, sizeof(buf)) == -1);
	for (size_t i = 0; i < CLIP_HEADER_SIZE; i++)
		CHECK(decode(CLIP_STATE, buf, i) == -1);
	buf[0] = 0xff; /* a counter that could never be overtaken */
	CHECK(decode(CLIP_TEXT, buf, sizeof(buf)) == -1);

	srand(1); /* random input in exactly sized blocks, for the sanitizers */
	for (int i = 0; i < 100000; i++) {
		size_t len = (size_t)(rand() % 60);
		uint8_t *p = malloc(len ? len : 1);

		CHECK(p);
		for (size_t j = 0; j < len; j++)
			p[j] = (uint8_t)(j < 8 ? 0 : rand());
		if (len > 8)
			p[7] = 1;
		decode((uint8_t)(rand() % 4), p, len);
		clip_valid_text((const char *)p, len);
		free(p);
	}
	return 0;
}
