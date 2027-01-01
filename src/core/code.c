#include "eco/code.h"

#include <openssl/evp.h>
#include <stdio.h>
#include <string.h>

/* Every part has a fixed size, so joining them is unambiguous. */
static int hash(const char label[16], const uint8_t *const parts[], size_t count, uint8_t out[32])
{
	uint8_t buf[16 + 4 * 32];
	size_t len = 16;

	memcpy(buf, label, 16);
	for (size_t i = 0; i < count; i++, len += 32)
		memcpy(buf + len, parts[i], 32);
	return EVP_Digest(buf, len, out, NULL, EVP_sha256(), NULL) == 1 ? 0 : -1;
}

int eco_code_commit(const uint8_t accepter[ECO_ID_SIZE], const uint8_t joiner[ECO_ID_SIZE],
		    const uint8_t nonce[ECO_NONCE_SIZE], uint8_t out[ECO_NONCE_SIZE])
{
	const uint8_t *const parts[] = { accepter, joiner, nonce };

	return hash("eco-pair-commit", parts, 3, out);
}

int eco_code_digits(const uint8_t accepter[ECO_ID_SIZE], const uint8_t joiner[ECO_ID_SIZE],
		    const uint8_t accepter_nonce[ECO_NONCE_SIZE],
		    const uint8_t joiner_nonce[ECO_NONCE_SIZE], char out[ECO_CODE_DIGITS + 1])
{
	const uint8_t *const parts[] = { accepter, joiner, accepter_nonce, joiner_nonce };
	uint8_t sum[32];
	uint32_t n;

	if (hash("eco-pair-digits", parts, 4, sum) < 0)
		return -1;
	n = (uint32_t)sum[0] << 24 | (uint32_t)sum[1] << 16 | (uint32_t)sum[2] << 8 | sum[3];
	snprintf(out, ECO_CODE_DIGITS + 1, "%06u", n % 1000000u);
	return 0;
}
