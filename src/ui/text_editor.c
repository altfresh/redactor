#include "text_editor.h"
#include "SDL3/SDL_rect.h"
#include "../gfx.h"
#include <stdio.h>
#include <math.h>
#include "../textcmd.h"
#include "../parse/markdown.h"

struct render_info {
    int from;
    int to;
    float line_column_width;
    float offs_y;
    float offs_x;
};

void text_editor_ui_adjust_scroll(struct text_editor_ui_data *data, struct scroll_underscan underscan, SDL_FPoint *scroll)
{
    float cursor_y1 = data->range.to.line * data->line_height;
    float cursor_y2 = cursor_y1 + data->line_height;
    float view_y1 = scroll->y;
    float view_y2 = view_y1 + data->dest.h;

    if (cursor_y1 < view_y1 + underscan.vertical)
    {
        scroll->y = cursor_y1 - underscan.vertical;
    }

    else if (cursor_y2 > view_y2 - underscan.vertical)
    {
        scroll->y = cursor_y2 + underscan.vertical - data->dest.h;
    }

    if (scroll->y < 0) scroll->y = 0;
}

void text_editor_set_scroll(struct text_editor_ui_data *data, SDL_FPoint scroll)
{
    data->scroll = scroll;
    if (data->scroll.y < 0) data->scroll.y = 0;
    if (data->scroll.y > data->buffer->line_count * data->line_height) data->scroll.y = data->buffer->line_count * data->line_height;
}

static void _get_visible_range(struct text_editor_ui_data *data, int *from, int *to)
{
    *from = (int)(data->scroll.y / data->line_height - 1);
    *to = (int)((data->scroll.y + data->dest.h) / data->line_height + 1);
    if (*from < 0) *from = 0;
    if (*to > data->buffer->line_count) *to = (int)data->buffer->line_count;
}

static struct render_info _get_render_info(struct text_editor_ui_data *data)
{
    struct render_info info = { 0 };
    
    char line_number_str[16] = { 0 };
    snprintf(line_number_str, sizeof(line_number_str), "%03llu", data->buffer->line_count);
    SDL_FPoint size = gfx_measure_text(data->gfx, data->font, line_number_str);
    if (data->show_lines)
    {
        info.line_column_width = size.x + 40;
    }

    _get_visible_range(data, &info.from, &info.to);
    info.offs_y = data->dest.y - fmodf(data->scroll.y, data->line_height);
    info.offs_x = data->dest.x;
    return info;
}

struct buffer_marker text_editor_ui_map_point(struct text_editor_ui_data *data, SDL_FPoint point)
{
    struct buffer_marker marker = { 0 };

    struct render_info info = _get_render_info(data);

    int line = (int)((point.y - info.offs_y) / data->line_height) + info.from;
    int column = 0;

    float rel_x = point.x - (data->dest.x + info.line_column_width);

    if (line < 0) line = 0;
    if (line >= (int)data->buffer->line_count) line = (int)data->buffer->line_count - 1;
    
    // get the line and continously measure the width of the line until it's greater than rel_x
    for (int i = 0; i < data->buffer->lines[line].length; i++)
    {
        char *slice = buffer_get_range(data->buffer, (struct buffer_range){{line, 0}, {line, i+1}});
        SDL_FPoint size = gfx_measure_text(data->gfx, data->font, slice);
        if (rel_x < size.x) break;
        column += 1;
    }

    return (struct buffer_marker){line, column};
}

static void draw_number_line(struct text_editor_ui_data *data, struct render_info info)
{
    // Draw line separator
    gfx_fill_rect(data->gfx, (SDL_FRect){data->dest.x + info.line_column_width, data->dest.y, 1, data->dest.h}, data->colorscheme.border);

    float offs_y = info.offs_y;
    for (int i = info.from; i < info.to; i++)
    {
        char line_number_str[16] = { 0 };
        snprintf(line_number_str, sizeof(line_number_str), "%d", i + 1);
        SDL_FRect rect = { data->dest.x, offs_y + (i - info.from) * data->line_height, info.line_column_width-20, data->line_height };
        gfx_draw_aligned_text(data->gfx, data->font, rect, line_number_str, 1, 0.5, data->colorscheme.line_numbers);
    }
}

void clip_rect_f(struct gfx_state *gfx, SDL_FRect *rect)
{
    if (rect == NULL)
    {
        SDL_SetRenderClipRect(gfx->renderer, NULL);
        return;
    }
    SDL_Rect r = { (int)rect->x, (int)rect->y, (int)rect->w, (int)rect->h };
    SDL_SetRenderClipRect(gfx->renderer, &r);
}

SDL_FPoint _get_cursor_position(struct text_editor_ui_data *data, struct buffer_marker marker, struct render_info info)
{
    struct buffer_range pretext_range = buffer_marker_pretext_range(data->buffer, marker);
    char *pretext = buffer_get_range(data->buffer, pretext_range);
    SDL_FPoint pretext_size = gfx_measure_text(data->gfx, data->font, pretext);
    free(pretext);
    return (SDL_FPoint){info.offs_x + info.line_column_width + 10 + pretext_size.x, info.offs_y + (marker.line-info.from) * data->line_height};
}

