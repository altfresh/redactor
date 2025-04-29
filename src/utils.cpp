#include "utils.hpp"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

char *utils_copy_string(const char *str)
{
    size_t len = strlen(str) + 1;
    char *copy = (char *)malloc(len);
    memcpy(copy, str, len);
    return copy;
}

char *utils_truncate_filename(char *filename)
{
    char *last_slash = strrchr(filename, '/');
    if (last_slash) {
        return last_slash + 1;
    }
    char *last_backslash = strrchr(filename, '\\');
    if (last_backslash) {
        return last_backslash + 1;
    }
    return filename;
}

char *utils_read_file(char *filename)
{
    FILE *f = fopen(filename, "rb");
    if (!f)
    {
        return utils_copy_string("");
    }

    fseek(f, 0, SEEK_END);
    int file_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *file_data = (char *)malloc(file_size+1);
    fread(file_data, 1, file_size, f);
    fclose(f);
    file_data[file_size] = 0;

    return file_data;
} 