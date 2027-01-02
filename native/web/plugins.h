#pragma once
// GStreamer's list of its plugins. To make it, every plugin is loaded with its libraries.
// plugins.c does that once after the start, as root, so that no page can change it.
#define PLUGINS_DIR "/run/openflip-gst"
#define PLUGINS_LIST PLUGINS_DIR "/registry.bin"
