#include "text_editor_ui.h"
#include "SDL3/SDL_rect.h"
#include <stdio.h>

void measure_string(struct text_editor_ui_data *data, const char *str, SDL_FRect *rect)
{
    int measured_width;
    size_t measured_length;
    TTF_MeasureString(data->font, str, 0, 0, &measured_width, &measured_length);

    rect->x = 0;
    rect->y = 0;
    rect->w = measured_width;
    rect->h = TTF_GetFontHeight(data->font);
}

void draw_string(struct text_editor_ui_data *data, uint32_t color, const char *str, int x, int y)
{
    TTF_Text *text = TTF_CreateText(data->text_engine, data->font, str, 0);
    TTF_SetTextColor(text, color>>24, color>>16, color>>8, color);
    TTF_DrawRendererText(text, x, y);
    TTF_DestroyText(text);
}

void text_editor_ui_adjust_scroll(struct text_editor_ui_data *data, SDL_FPoint *scroll)
{
    float cursor_y1 = data->marker.line * data->line_height;
    float cursor_y2 = cursor_y1 + data->line_height;
    float view_y1 = scroll->y;
    float view_y2 = view_y1 + data->dest.h;

    if (cursor_y1 < view_y1)
    {
        scroll->y = cursor_y1;
    }
    else if (cursor_y2 > view_y2)
    {
        scroll->y = cursor_y2 - data->dest.h;
    }
}

void text_editor_ui_draw(struct text_editor_ui_data *data)
{
    float offs_x = data->dest.x;
    float offs_y = data->dest.y - data->scroll.y;

    float line_column_width = 70;

    SDL_SetRenderDrawColor(data->renderer, 0x30, 0x30, 0x30, 0xFF);
    SDL_RenderLine(data->renderer, offs_x + line_column_width, data->dest.y, offs_x + line_column_width, offs_y + data->dest.h);

    for (int i = 0; i < data->buffer->line_count; i++)
    {
        char line_number_str[16] = { 0 };
        SDL_FRect rect;

        snprintf(line_number_str, sizeof(line_number_str), "%4d", i + 1);
        measure_string(data, line_number_str, &rect);

        float y = offs_y + i * data->line_height + (data->line_height - rect.h)/2;
        float x = offs_x + (line_column_width - rect.w - 10);

        draw_string(data, 0xCCCCCCFF, line_number_str, x, y);

        draw_string(data, 0xFFFFFFFF, data->buffer->lines[i].data, offs_x + line_column_width + 10, y);
    }

    SDL_SetRenderDrawColor(data->renderer, 0xFF, 0xFF, 0xFF, 0xFF);

    struct buffer_range pretext_range = buffer_marker_pretext_range(data->buffer, data->marker);
    char *pretext = buffer_get_range(data->buffer, pretext_range);

    SDL_FRect pretext_rect;
    measure_string(data, pretext, &pretext_rect);

    float cursor_x = offs_x + line_column_width + 10 + pretext_rect.w;
    float cursor_y = offs_y + data->marker.line * data->line_height;

    SDL_RenderLine(data->renderer, cursor_x, cursor_y, cursor_x, cursor_y + data->line_height);
}