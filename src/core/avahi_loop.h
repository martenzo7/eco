#ifndef ECO_AVAHI_LOOP_H
#define ECO_AVAHI_LOOP_H

#include <avahi-common/watch.h>

#include "eco/loop.h"

/* Lets Avahi use our event loop. api must stay valid while Avahi uses it. */
void eco_avahi_loop_init(AvahiPoll *api, struct eco_loop *loop);

#endif
