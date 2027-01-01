#include "avahi_loop.h"

#include <avahi-common/timeval.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <unistd.h>

/* Avahi names these types and leaves their contents to us. Its event bits are
 * those of poll(), which have the same values as the EPOLL ones. */
struct AvahiWatch {
	struct eco_loop *loop;
	struct eco_source src;
	int fd; /* the one that Avahi knows */
	bool active;
	AvahiWatchEvent happened;
	AvahiWatchCallback callback;
	void *data;
};

struct AvahiTimeout {
	struct eco_loop *loop;
	struct eco_source src;
	AvahiTimeoutCallback callback;
	void *data;
};

static void on_watch(int fd, uint32_t events, void *data)
{
	AvahiWatch *w = data;

	(void)fd;
	w->happened = (AvahiWatchEvent)events;
	w->callback(w, w->fd, w->happened, w->data); /* may free w */
}

static void watch_update(AvahiWatch *w, AvahiWatchEvent event)
{
	/* epoll reports errors even for an empty mask, which would spin. */
	if (w->active && !event)
		eco_loop_remove(w->loop, &w->src);
	else if (w->active)
		eco_loop_modify(w->loop, &w->src, (uint32_t)event);
	else if (event && eco_loop_add(w->loop, &w->src, (uint32_t)event) < 0)
		return;
	w->active = event != 0;
}

static AvahiWatch *watch_new(const AvahiPoll *api, int fd, AvahiWatchEvent event,
			     AvahiWatchCallback callback, void *data)
{
	AvahiWatch *w = calloc(1, sizeof(*w));

	if (!w)
		return NULL;
	w->loop = api->userdata;
	w->fd = fd;
	w->callback = callback;
	w->data = data;
	/* D-Bus watches one socket twice, for reading and for writing. epoll
	 * takes each descriptor once, so every watch gets its own copy. */
	w->src = (struct eco_source){ .fd = fcntl(fd, F_DUPFD_CLOEXEC, 3),
				      .fn = on_watch, .data = w };
	if (w->src.fd < 0) {
		free(w);
		return NULL;
	}
	watch_update(w, event);
	return w;
}

static AvahiWatchEvent watch_events(AvahiWatch *w)
{
	return w->happened;
}

static void watch_free(AvahiWatch *w)
{
	watch_update(w, 0);
	close(w->src.fd);
	free(w);
}

static void on_timeout(int fd, uint32_t events, void *data)
{
	AvahiTimeout *t = data;
	uint64_t count;

	(void)events;
	if (read(fd, &count, sizeof(count)) < 0)
		return;
	t->callback(t, t->data); /* may free t */
}

static void timeout_update(AvahiTimeout *t, const struct timeval *tv)
{
	struct itimerspec when = { 0 };

	if (tv) {
		AvahiUsec left = -avahi_age(tv); /* tv is a wall clock time */

		if (left < 1)
			left = 1;
		when.it_value.tv_sec = left / 1000000;
		when.it_value.tv_nsec = left % 1000000 * 1000;
	}
	timerfd_settime(t->src.fd, 0, &when, NULL);
}

static AvahiTimeout *timeout_new(const AvahiPoll *api, const struct timeval *tv,
				 AvahiTimeoutCallback callback, void *data)
{
	AvahiTimeout *t = calloc(1, sizeof(*t));

	if (!t)
		return NULL;
	t->loop = api->userdata;
	t->callback = callback;
	t->data = data;
	t->src = (struct eco_source){
		.fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC),
		.fn = on_timeout, .data = t,
	};
	if (t->src.fd < 0 || eco_loop_add(t->loop, &t->src, EPOLLIN) < 0) {
		if (t->src.fd >= 0)
			close(t->src.fd);
		free(t);
		return NULL;
	}
	timeout_update(t, tv);
	return t;
}

static void timeout_free(AvahiTimeout *t)
{
	eco_loop_remove(t->loop, &t->src);
	close(t->src.fd);
	free(t);
}

void eco_avahi_loop_init(AvahiPoll *api, struct eco_loop *loop)
{
	*api = (AvahiPoll){
		.userdata = loop,
		.watch_new = watch_new,
		.watch_update = watch_update,
		.watch_get_events = watch_events,
		.watch_free = watch_free,
		.timeout_new = timeout_new,
		.timeout_update = timeout_update,
		.timeout_free = timeout_free,
	};
}
