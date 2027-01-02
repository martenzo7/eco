#include "check.h"
#include "eco/plugin.h"

static int stopped;
static int received;

static enum eco_start_result start_ok(struct eco_ctx *ctx, void **state)
{
	(void)ctx;
	*state = &received;
	return ECO_START_OK;
}

static enum eco_start_result start_unavailable(struct eco_ctx *ctx, void **state)
{
	(void)ctx;
	(void)state;
	return ECO_START_UNAVAILABLE;
}

static void stop(void *state)
{
	CHECK(state == &received);
	stopped++;
}

static int on_packet(void *state, struct eco_conn *from, const struct eco_packet *pkt)
{
	(void)from;
	(void)pkt;
	++*(int *)state;
	return 0;
}

int main(void)
{
	const struct eco_plugin good = { "good", 1, start_ok, stop, on_packet, NULL };
	const struct eco_plugin missing = { "missing", 2, start_unavailable, stop, on_packet, NULL };
	struct eco_plugin_slot slots[] = { { .plugin = &good }, { .plugin = &missing } };
	struct eco_packet pkt = { .channel = 1 };
	struct eco_ctx ctx = { 0 };

	CHECK(eco_plugins_start(slots, 2, &ctx) == 1);
	CHECK(eco_plugins_dispatch(slots, 2, NULL, &pkt) == 0 && received == 1);
	pkt.channel = 2; /* known but not running */
	CHECK(eco_plugins_dispatch(slots, 2, NULL, &pkt) == -1 && received == 1);
	pkt.channel = 99; /* unknown */
	CHECK(eco_plugins_dispatch(slots, 2, NULL, &pkt) == -1);
	eco_plugins_stop(slots, 2);
	eco_plugins_stop(slots, 2); /* safe to repeat */
	CHECK(stopped == 1);

	/* Every built-in needs its own channel, and 0 belongs to the core. */
	for (size_t i = 0; i < eco_builtin_plugin_count; i++) {
		CHECK(eco_builtin_plugins[i]->channel != ECO_CHANNEL_CORE);
		for (size_t j = 0; j < i; j++)
			CHECK(eco_builtin_plugins[i]->channel != eco_builtin_plugins[j]->channel);
	}
	return 0;
}
