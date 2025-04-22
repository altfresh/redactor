#include "buffer_iter.h"

struct buffer_iter buffer_iter_new(struct buffer *buffer)
{
    struct buffer_iter iter = {
        .buffer = buffer,
        .marker = (struct buffer_marker){0, 0},
    };
    return iter;
}

int buffer_iter_next(struct buffer_iter *iter)
{
    int c = buffer_get_char(iter->buffer, iter->marker);
    if (c == 0)
    {
        return 0;
    }
    iter->marker = buffer_move_marker(iter->buffer, iter->marker, 1, 0);
    return c;
}

int buffer_iter_get_char(struct buffer_iter *iter)
{
    return buffer_get_char(iter->buffer, iter->marker);
}

struct buffer_marker buffer_iter_get_marker(struct buffer_iter *iter)
{
    return iter->marker;
}

