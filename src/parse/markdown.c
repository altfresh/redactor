#include "markdown.h"
#include "../buffer_iter.h"

typedef struct {
    text_cmd_list_t list;
    text_cmd_type_t type;
    buffer_iter_t iter;
    struct buffer_marker start;
} parse_recorder_t;

parse_recorder_t parse_recorder_new(struct buffer *buffer)
{
    buffer_iter_t iter = buffer_iter_new(buffer);
    struct buffer_marker start = buffer_iter_get_marker(&iter);

    return (parse_recorder_t){text_cmd_list_new(), TEXTCMD_DEFAULT, iter, start};
}

void parse_recorder_stage(parse_recorder_t *recorder)
{
    if (!buffer_markers_equal(recorder->start, recorder->iter.marker))
    {
        struct buffer_range range = {recorder->start, recorder->iter.marker};
        text_cmd_list_add(&recorder->list, text_cmd_new(range, recorder->type));
    }
}

void parse_recorder_begin(parse_recorder_t *recorder, text_cmd_type_t type)
{
    parse_recorder_stage(recorder);
    recorder->type = type;
    recorder->start = recorder->iter.marker;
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

text_cmd_list_t markdown_parse(struct buffer *buffer)
{
    parse_recorder_t recorder = parse_recorder_new(buffer);

    while (buffer_iter_get_char(&recorder.iter))
    {
        int c = buffer_iter_get_char(&recorder.iter);
        if (c == '#' && recorder.iter.marker.column == 0)
        {
            parse_recorder_begin(&recorder, TEXTCMD_HEADER);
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
        else
        {
            buffer_iter_next(&recorder.iter);
        }
    }
    parse_recorder_stage(&recorder);

    return recorder.list;
}
