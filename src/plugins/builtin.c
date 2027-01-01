/* The list of plugins compiled into the daemon. */
#include "eco/plugin.h"

extern const struct eco_plugin eco_plugin_clipboard;
extern const struct eco_plugin eco_plugin_audio;
extern const struct eco_plugin eco_plugin_camera;
extern const struct eco_plugin eco_plugin_mirror;
extern const struct eco_plugin eco_plugin_sidecar;
extern const struct eco_plugin eco_plugin_unlock;

const struct eco_plugin *const eco_builtin_plugins[] = {
	&eco_plugin_clipboard, &eco_plugin_audio,   &eco_plugin_camera,
	&eco_plugin_mirror,    &eco_plugin_sidecar, &eco_plugin_unlock,
};
const size_t eco_builtin_plugin_count =
	sizeof(eco_builtin_plugins) / sizeof(eco_builtin_plugins[0]);
