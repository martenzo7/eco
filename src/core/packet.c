#include "eco/packet.h"

#include <string.h>

enum eco_decode_result eco_packet_decode(const uint8_t *buf, size_t len,
					 struct eco_packet *pkt,
					 size_t *consumed)
{
	uint32_t length;

	if (len < ECO_PACKET_HEADER_SIZE)
		return ECO_DECODE_NEED_MORE;

	length = (uint32_t)buf[0] << 24 | (uint32_t)buf[1] << 16 |
		 (uint32_t)buf[2] << 8 | (uint32_t)buf[3];

	/* Reject before buffering, so a peer cannot make us wait for 4 GiB. */
	if (length > ECO_PACKET_MAX_PAYLOAD || buf[6] != 0 || buf[7] != 0)
		return ECO_DECODE_INVALID;
	if (len - ECO_PACKET_HEADER_SIZE < length)
		return ECO_DECODE_NEED_MORE;

	pkt->length = length;
	pkt->channel = buf[4];
	pkt->type = buf[5];
	pkt->payload = buf + ECO_PACKET_HEADER_SIZE;
	*consumed = ECO_PACKET_HEADER_SIZE + (size_t)length;
	return ECO_DECODE_OK;
}

size_t eco_packet_encode(const struct eco_packet *pkt, uint8_t *buf, size_t cap)
{
	size_t total = ECO_PACKET_HEADER_SIZE + (size_t)pkt->length;

	if (pkt->length > ECO_PACKET_MAX_PAYLOAD || cap < total)
		return 0;

	buf[0] = (uint8_t)(pkt->length >> 24);
	buf[1] = (uint8_t)(pkt->length >> 16);
	buf[2] = (uint8_t)(pkt->length >> 8);
	buf[3] = (uint8_t)pkt->length;
	buf[4] = pkt->channel;
	buf[5] = pkt->type;
	buf[6] = 0;
	buf[7] = 0;
	if (pkt->length > 0)
		memcpy(buf + ECO_PACKET_HEADER_SIZE, pkt->payload, pkt->length);
	return total;
}
