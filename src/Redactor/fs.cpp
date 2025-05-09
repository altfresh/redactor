#include "fs.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>

bool fs_isdir(const char *path)
{
    DWORD attrs = GetFileAttributesA(path);
    return (attrs != INVALID_FILE_ATTRIBUTES) && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

struct fs_entry_list fs_listdir(const char *path)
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

        list.entries = (struct fs_entry *)realloc(list.entries, (list.count + 1) * sizeof(struct fs_entry));
        size_t max = path_len + strlen(find_data.cFileName) + 2;
        list.entries[list.count].path = (char *)malloc(max);
        snprintf(list.entries[list.count].path, max, "%s\\%s", path, find_data.cFileName);
        list.entries[list.count].is_directory = (find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        list.count++;
    } while (FindNextFileA(find_handle, &find_data));

    FindClose(find_handle);
    return list;
}

#else
#include <dirent.h>
#include <sys/stat.h>

bool fs_isdir(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0)
    {
        return false;
    }
    return S_ISDIR(st.st_mode);
}

struct fs_entry_list fs_listdir(const char *path)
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

        list.entries = (struct fs_entry *)realloc(list.entries, (list.count + 1) * sizeof(struct fs_entry));
        size_t max = strlen(path) + strlen(entry->d_name) + 2;
        list.entries[list.count].path = (char *)malloc(max);
        snprintf(list.entries[list.count].path, max, "%s/%s", path, entry->d_name);
        list.entries[list.count].is_directory = fs_isdir(list.entries[list.count].path);
        list.count++;
    }

    closedir(dir);
    return list;
}
#endif

void fs_entry_list_free(fs_entry_list_t *list)
{
    for (size_t i = 0; i < list->count; i++)
    {
        free(list->entries[i].path);
    }
    free(list->entries);
    list->entries = NULL;
    list->count = 0;
}
