#include "red.h"
#include "text_editor_ui.h"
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
    SDL_FPoint scroll;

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

    struct text_editor_ui_data data = { 0 };

    data.buffer = &GLB_red.buffer;
    data.dest = *(SDL_FRect*)&pass.rects[pass.rects_depth-1];
    data.line_height = 35;
    data.scroll = GLB_red.scroll;
    
    data.marker = GLB_red.marker;
    data.text_engine = GLB_red.text_engine;
    data.font = GLB_red.font_mono;
    data.renderer = GLB_red.renderer;
    data.window = GLB_red.window;
    data.show_lines = GLB_red.show_lines;

    text_editor_ui_adjust_scroll(&data, &GLB_red.scroll);
    
    data.scroll = GLB_red.scroll;
    text_editor_ui_draw(&data);

    ui_unclip(&pass);
}