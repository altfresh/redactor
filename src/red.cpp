#include "red.hpp"
#include "SDL3/SDL_dialog.h"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_messagebox.h"
#include "SDL3/SDL_rect.h"
#include <SDL3/SDL_stdinc.h>
#include <stdio.h>
#include <stdint.h>
#include <SDL3/SDL_video.h>
#include "core/allocator.hpp"
#include "core/arena.hpp"
#include "core/types.hpp"
#include "editor_view.hpp"
#include "gfx.hpp"
#include "logging.hpp"
#include "widget.hpp"
#include "config.hpp"
#include "fs.hpp"
#include "resources.hpp"
#include "utils.hpp"

struct tab
{
    Str filename;
    struct editor_view editor_view;
};

struct split_file
{
    Str filename;
};

struct split_files
{
    struct split_file files[64];
    int count;
};

static void split_files_init(struct split_files *split_files);
static void split_files_add(struct split_files *split_files, Str filename);
static void split_files_remove(struct split_files *split_files, Str filename);
static bool split_files_contains(struct split_files *split_files, Str filename);
static void split_files_clear(struct split_files *split_files);

struct red
{
    config_t config;
    TTF_TextEngine *text_engine;
    resources_t resources;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_FPoint scroll;

    char line_number[32];
    int line_number_len;

    bool goto_line;

    struct tab tabs[64];
    int tab_count;
    int tab_index;

    Str current_dir;
    bool is_tree_view_enabled;
    bool is_root_collapsed;
    fs_entry_list_t file_tree;

    struct widget_list widget_list;

    Str collapsed_dirs[64];
    int collapsed_dirs_count;
    
    struct split_files split_files;
};

Str _alloc_str(AllocArena *arena, Str str)
{
    U8 *ptr = (U8*)arena->alloc(str.size);
    memcpy(ptr, str.data, str.size);
    str.data = ptr;
    return str;
}

struct OpenMessageNode
{
    Str filename;
    OpenMessageNode *next;
};

// TODO: Data queue structure.
struct OpenMessageQueue
{
    // TODO: Don't use SDL types? Easy to refactor anyway.
    SDL_Mutex *mutex;
    AllocArena *arena;
    OpenMessageNode *first;
    OpenMessageNode *last;

    static OpenMessageQueue init();
    template <typename T>
    void handle(T &&func)
    {
        SDL_LockMutex(this->mutex);
        OpenMessageNode *node = this->first;
        while (node)
        {
            func(node->filename);
            node = node->next;
        }

        this->first = nullptr;
        this->last = nullptr;
        SDL_UnlockMutex(this->mutex);
    }
    void enqueue(Str filename);
    void free();
};

OpenMessageQueue OpenMessageQueue::init()
{
    OpenMessageQueue queue = {};
    queue.mutex = SDL_CreateMutex();
    queue.arena = Arena::mk(1024 * 1024);
    return queue;
}

void OpenMessageQueue::enqueue(Str filename)
{
    SDL_LockMutex(this->mutex);
    Str str = _alloc_str(this->arena, filename);
    OpenMessageNode *node = this->arena->alloc_type<OpenMessageNode>();
    node->filename = str;
    node->next = this->first;
    if (this->first == nullptr)
    {
        this->last = node;
    }
    this->first = node;
    SDL_UnlockMutex(this->mutex);
}

void OpenMessageQueue::free()
{
    SDL_DestroyMutex(this->mutex);
    this->arena->free();
}

OpenMessageQueue GLB_open_message_queue;

struct red GLB_red;

