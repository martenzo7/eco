#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "eco/code.h"
#include "eco/config.h"
#include "eco/identity.h"
#include "eco/message.h"
#include "eco/packet.h"
#include "eco/peers.h"
#include "eco/util.h"

static char dir[] = "/tmp/eco-test-XXXXXX";

static const char *in_dir(const char *name)
{
	static char path[ECO_PATH_MAX];

	CHECK(eco_path(path, sizeof(path), dir, name) == 0);
	return path;
}

static void test_identity(void)
{
	const char *path = in_dir("identity.key");
	struct eco_identity a, b;
	struct stat st;

	CHECK(eco_identity_load(&a, path) == 0);
	CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
	CHECK(eco_identity_load(&b, path) == 0);
	CHECK(!memcmp(a.id, b.id, sizeof(a.id))); /* survives a restart */
	eco_identity_free(&a);
	eco_identity_free(&b);

	CHECK(chmod(path, 0644) == 0);
	CHECK(eco_identity_load(&a, path) == -1);
	CHECK(eco_write_file(path, "junk", 4) == 0);
	CHECK(eco_identity_load(&a, path) == -1); /* never replaced */
	CHECK(stat(path, &st) == 0 && st.st_size == 4);
	unlink(path);
}

static void test_peers(void)
{
	static struct eco_peers peers, again;
	const char *path = in_dir("peers");
	uint8_t id[ECO_ID_SIZE] = { 1 };

	CHECK(eco_peers_load(&peers, path) == 0 && peers.count == 0);
	CHECK(eco_peers_add(&peers, id, "my phone", "10.0.0.2", 99) == 0);
	CHECK(eco_peers_add(&peers, id, "re\nnamed\x1b", NULL, 0) == 0);
	CHECK(peers.count == 1);
	CHECK(eco_peers_add(&peers, id, peers.list[0].name, peers.list[0].host, 99) == 0);
	for (uint8_t i = 2; i <= ECO_PEERS_MAX; i++) {
		id[0] = i;
		CHECK(eco_peers_add(&peers, id, "x", NULL, 0) == 0);
	}
	id[0] = 200;
	CHECK(eco_peers_add(&peers, id, "one too many", NULL, 0) == -1);

	CHECK(eco_peers_load(&again, path) == 0 && again.count == ECO_PEERS_MAX);
	CHECK(!strcmp(again.list[0].name, "re?named?"));
	CHECK(!strcmp(again.list[0].host, "10.0.0.2") && again.list[0].port == 99);
	id[0] = 1;
	CHECK(eco_peers_remove(&again, id) == 0 && !eco_peers_find(&again, id));
	CHECK(eco_peers_remove(&again, id) == -1);
	CHECK(eco_peers_load(&peers, path) == 0 && peers.count == ECO_PEERS_MAX - 1);

	CHECK(eco_write_file(path, "garbage\n", 8) == 0);
	CHECK(eco_peers_load(&peers, path) == -1);
	unlink(path);
}

static int config(const char *text)
{
	struct eco_config cfg;
	const char *path = in_dir("config");
	int ret;

	eco_config_defaults(&cfg);
	CHECK(eco_write_file(path, text, strlen(text)) == 0);
	ret = eco_config_load(&cfg, path, 1);
	unlink(path);
	if (ret == 0 && strstr(text, "port"))
		CHECK(cfg.port == 1234);
	return ret;
}

static void test_config(void)
{
	CHECK(config("") == 0);
	CHECK(config("# hi\n\n  port = 1234  \nname = My PC\nping_timeout=60\n") == 0);
	CHECK(config("port = 0\n") == -1);
	CHECK(config("port = 12x\n") == -1);
	CHECK(config("nonsense = 1\n") == -1);
	CHECK(config("name\n") == -1);
	CHECK(config("ping_interval = 50\n") == -1); /* above the timeout */
}

