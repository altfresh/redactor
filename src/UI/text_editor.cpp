#include "text_editor.hpp"
#include "Parsers/markdown.hpp"
#include "SDL3/SDL_rect.h"
#include "Redactor/Graphics.hpp"
#include <cstdio>
#include "Redactor/textcmd.hpp"
#include "Parsers/Markdown.hpp"
#include "Redactor/buffer_iter.hpp"
#include "SDL3_ttf/SDL_ttf.h"

struct cursor_location_t
{
    int line;
    int column;
    float y0;
    float y1;
    float x;
};

text_layout_segment_t _text_layout_segment_new(text_cmd_t cmd, text_editor_ui_data_t *data, struct buffer *buffer)
{
    text_layout_segment_t segment = {};
    segment.range = cmd.range;

    switch (cmd.type)
    {
        case TEXTCMD_DEFAULT:
            segment.color = data->colorscheme.foreground_inactive;
            segment.font = data->font;
            break;
        case TEXTCMD_HEADER:
            segment.color = data->colorscheme.highlight_heading;
            segment.font = data->font_big;
            break;
        case TEXTCMD_CODE:
            segment.color = data->colorscheme.highlight_code;
            segment.font = data->font;
            break;
        case TEXTCMD_QUOTE:
            segment.color = data->colorscheme.highlight_quote;
            segment.font = data->font;
            break;
        case TEXTCMD_BOLD:
            segment.color = data->colorscheme.cursor_focused;
            segment.font = data->font;
            break;
    }

    return segment;
}

text_cmd_list_t text_cmd_list_segment_line_by_line(struct buffer *buffer, text_cmd_list_t list)
{
    text_cmd_list_t out = text_cmd_list_new();
    for (int i = 0; i < list.count; i++)
    {
        text_cmd_t cmd = list.cmds[i];
        buffer_range_line_by_line_iter_t iter = buffer_range_line_by_line_iter_new(buffer, cmd.range);
        while (!iter.finished)
        {
            struct buffer_range range = buffer_range_line_by_line_iter_next(&iter);
            text_cmd_t new_cmd = { };
            new_cmd.range = range;
            new_cmd.type = cmd.type;
            text_cmd_list_add(&out, new_cmd);
        }
    }
    return out;
}

vector2d gfx_measure_text(graphics_builder *gfx, TTF_Font *font, const char *text)
{
    int W;
    TTF_MeasureString(font, text, 0, 0, &W, nullptr);
    return vector2d{(float)W, (float)TTF_GetFontHeight(font)};
}

void _add_segment(TTF_Font *default_font, text_layout_line_t *line, text_layout_segment_t segment)
{
    float height = TTF_GetFontSize(segment.font) * 1.5;

    if (buffer_range_empty(segment.range))
    {
        height = TTF_GetFontSize(default_font) * 1.5;
    }

    line->height = Math::Max(line->height, height);
    line->segments = (text_layout_segment_t *)realloc(line->segments, (line->count + 1) * sizeof(text_layout_segment_t));
    line->segments[line->count++] = segment;
}

text_layout_data_t text_layout_data_generate(text_editor_ui_data_t data)
{
    text_layout_data_t layout = {0};
    // TODO: Simplify arrays somehow.
    layout.lines = (text_layout_line_t *)calloc(data.buffer->line_count, sizeof(text_layout_line_t));
    layout.count = data.buffer->line_count;
    layout.data = data;
    char biggest_line[32] = { 0 };
    sprintf(biggest_line, " %3zu ", data.buffer->line_count);

    layout.line_width = gfx_measure_text(data.gfx, data.font, biggest_line).x;

    text_cmd_list_t list_unsegmented = Markdown_Parse(data.buffer);
    text_cmd_list_t list_segmented = text_cmd_list_segment_line_by_line(data.buffer, list_unsegmented);
    text_cmd_list_free(&list_unsegmented);

    for (int i = 0; i < list_segmented.count; i++)
    {
        text_cmd_t cmd = list_segmented.cmds[i];
        text_layout_line_t *line = &layout.lines[cmd.range.from.line];
        text_layout_segment_t segment = _text_layout_segment_new(cmd, &data, data.buffer);
        _add_segment(data.font, line, segment);
    }

    text_cmd_list_free(&list_segmented);

    return layout;
}

void text_layout_data_free(text_layout_data_t *data)
{
    for (int i = 0; i < data->count; i++)
    {
        free(data->lines[i].segments);
    }
    free(data->lines);
}

