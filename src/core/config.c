#include "eco/config.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "eco/log.h"
#include "eco/util.h"

void eco_config_defaults(struct eco_config *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	if (gethostname(cfg->name, sizeof(cfg->name) - 1) < 0)
		cfg->name[0] = '\0';
	eco_clean_name(cfg->name);
	cfg->port = 47321;
	cfg->discovery = true;
	cfg->clipboard = true;
	cfg->ping_interval = 15000;
	cfg->ping_timeout = 45000;
}

static char *trim(char *s)
{
	char *end;

	s += strspn(s, " \t\r");
	end = s + strlen(s);
	while (end > s && strchr(" \t\r", end[-1]))
		end--;
	*end = '\0';
	return s;
}

static int parse_bool(const char *val, bool *out)
{
	if (strcmp(val, "yes") != 0 && strcmp(val, "no") != 0)
		return -1;
	*out = val[0] == 'y';
	return 0;
}

static int set(struct eco_config *cfg, const char *key, const char *val)
{
	long n;

	if (!strcmp(key, "name")) {
		if (!*val || strlen(val) > ECO_NAME_MAX)
			return -1;
		strcpy(cfg->name, val);
		eco_clean_name(cfg->name);
	} else if (!strcmp(key, "listen")) {
		if (strlen(val) >= sizeof(cfg->listen))
			return -1;
		strcpy(cfg->listen, val);
	} else if (!strcmp(key, "port")) {
		if (eco_parse_long(val, 1, 65535, &n) < 0)
			return -1;
		cfg->port = (uint16_t)n;
	} else if (!strcmp(key, "discovery")) {
		return parse_bool(val, &cfg->discovery);
	} else if (!strcmp(key, "clipboard")) {
		return parse_bool(val, &cfg->clipboard);
	} else if (!strcmp(key, "ping_interval")) {
		if (eco_parse_long(val, 1, 86400, &n) < 0)
			return -1;
		cfg->ping_interval = n * 1000;
	} else if (!strcmp(key, "ping_timeout")) {
		if (eco_parse_long(val, 1, 86400, &n) < 0)
			return -1;
		cfg->ping_timeout = n * 1000;
	} else {
		return -1;
	}
	return 0;
}

int eco_config_load(struct eco_config *cfg, const char *path, int required)
{
	char buf[8192];
	char *next = buf;
	char *line;

	if (eco_read_file(path, buf, sizeof(buf)) < 0) {
		if (errno == ENOENT && !required)
			return 0;
		eco_log(ECO_LOG_ERROR, "%s: %s", path, strerror(errno));
		return -1;
	}
	for (int no = 1; (line = strsep(&next, "\n")); no++) {
		char *val;

		line = trim(line);
		if (!*line || *line == '#')
			continue;
		val = strchr(line, '=');
		if (val)
			*val++ = '\0';
		if (!val || set(cfg, trim(line), trim(val)) < 0) {
			eco_log(ECO_LOG_ERROR, "%s:%d: unknown key or invalid value", path, no);
			return -1;
		}
	}
	if (cfg->ping_timeout <= cfg->ping_interval) {
		eco_log(ECO_LOG_ERROR, "%s: ping_timeout must be longer than ping_interval", path);
		return -1;
	}
	return 0;
}
