#ifndef RED_FS_H
#define RED_FS_H

#include <stdbool.h>
#include <stddef.h>
#include "Basics/Defines.hpp"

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

struct fs_raw_file
{
    U8 *Data;
    size_t Size;
};

bool FS_IsDir(const char *path);
fs_entry_list FS_ListDir(const char *path);
void FS_EntryListFree(fs_entry_list *list);

fs_raw_file FS_ReadRawFile(Str Path);
void FS_FreeRawFile(fs_raw_file *file);
bool FS_WriteRawFile(Str Path, U8 *Data, size_t Size);

#endif
