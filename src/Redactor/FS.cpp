#include "FS.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <span>

#ifdef _WIN32
#include <windows.h>

bool FS_IsDir(Str path)
{
  std::string path_ = path.ToStdString();
  DWORD attrs = GetFileAttributesA(path_.c_str());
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

FsRawFile FS_ReadRawFile(Str path)
{
  std::string _path = path.ToStdString();
  FsRawFile result = { };
  FILE *file = fopen(_path.c_str(), "rb");
  if (!file) {
    return result;
  }

  fseek(file, 0, SEEK_END);
  result.size = ftell(file);
  fseek(file, 0, SEEK_SET);

  result.data = (U8 *)malloc(result.size+1);
  fread(result.data, 1, result.size, file);
  result.data[result.size] = '\0';
  fclose(file);

  return result;
}

void FS_FreeRawFile(FsRawFile *file)
{
  free(file->data);
  file->data = NULL;
  file->size = 0;
}

bool FS_WriteRawFile(Str path, std::span<U8> span)
{
  std::string _path = path.ToStdString();
  FILE *file = fopen(_path.c_str(), "wb");
  if (!file) {
    return false;
  }

  /* TODO: Handle errors */
  fwrite(span.data(), 1, span.size(), file);
  fclose(file);

  return file != NULL;
}

/* TODO: Remove this wrapper */
auto FS_GetExtension(Str path) -> std::string
{
  std::filesystem::path p(path.ToStdString());
  return p.extension().string();
}