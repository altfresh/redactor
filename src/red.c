#include "red.h"
#include "SDL3/SDL_dialog.h"
#include "SDL3/SDL_rect.h"
#include "SDL3/SDL_stdinc.h"
#include <stdio.h>
#include <stdint.h>
#include "SDL3_image/SDL_image.h"
#include "editor_view.h"
#include "gfx.h"
#include "logging.h"
#include "widget.h"
#include "config.h"
#include "fs.h"

struct tab
{
    char *filename;
    struct editor_view editor_view;
};

struct red
{
    struct config config;
    TTF_TextEngine *text_engine;
    TTF_Font *font_ui;
    TTF_Font *font_mono;
    SDL_Texture *icons;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_FPoint scroll;

    char line_number[32];
    int line_number_len;

    bool goto_line;

    struct tab tabs[10];
    int tab_count;
    int tab_index;

    char *current_dir;
    bool is_tree_view_enabled;
    bool is_root_collapsed;
    struct fs_entry_list file_tree;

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

    const char *id = widget_list_get_id_hovered_live(&GLB_red.widget_list, (SDL_FPoint){(float)area->x, (float)area->y});
    if (id && strcmp(id, "title_bar") == 0)
    {
        return SDL_HITTEST_DRAGGABLE;
    }

    return SDL_HITTEST_NORMAL;
}

void alloc_tab(char *filename, char *content)
{
    GLB_red.tabs[GLB_red.tab_count].editor_view = editor_view_init(content, GLB_red.font_mono, GLB_red.config);
    GLB_red.tabs[GLB_red.tab_count].filename = filename;
    GLB_red.tab_count++;
    GLB_red.tab_index = GLB_red.tab_count - 1;
}

void close_tab(int index)
{
    if (index < 0 || index >= GLB_red.tab_count)
    {
        return;
    }

    editor_view_deinit(&GLB_red.tabs[index].editor_view);
    memmove(&GLB_red.tabs[index], &GLB_red.tabs[GLB_red.tab_count-1], sizeof(struct tab));
    
    GLB_red.tab_count--;
    if (GLB_red.tab_index >= GLB_red.tab_count)
    {
        GLB_red.tab_index = GLB_red.tab_count - 1;
    }
}

void save_tab(int index)
{
    if (index < 0 || index >= GLB_red.tab_count)
    {
        return;
    }

    FILE *f = fopen(GLB_red.tabs[index].filename, "wb");

    for (int i = 0; i < GLB_red.tabs[index].editor_view.editor.buffer.line_count; i++)
    {
        struct buffer_line *line = &GLB_red.tabs[index].editor_view.editor.buffer.lines[i];
        fwrite(line->data, 1, line->length, f);
        if (i < GLB_red.tabs[index].editor_view.editor.buffer.line_count-1)
        {
            fwrite("\n", 1, 1, f);
        }
    }

    fclose(f);  
}

