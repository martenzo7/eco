#include "eco/util.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

int64_t eco_now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_BOOTTIME, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void eco_hex_encode(const uint8_t *in, size_t len, char *out)
{
	static const char digits[] = "0123456789abcdef";

	for (size_t i = 0; i < len; i++) {
		out[2 * i] = digits[in[i] >> 4];
		out[2 * i + 1] = digits[in[i] & 15];
	}
	out[2 * len] = '\0';
}

static int hex_digit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int eco_hex_decode(const char *hex, uint8_t *out, size_t len)
{
	if (strlen(hex) != 2 * len)
		return -1;
	for (size_t i = 0; i < len; i++) {
		int hi = hex_digit(hex[2 * i]);
		int lo = hex_digit(hex[2 * i + 1]);

		if (hi < 0 || lo < 0)
			return -1;
		out[i] = (uint8_t)(hi << 4 | lo);
	}
	return 0;
}

int eco_parse_long(const char *s, long min, long max, long *out)
{
	char *end;
	long v;

	if (*s < '0' || *s > '9')
		return -1;
	errno = 0;
	v = strtol(s, &end, 10);
	if (errno || *end || v < min || v > max)
		return -1;
	*out = v;
	return 0;
}

void eco_clean_name(char *name)
{
	unsigned char *p = (unsigned char *)name;

	if (!*p) {
		strcpy(name, "?"); /* every name buffer holds at least this */
		return;
	}
	for (; *p; p++) {
		if (*p < 0x20 || *p == 0x7f)
			*p = '?';
		/* C1 control characters, encoded as UTF-8. */
		else if (*p == 0xc2 && p[1] >= 0x80 && p[1] < 0xa0)
			*p = p[1] = '?';
	}
}

int eco_path(char *out, size_t cap, const char *dir, const char *name)
{
	int n = snprintf(out, cap, "%s/%s", dir, name);

	if (n < 0 || (size_t)n >= cap) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return 0;
}

static int make_dirs(const char *path)
{
	char tmp[ECO_PATH_MAX];
	size_t len = strlen(path);

	if (len >= sizeof(tmp)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(tmp, path, len + 1);
	for (char *p = tmp + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		if (mkdir(tmp, 0700) < 0 && errno != EEXIST)
			return -1;
		*p = '/';
	}
	return mkdir(tmp, 0700) < 0 && errno != EEXIST ? -1 : 0;
}

/* $env/eco, or $HOME/fallback/eco. */
static int xdg_dir(char *out, size_t cap, const char *env, const char *fallback)
{
	char base[ECO_PATH_MAX];
	const char *dir = getenv(env);

	if (!dir || dir[0] != '/') {
		const char *home = getenv("HOME");

		if (!fallback || !home || home[0] != '/') {
			errno = ENOENT;
			return -1;
		}
		if (eco_path(base, sizeof(base), home, fallback) < 0)
			return -1;
		dir = base;
	}
	return eco_path(out, cap, dir, "eco");
}

int eco_config_dir(char *out, size_t cap)
{
	return xdg_dir(out, cap, "XDG_CONFIG_HOME", ".config");
}

int eco_data_dir(char *out, size_t cap)
{
	return xdg_dir(out, cap, "XDG_DATA_HOME", ".local/share") < 0 ? -1 : make_dirs(out);
}

int eco_runtime_dir(char *out, size_t cap)
{
	return xdg_dir(out, cap, "XDG_RUNTIME_DIR", NULL) < 0 ? -1 : make_dirs(out);
}

ssize_t eco_read_file(const char *path, char *buf, size_t cap)
{
	size_t len = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0)
		return -1;
	while (len < cap) {
		ssize_t n = read(fd, buf + len, cap - len);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			int err = errno;

			close(fd);
			errno = err;
			return -1;
		}
		if (n == 0)
			break;
		len += (size_t)n;
	}
	close(fd);
	if (len == cap) {
		errno = EFBIG;
		return -1;
	}
	buf[len] = '\0';
	return (ssize_t)len;
}

int eco_write_file(const char *path, const void *data, size_t len)
{
	char tmp[ECO_PATH_MAX + 16];
	const char *p = data;
	int n = snprintf(tmp, sizeof(tmp), "%s.XXXXXX", path);
	int fd, err;

	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	fd = mkostemp(tmp, O_CLOEXEC); /* creates with mode 0600 */
	if (fd < 0)
		return -1;
	while (len > 0) {
		ssize_t w = write(fd, p, len);

		if (w < 0 && errno == EINTR)
			continue;
		if (w < 0)
			goto fail;
		p += w;
		len -= (size_t)w;
	}
	if (fsync(fd) < 0 || rename(tmp, path) < 0)
		goto fail;
	close(fd);
	return 0;
fail:
	err = errno;
	close(fd);
	unlink(tmp);
	errno = err;
	return -1;
}