static SDL_HitTestResult _within_hittable_area(const SDL_Point *area, int width, int height, int border_size)
{
    int dir_x = 0;
    int dir_y = 0;

    if (area->x < border_size)
    {
        dir_x = -1;
    }
    else if (area->x > width - border_size)
    {
        dir_x = 1;
    }

    if (area->y < border_size)
    {
        dir_y = -1;
    }
    else if (area->y > height - border_size)
    {
        dir_y = 1;
    }

    if (dir_x == -1 && dir_y ==  0) return SDL_HITTEST_RESIZE_LEFT;
    if (dir_x ==  1 && dir_y ==  0) return SDL_HITTEST_RESIZE_RIGHT;
    if (dir_x ==  0 && dir_y == -1) return SDL_HITTEST_RESIZE_TOP;
    if (dir_x ==  0 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOM;
    if (dir_x == -1 && dir_y == -1) return SDL_HITTEST_RESIZE_TOPLEFT;
    if (dir_x ==  1 && dir_y == -1) return SDL_HITTEST_RESIZE_TOPRIGHT;
    if (dir_x ==  1 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
    if (dir_x == -1 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOMLEFT;

    return SDL_HITTEST_NORMAL;
}

static SDL_HitTestResult _hit_test(SDL_Window *win, const SDL_Point *area, void *data)
{
    SDL_HitTestResult result = SDL_HITTEST_NORMAL;

    const char *id = widget_list_get_id_hovered_live(&GLB_red.widget_list, {(float)area->x, (float)area->y});
    if (id && strcmp(id, "title_bar") == 0)
    {
        result = SDL_HITTEST_DRAGGABLE;
    }

    int window_width, window_height;    
    SDL_GetWindowSize(win, &window_width, &window_height);

    if (!(SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED))
    {
        SDL_HitTestResult _result = _within_hittable_area(area, window_width, window_height, 10);
        if (_result != SDL_HITTEST_NORMAL)
        {
            result = _result;
        }
    }

    return result;
}

static void _alloc_tab(struct red *red, Str filename, FileData file_data)
{
    if (red->tab_count >= 64)
    {
        log_error("Tab limit reached (64)");
        return;
    }

    for (int i = 0; i < file_data.size-1; i++)
    {
        if (file_data.data[i] == '\0')
        {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Error", "This is a binary file", red->window);
            return;
        }
    }

    // Check if file is already open
    for (int i = 0; i < red->tab_count; i++)
    {
        if (utils_str_compare(red->tabs[i].filename, filename) == 0)
        {
            log_info("File already open: %s", filename);
            red->tab_index = i;
            return;
        }
    }

    char *cstr = utils_str_to_cstr(filename);
    red->tabs[red->tab_count].editor_view = editor_view_init(cstr, red->resources, red->config);
    free(cstr);
    red->tabs[red->tab_count].filename = filename;
    red->tab_count++;
    red->tab_index = red->tab_count - 1;
    log_info("Opened file: %s", filename);
}

static void _close_tab(struct red *red, int index)
{
    if (index < 0 || index >= red->tab_count)
    {
        log_error("Invalid tab index: %d", index);
        return;
    }

    log_info("Closing file: %s", red->tabs[index].filename);
    editor_view_deinit(&red->tabs[index].editor_view);
    utils_str_free_allocated_by_malloc(red->tabs[index].filename);
    memmove(&red->tabs[index], &red->tabs[red->tab_count-1], sizeof(struct tab));
    
    red->tab_count--;
    if (red->tab_index >= red->tab_count)
    {
        red->tab_index = red->tab_count - 1;
    }
}

static void _save_tab(struct red *red, int index)
{
    if (index < 0 || index >= red->tab_count)
    {
        log_error("Invalid tab index for save: %d", index);
        return;
    }

    log_info("Saving file: %s", red->tabs[index].filename);
    FILE *f = utils_open_file(red->tabs[index].filename);
    if (!f)
    {
        log_error("Failed to open file for writing: %s", red->tabs[index].filename);
        return;
    }

    for (int i = 0; i < red->tabs[index].editor_view.editor.buffer.line_count; i++)
    {
        struct buffer_line *line = &red->tabs[index].editor_view.editor.buffer.lines[i];
        fwrite(line->data, 1, line->length, f);
        if (i < red->tabs[index].editor_view.editor.buffer.line_count-1)
        {
            fwrite("\n", 1, 1, f);
        }
    }

    fclose(f);  
}

void red_init(
    SDL_Window *window,
    SDL_Renderer *renderer,
    TTF_TextEngine *text_engine,
    resources_t resources,
    config_t config,
    int argc,
    char **argv
)
{
    struct red *red = &GLB_red;

    log_info("Initializing editor");
    GLB_open_message_queue = OpenMessageQueue::init();
    red->config = config;
    red->resources = resources;
    red->text_engine = text_engine;
    red->window = window;
    red->renderer = renderer;

    split_files_init(&red->split_files);

    SDL_SetWindowHitTest(red->window, _hit_test, NULL);

    if (argc >= 2)
    {
        if (fs_isdir(argv[1])) 
        {
            log_info("Opening directory: %s", argv[1]);
            red->current_dir = utils_cstr_to_str(argv[1]);
            red->is_tree_view_enabled = true;
            red->file_tree = fs_listdir(argv[1]);
        }
        else
        {
            for (int i = 1; i < argc; i++)
            {            
                log_info("Opening file from command line: %s", argv[i]);
                Str str = utils_cstr_to_str(argv[i]);

                FileData file_data = utils_read_file(str);
                if (file_data.is_valid)
                {
                    _alloc_tab(red, str, file_data);
                }
                else
                {
                    log_error("Failed to open file: %s", argv[i]);
                }

                utils_str_free_allocated_by_malloc(str);
            }
        }
    }
    else
    {
        log_info("Starting with scratch buffer");
    }
    
    log_info("Initialization complete");
}

struct tab *_get_current_tab(struct red *red)
{
    if (red->tab_index < 0 || red->tab_index >= red->tab_count)
    {
        return NULL;
    }
    return &red->tabs[red->tab_index];
}

struct editor_view *get_current_editor_view(struct red *red)
{
    struct tab *tab = _get_current_tab(red);
    if (!tab)
    {
        return NULL;
    }
    return &tab->editor_view;
}

static void _add_char(struct red *red, char c)
{
    if (red->goto_line)
    {
        if ((c >= 32 && c < 127) && red->line_number_len < 31)
        {
            red->line_number[red->line_number_len++] = c;
            red->line_number[red->line_number_len] = 0;
        }
        return;
    }
}

bool red_keydown(struct red *red, SDL_Keycode keycode, bool ctrl)
{
    if (keycode == SDLK_G && ctrl)
    {
        red->line_number[0] = 0;
        red->line_number_len = 0;
        red->goto_line = !red->goto_line;
        log_info("Goto line mode %s", red->goto_line ? "enabled" : "disabled");
        return true;
    }
    else if (keycode == SDLK_W && ctrl)
    {
        if (red->split_files.count == 0)
        {
            log_info("Closing current tab");
            _close_tab(red, red->tab_index);
        }
        return true;
    }
    else if (keycode == SDLK_S && ctrl)
    {
        log_info("Saving current tab");
        _save_tab(red, red->tab_index);
        return true;
    }
    return false;
}

void red_event(SDL_Event *event)
{
    struct red *red = &GLB_red;

    switch (event->type)
    {
        case SDL_EVENT_KEY_DOWN:
        {
            SDL_Keycode keycode = event->key.key;
            SDL_Keymod mod = SDL_GetModState();
            bool ctrl = (mod & SDL_KMOD_CTRL);

            if (red_keydown(red, keycode, ctrl))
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
                _add_char(red, text[i]);
            }
            break;
        }
        default:
            break;
    }

    if (widget_list_handle_event(&red->widget_list, event))
    {
        return;
    }

    struct editor_view *editor_view = get_current_editor_view(red);
    if (editor_view)
    {
        if (red->split_files.count > 0)
        {
            for (int i = 0; i < red->split_files.count; i++)
            {
                for (int j = 0; j < red->tab_count; j++)
                {
                    if (utils_str_compare(red->tabs[j].filename, red->split_files.files[i].filename) == 0)
                    {
                        char id[256];
                        snprintf(id, 256, "editor_%s", red->split_files.files[i].filename);
                        red->tabs[j].editor_view.focused = widget_list_get_info(&red->widget_list, id).is_focused;
                        red->tabs[j].editor_view.hovered = widget_list_get_info(&red->widget_list, id).is_hovered;
                    }
                }
            }
        }
        else
        {
            editor_view->focused = widget_list_get_info(&red->widget_list, "editor").is_focused;
            editor_view->hovered = widget_list_get_info(&red->widget_list, "editor").is_hovered;
        }
    }
    
    if (red->split_files.count > 0)
    {
        for (int i = 0; i < red->split_files.count; i++)
        {
            for (int j = 0; j < red->tab_count; j++)
            {
                if (utils_str_compare(red->tabs[j].filename, red->split_files.files[i].filename) == 0)
                {
                    char id[256];
                    snprintf(id, 256, "editor_%s", red->split_files.files[i].filename);
                    if (editor_view_handle_event(&red->tabs[j].editor_view, event))
                    {
                        return;
                    }
                }
            }
        }
    }
    else if (editor_view)
    {
        if (editor_view_handle_event(editor_view, event))
        {
            return;
        }
    }
}

void _utf8_codepoint_to_string(int codepoint, char *dst)
{
    SDL_UCS4ToUTF8(codepoint, dst);
}

static bool _icon_button_pressed(struct red *red, struct gfx_state *gfx, int icon_codepoint, SDL_FRect button)
{
    char icon_buf[5] = { 0 };
    _utf8_codepoint_to_string(icon_codepoint, icon_buf);
    widget_list_add(&red->widget_list, icon_buf, button);
    if (widget_is_hovered(&red->widget_list, icon_buf))
    {
        gfx_fill_rect(gfx, button, 0x444444FF);
    }
    gfx_draw_rect(gfx, button, 0x444444FF);

    SDL_FRect icon_src = { 78.0f*icon_codepoint, 0, 78.0f, 76.0f };
    SDL_FRect icon_dest = { button.x+(button.w-20)/2, button.y+(button.h-20)/2, 20.0f, 20.0f };
    SDL_SetTextureColorMod(red->resources.icons, 0xAA, 0xAA, 0xAA);
    SDL_RenderTexture(red->renderer, red->resources.icons, &icon_src, &icon_dest);

    return widget_is_clicked(&red->widget_list, icon_buf);
}

static void _open_file_dialog_callback(void *userdata, const char * const *filelist, int filter)
{
    for (int i = 0; filelist[i]; i++)
    {
        Str str = utils_cstr_to_str(filelist[i]);
        GLB_open_message_queue.enqueue(str);
        utils_str_free_allocated_by_malloc(str);
    }
}

static void _flush_open_queue(struct red *red)
{
    GLB_open_message_queue.handle([red](Str filename) {
        log_info("Processing queued file: %s", filename.data);
        FileData file_data = utils_read_file(filename);
        _alloc_tab(red, filename, file_data);
        utils_free_file_data(file_data);
    });
}

static void _open_split_tab(struct red *red, Str filename)
{
    log_info("Opening split view for: %s", filename.data);
    split_files_add(&red->split_files, filename);
}

static void _close_split_tab(struct red *red, Str filename)
{
    log_info("Closing split view for: %s", filename.data);
    split_files_remove(&red->split_files, filename);
}

static bool _is_split_tab(struct red *red, Str filename)
{
    return split_files_contains(&red->split_files, filename);
}

static void _draw_titlebar(struct red *red, struct gfx_state *gfx, int window_width, float editor_offset)
{
    if (editor_offset < 48+10)
    {
        editor_offset = 48+10;
    }

    SDL_FRect title_bar = { 0, 0, (float)window_width, 48.0f };
    SDL_FRect open_button = { 20.0f+editor_offset, 8.0f, 100.0f, title_bar.h-8.0f };
    SDL_FRect sidebar_button = { 0.0f, 0.0f, 48.0f, 48.0f };
    SDL_FRect close_button = { (float)window_width-48.0f, 0, 48.0f, 48.0f };
    SDL_FRect maximize_button = { (float)window_width-48.0f-47.0f, 0, 48.0f, 48.0f };
    SDL_FRect minimize_button = { (float)window_width-48.0f-47.0f-47.0f, 0, 48.0f, 48.0f };

    widget_list_add(&red->widget_list, "title_bar", title_bar);
    gfx_draw_rect(gfx, title_bar, 0x444444FF);
    
    gfx_draw_rect(gfx, open_button, 0x444444FF);
    widget_list_add(&red->widget_list, "open_button", open_button);
    if (widget_is_hovered(&red->widget_list, "open_button"))
    {
        gfx_fill_rect(gfx, open_button, 0x444444FF);
    }
    if (widget_is_clicked(&red->widget_list, "open_button"))
    {
        log_info("Opening file dialog");
        SDL_ShowOpenFileDialog(_open_file_dialog_callback, NULL, red->window, NULL, 0, NULL, true);
    }
    gfx_draw_aligned_text(gfx, red->resources.font_ui, open_button, "+", 0.5, 0.5, 0xFFFFFFFF);

    if (red->current_dir && _icon_button_pressed(red, gfx, red->is_tree_view_enabled ? 0x3 : 0x4, sidebar_button))
    {
        log_info("Toggling tree view: %s", red->is_tree_view_enabled ? "disabled" : "enabled");
        red->is_tree_view_enabled = !red->is_tree_view_enabled;
    }
 
    float x = open_button.x + open_button.w + 10.0f;
    float max_x = minimize_button.x;
    SDL_FRect clip_rect = { x, 0, max_x - x, title_bar.h };
    gfx_begin_clipping(gfx, clip_rect);

    float total_width = 0;
    for (int i = 0; i < red->tab_count; i++)
    {
        char title[100];
        snprintf(title, 100, " %s ", utils_truncate_filename(red->tabs[i].filename));
        SDL_FPoint title_size = gfx_measure_text(gfx, red->resources.font_ui, title);
        total_width += title_size.x + 50;
    }

    float max_scroll = total_width - (max_x - x);

    struct widget *title_bar_widget = widget_list_get_widget(&red->widget_list, "title_bar");
    if (title_bar_widget->scroll > max_scroll)
    {
        title_bar_widget->scroll = max_scroll;
    }
    if (title_bar_widget->scroll < 0)
    {
        title_bar_widget->scroll = 0;
    }

    if (max_scroll > 0 && title_bar_widget)
    {
        x -= title_bar_widget->scroll;
    }

    for (int i = 0; i < red->tab_count; i++)
    {
        char title[100];
        snprintf(title, 100, " %s ", utils_truncate_filename(red->tabs[i].filename));

        SDL_FPoint title_size = gfx_measure_text(gfx, red->resources.font_ui, title);
        float tab_width = title_size.x + 40;
        float tab_height = 40;
        float y = 49 - tab_height;
        SDL_FRect tab = { x, y, tab_width, tab_height };

        widget_list_add(&red->widget_list, red->tabs[i].filename, tab);
        if (widget_is_hovered(&red->widget_list, red->tabs[i].filename))
        {
            gfx_fill_rect(gfx, tab, red->config.colorscheme.highlight_primary);
        }
        if (widget_is_clicked(&red->widget_list, red->tabs[i].filename))
        {
            SDL_Keymod mod = SDL_GetModState();
            bool ctrl = (mod & SDL_KMOD_CTRL);
            
            if (ctrl)
            {
                if (_is_split_tab(red, red->tabs[i].filename))
                {
                    _close_split_tab(red, red->tabs[i].filename);
                }
                else
                {
                    _open_split_tab(red, red->tabs[i].filename);
                }
            }
            else
            {
                log_info("Switching to tab: %s", red->tabs[i].filename);
                red->split_files.count = 0;
                red->tab_index = i;
            }
        }

        bool is_selected = red->split_files.count > 0 ? _is_split_tab(red, red->tabs[i].filename) : i == red->tab_index;

        uint32_t color = is_selected ? red->config.colorscheme.background_secondary : red->config.colorscheme.background_primary;
        gfx_fill_rect(gfx, tab, color);
 
        color = red->config.colorscheme.highlight_primary;
        gfx_draw_rect(gfx, tab, color);       

        color = is_selected ? red->config.colorscheme.foreground_active : red->config.colorscheme.foreground_inactive;
        gfx_draw_aligned_text(gfx, red->resources.font_ui, tab, title, 0.5, 0.5, color);

        x += tab_width + 10;
    }
    
    gfx_end_clipping(gfx);

    if (_icon_button_pressed(red, gfx, 0x2, close_button))
    {
        log_info("Closing application");
        exit(0);
    }
    if (_icon_button_pressed(red, gfx, 0x1, maximize_button))
    {
        log_info("Maximizing window");
        SDL_MaximizeWindow(red->window);
    }
    if (_icon_button_pressed(red, gfx, 0x0, minimize_button))
    {
        log_info("Minimizing window");
        SDL_MinimizeWindow(red->window);
    }
}

static void _draw_file_tree_entry(struct red *red, struct gfx_state *gfx, SDL_FRect *text_rect, struct fs_entry *entry, int depth)
{
    char *name = utils_truncate_filename(entry->path);
    SDL_FRect entry_rect = { text_rect->x, text_rect->y, text_rect->w, 35.0f };
    widget_list_add(&red->widget_list, entry->path, entry_rect);
    text_rect->y += entry_rect.h;

    if (widget_is_hovered(&red->widget_list, entry->path))
    {
        gfx_fill_rect(gfx, entry_rect, red->config.colorscheme.selection);
    }

    if (entry->is_directory)
    {
        bool is_collapsed = false;
        for (int i = 0; i < red->collapsed_dirs_count; i++)
        {
            if (strcmp(red->collapsed_dirs[i], entry->path) == 0)
            {
                is_collapsed = true;
                break;
            }
        }

        if (widget_is_clicked(&red->widget_list, entry->path))
        {
            if (is_collapsed)
            {
                log_info("Expanding directory: %s", entry->path);
                for (int i = 0; i < red->collapsed_dirs_count; i++)
                {
                    if (strcmp(red->collapsed_dirs[i], entry->path) == 0)
                    {
                        memmove(&red->collapsed_dirs[i], &red->collapsed_dirs[i+1], 
                            (red->collapsed_dirs_count - i - 1) * sizeof(char*));
                        red->collapsed_dirs_count--;
                        break;
                    }
                }
            }
            else
            {
                log_info("Collapsing directory: %s", entry->path);
                if (red->collapsed_dirs_count < sizeof(red->collapsed_dirs)/sizeof(red->collapsed_dirs[0]))
                {
                    red->collapsed_dirs[red->collapsed_dirs_count++] = utils_copy_string(entry->path);
                }
            }
        }

        gfx_draw_text(gfx, red->resources.font_ui, is_collapsed ? ">" : "V", 
            {entry_rect.x + 20 + depth * 20, entry_rect.y}, 
            red->config.colorscheme.foreground_inactive);
        gfx_draw_text(gfx, red->resources.font_ui, name, 
            {entry_rect.x + 40 + depth * 20, entry_rect.y}, 
            red->config.colorscheme.foreground_inactive);

        if (!is_collapsed)
        {
            // TODO: Don't fetch subdirs every frame
            struct fs_entry_list subdir = fs_listdir(entry->path);
            for (int i = 0; i < subdir.count; i++)
            {
                _draw_file_tree_entry(red, gfx, text_rect, &subdir.entries[i], depth + 1);
            }
            fs_entry_list_free(&subdir);
        }
    }
    else
    {
        if (widget_is_clicked(&red->widget_list, entry->path))
        {
            log_info("Opening file from tree: %s", entry->path);
            Str file_data = utils_read_file(entry->path);
            _alloc_tab(red, entry->path, file_data);
            free(file_data.data);
            red->tab_index = red->tab_count - 1;
        }
        
        gfx_draw_text(gfx, red->resources.font_ui, name, 
            {entry_rect.x + 40 + depth * 20, entry_rect.y}, 
            red->config.colorscheme.line_number);
    }
}

static void _draw_sidebar(struct red *red, struct gfx_state *gfx, float editor_offset, int window_height)
{
    if (!red->is_tree_view_enabled || !red->current_dir)
    {
        return;
    }

    SDL_FRect file_tree_rect = { 0, 48.0f, editor_offset, window_height-48.0f };
    widget_list_add(&red->widget_list, "file_tree", file_tree_rect);
    
    struct widget *file_tree = widget_list_get_widget(&red->widget_list, "file_tree");
    SDL_FRect file_tree_clip_rect = { file_tree_rect.x, file_tree_rect.y, file_tree_rect.w, file_tree_rect.h };
    gfx_begin_clipping(gfx, file_tree_clip_rect);
    float scroll = file_tree->scroll;

    gfx_draw_rect(gfx, file_tree_rect, 0x444444FF);
    file_tree_rect.x -= 1;
    gfx_fill_rect(gfx, file_tree_rect, 0x2B2B2BFF);

    SDL_FRect text_rect = { file_tree_rect.x, file_tree_rect.y, editor_offset, 35 };

    char *dir_trunc = utils_truncate_filename(red->current_dir);
    widget_list_add(&red->widget_list, "dir_name", text_rect);
    if (widget_is_clicked(&red->widget_list, "dir_name"))
    {
        log_info("Toggling root directory collapse");
        red->is_root_collapsed = !red->is_root_collapsed;
    }
    if (widget_is_hovered(&red->widget_list, "dir_name"))
    {
        gfx_fill_rect(gfx, text_rect, red->config.colorscheme.highlight_primary);
    }

    text_rect.y -= scroll;
    gfx_draw_text(gfx, red->resources.font_ui, dir_trunc, {text_rect.x+20, text_rect.y}, red->config.colorscheme.foreground_inactive);
    text_rect.y += 35;

    if (!red->is_root_collapsed)
    {
        for (int i = 0; i < red->file_tree.count; i++)  
        {
            _draw_file_tree_entry(red, gfx, &text_rect, &red->file_tree.entries[i], 0);
        }
    }

    gfx_end_clipping(gfx);
}

static void _draw_editor_view(struct red *red, struct gfx_state *gfx, float editor_offset, int window_width, int window_height)
{
    SDL_FRect editor_view_rect = { editor_offset, 48.0f, (float)window_width-editor_offset, (float)window_height-48.0f };
    struct editor_view *editor_view = get_current_editor_view(red);
    if (editor_view)
    {
        if (red->split_files.count > 0)
        {
            // Calculate width for each view
            float view_width = editor_view_rect.w / (red->split_files.count);

            // Draw split views
            float x = editor_view_rect.x;
            for (int i = 0; i < red->split_files.count; i++)
            {
                // Find the tab for this split file
                for (int j = 0; j < red->tab_count; j++)
                {
                    if (strcmp(red->tabs[j].filename, red->split_files.files[i].filename) == 0)
                    {
                        SDL_FRect split_view = { x, editor_view_rect.y, view_width, editor_view_rect.h };
                        red->tabs[j].editor_view.dest = split_view;
                        char id[256];
                        snprintf(id, 256, "editor_%s", red->split_files.files[i].filename);
                        widget_list_add(&red->widget_list, id, split_view);
                        editor_view_draw(&red->tabs[j].editor_view, gfx);
                        x += view_width;
                        break;
                    }
                }
            }
        }
        else
        {
            editor_view->dest = editor_view_rect;
            widget_list_add(&red->widget_list, "editor", editor_view_rect);
            editor_view_draw(editor_view, gfx);
        }
    }
}

void red_draw()
{
    struct red *red = &GLB_red;

    _flush_open_queue(red);

    struct gfx_state gfx = gfx_start(red->window, red->renderer, red->text_engine);
    widget_list_begin(&red->widget_list);
    
    int window_width, window_height;
    SDL_GetWindowSize(red->window, &window_width, &window_height);

    float editor_offset = 0.0f;
    if (red->is_tree_view_enabled)
    {
        editor_offset = 340.0f;
    }

    SDL_FRect screen = { 0, 0, (float)window_width, (float)window_height };
    gfx_fill_rect(&gfx, screen, 0x333333FF);

    _draw_sidebar(red, &gfx, editor_offset, window_height);
    _draw_titlebar(red, &gfx, window_width, editor_offset);
    _draw_editor_view(red, &gfx, editor_offset, window_width, window_height);

    gfx_draw_rect(&gfx, screen, red->config.colorscheme.highlight_primary);

    widget_list_end(&red->widget_list);
}

void red_destroy()
{
    struct red *red = &GLB_red;
    log_info("Shutting down editor");
    SDL_DestroyRenderer(red->renderer);
    resources_destroy(&red->resources);
    for (int i = 0; i < red->tab_count; i++)
    {
        log_info("Cleaning up tab: %s", red->tabs[i].filename);
        free(red->tabs[i].filename);
        editor_view_deinit(&red->tabs[i].editor_view);
    }
    split_files_clear(&red->split_files);
    log_info("Shutdown complete");
}

static void split_files_init(struct split_files *split_files)
{
    split_files->count = 0;
}

static void split_files_add(struct split_files *split_files, Str filename)
{
    if (split_files->count >= 64)
    {
        return;
    }

    for (int i = 0; i < split_files->count; i++)
    {
        if (utils_str_compare(split_files->files[i].filename, filename) == 0)
        {
            return;
        }
    }

    split_files->files[split_files->count].filename = utils_copy_string(filename);
    split_files->count++;
}

static void split_files_remove(struct split_files *split_files, Str filename)
{
    for (int i = 0; i < split_files->count; i++)
    {
        if (utils_str_compare(split_files->files[i].filename, filename) == 0)
        {
            utils_str_free_allocated_by_malloc(split_files->files[i].filename);
            memmove(&split_files->files[i], &split_files->files[i+1], 
                (split_files->count - i - 1) * sizeof(struct split_file));
            split_files->count--;
            break;
        }
    }
}

static bool split_files_contains(struct split_files *split_files, Str filename)
{
    for (int i = 0; i < split_files->count; i++)
    {
        if (utils_str_compare(split_files->files[i].filename, filename) == 0)
        {
            return true;
        }
    }
    return false;
}

static void split_files_clear(struct split_files *split_files)
{
    for (int i = 0; i < split_files->count; i++)
    {
        utils_str_free_allocated_by_malloc(split_files->files[i].filename);
    }
    split_files->count = 0;
}

