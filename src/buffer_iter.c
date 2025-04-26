#include "buffer_iter.h"

buffer_iter_t buffer_iter_new(struct buffer *buffer)
{
    buffer_iter_t iter = {
        .buffer = buffer,
        .marker = (struct buffer_marker){0, 0},
    };
    return iter;
}

int buffer_iter_next(buffer_iter_t *iter)
{
    int c = buffer_get_char(iter->buffer, iter->marker);
    if (c == 0)
    {
        return 0;
    }
    iter->marker = buffer_move_marker(iter->buffer, iter->marker, 1, 0);
    return c;
}

int buffer_iter_get_char(buffer_iter_t *iter)
{
    return buffer_get_char(iter->buffer, iter->marker);
}

bool buffer_iter_compare(buffer_iter_t *iter, char *str)
{
    struct buffer_marker marker = iter->marker;
    for (int i = 0; str[i] != '\0'; i++)
    {
        int c = buffer_get_char(iter->buffer, marker);

        if (c != str[i])
        {
            return false;
        }
        
        marker = buffer_move_marker(iter->buffer, marker, 1, 0);
    }
    return true;
}

struct buffer_marker buffer_iter_get_marker(buffer_iter_t *iter)
{
    return iter->marker;
}

buffer_range_line_by_line_iter_t buffer_range_line_by_line_iter_new(struct buffer *buffer, struct buffer_range range)
{
    range = buffer_normalize_range(range);

    return (buffer_range_line_by_line_iter_t){buffer, range, false};
}

struct buffer_range buffer_range_line_by_line_iter_next(buffer_range_line_by_line_iter_t *iter)
{
    iter->new_line = false;

    if (iter->range.from.line == iter->range.to.line)
    {
        iter->finished = true;
        return (struct buffer_range){{iter->range.from.line, iter->range.from.column}, {iter->range.from.line, iter->range.to.column}};
    }

    size_t line_size = iter->buffer->lines[iter->range.from.line].size;

    struct buffer_range new_range = {{iter->range.from.line, iter->range.from.column}, {iter->range.from.line, line_size}};
    
    iter->range.from.line += 1;
    iter->range.from.column = 0;
    iter->new_line = true;

    return new_range;
}