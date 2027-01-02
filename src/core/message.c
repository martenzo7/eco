#include "eco/message.h"

#include <stdio.h>
#include <string.h>

#include "eco/util.h"

size_t eco_name_encode(const char *name, uint8_t *buf)
{
	size_t len = strnlen(name, ECO_NAME_MAX);

	buf[0] = (uint8_t)len;
	memcpy(buf + 1, name, len);
	return len + 1;
}

size_t eco_name_decode(char name[ECO_NAME_MAX + 1], const uint8_t *buf, size_t len)
{
	size_t n;

	if (len < 1)
		return 0;
	n = buf[0];
	if (n > ECO_NAME_MAX || n > len - 1 || memchr(buf + 1, '\0', n))
		return 0;
	memcpy(name, buf + 1, n);
	name[n] = '\0';
	eco_clean_name(name);
	return n + 1;
}

size_t eco_hello_encode(const struct eco_hello *msg, uint8_t *buf)
{
	size_t n = 1;

	buf[0] = msg->version;
	n += eco_name_encode(msg->name, buf + n);
	buf[n++] = (uint8_t)(msg->channels >> 24);
	buf[n++] = (uint8_t)(msg->channels >> 16);
	buf[n++] = (uint8_t)(msg->channels >> 8);
	buf[n++] = (uint8_t)msg->channels;
	buf[n++] = (uint8_t)(msg->port >> 8);
	buf[n++] = (uint8_t)msg->port;
	return n;
}

int eco_hello_decode(struct eco_hello *msg, const uint8_t *buf, size_t len)
{
	size_t n;

	if (len < 1)
		return -1;
	msg->version = buf[0];
	n = eco_name_decode(msg->name, buf + 1, len - 1);
	if (n == 0 || len - 1 - n < 4)
		return -1;
	buf += 1 + n;
	msg->channels = (uint32_t)buf[0] << 24 | (uint32_t)buf[1] << 16 |
			(uint32_t)buf[2] << 8 | (uint32_t)buf[3];
	/* Added later: older versions do not send it. */
	msg->port = 0;
	if (len - 1 - n >= 6)
		msg->port = (uint16_t)(buf[4] << 8 | buf[5]);
	return 0;
}

size_t eco_pair_encode(const struct eco_pair *msg, uint8_t *buf)
{
	memcpy(buf, msg->secret, ECO_SECRET_SIZE);
	return ECO_SECRET_SIZE + eco_name_encode(msg->name, buf + ECO_SECRET_SIZE);
}

int eco_pair_decode(struct eco_pair *msg, const uint8_t *buf, size_t len)
{
	if (len < ECO_SECRET_SIZE)
		return -1;
	memcpy(msg->secret, buf, ECO_SECRET_SIZE);
	return eco_name_decode(msg->name, buf + ECO_SECRET_SIZE, len - ECO_SECRET_SIZE) ? 0 : -1;
}

int eco_pair_uri_format(const struct eco_pair_uri *uri, char *out, size_t cap)
{
	char id[2 * ECO_ID_SIZE + 1];
	char secret[2 * ECO_SECRET_SIZE + 1];
	int n;

	eco_hex_encode(uri->id, sizeof(uri->id), id);
	eco_hex_encode(uri->secret, sizeof(uri->secret), secret);
	n = snprintf(out, cap, "eco://pair?host=%s&port=%u&id=%s&secret=%s",
		     uri->host, uri->port, id, secret);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}

int eco_pair_uri_parse(struct eco_pair_uri *uri, const char *text)
{
	static const char prefix[] = "eco://pair?";
	char buf[ECO_URI_MAX];
	char *save = NULL;
	unsigned seen = 0;
	long port;

	if (strncmp(text, prefix, strlen(prefix)) != 0)
		return -1;
	text += strlen(prefix);
	if (strlen(text) >= sizeof(buf))
		return -1;
	strcpy(buf, text);

	for (char *f = strtok_r(buf, "&", &save); f; f = strtok_r(NULL, "&", &save)) {
		char *val = strchr(f, '=');

		if (!val)
			return -1;
		*val++ = '\0';
		if (!strcmp(f, "host")) {
			/* Only address characters: this ends up in the peers file. */
			if (!*val || strlen(val) >= sizeof(uri->host) ||
			    strspn(val, "0123456789abcdefghijklmnopqrstuvwxyz"
					"ABCDEFGHIJKLMNOPQRSTUVWXYZ.:%-_") != strlen(val))
				return -1;
			strcpy(uri->host, val);
			seen |= 1;
		} else if (!strcmp(f, "port")) {
			if (eco_parse_long(val, 1, 65535, &port) < 0)
				return -1;
			uri->port = (uint16_t)port;
			seen |= 2;
		} else if (!strcmp(f, "id")) {
			if (eco_hex_decode(val, uri->id, sizeof(uri->id)) < 0)
				return -1;
			seen |= 4;
		} else if (!strcmp(f, "secret")) {
			if (eco_hex_decode(val, uri->secret, sizeof(uri->secret)) < 0)
				return -1;
			seen |= 8;
		}
	}
	return seen == 15 ? 0 : -1;
}
