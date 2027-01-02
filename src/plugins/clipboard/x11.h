#ifndef ECO_CLIPBOARD_X11_H
#define ECO_CLIPBOARD_X11_H

#include <stddef.h>

#include "eco/loop.h"

/* The clipboard of an X11 display (the one used by Ctrl+C, not the one of the
 * middle mouse button). On Wayland this talks to Xwayland. */
struct x11_clip;

/* Called when another program has copied text. Text that a password manager
 * marks as secret, or that is longer than max, is left out. */
typedef void (*x11_copied_fn)(void *data, const char *text, size_t len);

/* Returns NULL if there is no usable display. */
struct x11_clip *x11_clip_new(struct eco_loop *loop, size_t max, x11_copied_fn copied,
			      void *data);
void x11_clip_free(struct x11_clip *clip);

/* Puts text on the clipboard. */
void x11_clip_set(struct x11_clip *clip, const char *text, size_t len);

#endif
