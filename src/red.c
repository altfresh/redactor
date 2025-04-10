#include "red.h"
#include "SDL3/SDL_rect.h"
#include "text_editor_ui.h"
#include "buffer.h"
#include <stdio.h>
#include <stdint.h>
#include "editor.h"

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
    char line_number[32];
    int line_number_len;

    bool show_lines;
    bool goto_line;

    struct editor editor;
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

struct text_editor_ui_data _construct_editor_ui(struct red *red)
{
    struct text_editor_ui_data data = { 0 };

    int w, h;
    SDL_GetWindowSize(red->window, &w, &h);
    data.dest = (SDL_FRect){0, 48, w, h-48};

    data.buffer = &red->editor.buffer;
    data.line_height = 35;
    data.scroll = red->scroll;
    
    data.range = red->editor.range;
    data.font = red->font_mono;
    data.show_lines = red->show_lines;

    data.colorscheme.background = 0x222222FF;
    data.colorscheme.text = 0xDDDDDDFF;
    data.colorscheme.line_numbers = 0xCCCCCCFF;
    data.colorscheme.cursor = 0x99EEFFFF;
    data.colorscheme.border = 0x333333FF;
    data.colorscheme.selection = 0x333333FF;

    return data;
}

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
    GLB_red.show_lines = true;

    SDL_SetWindowHitTest(GLB_red.window, red_hit_test, NULL);

    if (argc >= 2) {
        GLB_red.filename = argv[1];
        char *filename = argv[1];
        FILE *f = fopen(filename, "rb");
        fseek(f, 0, SEEK_END);
        int file_size = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *file_data = malloc(file_size+1);
        fread(file_data, 1, file_size, f);
        fclose(f);
        file_data[file_size] = 0;

        GLB_red.editor = editor_init(file_data);
        free(file_data);
    }
    else
    {
        GLB_red.editor = editor_init("");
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
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_INSERT,
            .p1 = 0,
            .p2 = 0,
            .text = s,
        });
    }

    struct text_editor_ui_data data = _construct_editor_ui(&GLB_red);
    struct scroll_underscan underscan = { 100, 100 };
    text_editor_ui_adjust_scroll(&data, underscan, &GLB_red.scroll);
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
                editor_do_command(&GLB_red.editor, (struct editor_command){
                    .type = EDITOR_COMMAND_GOTO,
                    .p1 = number-1,
                    .p2 = 1000,
                });
            }
            GLB_red.goto_line = false;
        }
        return;
    }

    if (keycode == SDLK_BACKSPACE)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_DELETE
        });
    }
    else if (keycode == SDLK_RETURN)
    {
        char s[2] = { '\n', 0 };
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_INSERT,
            .p1 = 0,
            .p2 = 0,
            .text = s,
        });
    }
    else if (keycode == SDLK_TAB)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_INSERT,
            .p1 = 0,
            .p2 = 0,
            .text = "\t",
        });
    }
    else if (keycode == SDLK_UP)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_MOVE_BY,
            .p1 = -1,
            .p2 = 0,
        });
    }
    else if (keycode == SDLK_DOWN)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_MOVE_BY,
            .p1 = 1,
            .p2 = 0,
        });
    }
    else if (keycode == SDLK_LEFT)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_MOVE_BY,
            .p1 = 0,
            .p2 = -1,
        });
    }
    else if (keycode == SDLK_RIGHT)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_MOVE_BY,
            .p1 = 0,
            .p2 = 1,
        });
    }
    else if (keycode == SDLK_LSHIFT || keycode == SDLK_RSHIFT)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_SHIFT_DOWN,
        });
    }
    else if (keycode == SDLK_LCTRL || keycode == SDLK_RCTRL)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_CTRL_DOWN,
        });
    }
    else if (keycode == SDLK_V && ctrl)
    {
        char *clipboard = SDL_GetClipboardText();
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_INSERT,
            .text = clipboard,
        });
        SDL_free(clipboard);
    }
    else if (keycode == SDLK_C && ctrl)
    {
        char *clipboard = editor_copy(&GLB_red.editor);
        SDL_SetClipboardText(clipboard);
        SDL_free(clipboard);
    }
    else if (keycode == SDLK_Z && ctrl)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){
            .type = EDITOR_COMMAND_UNDO,
        });
    }

    struct text_editor_ui_data data = _construct_editor_ui(&GLB_red);
    struct scroll_underscan underscan = { 100, 100 };
    text_editor_ui_adjust_scroll(&data, underscan, &GLB_red.scroll);
}

