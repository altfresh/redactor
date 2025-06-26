#include "FS.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <windows.h>

bool FS_IsDir(Str path)
{
  char* path_ = path.CopyToCStr();
  DWORD attrs = GetFileAttributesA(path_);
  free(path_);
  return (attrs != INVALID_FILE_ATTRIBUTES) && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

FsEntryList FS_ListDir(Str path)
{
  FsEntryList list = {0};
  WIN32_FIND_DATAA find_data;

  size_t path_len = path.size;
  char *search_path = (char *)malloc(path_len + 3);
  snprintf(search_path, path_len + 3, "%.*s\\*", (int)path.size, path.data);

  HANDLE find_handle = FindFirstFileA(search_path, &find_data);
  if (find_handle == INVALID_HANDLE_VALUE) {
    return list;
  }

  do {
    if (strcmp(find_data.cFileName, ".") == 0 || strcmp(find_data.cFileName, "..") == 0) {
      continue;
    }

    list.entries = (FsEntry*)realloc(list.entries, (list.count + 1) * sizeof(FsEntry));
    size_t max = path_len + strlen(find_data.cFileName) + 2;
    list.entries[list.count].path = (char *)malloc(max);
    snprintf(list.entries[list.count].path, max, "%.*s\\%s", (int)path.size, path.data, find_data.cFileName);
    list.entries[list.count].is_dir = (find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    list.count++;
  } while (FindNextFileA(find_handle, &find_data));

  FindClose(find_handle);
  return list;
}

#else
#include <dirent.h>
#include <sys/stat.h>

bool FS_IsDir(Str path)
{
  char *path_ = path.CopyToCStr();
  struct stat st;
  if (stat(path_, &st) != 0) {
    free(path_);
    return false;
  }
  free(path_);
  return S_ISDIR(st.st_mode);
}

FsEntryList FS_ListDir(Str path)
{
  FsEntryList list = {0};

  char *path_ = path.CopyToCStr();
  DIR *dir = opendir(path_);
  if (!dir) {
    free(path_);
    return list;
  }

  struct dirent *entry;
  while ((entry = readdir(dir))) {
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
      continue;
    }

    list.entries = (FsEntry*)realloc(list.entries, (list.count + 1) * sizeof(FsEntry));
    size_t max = path.size + strlen(entry->d_name) + 2;
    list.entries[list.count].path = (char *)malloc(max);
    snprintf(list.entries[list.count].path, max, "%.*s/%s", (int)path.size, path.data, entry->d_name);
    list.entries[list.count].is_dir = FS_IsDir(Str::FromCStr(list.entries[list.count].path));
    list.count++;
  }

  free(path_);
  closedir(dir);
  return list;
}
#endif

void FS_EntryListFree(FsEntryList *list)
{
  for (size_t i = 0; i < list->count; i++) {
    free(list->entries[i].path);
  }
  free(list->entries);
  list->entries = NULL;
  list->count = 0;
}

FsRawFile FS_ReadRawFile(Str Path)
{
  CStr PathC = Path.CopyToCStr();
  FsRawFile Result = { };
  FILE *file = fopen(PathC, "rb");
  if (!file) {
    goto end;
  }

  fseek(file, 0, SEEK_END);
  Result.size = ftell(file);
  fseek(file, 0, SEEK_SET);

  Result.data = (U8 *)malloc(Result.size+1);
  fread(Result.data, 1, Result.size, file);
  Result.data[Result.size] = '\0';
  fclose(file);

end:
  free(PathC);
  return Result;
}

void FS_FreeRawFile(FsRawFile *file)
{
  free(file->data);
  file->data = NULL;
  file->size = 0;
}

bool FS_WriteRawFile(Str path, U8 *data, size_t size)
{
  CStr PathC = path.CopyToCStr();
  FILE *file = fopen(PathC, "wb");
  if (!file) {
    goto end;
  }

  // TODO: Handle errors
  fwrite(data, 1, size, file);
  fclose(file);

end:
  free(PathC);
  return file != NULL;
}

/* TODO: this function wouldn't work most of the time, but it's good enough for now */
auto FS_GetExtension(Str path) -> std::string
{
  int last_dot = -1;

  for (int i=0; i<path.size; i++) {
    if (path.data[i] == '.') {
      last_dot = i;
    }
  }

  if (last_dot >= 0) {
    return path.ToStdString().substr(last_dot+1);
  }

  return "";
}