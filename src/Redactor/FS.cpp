#include "FS.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <windows.h>

bool FS_IsDir(const char *path)
{
    DWORD attrs = GetFileAttributesA(path);
    return (attrs != INVALID_FILE_ATTRIBUTES) && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

struct fs_entry_list FS_ListDir(const char *path)
{
    struct fs_entry_list list = {0};
    WIN32_FIND_DATAA find_data;

    size_t path_len = strlen(path);
    char *search_path = (char *)malloc(path_len + 3);
    snprintf(search_path, path_len + 3, "%s\\*", path);
    
    HANDLE find_handle = FindFirstFileA(search_path, &find_data);
    if (find_handle == INVALID_HANDLE_VALUE)
    {
        return list;
    }

    do 
    {
        if (strcmp(find_data.cFileName, ".") == 0 || strcmp(find_data.cFileName, "..") == 0)
        {
            continue;
        }

        list.Entries = (struct fs_entry *)realloc(list.Entries, (list.Count + 1) * sizeof(struct fs_entry));
        size_t max = path_len + strlen(find_data.cFileName) + 2;
        list.Entries[list.Count].Path = (char *)malloc(max);
        snprintf(list.Entries[list.Count].Path, max, "%s\\%s", path, find_data.cFileName);
        list.Entries[list.Count].IsDirectory = (find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        list.Count++;
    } while (FindNextFileA(find_handle, &find_data));

    FindClose(find_handle);
    return list;
}

#else
#include <dirent.h>
#include <sys/stat.h>

bool FS_IsDir(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0)
    {
        return false;
    }
    return S_ISDIR(st.st_mode);
}

struct fs_entry_list FS_ListDir(const char *path)
{
    struct fs_entry_list list = {0};
    DIR *dir = opendir(path);
    if (!dir)
    {
        return list;
    }

    struct dirent *entry;
    while ((entry = readdir(dir)))
    {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
        {
            continue;
        }

        list.Entries = (struct fs_entry *)realloc(list.Entries, (list.Count + 1) * sizeof(struct fs_entry));
        size_t max = strlen(path) + strlen(entry->d_name) + 2;
        list.Entries[list.Count].Path = (char *)malloc(max);
        snprintf(list.Entries[list.Count].Path, max, "%s/%s", path, entry->d_name);
        list.Entries[list.Count].IsDirectory = FS_IsDir(list.Entries[list.Count].Path);
        list.Count++;
    }

    closedir(dir);
    return list;
}
#endif

void FS_EntryListFree(fs_entry_list *list)
{
    for (size_t i = 0; i < list->Count; i++)
    {
        free(list->Entries[i].Path);
    }
    free(list->Entries);
    list->Entries = NULL;
    list->Count = 0;
}

fs_raw_file FS_ReadRawFile(Str Path)
{
    CStr PathC = Path.CopyToCStr();
    fs_raw_file Result = { };
    FILE *file = fopen(PathC, "rb");
    if (!file) {
        goto end;
    }

    fseek(file, 0, SEEK_END);
    Result.Size = ftell(file);
    fseek(file, 0, SEEK_SET);

    Result.Data = (U8 *)malloc(Result.Size+1);
    fread(Result.Data, 1, Result.Size, file);
    Result.Data[Result.Size] = '\0';
    fclose(file);

end:
    free(PathC);
    return Result;
}

void FS_FreeRawFile(fs_raw_file *file)
{
    free(file->Data);
    file->Data = NULL;
    file->Size = 0;
}

bool FS_WriteRawFile(Str Path, U8 *Data, size_t Size)
{
    CStr PathC = Path.CopyToCStr();
    FILE *file = fopen(PathC, "wb");
    if (!file) {
        goto end;
    }

    // TODO: Handle errors
    fwrite(Data, 1, Size, file);
    fclose(file);

end:
    free(PathC);
    return file != NULL;
}