void red_keyup(SDL_Keycode keycode)
{
    if (keycode == SDLK_LSHIFT || keycode == SDLK_RSHIFT)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){.type = EDITOR_COMMAND_SHIFT_UP});
    }
    if (keycode == SDLK_LCTRL || keycode == SDLK_RCTRL)
    {
        editor_do_command(&GLB_red.editor, (struct editor_command){.type = EDITOR_COMMAND_CTRL_UP});
    }
}

void red_event(SDL_Event *event)
{
    switch (event->type)
    {
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        {
            if (event->button.button == SDL_BUTTON_LEFT)
            {
                struct text_editor_ui_data data = _construct_editor_ui(&GLB_red);
                struct buffer_marker marker = text_editor_ui_map_point(&data, (SDL_FPoint){event->button.x, event->button.y});

                editor_do_command(&GLB_red.editor, (struct editor_command){
                    .type = EDITOR_COMMAND_PRESS,
                    .p1 = marker.line,
                    .p2 = marker.column,
                });
            }
        }
        break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
        {
            if (event->button.button == SDL_BUTTON_LEFT)
            {
                editor_do_command(&GLB_red.editor, (struct editor_command){
                    .type = EDITOR_COMMAND_RELEASE,
                });
            }
        }
        break;
        case SDL_EVENT_MOUSE_MOTION:
        {
            struct text_editor_ui_data data = _construct_editor_ui(&GLB_red);
            struct buffer_marker marker = text_editor_ui_map_point(&data, (SDL_FPoint){event->motion.x, event->motion.y});

            editor_do_command(&GLB_red.editor, (struct editor_command){
                .type = EDITOR_COMMAND_HOVER,
                .p1 = marker.line,
                .p2 = marker.column,
            });
        }
        break;
        case SDL_EVENT_MOUSE_WHEEL:
        {
            GLB_red.scroll.y -= event->wheel.y*50;
            struct text_editor_ui_data data = _construct_editor_ui(&GLB_red);
            text_editor_set_scroll(&data, GLB_red.scroll);
            GLB_red.scroll = data.scroll;
        }
        break;
        case SDL_EVENT_KEY_DOWN:
        {
            SDL_Keycode keycode = event->key.key;
            SDL_Keymod mod = SDL_GetModState();
            bool ctrl = (mod & SDL_KMOD_CTRL);

            red_keydown(keycode, ctrl);
            break;
        }
        case SDL_EVENT_KEY_UP:
        {
            red_keyup(event->key.key);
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
    struct gfx_state gfx = gfx_start(GLB_red.window, GLB_red.renderer, GLB_red.text_engine);
    
    SDL_FRect screen = { 0, 0, 0, 0 };

    gfx_fill_rect(&gfx, screen, 0x333333FF);

    float x = 80;
    const char *tabs[2] = { "red.c", "ui.c" };
    for (int i = 0; i < 2; i++)
    {
        char title[100];
        snprintf(title, 100, "%s%c", tabs[i], GLB_red.editor.buffer.dirty ? '*' : ' ');

        SDL_FPoint title_size = gfx_measure_text(&gfx, GLB_red.font_ui, title);
        float tab_width = title_size.x + 40;
        float tab_height = 40;
        float y = 49 - tab_height;

        uint32_t color = 0x444444FF;

        gfx_fill_rect(&gfx, (SDL_FRect){x-1, y-1, tab_width+2, tab_height+1}, color);

        color = 0x333333FF;
        if (i == 0) color = 0x222222FF;

        gfx_fill_rect(&gfx, (SDL_FRect){x, y, tab_width, tab_height}, color);
        
        color = 0xCCCCCCFF;
        if (i == 0) color = 0xEEEEEEFF;

        gfx_draw_text(&gfx, GLB_red.font_ui, title, (SDL_FPoint){x+tab_width/2-title_size.x/2, y+tab_height/2-title_size.y/2}, color);
        x += tab_width + 20;
    }

    struct text_editor_ui_data data = _construct_editor_ui(&GLB_red);
    data.gfx = &gfx;

    struct scroll_underscan underscan = { 100, 100 };
    text_editor_ui_draw(&data);
}