cursor_location_t _get_cursor_location(text_layout_data_t data, struct buffer_marker marker)
{
    cursor_location_t loc = {};
    loc.line = marker.line;
    loc.column = marker.column;

    if (marker.line >= data.count)
    {
        return loc;
    }

    text_layout_line_t *line = &data.lines[marker.line];
    loc.y0 = data.data.dest.y - data.data.scroll.y;
    for (int i = 0; i < marker.line; i++)
    {
        loc.y0 += data.lines[i].height;
    }
    loc.y1 = loc.y0 + line->height;

    float x = data.data.dest.x + (data.data.show_lines ? data.line_width : 0) + 10;
    int col = 0;
    for (int i = 0; i < line->count; i++)
    {
        text_layout_segment_t *segment = &line->segments[i];
        char *text = buffer_get_range(data.data.buffer, segment->range);
        if (!text)
        {
            continue;
        }

        int len = strlen(text);
        if (col + len >= marker.column)
        {
            int substr_len = marker.column - col;
            char *substr = (char *)malloc(substr_len + 1);
            strncpy(substr, text, substr_len);
            substr[substr_len] = '\0';
            x += gfx_measure_text(data.data.gfx, segment->font, substr).x;
            free(substr);
            free(text);
            break;
        }

        x += gfx_measure_text(data.data.gfx, segment->font, text).x;
        col += len;
        free(text);
    }

    loc.x = x;
    return loc;
}

void _draw_selection_line_by_line(text_layout_data_t data, graphics_builder *gfx, struct buffer_range range)
{
    buffer_range_line_by_line_iter_t iter = buffer_range_line_by_line_iter_new(data.data.buffer, range);
    while (!iter.finished)
    {
        struct buffer_range line_range = buffer_range_line_by_line_iter_next(&iter);
        cursor_location_t from = _get_cursor_location(data, line_range.from);
        cursor_location_t to = _get_cursor_location(data, line_range.to);

        SDL_FRect rect = {
            from.x,
            from.y0,
            to.x - from.x,
            from.y1 - from.y0
        };

        if (!iter.finished)
        {
            rect.w += 10;
        }

        data.data.gfx->AddRect(data.data.colorscheme.selection, rect);
    }
}

void _draw_text_box(text_layout_data_t data, graphics_builder *gfx, struct buffer *buffer, SDL_FRect dest)
{
    _draw_selection_line_by_line(data, gfx, data.data.range);

    float y = dest.y - data.data.scroll.y;
    for (int i = 0; i < data.count; i++)
    {
        text_layout_line_t *line = &data.lines[i];

        if (data.data.show_lines)
        {
            char line_num[16];
            snprintf(line_num, sizeof(line_num), " %3d", i + 1);
            SDL_FRect line_num_rect = {dest.x, y, data.line_width, line->height};
            gfx->AddText("font.code", line_num, data.data.colorscheme.foreground_inactive, {line_num_rect.x, line_num_rect.y});
        }

        float x = dest.x + (data.data.show_lines ? data.line_width : 0) + 10;
        for (int j = 0; j < line->count; j++)
        {
            text_layout_segment_t *segment = &line->segments[j];
            char *text = buffer_get_range(buffer, segment->range);
            if (text)
            {
                gfx->AddText("font.code", text, segment->color, {x, y});
                x += gfx_measure_text(gfx, segment->font, text).x;
                free(text);
            }
        }
        y += line->height;
    }

    if (data.data.show_lines)
    {
        SDL_FRect line_num_rect = {dest.x + data.line_width, dest.y, 1, dest.h};
        gfx->AddRect(data.data.colorscheme.selection, line_num_rect);
    }

    cursor_location_t cursor = _get_cursor_location(data, data.data.range.to);
    SDL_FRect cursor_rect = {cursor.x, cursor.y0, 2, cursor.y1 - cursor.y0};
    gfx->AddRect(data.data.colorscheme.cursor_focused, cursor_rect);
}

void text_layout_data_draw(text_layout_data_t data, graphics_builder *gfx, struct buffer *buffer)
{
    _draw_text_box(data, gfx, buffer, data.data.dest);
}

struct buffer_marker text_layout_map_point(text_layout_data_t data, SDL_FPoint point)
{
    struct buffer_marker marker = {};
    float y = data.data.dest.y - data.data.scroll.y;

    for (int i = 0; i < data.count; i++)
    {
        text_layout_line_t *line = &data.lines[i];
        if (point.y >= y && point.y < y + line->height)
        {
            marker.line = i;
            float x = data.data.dest.x + (data.data.show_lines ? data.line_width : 0) + 10;
            int col = 0;

            for (int j = 0; j < line->count; j++)
            {
                text_layout_segment_t *segment = &line->segments[j];
                char *text = buffer_get_range(data.data.buffer, segment->range);
                if (!text)
                {
                    continue;
                }

                float width = gfx_measure_text(data.data.gfx, segment->font, text).x;
                if (point.x >= x && point.x < x + width)
                {
                    int len = strlen(text);
                    float char_width = width / len;
                    marker.column = col + (int)((point.x - x) / char_width);
                    free(text);
                    return marker;
                }

                x += width;
                col += strlen(text);
                free(text);
            }

            marker.column = col;
            return marker;
        }
        y += line->height;
    }


    marker.line = data.count - 1;
    marker.column = 0;
    return marker;
}

void text_layout_set_scroll(text_layout_data_t *data, SDL_FPoint scroll)
{
    float totalheight = 0;
    for (int i = 0; i < data->count; i++)
    {
        totalheight += data->lines[i].height;
    }

    if (scroll.y < 0)
    {
        scroll.y = 0;
    }
    else if (scroll.y > totalheight)
    {
        scroll.y = totalheight;
    }

    data->data.scroll = scroll;
}