#ifndef RED_FS_H
#define RED_FS_H

#include <stdbool.h>
#include <stddef.h>

struct fs_entry
{
    char *path;
    bool is_directory;
};

struct fs_entry_list
{
    struct fs_entry *entries;
    size_t count;
};

typedef struct fs_entry_list fs_entry_list_t;

bool fs_isdir(const char *path);
fs_entry_list_t fs_listdir(const char *path);
void fs_entry_list_free(fs_entry_list_t *list);

#endif
