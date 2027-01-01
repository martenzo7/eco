#ifndef ECO_IDENTITY_H
#define ECO_IDENTITY_H

#include <openssl/evp.h>
#include <openssl/x509.h>
#include <stdint.h>

#define ECO_ID_SIZE 32

/* This device's long-term key. Its ID is the SHA-256 of the public key in
 * SubjectPublicKeyInfo form, i.e. of publicKey.encoded on Android. */
struct eco_identity {
	EVP_PKEY *key;
	X509 *cert; /* self-signed and rebuilt at each start; only the key matters */
	uint8_t id[ECO_ID_SIZE];
};

/* Loads the key at path, or creates it if the file does not exist. An
 * unreadable key is an error: replacing it would break every pairing. */
int eco_identity_load(struct eco_identity *ident, const char *path);
void eco_identity_free(struct eco_identity *ident);

/* Computes the device ID of a certificate. Returns 0 or -1. */
int eco_cert_id(X509 *cert, uint8_t id[ECO_ID_SIZE]);

#endif
