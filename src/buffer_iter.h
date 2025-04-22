#ifndef BUFFER_ITER_H
#define BUFFER_ITER_H

#include "buffer.h"

struct buffer_iter
{
    struct buffer *buffer;
    struct buffer_marker marker;
};

struct buffer_iter buffer_iter_new(struct buffer *buffer);
int buffer_iter_get_char(struct buffer_iter *iter);
int buffer_iter_next(struct buffer_iter *iter);
struct buffer_marker buffer_iter_get_marker(struct buffer_iter *iter);

#endif

