#ifndef ECO_CTL_CLIENT_H
#define ECO_CTL_CLIENT_H

#include <stddef.h>

#define REPLY_SIZE 32768

/* Sends one command to ecod; arg may be NULL. Returns 0 with the answer in
 * reply, or -1 with an error message in reply (no newline at the end). */
int request(const char *command, const char *arg, char reply[REPLY_SIZE]);

/* Makes sure that ecod runs, and starts it in the background if not. It keeps
 * running after we exit. Returns 0 if it was running, 1 if it was started, or
 * -1 with an error message in reply. */
int ensure_daemon(char reply[REPLY_SIZE]);

/* Explains a failed join. */
#define JOIN_FAILED "pairing failed: the link may have expired, or the device cannot be reached"

#endif
