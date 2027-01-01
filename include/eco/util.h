#ifndef ECO_UTIL_H
#define ECO_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define ECO_PATH_MAX 512

/* Milliseconds since boot, including time spent suspended. */
int64_t eco_now_ms(void);

/* out needs 2 * len + 1 bytes. */
void eco_hex_encode(const uint8_t *in, size_t len, char *out);
/* hex must be exactly 2 * len digits. Returns 0 or -1. */
int eco_hex_decode(const char *hex, uint8_t *out, size_t len);

/* Parses a whole decimal string within [min, max]. Returns 0 or -1. */
int eco_parse_long(const char *s, long min, long max, long *out);

/* Replaces control characters, so remote names are safe to print and store. */
void eco_clean_name(char *name);

/* Joins dir and name. Returns 0, or -1 if the result does not fit. */
int eco_path(char *out, size_t cap, const char *dir, const char *name);

/* These fill out with a directory path. The data and runtime directories are
 * created with mode 0700. Return 0, or -1 with errno set. */
int eco_config_dir(char *out, size_t cap);
int eco_data_dir(char *out, size_t cap);
int eco_runtime_dir(char *out, size_t cap);

/* Reads a whole file and NUL-terminates it. Returns its length, or -1 with
 * errno set (EFBIG if it does not fit). */
ssize_t eco_read_file(const char *path, char *buf, size_t cap);
/* Atomically replaces path, with mode 0600. Returns 0, or -1 with errno set. */
int eco_write_file(const char *path, const void *data, size_t len);

#endif
