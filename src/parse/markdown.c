#include "markdown.h"
#include "../buffer_iter.h"

text_cmd_list_t markdown_parse(struct buffer *buffer)
{
    text_cmd_list_t list = text_cmd_list_new();
    struct buffer_iter iter = buffer_iter_new(buffer);

    struct buffer_marker start = buffer_iter_get_marker(&iter);

    while (buffer_iter_get_char(&iter) != 0)
    {
        int c = buffer_iter_get_char(&iter);
        if (c == '#')
        {
            if (!buffer_markers_equal(start, iter.marker))
            {
                struct buffer_range range = {start, iter.marker};
                text_cmd_list_add(&list, text_cmd_new(range, TEXTCMD_DEFAULT));
            }

            start = iter.marker;

            while (buffer_iter_next(&iter))
            {
                if (buffer_iter_get_char(&iter) == '\n')
                {
                    break;
                }
            }

            struct buffer_range range = {start, iter.marker};
            text_cmd_list_add(&list, text_cmd_new(range, TEXTCMD_HEADER));
            start = iter.marker;
        }
        else if (c == '>')
        {
            if (!buffer_markers_equal(start, iter.marker))
            {
                struct buffer_range range = {start, iter.marker};
                text_cmd_list_add(&list, text_cmd_new(range, TEXTCMD_DEFAULT));
            }
            
            start = iter.marker;

            while (buffer_iter_next(&iter))
            {
                if (buffer_iter_get_char(&iter) == '\n')
                {
                    break;
                }
            }

            struct buffer_range range = {start, iter.marker};
            text_cmd_list_add(&list, text_cmd_new(range, TEXTCMD_QUOTE));
            start = iter.marker;
        }
        else
        {
            buffer_iter_next(&iter);
        }
    }

    if (!buffer_markers_equal(start, iter.marker))
    {
        struct buffer_range range = {start, iter.marker};
        text_cmd_list_add(&list, text_cmd_new(range, TEXTCMD_DEFAULT));
    }
    return list;
}
