#include "red.h"
#include "SDL3/SDL_dialog.h"
#include "SDL3/SDL_rect.h"
#include "SDL3/SDL_stdinc.h"
#include "buffer.h"
#include <stdio.h>
#include <stdint.h>
#include "editor.h"
#include "editor_view.h"
#include "widget.h"

struct tab
{
    char *filename;
    struct editor_view editor_view;
};

struct red
{
    TTF_TextEngine *text_engine;
    TTF_Font *font_ui;
    TTF_Font *font_mono;
    TTF_Font *font_icon;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_FPoint scroll;

    char line_number[32];
    int line_number_len;

    bool goto_line;

    struct tab tabs[10];
    int tab_count;
    int tab_index;

    struct widget_list widget_list;
};

struct open_obj
{
    char *filename;
};

struct open_obj open_queue[10];
int open_queue_count;
SDL_Mutex *open_queue_mutex;

struct red GLB_red;


char *truncate_filename(char *filename)
{
    char *last_slash = strrchr(filename, '/');
    if (last_slash) {
        return last_slash + 1;
    }
    char *last_backslash = strrchr(filename, '\\');
    if (last_backslash) {
        return last_backslash + 1;
    }
    return filename;
}

SDL_HitTestResult red_hit_test(SDL_Window *win, const SDL_Point *area, void *data)
{
    int dir_x = 0;
    int dir_y = 0;

    int window_width, window_height;    
    SDL_GetWindowSize(win, &window_width, &window_height);

    if (!(SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED))
    {
        if (area->x < 10)
        {
            dir_x = -1;
        }
        else if (area->x > window_width - 10)
        {
            dir_x = 1;
        }

        if (area->y < 10)
        {
            dir_y = -1;
        }
        else if (area->y > window_height - 10)
        {
            dir_y = 1;
        }
    }

    if (dir_x == -1 && dir_y ==  0) return SDL_HITTEST_RESIZE_LEFT;
    if (dir_x ==  1 && dir_y ==  0) return SDL_HITTEST_RESIZE_RIGHT;
    if (dir_x ==  0 && dir_y == -1) return SDL_HITTEST_RESIZE_TOP;
    if (dir_x ==  0 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOM;
    if (dir_x == -1 && dir_y == -1) return SDL_HITTEST_RESIZE_TOPLEFT;
    if (dir_x ==  1 && dir_y == -1) return SDL_HITTEST_RESIZE_TOPRIGHT;
    if (dir_x ==  1 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
    if (dir_x == -1 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOMLEFT;

    const char *id = widget_list_get_id_hovered_live(&GLB_red.widget_list, (SDL_FPoint){area->x, area->y});
    if (id && strcmp(id, "title_bar") == 0)
    {
        return SDL_HITTEST_DRAGGABLE;
    }

    return SDL_HITTEST_NORMAL;
}

void alloc_tab(char *filename, char *content)
{
    GLB_red.tabs[GLB_red.tab_count].editor_view = editor_view_init(content, GLB_red.font_mono);
    GLB_red.tabs[GLB_red.tab_count].filename = filename;
    GLB_red.tab_count++;
}

char *read_file(char *filename)
{
    FILE *f = fopen(filename, "rb");
    fseek(f, 0, SEEK_END);
    int file_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *file_data = malloc(file_size+1);
    fread(file_data, 1, file_size, f);
    fclose(f);
    file_data[file_size] = 0;

    return file_data;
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
    open_queue_mutex = SDL_CreateMutex();
    GLB_red.font_ui = font_ui;
    GLB_red.font_mono = font_mono;
    GLB_red.font_icon = font_icon;
    GLB_red.text_engine = text_engine;
    GLB_red.window = window;
    GLB_red.renderer = renderer;

    SDL_SetWindowHitTest(GLB_red.window, red_hit_test, NULL);

    if (argc >= 2) {
        for (int i = 1; i < argc; i++)
        {
            char *file_data = read_file(argv[i]);
            alloc_tab(argv[i], file_data);
            free(file_data);
        }
    }
    else
    {
        alloc_tab("<scratch>", "");
    }
    
    printf("Init OK\n");
}

struct tab *get_current_tab()
{
    if (GLB_red.tab_index >= GLB_red.tab_count)
    {
        return NULL;
    }
    return &GLB_red.tabs[GLB_red.tab_index];
}

struct editor_view *get_current_editor_view()
{
    struct tab *tab = get_current_tab();
    if (!tab)
    {
        return NULL;
    }
    return &tab->editor_view;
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
}

void red_keydown(SDL_Keycode keycode, bool ctrl)
{
    if (keycode == SDLK_G && ctrl)
    {
        GLB_red.line_number[0] = 0;
        GLB_red.line_number_len = 0;
        GLB_red.goto_line = !GLB_red.goto_line;
    }
}

void red_event(SDL_Event *event)
{
    if (widget_list_handle_event(&GLB_red.widget_list, event))
    {
        return;
    }

    struct editor_view *editor_view = get_current_editor_view();
    if (editor_view)
    {
        editor_view->focused = widget_list_get_info(&GLB_red.widget_list, "editor").is_focused;
        editor_view->hovered = widget_list_get_info(&GLB_red.widget_list, "editor").is_hovered;
    }

    if (editor_view && editor_view_handle_event(editor_view, event))
    {
        return;
    }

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

void utf8_codepoint_to_string(int codepoint, char *dst)
{
    SDL_UCS4ToUTF8(codepoint, dst);
}

bool icon_button_pressed(struct gfx_state *gfx, int icon_codepoint, SDL_FRect button)
{
    char icon_buf[5] = { 0 };
    utf8_codepoint_to_string(icon_codepoint, icon_buf);
    widget_list_add(&GLB_red.widget_list, icon_buf, button);
    if (widget_is_hovered(&GLB_red.widget_list, icon_buf))
    {
        gfx_fill_rect(gfx, button, 0x444444FF);
    }
    gfx_draw_rect(gfx, button, 0x444444FF);
    gfx_draw_aligned_text(gfx, GLB_red.font_icon, button, icon_buf, 0.5, 0.5, 0xFFFFFFFF);
    return widget_is_clicked(&GLB_red.widget_list, icon_buf);
}

void red_open_file_dialog_callback(void *userdata, const char * const *filelist, int filter)
{
    SDL_LockMutex(open_queue_mutex);
    
    while (*filelist && open_queue_count < 10)
    {
        open_queue[open_queue_count].filename = strdup(*filelist);
        open_queue_count++;
        filelist++;
    }

    SDL_UnlockMutex(open_queue_mutex);
}

void red_flush_open_queue()
{
    SDL_LockMutex(open_queue_mutex);
    for (int i = 0; i < open_queue_count; i++)
    {
        char *file_data = read_file(open_queue[i].filename);
        alloc_tab(open_queue[i].filename, file_data);
        free(file_data);
        GLB_red.tab_index = GLB_red.tab_count - 1;
    }
    open_queue_count = 0;
    SDL_UnlockMutex(open_queue_mutex);
}

void red_draw()
{
    red_flush_open_queue();

    struct gfx_state gfx = gfx_start(GLB_red.window, GLB_red.renderer, GLB_red.text_engine);
    widget_list_begin(&GLB_red.widget_list);
    
    int window_width, window_height;
    SDL_GetWindowSize(GLB_red.window, &window_width, &window_height);

    SDL_FRect screen = { 0, 0, window_width, window_height };
    SDL_FRect title_bar = { 0, 0, window_width, 48 };
    SDL_FRect editor_view_rect = { 0, 48, window_width, window_height-48 };
    SDL_FRect open_button = { 20, 8, 100, title_bar.h-8 };
    SDL_FRect close_button = { window_width-48, 0, 48, 48 };
    SDL_FRect maximize_button = { window_width-48-47, 0, 48, 48 };
    SDL_FRect minimize_button = { window_width-48-47-47, 0, 48, 48 };

    widget_list_add(&GLB_red.widget_list, "title_bar", title_bar);

    gfx_fill_rect(&gfx, screen, 0x333333FF);
    gfx_draw_rect(&gfx, title_bar, 0x444444FF);
    
    gfx_draw_rect(&gfx, open_button, 0x444444FF);
    widget_list_add(&GLB_red.widget_list, "open_button", open_button);
    if (widget_is_hovered(&GLB_red.widget_list, "open_button"))
    {
        gfx_fill_rect(&gfx, open_button, 0x444444FF);
    }
    if (widget_is_clicked(&GLB_red.widget_list, "open_button"))
    {
        SDL_ShowOpenFileDialog(red_open_file_dialog_callback, NULL, GLB_red.window, NULL, 0, NULL, true);
    }
    gfx_draw_aligned_text(&gfx, GLB_red.font_ui, open_button, "Open", 0.5, 0.5, 0xFFFFFFFF);

    if (icon_button_pressed(&gfx, 0xe8bb, close_button))
    {
        SDL_Quit();
    }
    if (icon_button_pressed(&gfx, 0xe922, maximize_button))
    {
        SDL_MaximizeWindow(GLB_red.window);
    }
    if (icon_button_pressed(&gfx, 0xe921, minimize_button))
    {
        SDL_MinimizeWindow(GLB_red.window);
    }

    float x = 140;
    for (int i = 0; i < GLB_red.tab_count; i++)
    {
        char title[100];
        snprintf(title, 100, "%s", truncate_filename(GLB_red.tabs[i].filename));

        SDL_FPoint title_size = gfx_measure_text(&gfx, GLB_red.font_ui, title);
        float tab_width = title_size.x + 40;
        float tab_height = 40;
        float y = 49 - tab_height;
        SDL_FRect tab = { x, y, tab_width, tab_height };

        widget_list_add(&GLB_red.widget_list, title, tab);
        if (widget_is_hovered(&GLB_red.widget_list, title))
        {
            gfx_fill_rect(&gfx, tab, 0x444444FF);
        }
        if (widget_is_clicked(&GLB_red.widget_list, title))
        {
            GLB_red.tab_index = i;
        }

        uint32_t color = 0x333333FF;
        if (i == GLB_red.tab_index) color = 0x222222FF;

        gfx_fill_rect(&gfx, tab, color);
 
        color = 0x444444FF;

        gfx_draw_rect(&gfx, tab, color);       

        color = 0xCCCCCCFF;
        if (i == 0) color = 0xEEEEEEFF;

        gfx_draw_aligned_text(&gfx, GLB_red.font_ui, tab, title, 0.5, 0.5, color);
        x += tab_width + 20;
    }

    struct editor_view *editor_view = get_current_editor_view();
    if (editor_view)
    {
        editor_view->dest = editor_view_rect;
        widget_list_add(&GLB_red.widget_list, "editor", editor_view_rect);
        editor_view_draw(editor_view, &gfx);
    }

    gfx_draw_rect(&gfx, screen, 0x444444FF);

    widget_list_end(&GLB_red.widget_list);
    // widget_list_draw_debug(&GLB_red.widget_list, GLB_red.font_ui, &gfx);
}