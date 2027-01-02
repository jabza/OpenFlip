// A browser host that never answers, for builds without WebKit.
#include "link.h"
bool web_link_send(const void *data, size_t size) { (void)data; (void)size; return false; }
