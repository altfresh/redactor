#ifndef RED_FS_H
#define RED_FS_H

#include <stdbool.h>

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

bool fs_isdir(const char *path);
struct fs_entry_list fs_listdir(const char *path);
void fs_free_entry_list(struct fs_entry_list *list);

#endif
