#include "red.h"
#include "ui.h"
#include "buffer.h"
#include <stdio.h>
#include <stdint.h>

struct red
{
    TTF_TextEngine *text_engine;
    TTF_Font *font_ui;
    TTF_Font *font_mono;
    TTF_Font *font_icon;
    SDL_Window *window;
    SDL_Renderer *renderer;

    char *filename;
    struct buffer_marker marker;
    struct buffer buffer;

    char line_number[32];
    int line_number_len;

    bool show_lines;
    bool goto_line;
};

void CopyBytes(void *dst, const void *src, size_t size)
{
    for (int i = 0; i < size; i++) ((uint8_t*)dst)[i] = ((uint8_t*)src)[i];
}

int string_length(const char *str)
{
    int i = 0;
    while (str[i++]);
    return i;
}

struct red GLB_red;

SDL_HitTestResult red_hit_test(SDL_Window *win, const SDL_Point *area, void *data)
{
    SDL_HitTestResult result = SDL_HITTEST_NORMAL;

    // Define the title bar area
    SDL_Rect title_bar = {0, 0, 800, 48}; // Example size, adjust as needed

    // Check if the cursor is within the title bar area
    if (SDL_PointInRect(area, &title_bar))
    {
        result = SDL_HITTEST_DRAGGABLE;
    }

    return result;
}

void red_init(
    SDL_Window *window,
    SDL_Renderer *renderer,
    TTF_TextEngine *text_engine,
    TTF_Font *font_ui,
    TTF_Font *font_mono,
    TTF_Font *font_icon,
    int argc,
    char **argv
)
{
    GLB_red.font_ui = font_ui;
    GLB_red.font_mono = font_mono;
    GLB_red.font_icon = font_icon;
    GLB_red.text_engine = text_engine;
    GLB_red.window = window;
    GLB_red.renderer = renderer;
    GLB_red.buffer = buffer_init();
    GLB_red.show_lines = true;

    SDL_SetWindowHitTest(GLB_red.window, red_hit_test, NULL);

    if (argc >= 2) {
        GLB_red.filename = argv[1];
        char *filename = argv[1];
        FILE *f = fopen(filename, "rb");
        fseek(f, 0, SEEK_END);
        int file_size = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *file_data = malloc(file_size);
        fread(file_data, 1, file_size, f);
        fclose(f);

        GLB_red.buffer = buffer_init();
        buffer_insert(&GLB_red.buffer, GLB_red.marker, file_data);
        free(file_data);
    }
}

void red_add_char(char c)
{
    if (GLB_red.goto_line)
    {
        if ((c >= 32 && c < 127) && GLB_red.line_number_len < 31)
        {
            GLB_red.line_number[GLB_red.line_number_len++] = c;
            GLB_red.line_number[GLB_red.line_number_len] = 0;
        }
        return;
    }


    if (c >= 32 && c < 127)
    {
        char s[2] = { c, 0 };
        GLB_red.marker = buffer_insert(&GLB_red.buffer, GLB_red.marker, s);
    }
}

