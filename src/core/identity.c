#include "eco/identity.h"

#include <errno.h>
#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/pem.h>
#include <string.h>
#include <sys/stat.h>

#include "eco/log.h"
#include "eco/util.h"

static EVP_PKEY *create_key(const char *path)
{
	EVP_PKEY *key = EVP_EC_gen("P-256");
	BIO *bio = BIO_new(BIO_s_secmem());
	char *pem;
	long len;
	int ok = 0;

	if (key && bio && PEM_write_bio_PrivateKey(bio, key, NULL, NULL, 0, NULL, NULL) == 1) {
		len = BIO_get_mem_data(bio, &pem);
		if (len > 0 && eco_write_file(path, pem, (size_t)len) == 0)
			ok = 1;
		else
			eco_log(ECO_LOG_ERROR, "%s: %s", path, strerror(errno));
	} else {
		eco_log(ECO_LOG_ERROR, "cannot generate the device key");
	}
	BIO_free(bio);
	if (!ok) {
		EVP_PKEY_free(key);
		return NULL;
	}
	eco_log(ECO_LOG_INFO, "created a new device key");
	return key;
}

static EVP_PKEY *load_key(const char *path)
{
	char pem[4096];
	char group[32] = "";
	struct stat st;
	EVP_PKEY *key = NULL;
	BIO *bio;
	ssize_t len;

	if (stat(path, &st) < 0) {
		if (errno == ENOENT)
			return create_key(path);
		eco_log(ECO_LOG_ERROR, "%s: %s", path, strerror(errno));
		return NULL;
	}
	if (st.st_mode & 077) {
		eco_log(ECO_LOG_ERROR, "%s: other users can access this key; fix with chmod 600", path);
		return NULL;
	}
	len = eco_read_file(path, pem, sizeof(pem));
	if (len < 0) {
		eco_log(ECO_LOG_ERROR, "%s: %s", path, strerror(errno));
		return NULL;
	}
	bio = BIO_new_mem_buf(pem, (int)len);
	if (bio)
		key = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
	BIO_free(bio);
	OPENSSL_cleanse(pem, sizeof(pem));
	if (!key || EVP_PKEY_get_group_name(key, group, sizeof(group), NULL) != 1 ||
	    strcmp(group, SN_X9_62_prime256v1) != 0) {
		eco_log(ECO_LOG_ERROR, "%s: not a valid P-256 private key", path);
		EVP_PKEY_free(key);
		return NULL;
	}
	return key;
}

static X509 *make_cert(EVP_PKEY *key)
{
	X509 *cert = X509_new();
	X509_NAME *name;

	if (!cert)
		return NULL;
	name = X509_get_subject_name(cert);
	/* Peers pin the key and ignore the dates, so a wrong clock is harmless. */
	if (X509_set_version(cert, X509_VERSION_3) != 1 ||
	    ASN1_INTEGER_set(X509_get_serialNumber(cert), 1) != 1 ||
	    !X509_gmtime_adj(X509_getm_notBefore(cert), -86400L) ||
	    !X509_time_adj_ex(X509_getm_notAfter(cert), 3650, 0, NULL) ||
	    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
				       (const unsigned char *)"eco device", -1, -1, 0) != 1 ||
	    X509_set_issuer_name(cert, name) != 1 ||
	    X509_set_pubkey(cert, key) != 1 ||
	    X509_sign(cert, key, EVP_sha256()) == 0) {
		X509_free(cert);
		return NULL;
	}
	return cert;
}

int eco_cert_id(X509 *cert, uint8_t id[ECO_ID_SIZE])
{
	unsigned char *der = NULL;
	int len = i2d_X509_PUBKEY(X509_get_X509_PUBKEY(cert), &der);
	int ok;

	if (len <= 0)
		return -1;
	ok = EVP_Digest(der, (size_t)len, id, NULL, EVP_sha256(), NULL);
	OPENSSL_free(der);
	return ok == 1 ? 0 : -1;
}

int eco_identity_load(struct eco_identity *ident, const char *path)
{
	memset(ident, 0, sizeof(*ident));
	ident->key = load_key(path);
	if (!ident->key)
		return -1;
	ident->cert = make_cert(ident->key);
	if (!ident->cert || eco_cert_id(ident->cert, ident->id) < 0) {
		eco_log(ECO_LOG_ERROR, "cannot create the device certificate");
		eco_identity_free(ident);
		return -1;
	}
	return 0;
}

void eco_identity_free(struct eco_identity *ident)
{
	X509_free(ident->cert);
	EVP_PKEY_free(ident->key);
	memset(ident, 0, sizeof(*ident));
}
