#ifndef RED_FS_H
#define RED_FS_H

#include <stdbool.h>
#include <stddef.h>
#include "Basics/Defines.hpp"

struct FsEntry
{
  char *path;
  bool is_dir;
};

struct FsEntryList
{
  FsEntry *entries;
  size_t count;
};

struct FsRawFile
{
  U8 *data;
  size_t size;
};

bool FS_IsDir(Str path);
FsEntryList FS_ListDir(Str path);
void FS_EntryListFree(FsEntryList *list);

FsRawFile FS_ReadRawFile(Str path);
void FS_FreeRawFile(FsRawFile *file);
bool FS_WriteRawFile(Str path, U8 *data, size_t size);
std::string FS_GetExtension(Str path);

#endif