void red_keydown(SDL_Keycode keycode, bool ctrl)
{
    if (keycode == SDLK_L && ctrl)
    {
        GLB_red.show_lines = !GLB_red.show_lines;
    }
    if (keycode == SDLK_G && ctrl)
    {
        GLB_red.line_number[0] = 0;
        GLB_red.line_number_len = 0;
        GLB_red.goto_line = !GLB_red.goto_line;
    }

    if (GLB_red.goto_line)
    {
        if (keycode == SDLK_BACKSPACE && GLB_red.line_number_len > 0)
        {
            GLB_red.line_number[--GLB_red.line_number_len] = 0;
        }
        if (keycode == SDLK_RETURN)
        {
            char *endptr;
            long number = strtol(GLB_red.line_number, &endptr, 10);
            if (endptr != GLB_red.line_number)
            {
                GLB_red.marker.line = number-1;
                GLB_red.marker.column = 1000;
                GLB_red.marker = buffer_sanitize_marker(&GLB_red.buffer, GLB_red.marker);
            }
            GLB_red.goto_line = false;
        }
        return;
    }

    if (keycode == SDLK_BACKSPACE)
    {
        struct buffer_range range = { buffer_move_marker(&GLB_red.buffer, GLB_red.marker, -1, 0), GLB_red.marker };
        GLB_red.marker = buffer_remove(&GLB_red.buffer, range);
    }
    else if (keycode == SDLK_RETURN)
    {
        char s[2] = { '\n', 0 };
        GLB_red.marker = buffer_insert(&GLB_red.buffer, GLB_red.marker, s);
    }
    else if (keycode == SDLK_TAB)
    {
        char s[5] = { ' ', ' ', ' ', ' ', 0 };
        GLB_red.marker = buffer_insert(&GLB_red.buffer, GLB_red.marker, s);
    }
    else if (keycode == SDLK_UP)
    {
        GLB_red.marker = buffer_move_marker(&GLB_red.buffer, GLB_red.marker, 0, -1);
    }
    else if (keycode == SDLK_DOWN)
    {
        GLB_red.marker = buffer_move_marker(&GLB_red.buffer, GLB_red.marker, 0, 1);
    }
    else if (keycode == SDLK_LEFT)
    {
        GLB_red.marker = buffer_move_marker(&GLB_red.buffer, GLB_red.marker, -1, 0);
    }
    else if (keycode == SDLK_RIGHT)
    {
        GLB_red.marker = buffer_move_marker(&GLB_red.buffer, GLB_red.marker, 1, 0);
    }   
}

void red_event(SDL_Event *event)
{
    switch (event->type)
    {
        case SDL_EVENT_KEY_DOWN:
        {
            SDL_Keycode keycode = event->key.key;
            SDL_Keymod mod = SDL_GetModState();
            bool ctrl = (mod & SDL_KMOD_CTRL);

            red_keydown(keycode, ctrl);
            break;
        }
        case SDL_EVENT_TEXT_INPUT:
        {
            const char* text = event->text.text;
            for (int i = 0; text[i]; i++)
            {
                red_add_char(text[i]);
            }
            break;
        }
        default:
            break;
    }
}

