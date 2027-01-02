// What only a name tells. Nothing else in a file with text says so.
#pragma once
#include "media.h"

enum media_hint { MEDIA_NO_HINT, MEDIA_LINES, MEDIA_MARKDOWN, MEDIA_WEB, MEDIA_CARD, MEDIA_COMIC, MEDIA_PLAIN };
enum media_hint media_hint(const char *name);
