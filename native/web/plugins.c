#include <gst/gst.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "plugins.h"

int main(void)
{
    mkdir(PLUGINS_DIR, 0755);
    setenv("GST_REGISTRY", PLUGINS_LIST, 1);
    gst_init(NULL, NULL);
    // GStreamer makes it readable for its owner only.
    return chmod(PLUGINS_LIST, 0644) ? 1 : 0;
}