void _draw_cursor(struct text_editor_ui_data *data, struct buffer_marker marker, struct render_info info)
{
    SDL_FPoint position = _get_cursor_position(data, marker, info);
    gfx_fill_rect(data->gfx, (SDL_FRect){position.x, position.y, 2, data->line_height}, data->colorscheme.cursor);
}

void _draw_selection(struct text_editor_ui_data *data, struct buffer_range range, struct render_info info)
{
    range = buffer_normalize_range(range);

    if (range.from.line == range.to.line)
    {
        SDL_FPoint pos_from = _get_cursor_position(data, range.from, info);
        SDL_FPoint pos_to = _get_cursor_position(data, range.to, info);
        gfx_fill_rect(data->gfx, (SDL_FRect){pos_from.x, pos_from.y, pos_to.x - pos_from.x, data->line_height}, data->colorscheme.selection);
    }
    else
    {
        for (int i = range.from.line; i <= range.to.line; i++)
        {
            int from_col = i == range.from.line ? range.from.column : 0;
            int to_col = i == range.to.line ? range.to.column : 1000000;
            
            struct buffer_range _range = {   
                .from = (struct buffer_marker){i, from_col},
                .to = (struct buffer_marker){i, to_col}
            };

            _range = buffer_sanitize_range(data->buffer, _range);
            _draw_selection(data, _range, info);
        }
    }
}

typedef struct {
    struct buffer *buffer;
    struct buffer_range range;
    bool finished;
    bool new_line;
} buffer_range_line_by_line_iter_t;

buffer_range_line_by_line_iter_t buffer_range_line_by_line_iter_new(struct buffer *buffer, struct buffer_range range)
{
    return (buffer_range_line_by_line_iter_t){buffer, range, false};
}

struct buffer_range buffer_range_line_by_line_iter_next(buffer_range_line_by_line_iter_t *iter)
{
    iter->new_line = false;

    if (iter->range.from.line == iter->range.to.line)
    {
        iter->finished = true;
        return (struct buffer_range){{iter->range.from.line, 0}, {iter->range.from.line, iter->range.to.column}};
    }

    size_t line_size = iter->buffer->lines[iter->range.from.line].size;

    struct buffer_range new_range = {{iter->range.from.line, iter->range.from.column}, {iter->range.from.line, line_size}};
    
    iter->range.from.line += 1;
    iter->range.from.column = 0;
    iter->new_line = true;

    return new_range;
}

typedef struct {
    struct text_editor_ui_data *data;
    struct render_info info;
    float offs_y;
    float offs_x;
} text_cmd_draw_iter_t;

void _draw_segment(text_cmd_draw_iter_t *iter, text_cmd_t cmd)
{
    uint32_t text_color = iter->data->colorscheme.text;

    switch (cmd.type)
    {
        case TEXTCMD_DEFAULT:
            text_color = iter->data->colorscheme.text;
            break;
        case TEXTCMD_HEADER:
            text_color = 0x4499FFFF;
            break;
        case TEXTCMD_CODE:
            text_color = 0x444444FF;
            break;
        case TEXTCMD_QUOTE:
            text_color = 0x88FF88FF;
            break;
    }

    buffer_range_line_by_line_iter_t b_iter = buffer_range_line_by_line_iter_new(iter->data->buffer, cmd.range);

    while (!b_iter.finished)
    {
        struct buffer_range range = buffer_range_line_by_line_iter_next(&b_iter);
        char *text = buffer_get_range(iter->data->buffer, range);
        SDL_FRect rect = {iter->offs_x + iter->data->dest.x + iter->info.line_column_width + 10, iter->offs_y + iter->data->dest.y, iter->data->dest.w, iter->data->line_height};
        gfx_draw_aligned_text(iter->data->gfx, iter->data->font, rect, text, 0, 0.5, text_color);
        SDL_FPoint size = gfx_measure_text(iter->data->gfx, iter->data->font, text);
        free(text);
        iter->offs_x += size.x;
        if (b_iter.new_line)
        {
            iter->offs_y += iter->data->line_height;
            iter->offs_x = 0;
        }
    }
}

void text_editor_ui_draw(struct text_editor_ui_data *data)
{
    uint32_t background_color = data->colorscheme.background;

    clip_rect_f(data->gfx, &data->dest);
    gfx_fill_rect(data->gfx, data->dest, background_color);

    struct render_info info = _get_render_info(data);
    
    // highlight selected lines
    struct buffer_range range = buffer_normalize_range(data->range);
    for (int i = range.from.line; i <= range.to.line; i++)
    {
        gfx_fill_rect(data->gfx, (SDL_FRect){data->dest.x, info.offs_y + (i-info.from) * data->line_height, data->dest.w, data->line_height}, data->colorscheme.tint);
    }   

    if (data->show_lines)
    {
        draw_number_line(data, info);
    }

    _draw_selection(data, range, info);

    text_cmd_list_t list = markdown_parse(data->buffer);

    text_cmd_draw_iter_t iter = {data, info, -data->scroll.y, 0};
    for (int i = 0; i < list.count; i++)
    {
        _draw_segment(&iter, list.cmds[i]);
    }
    
    text_cmd_list_free(&list);

    // Draw cursor
    _draw_cursor(data, data->range.to, info);
    clip_rect_f(data->gfx, NULL);
}