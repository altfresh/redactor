#ifndef RED_TEXTCMD_H
#define RED_TEXTCMD_H

#include "buffer.hpp"

typedef enum {
    TEXTCMD_DEFAULT,
    TEXTCMD_HEADER,
    TEXTCMD_CODE,
    TEXTCMD_QUOTE,
    TEXTCMD_BOLD,
} text_cmd_type_t;

typedef struct text_cmd {
    struct buffer_range range;
    text_cmd_type_t type;
    int level;
} text_cmd_t;

typedef struct text_cmd_list{
    text_cmd_t *cmds;
    int count;
} text_cmd_list_t;

text_cmd_t text_cmd_new(struct buffer_range range, text_cmd_type_t type);

text_cmd_list_t text_cmd_list_new();
void text_cmd_list_free(text_cmd_list_t *list);
void text_cmd_list_add(text_cmd_list_t *list, text_cmd_t cmd);
void text_cmd_list_print_DEBUG(text_cmd_list_t *list, struct buffer *buffer);

#endif

