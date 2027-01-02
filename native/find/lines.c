#include "find.h"
#include <string.h>

bool find_line(char **answer, char *fields[], int count)
{
    char *line = *answer, *end = strchr(line, '\n');
    if (!end) return false;
    *end = 0;
    *answer = end + 1;
    for (int i = 0; i < count; ++i) {
        fields[i] = line;
        line += strcspn(line, "\t");
        if (*line) *line++ = 0;
    }
    return true;
}