static void test_messages(void)
{
	struct eco_hello hello = { .version = 1, .name = "caf\xc3\xa9", .channels = 0x80000002,
				   .port = 47321 };
	struct eco_hello hello2;
	struct eco_pair pair = { .secret = { 9, 8, 7 }, .name = "phone" };
	struct eco_pair pair2;
	struct eco_pair_uri uri = { .host = "fe80::1", .port = 5, .id = { 3 }, .secret = { 4 } };
	struct eco_pair_uri uri2;
	uint8_t buf[ECO_MESSAGE_MAX];
	char text[ECO_URI_MAX];
	size_t n = eco_hello_encode(&hello, buf);

	for (size_t i = 0; i < n - 2; i++)
		CHECK(eco_hello_decode(&hello2, buf, i) == -1);
	CHECK(eco_hello_decode(&hello2, buf, n - 2) == 0 && hello2.port == 0);
	CHECK(eco_hello_decode(&hello2, buf, n) == 0);
	CHECK(hello2.port == 47321);
	CHECK(hello2.channels == hello.channels && !strcmp(hello2.name, hello.name));

	n = eco_pair_encode(&pair, buf);
	for (size_t i = 0; i < n; i++)
		CHECK(eco_pair_decode(&pair2, buf, i) == -1);
	CHECK(eco_pair_decode(&pair2, buf, n) == 0);
	CHECK(!memcmp(pair.secret, pair2.secret, sizeof(pair.secret)));

	CHECK(eco_pair_uri_format(&uri, text, sizeof(text)) == 0);
	CHECK(eco_pair_uri_parse(&uri2, text) == 0);
	CHECK(!strcmp(uri.host, uri2.host) && uri.port == uri2.port);
	CHECK(!memcmp(uri.id, uri2.id, sizeof(uri.id)));
	CHECK(eco_pair_uri_parse(&uri2, "eco://pair?host=1.2.3.4&port=1") == -1);
	CHECK(eco_pair_uri_parse(&uri2, "https://example.com") == -1);
	text[strlen(text) - 1] = '\0';
	CHECK(eco_pair_uri_parse(&uri2, text) == -1);
}

static void test_code(void)
{
	uint8_t a[32] = { 1 }, b[32] = { 2 }, na[32] = { 3 }, nb[32] = { 4 };
	uint8_t c1[32], c2[32];
	char d1[7], d2[7];

	CHECK(eco_code_commit(a, b, na, c1) == 0 && eco_code_commit(a, b, nb, c2) == 0);
	CHECK(memcmp(c1, c2, 32) != 0);
	CHECK(eco_code_commit(b, a, na, c2) == 0 && memcmp(c1, c2, 32) != 0);
	CHECK(eco_code_digits(a, b, na, nb, d1) == 0 && strlen(d1) == 6);
	CHECK(eco_code_digits(a, b, na, nb, d2) == 0 && !strcmp(d1, d2));
	nb[31] ^= 1; /* any change gives another code */
	CHECK(eco_code_digits(a, b, na, nb, d2) == 0 && strcmp(d1, d2) != 0);
	nb[31] ^= 1;
	b[31] ^= 1;
	CHECK(eco_code_digits(a, b, na, nb, d2) == 0 && strcmp(d1, d2) != 0);
}

/* Random input in exactly sized heap blocks, so that the sanitizers catch any
 * read past the end. The seed is fixed, to keep failures repeatable. */
static void test_random(void)
{
	srand(1);
	for (int round = 0; round < 200000; round++) {
		size_t len = (size_t)(rand() % 100);
		uint8_t *buf = malloc(len ? len : 1);
		struct eco_packet pkt;
		struct eco_hello hello;
		struct eco_pair pair;
		size_t used;

		CHECK(buf);
		for (size_t i = 0; i < len; i++)
			buf[i] = (uint8_t)(rand() % (round % 2 ? 256 : 24));
		if (len >= 8 && round % 4 == 0)
			memset(buf, 0, 3), buf[6] = buf[7] = 0;
		if (eco_packet_decode(buf, len, &pkt, &used) == ECO_DECODE_OK) {
			CHECK(used <= len && pkt.length == used - ECO_PACKET_HEADER_SIZE);
			CHECK(pkt.payload == buf + ECO_PACKET_HEADER_SIZE);
		}
		if (eco_hello_decode(&hello, buf, len) == 0)
			CHECK(strlen(hello.name) <= ECO_NAME_MAX);
		if (eco_pair_decode(&pair, buf, len) == 0)
			CHECK(strlen(pair.name) <= ECO_NAME_MAX);
		free(buf);
	}
}

int main(void)
{
	CHECK(mkdtemp(dir));
	test_identity();
	test_peers();
	test_config();
	test_messages();
	test_code();
	test_random();
	CHECK(rmdir(dir) == 0); /* also proves no temporary files are left */
	return 0;
}
