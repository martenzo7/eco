#ifndef ECO_CONTROL_H
#define ECO_CONTROL_H

#include "eco/loop.h"
#include "eco/net.h"

/* Local control socket, used by ecoctl. A client sends one command line and
 * reads the reply until the daemon closes the connection. The first reply
 * line is "ok", or "error: " and a message. Only the same user may connect. */
#define ECO_CONTROL_SOCKET "control.sock"

struct eco_control;

/* Returns NULL after logging. */
struct eco_control *eco_control_new(struct eco_loop *loop, struct eco_net *net,
				    const struct eco_identity *ident,
				    const struct eco_peers *peers);
void eco_control_free(struct eco_control *control);

#endif
