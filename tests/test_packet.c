#include <string.h>

#include "check.h"
#include "eco/packet.h"

int main(void)
{
	static uint8_t big[ECO_PACKET_HEADER_SIZE + ECO_PACKET_MAX_PAYLOAD];
	const uint8_t data[] = "hello";
	struct eco_packet in = { .channel = ECO_CHANNEL_CLIPBOARD, .type = 7,
				 .length = sizeof(data), .payload = data };
	struct eco_packet out;
	uint8_t buf[64];
	size_t used = 0;
	size_t n = eco_packet_encode(&in, buf, sizeof(buf));

	/* Round trip, with every truncation asking for more. */
	CHECK(n == ECO_PACKET_HEADER_SIZE + sizeof(data));
	for (size_t i = 0; i < n; i++)
		CHECK(eco_packet_decode(buf, i, &out, &used) == ECO_DECODE_NEED_MORE);
	CHECK(eco_packet_decode(buf, sizeof(buf), &out, &used) == ECO_DECODE_OK);
	CHECK(used == n && out.channel == in.channel && out.type == in.type);
	CHECK(out.length == in.length && !memcmp(out.payload, data, sizeof(data)));

	/* Output buffer one byte short. */
	CHECK(eco_packet_encode(&in, buf, n - 1) == 0);

	/* Reserved bytes must be zero. */
	buf[7] = 1;
	CHECK(eco_packet_decode(buf, n, &out, &used) == ECO_DECODE_INVALID);

	/* Empty payload. */
	in.length = 0;
	in.payload = NULL;
	CHECK(eco_packet_encode(&in, buf, sizeof(buf)) == ECO_PACKET_HEADER_SIZE);
	CHECK(eco_packet_decode(buf, ECO_PACKET_HEADER_SIZE, &out, &used) == ECO_DECODE_OK);
	CHECK(out.length == 0 && used == ECO_PACKET_HEADER_SIZE);

	/* Largest payload is fine; one more is rejected from the header alone. */
	in.length = ECO_PACKET_MAX_PAYLOAD;
	in.payload = calloc(1, ECO_PACKET_MAX_PAYLOAD);
	CHECK(in.payload);
	CHECK(eco_packet_encode(&in, big, sizeof(big)) == sizeof(big));
	CHECK(eco_packet_decode(big, sizeof(big), &out, &used) == ECO_DECODE_OK);
	free((void *)in.payload);
	big[3] = 1;
	CHECK(eco_packet_decode(big, ECO_PACKET_HEADER_SIZE, &out, &used) == ECO_DECODE_INVALID);
	memset(big, 0xff, 4);
	CHECK(eco_packet_decode(big, ECO_PACKET_HEADER_SIZE, &out, &used) == ECO_DECODE_INVALID);
	return 0;
}
