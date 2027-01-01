#include "eco/log.h"

#include <stdarg.h>
#include <stdio.h>

static enum eco_log_level max_level = ECO_LOG_INFO;

void eco_log_set_level(enum eco_log_level level)
{
	max_level = level;
}

void eco_log(enum eco_log_level level, const char *fmt, ...)
{
	static const char *const names[] = { "error", "warn", "info", "debug" };
	va_list ap;

	if (level > max_level)
		return;
	fprintf(stderr, "ecod: %s: ", names[level]);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}
