#ifndef ECO_CODE_H
#define ECO_CODE_H

#include <stddef.h>
#include <stdint.h>

#include "eco/identity.h"

/* The six digits that two people compare while pairing.
 *
 * The accepting device first commits to its random number, then the joining
 * device sends its own, and only then is the first one revealed. Someone in
 * the middle must therefore fix their numbers before knowing the result, and
 * gets one guess in a million per attempt that a person confirms. */
#define ECO_NONCE_SIZE 32
#define ECO_CODE_DIGITS 6

/* accepter and joiner are the device IDs proven by the TLS handshake.
 * Both return 0 or -1. */
int eco_code_commit(const uint8_t accepter[ECO_ID_SIZE], const uint8_t joiner[ECO_ID_SIZE],
		    const uint8_t nonce[ECO_NONCE_SIZE], uint8_t out[ECO_NONCE_SIZE]);
int eco_code_digits(const uint8_t accepter[ECO_ID_SIZE], const uint8_t joiner[ECO_ID_SIZE],
		    const uint8_t accepter_nonce[ECO_NONCE_SIZE],
		    const uint8_t joiner_nonce[ECO_NONCE_SIZE], char out[ECO_CODE_DIGITS + 1]);

#endif
