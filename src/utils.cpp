#include "utils.hpp"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

FILE *utils_open_file(Str filename, const char *mode)
{
    // TODO: Not nice, but it works for now
    const char *cstr = utils_str_to_cstr(filename);
    FILE *f = fopen(cstr, mode);
    free((void *)cstr);
    return f;
}

char *utils_str_to_cstr(Str str)
{
    char *cstr = (char *)malloc(str.size + 1);
    memcpy(cstr, str.data, str.size);
    cstr[str.size] = '\0';
    return cstr;
}

Str utils_copy_string(Str str)
{
    size_t len = str.size + 1;
    U8 *copy = (U8 *)malloc(len);
    memcpy(copy, str.data, len);
    return Str{copy, len};
}

Str utils_truncate_filename(Str filename)
{
    for (int i = filename.size - 1; i >= 0; i--)
    {
        if (filename.data[i] == '/' || filename.data[i] == '\\')
        {
            return Str{filename.data + i + 1, filename.size - i - 1};
        }
    }
    return filename;
}

Str utils_cstr_to_str(const char *cstr)
{
    Str str;
    str.size = strlen(cstr);
    str.data = (U8*)malloc(str.size);
    memcpy(str.data, cstr, str.size);
    return str;
}

FileData utils_read_file(Str filename)
{
    FILE *f = utils_open_file(filename, "rb");
    if (!f)
    {
        return FileData{false, NULL, 0};
    }

    fseek(f, 0, SEEK_END);
    USZ file_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    U8 *file_data = (U8 *)malloc(file_size+1);
    fread(file_data, 1, file_size, f);
    fclose(f);
    file_data[file_size] = 0;

    return FileData{true, file_data, file_size};
} 

void utils_free_file_data(FileData file_data)
{
    free((void *)file_data.data);
}

int utils_str_compare(Str str1, Str str2)
{
    if (str1.size != str2.size)
    {
        return str1.size - str2.size;
    }

    return memcmp(str1.data, str2.data, str1.size);
}

void utils_str_free_allocated_by_malloc(Str str)
{
    free((void *)str.data);
}