char *read_file(char *filename)
{
    FILE *f = fopen(filename, "rb");
    if (!f)
    {
        return strdup("");
    }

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
    struct config config,
    int argc,
    char **argv
)
{
    open_queue_mutex = SDL_CreateMutex();
    GLB_red.config = config;
    GLB_red.font_ui = font_ui;
    GLB_red.font_mono = font_mono;
    GLB_red.text_engine = text_engine;
    GLB_red.window = window;
    GLB_red.renderer = renderer;
    GLB_red.icons = IMG_LoadTexture(renderer, config.resources.icons);

    SDL_SetWindowHitTest(GLB_red.window, red_hit_test, NULL);

    if (argc >= 2) {
        if (fs_isdir(argv[1])) 
        {
            GLB_red.current_dir = strdup(argv[1]);
            GLB_red.is_tree_view_enabled = true;
            struct fs_entry_list list = fs_listdir(argv[1]);
            GLB_red.file_tree = list;
        }
        else
        {
            for (int i = 1; i < argc; i++)
            {            
                char *file_data = read_file(argv[i]);
                alloc_tab(argv[i], file_data);
                free(file_data);
            }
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
    if (GLB_red.tab_index < 0 || GLB_red.tab_index >= GLB_red.tab_count)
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

bool red_keydown(SDL_Keycode keycode, bool ctrl)
{
    if (keycode == SDLK_G && ctrl)
    {
        GLB_red.line_number[0] = 0;
        GLB_red.line_number_len = 0;
        GLB_red.goto_line = !GLB_red.goto_line;
        return true;
    }
    else if (keycode == SDLK_W && ctrl)
    {
        close_tab(GLB_red.tab_index);
        return true;
    }
    else if (keycode == SDLK_S && ctrl)
    {
        save_tab(GLB_red.tab_index);
        return true;
    }
    return false;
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

            if (red_keydown(keycode, ctrl))
            {
                return;
            }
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

    SDL_FRect icon_src = { 78.0f*icon_codepoint, 0, 78.0f, 76.0f };
    SDL_FRect icon_dest = { button.x+(button.w-20)/2, button.y+(button.h-20)/2, 20.0f, 20.0f };
    SDL_SetTextureColorMod(GLB_red.icons, 0xAA, 0xAA, 0xAA);
    SDL_RenderTexture(GLB_red.renderer, GLB_red.icons, &icon_src, &icon_dest);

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

    float editor_offset = 0.0f;
    float tab_offset = 70.0f;
    if (GLB_red.is_tree_view_enabled)
    {
        editor_offset = tab_offset = 340.0f;
        tab_offset += 20.0f;
    }
    if (!GLB_red.current_dir)
    {
        tab_offset = 20.0f;
    }

    SDL_FRect screen = { 0, 0, (float)window_width, (float)window_height };
    SDL_FRect title_bar = { 0, 0, (float)window_width, 48.0f };
    SDL_FRect editor_view_rect = { editor_offset, 48.0f, (float)window_width-editor_offset, (float)window_height-48.0f };
    SDL_FRect open_button = { tab_offset, 8.0f, 100.0f, title_bar.h-8.0f };
    SDL_FRect sidebar_button = { 0.0f, 0.0f, 48.0f, 48.0f };
    SDL_FRect close_button = { (float)window_width-48.0f, 0, 48.0f, 48.0f };
    SDL_FRect maximize_button = { (float)window_width-48.0f-47.0f, 0, 48.0f, 48.0f };
    SDL_FRect minimize_button = { (float)window_width-48.0f-47.0f-47.0f, 0, 48.0f, 48.0f };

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
    gfx_draw_aligned_text(&gfx, GLB_red.font_ui, open_button, "+", 0.5, 0.5, 0xFFFFFFFF);

    if (GLB_red.current_dir && icon_button_pressed(&gfx, GLB_red.is_tree_view_enabled ? 0x3 : 0x4, sidebar_button))
    {
        GLB_red.is_tree_view_enabled = !GLB_red.is_tree_view_enabled;
    }
    if (icon_button_pressed(&gfx, 0x2, close_button))
    {
        log_info("Closing");
        exit(0);
    }
    if (icon_button_pressed(&gfx, 0x1, maximize_button))
    {
        SDL_MaximizeWindow(GLB_red.window);
    }
    if (icon_button_pressed(&gfx, 0x0, minimize_button))
    {
        SDL_MinimizeWindow(GLB_red.window);
    }

    float x = tab_offset + open_button.w + 10.0f;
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
            gfx_fill_rect(&gfx, tab, GLB_red.config.colorscheme.highlight_primary);
        }
        if (widget_is_clicked(&GLB_red.widget_list, title))
        {
            GLB_red.tab_index = i;
        }

        uint32_t color = i == GLB_red.tab_index ? GLB_red.config.colorscheme.background_secondary : GLB_red.config.colorscheme.background_primary;

        gfx_fill_rect(&gfx, tab, color);
 
        color = GLB_red.config.colorscheme.highlight_primary;

        gfx_draw_rect(&gfx, tab, color);       

        color = i == GLB_red.tab_index ? GLB_red.config.colorscheme.foreground_active : GLB_red.config.colorscheme.foreground_inactive;

        gfx_draw_aligned_text(&gfx, GLB_red.font_ui, tab, title, 0.5, 0.5, color);
        x += tab_width + 10;
    }


    if (GLB_red.is_tree_view_enabled && GLB_red.current_dir)
    {
        SDL_FRect file_tree_rect = { 0, 48.0f, editor_offset, window_height-48.0f };
        widget_list_add(&GLB_red.widget_list, "file_tree", file_tree_rect);

        gfx_draw_rect(&gfx, file_tree_rect, 0x444444FF);
        file_tree_rect.x -= 1;
        gfx_fill_rect(&gfx, file_tree_rect, 0x2B2B2BFF);

        SDL_FRect text_rect = { file_tree_rect.x, file_tree_rect.y, editor_offset, 35 };

        char *dir_trunc = truncate_filename(GLB_red.current_dir);
        widget_list_add(&GLB_red.widget_list, "dir_name", text_rect);
        if (widget_is_clicked(&GLB_red.widget_list, "dir_name"))
        {
            GLB_red.is_root_collapsed = !GLB_red.is_root_collapsed;
        }
        if (widget_is_hovered(&GLB_red.widget_list, "dir_name"))
        {
            gfx_fill_rect(&gfx, text_rect, GLB_red.config.colorscheme.highlight_primary);
        }
        gfx_draw_text(&gfx, GLB_red.font_ui, dir_trunc, (SDL_FPoint){text_rect.x+20, text_rect.y}, GLB_red.config.colorscheme.foreground_inactive);
        text_rect.y += 35;
        if (!GLB_red.is_root_collapsed)
        {
            for (int i = 0; i < GLB_red.file_tree.count; i++)
            {
                if (GLB_red.file_tree.entries[i].is_directory)
                {
                    continue;
                }

                widget_list_add(&GLB_red.widget_list, GLB_red.file_tree.entries[i].path, text_rect);
                if (widget_is_hovered(&GLB_red.widget_list, GLB_red.file_tree.entries[i].path))
                {
                    gfx_fill_rect(&gfx, text_rect, GLB_red.config.colorscheme.selection);
                }
                if (widget_is_clicked(&GLB_red.widget_list, GLB_red.file_tree.entries[i].path))
                {
                    char *file_data = read_file(GLB_red.file_tree.entries[i].path);
                    alloc_tab(GLB_red.file_tree.entries[i].path, file_data);
                    free(file_data);
                    GLB_red.tab_index = GLB_red.tab_count - 1;
                }
                
                char *file_trunc = truncate_filename(GLB_red.file_tree.entries[i].path);
                gfx_draw_text(&gfx, GLB_red.font_ui, file_trunc, (SDL_FPoint){text_rect.x+40, text_rect.y}, GLB_red.config.colorscheme.line_number);
                text_rect.y += 35;
            }
        }
    }

    struct editor_view *editor_view = get_current_editor_view();
    if (editor_view)
    {
        editor_view->dest = editor_view_rect;
        widget_list_add(&GLB_red.widget_list, "editor", editor_view_rect);
        editor_view_draw(editor_view, &gfx);
    }

    gfx_draw_rect(&gfx, screen, GLB_red.config.colorscheme.highlight_primary);

    widget_list_end(&GLB_red.widget_list);
    // widget_list_draw_debug(&GLB_red.widget_list, GLB_red.font_mono, &gfx);
}