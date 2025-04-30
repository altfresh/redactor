#ifndef RED_UTILS_H
#define RED_UTILS_H

#include "core/types.hpp"

struct FileData
{
    bool is_valid;
    U8 *data;
    USZ size;
};

FILE *utils_open_file(Str filename);
// WARNING: Uses malloc
char *utils_str_to_cstr(Str str);
Str utils_cstr_to_str(const char *cstr);
// WARNING: Uses malloc
Str utils_copy_string(Str str);
Str utils_truncate_filename(Str filename);
// WARNING: Uses malloc
FileData utils_read_file(Str filename);
void utils_free_file_data(FileData file_data);
int utils_str_compare(Str str1, Str str2);
void utils_str_free_allocated_by_malloc(Str str);

#endif 