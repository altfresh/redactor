#ifndef BUFFER_ITER_H
#define BUFFER_ITER_H

#include "buffer.hpp"
#include "core/types.hpp"
typedef struct {
    struct buffer *buffer;
    struct buffer_marker marker;
    size_t pos;
} buffer_iter_t;

typedef struct {
    struct buffer *buffer;
    struct buffer_range range;
    bool finished;
    bool new_line;
} buffer_range_line_by_line_iter_t;

buffer_iter_t buffer_iter_new(struct buffer *buffer);
int buffer_iter_get_char(buffer_iter_t *iter);
int buffer_iter_next(buffer_iter_t *iter);
struct buffer_marker buffer_iter_get_marker(buffer_iter_t *iter);
bool buffer_iter_compare(buffer_iter_t *iter, ConstCstr str);

buffer_range_line_by_line_iter_t buffer_range_line_by_line_iter_new(struct buffer *buffer, struct buffer_range range);
struct buffer_range buffer_range_line_by_line_iter_next(buffer_range_line_by_line_iter_t *iter);

#endif

