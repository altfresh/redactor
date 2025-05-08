#include "markdown.hpp"
#include "redactor/buffer_iter.hpp"
#include "redactor/buffer.hpp"
#include "redactor/textcmd.hpp"
#include <string.h>

typedef struct {
    text_cmd_list_t list;
    text_cmd_type_t type;
    buffer_iter_t iter;
    struct buffer_marker start;
    int level;
} parse_recorder_t;

parse_recorder_t parse_recorder_new(struct buffer *buffer)
{
    buffer_iter_t iter = buffer_iter_new(buffer);
    struct buffer_marker start = buffer_iter_get_marker(&iter);

    parse_recorder_t recorder = { };
    recorder.list = text_cmd_list_new();
    recorder.type = TEXTCMD_DEFAULT;
    recorder.iter = iter;
    recorder.start = start;

    return recorder;
}

void parse_recorder_stage(parse_recorder_t *recorder)
{
    if (!buffer_markers_equal(recorder->start, recorder->iter.marker))
    {
        struct buffer_range range = {recorder->start, recorder->iter.marker};
        text_cmd_t cmd = text_cmd_new(range, recorder->type);
        cmd.level = recorder->level;
        text_cmd_list_add(&recorder->list, cmd);
    }
}

void parse_recorder_begin(parse_recorder_t *recorder, text_cmd_type_t type)
{
    parse_recorder_stage(recorder);
    recorder->type = type;
    recorder->start = recorder->iter.marker;
    recorder->level = 0;
}

void parse_recorder_level(parse_recorder_t *recorder, int level)
{
    recorder->level = level;
}

void parse_until_char(parse_recorder_t *recorder, int c)
{
    while (buffer_iter_next(&recorder->iter))
    {
        if (buffer_iter_get_char(&recorder->iter) == c)
        {
            buffer_iter_next(&recorder->iter);
            break;
        }
    }
}

void parse_until_str_or_newline(parse_recorder_t *recorder, const_cstr str)
{
    while (buffer_iter_get_char(&recorder->iter))
    {
        if (buffer_iter_get_char(&recorder->iter) == '\n' || buffer_iter_compare(&recorder->iter, str))
        {
            if (buffer_iter_get_char(&recorder->iter) != '\n')
            {
                for (int i = 0; i < strlen(str); i++)
                {
                    buffer_iter_next(&recorder->iter);
                }
            }
            break;
        }
        else
        {
            buffer_iter_next(&recorder->iter);
        }
    }
}

text_cmd_list_t markdown_parse(struct buffer *buffer)
{
    parse_recorder_t recorder = parse_recorder_new(buffer);

    while (buffer_iter_get_char(&recorder.iter))
    {
        int c = buffer_iter_get_char(&recorder.iter);
        if (c == '#' && recorder.iter.marker.column == 0)
        {
            parse_recorder_begin(&recorder, TEXTCMD_HEADER);

            int level = 0;
            while (level < 5 && buffer_iter_get_char(&recorder.iter) == '#')
            {
                level++;
                buffer_iter_next(&recorder.iter);
            }
            
            parse_recorder_level(&recorder, level);
            parse_until_char(&recorder, '\n');
            parse_recorder_begin(&recorder, TEXTCMD_DEFAULT);
        }
        else if (c == '>' && recorder.iter.marker.column == 0)
        {
            parse_recorder_begin(&recorder, TEXTCMD_QUOTE);
            parse_until_char(&recorder, '\n');
            parse_recorder_begin(&recorder, TEXTCMD_DEFAULT);
        }
        else if (c == '`')
        {
            parse_recorder_begin(&recorder, TEXTCMD_CODE);
            parse_until_char(&recorder, '`');
            parse_recorder_begin(&recorder, TEXTCMD_DEFAULT);
        }
        else if (buffer_iter_compare(&recorder.iter, "**"))
        {
            parse_recorder_begin(&recorder, TEXTCMD_BOLD);
            buffer_iter_next(&recorder.iter);
            buffer_iter_next(&recorder.iter);
            parse_until_str_or_newline(&recorder, "**");
            parse_recorder_begin(&recorder, TEXTCMD_DEFAULT);
        }
        else if (buffer_iter_compare(&recorder.iter, "*"))
        {
            parse_recorder_begin(&recorder, TEXTCMD_BOLD);
            buffer_iter_next(&recorder.iter);
            buffer_iter_next(&recorder.iter);
            parse_until_str_or_newline(&recorder, "*");
            parse_recorder_begin(&recorder, TEXTCMD_DEFAULT);
        }
        else if (buffer_iter_compare(&recorder.iter, "!["))
        {
            parse_recorder_begin(&recorder, TEXTCMD_QUOTE);
            buffer_iter_next(&recorder.iter);
            buffer_iter_next(&recorder.iter);
            parse_until_str_or_newline(&recorder, "]");
            parse_until_str_or_newline(&recorder, "(");
            parse_until_str_or_newline(&recorder, ")");
            parse_recorder_begin(&recorder, TEXTCMD_DEFAULT);
        }
        else if (buffer_iter_compare(&recorder.iter, "["))
        {
            parse_recorder_begin(&recorder, TEXTCMD_BOLD);
            buffer_iter_next(&recorder.iter);
            parse_until_str_or_newline(&recorder, "]");
            parse_until_str_or_newline(&recorder, "(");
            parse_until_str_or_newline(&recorder, ")");
            parse_recorder_begin(&recorder, TEXTCMD_DEFAULT);
        }
        else
        {
            buffer_iter_next(&recorder.iter);
        }
    }
    parse_recorder_stage(&recorder);

    return recorder.list;
}
