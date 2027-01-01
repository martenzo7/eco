#include "eco/loop.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/epoll.h>
#include <unistd.h>

struct eco_loop {
	int epfd;
	bool quit;
};

struct eco_loop *eco_loop_new(void)
{
	struct eco_loop *loop = calloc(1, sizeof(*loop));

	if (!loop)
		return NULL;
	loop->epfd = epoll_create1(EPOLL_CLOEXEC);
	if (loop->epfd < 0) {
		free(loop);
		return NULL;
	}
	return loop;
}

void eco_loop_free(struct eco_loop *loop)
{
	if (!loop)
		return;
	close(loop->epfd);
	free(loop);
}

int eco_loop_add(struct eco_loop *loop, struct eco_source *src, uint32_t events)
{
	struct epoll_event ev = { .events = events, .data.ptr = src };

	return epoll_ctl(loop->epfd, EPOLL_CTL_ADD, src->fd, &ev);
}

int eco_loop_modify(struct eco_loop *loop, struct eco_source *src, uint32_t events)
{
	struct epoll_event ev = { .events = events, .data.ptr = src };

	return epoll_ctl(loop->epfd, EPOLL_CTL_MOD, src->fd, &ev);
}

int eco_loop_remove(struct eco_loop *loop, struct eco_source *src)
{
	return epoll_ctl(loop->epfd, EPOLL_CTL_DEL, src->fd, NULL);
}

int eco_loop_run(struct eco_loop *loop)
{
	while (!loop->quit) {
		struct epoll_event ev;
		struct eco_source *src;
		/* One event at a time: a callback may remove and free any
		 * source, so a batch could hold dangling pointers. */
		int n = epoll_wait(loop->epfd, &ev, 1, -1);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0)
			continue;
		src = ev.data.ptr;
		src->fn(src->fd, ev.events, src->data);
	}
	return 0;
}

void eco_loop_quit(struct eco_loop *loop)
{
	loop->quit = true;
}
