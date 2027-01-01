#ifndef ECO_LOG_H
#define ECO_LOG_H

enum eco_log_level { ECO_LOG_ERROR, ECO_LOG_WARN, ECO_LOG_INFO, ECO_LOG_DEBUG };

void eco_log_set_level(enum eco_log_level level);

/* Writes one line to stderr. Never log keys, clipboard contents or payloads. */
__attribute__((format(printf, 2, 3)))
void eco_log(enum eco_log_level level, const char *fmt, ...);

#endif