void red_draw()
{
    struct ui_pass pass = ui_pass_init(GLB_red.window, GLB_red.renderer, GLB_red.text_engine);

    ui_pass_fill_rect(&pass, 0x222222FF);

    ui_pass_draw_border(&pass, UI_CUT_DIR_BOTTOM, 1);
    ui_pass_draw_border(&pass, UI_CUT_DIR_TOP, 1);
    ui_pass_draw_border(&pass, UI_CUT_DIR_LEFT, 1);
    ui_pass_draw_border(&pass, UI_CUT_DIR_RIGHT, 1);
    
    ui_pass_cut_rect(&pass, UI_CUT_DIR_TOP, 48);
    {
        ui_pass_draw_border(&pass, UI_CUT_DIR_BOTTOM, 1);

        char title[100];
        snprintf(title, 100, "Text Editor - %s%c", GLB_red.filename, GLB_red.buffer.dirty ? '*' : ' ');

        ui_pass_draw_text(&pass, GLB_red.font_ui, title, 0xEEEEEEFF, false);

        ui_pass_cut_rect(&pass, UI_CUT_DIR_RIGHT, 48);
            ui_pass_draw_icon(&pass, GLB_red.font_icon, 0xE8BB, 0xCCCCCCFF);
            ui_pass_draw_border(&pass, UI_CUT_DIR_LEFT, 1);
        ui_pass_pop_rect(&pass);

        ui_pass_cut_rect(&pass, UI_CUT_DIR_RIGHT, 48);
            ui_pass_draw_icon(&pass, GLB_red.font_icon, 0xE922, 0xCCCCCCFF);
            ui_pass_draw_border(&pass, UI_CUT_DIR_LEFT, 1);
        ui_pass_pop_rect(&pass);

        ui_pass_cut_rect(&pass, UI_CUT_DIR_RIGHT, 48);
            ui_pass_draw_icon(&pass, GLB_red.font_icon, 0xE921, 0xCCCCCCFF);
            ui_pass_draw_border(&pass, UI_CUT_DIR_LEFT, 1);
        ui_pass_pop_rect(&pass);
    }
    ui_pass_pop_rect(&pass);
    

    ui_clip(&pass);

    if (GLB_red.show_lines)
    {
        ui_pass_cut_rect(&pass, UI_CUT_DIR_LEFT, 90);
        ui_pass_pad_rect(&pass, UI_CUT_DIR_TOP, 10);
        ui_scroll_y(&pass, GLB_red.marker.line*30-300);

        // draw line numbers
        for (int i = 0; i < GLB_red.buffer.line_count; i++)
        {
            ui_pass_cut_rect(&pass, UI_CUT_DIR_TOP, 30);

            if (i == GLB_red.marker.line && !GLB_red.goto_line)
            {
                ui_pass_fill_rect(&pass, 0x333333FF);
            }

            ui_pass_pad_rect(&pass, UI_CUT_DIR_LEFT, 10);
            ui_pass_pad_rect(&pass, UI_CUT_DIR_RIGHT, 10);

            char number[10];
            sprintf(number, "%d", i+1);
            ui_pass_draw_text(&pass, GLB_red.font_mono, number, 0xc29e8cFF, true);
            ui_pass_pop_rect(&pass);
        }

        ui_pass_pop_rect(&pass);
    }

    ui_pass_draw_border(&pass, UI_CUT_DIR_LEFT, 1);
    ui_pass_pad_rect(&pass, UI_CUT_DIR_TOP, 10);
    ui_scroll_y(&pass, GLB_red.marker.line*30-300);
    
    for (int i = 0; i < GLB_red.buffer.line_count; i++)
    {
        ui_pass_cut_rect(&pass, UI_CUT_DIR_TOP, 30);

        if (i == GLB_red.marker.line && !GLB_red.goto_line)
        {
            ui_pass_fill_rect(&pass, 0x333333FF);
        }
    
        ui_pass_pad_rect(&pass, UI_CUT_DIR_LEFT, 10);

        char *line = GLB_red.buffer.lines[i].data;
        ui_pass_draw_text(&pass, GLB_red.font_mono, line, GLB_red.goto_line ? 0x997c68FF : 0xffeee6FF, true);

        if (i == GLB_red.marker.line && !GLB_red.goto_line)
        {
            struct buffer_range range = buffer_marker_pretext_range(&GLB_red.buffer, GLB_red.marker);
            char *pretext = buffer_get_range(&GLB_red.buffer, range);
            struct ui_rect pretext_rect;
            ui_measure_text(&pass, GLB_red.font_mono, pretext, true, &pretext_rect);
            struct ui_rect marker_rect;
            marker_rect.x = pretext_rect.x+pretext_rect.w-2;
            marker_rect.y = pretext_rect.y;
            marker_rect.w = 2;
            marker_rect.h = 30;

            ui_pass_set_rect(&pass, marker_rect);
            ui_pass_fill_rect(&pass, 0xAAFFFFFF);
            ui_pass_pop_rect(&pass);
            free((void*)pretext);
        }

        ui_pass_pop_rect(&pass);
    }
    if (GLB_red.goto_line)
    {
        ui_pass_set_rect(&pass, (struct ui_rect){100, 60, 500, 50});
        ui_pass_fill_rect(&pass, 0x222222FF);
        ui_pass_draw_border(&pass, UI_CUT_DIR_BOTTOM, 1);
        ui_pass_draw_border(&pass, UI_CUT_DIR_TOP, 1);
        ui_pass_draw_border(&pass, UI_CUT_DIR_LEFT, 1);
        ui_pass_draw_border(&pass, UI_CUT_DIR_RIGHT, 1);

        ui_pass_pad_rect(&pass, UI_CUT_DIR_LEFT, 20);

        char text[100];
        snprintf(text, 100, "Goto Line: %s", GLB_red.line_number);
        ui_pass_draw_text(&pass, GLB_red.font_ui, text, 0xFFeee6FF, true);

        {
            struct ui_rect text_rect;
            ui_measure_text(&pass, GLB_red.font_ui, text, true, &text_rect);
            struct ui_rect marker_rect;
            marker_rect.x = text_rect.x+text_rect.w+2;
            marker_rect.y = text_rect.y+15;
            marker_rect.w = 2;
            marker_rect.h = 20;

            ui_pass_set_rect(&pass, marker_rect);
            ui_pass_fill_rect(&pass, 0xAAFFFFFF);
            ui_pass_pop_rect(&pass);
        }

        ui_pass_pop_rect(&pass);
    }
    ui_unclip(&pass);
}