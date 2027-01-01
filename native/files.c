#include "files.h"
#include <stdlib.h>
#include <string.h>

enum { FILES = 16 };
static struct file { char name[FILE_NAME]; void *data; int size; } files[FILES];

bool file_named(const char *name) { return *name && *name != '.' && strlen(name) < FILE_NAME && !strchr(name, '/'); }

static struct file *find(const char *name)
{
    for (int i = 0; i < FILES; ++i)
        if (files[i].data && !strcmp(files[i].name, name)) return &files[i];
    return NULL;
}

int files_load(const char *name, void *data, int size)
{
    struct file *f = find(name);
    if (!f || f->size > size) return -1;
    memcpy(data, f->data, (size_t)f->size);
    return f->size;
}

bool files_save(const char *name, const void *data, int size)
{
    struct file *f = find(name);
    for (int i = 0; i < FILES && !f; ++i)
        if (!files[i].data) f = &files[i];
    if (!f || !file_named(name)) return false;
    void *copy = malloc(size ? (size_t)size : 1);
    if (!copy) return false;
    memcpy(copy, data, (size_t)size);
    free(f->data);
    strcpy(f->name, name);
    f->data = copy;
    f->size = size;
    return true;
}
