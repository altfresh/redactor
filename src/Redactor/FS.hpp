#ifndef RED_FS_H
#define RED_FS_H

#include <stdbool.h>
#include <stddef.h>

struct fs_entry
{
    char *Path;
    bool IsDirectory;
};

struct fs_entry_list
{
    struct fs_entry *Entries;
    size_t Count;
};

bool FS_IsDir(const char *path);
fs_entry_list FS_ListDir(const char *path);
void FS_EntryListFree(fs_entry_list *list);

#endif
