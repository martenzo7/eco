#ifndef ECO_LOOP_H
#define ECO_LOOP_H

#include <stdint.h>

/* Single-threaded epoll loop. All core and plugin callbacks run on it, so
 * callbacks must not block; heavy media work belongs in its own thread. */
struct eco_loop;

typedef void (*eco_io_fn)(int fd, uint32_t events, void *data);

/* Owned by the caller; must stay valid until eco_loop_remove(). */
struct eco_source {
	int fd;
	eco_io_fn fn;
	void *data;
};

struct eco_loop *eco_loop_new(void);
void eco_loop_free(struct eco_loop *loop);

/* events is an EPOLL* mask. Return 0, or -1 with errno set. */
int eco_loop_add(struct eco_loop *loop, struct eco_source *src, uint32_t events);
int eco_loop_modify(struct eco_loop *loop, struct eco_source *src, uint32_t events);
int eco_loop_remove(struct eco_loop *loop, struct eco_source *src);

/* Runs until eco_loop_quit(). Returns 0, or -1 with errno set. */
int eco_loop_run(struct eco_loop *loop);
void eco_loop_quit(struct eco_loop *loop);

#endif
