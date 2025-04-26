#include "textcmd.h"
#include <stdio.h>

#define TEXTCMD_LIST_CAPACITY 1024

text_cmd_t text_cmd_new(struct buffer_range range, text_cmd_type_t type)
{
    text_cmd_t cmd = {
        .range = range,
        .type = type,
    };

    return cmd;
}

text_cmd_list_t text_cmd_list_new()
{
    text_cmd_list_t list = {
        .cmds = malloc(sizeof(text_cmd_t) * TEXTCMD_LIST_CAPACITY),
        .count = 0,
    };
    text_cmd_list_add(&list, text_cmd_new((struct buffer_range){ 0 }, TEXTCMD_DEFAULT));
    return list;
}

void text_cmd_list_free(text_cmd_list_t *list)
{
    free(list->cmds);
    list->cmds = NULL;
    list->count = 0;
}

void text_cmd_list_add(text_cmd_list_t *list, text_cmd_t cmd)
{
    if (list->count >= TEXTCMD_LIST_CAPACITY)
    {
        return;
    }
    list->cmds[list->count++] = cmd;
}

void text_cmd_list_print_DEBUG(text_cmd_list_t *list, struct buffer *buffer)
{
    for (int i = 0; i < list->count; i++)
    {
        printf("type: %d\n", list->cmds[i].type);
        char *range = buffer_get_range(buffer, list->cmds[i].range);
        printf("range: %s\n", range);
        free(range);
    }
}
