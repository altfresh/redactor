#include "editor_view.h"
#include "ui/text_editor.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

struct editor_view editor_view_init(const char *initial_text, TTF_Font *font, struct config config)
{
    struct editor_view view = { 0 };
    view.scroll = (SDL_FPoint){0, 0};
    view.show_lines = true;
    view.editor = editor_init(initial_text);
    view.font = font;
    view.config = config;
    return view;
}

struct text_editor_ui_data editor_view_get_ui_data(struct editor_view *view, struct gfx_state *gfx) {
    return (struct text_editor_ui_data){
        .dest = view->dest,
        .buffer = &view->editor.buffer,
        .line_height = 35,
        .scroll = view->scroll,
        .range = view->editor.range,
        .font = view->font,
        .show_lines = view->show_lines,
        .gfx = gfx,
        .colorscheme = {
            .background = view->config.colorscheme.background_secondary,
            .text = view->config.colorscheme.foreground_active,
            .line_numbers = view->config.colorscheme.line_number,
            .cursor = view->focused ? view->config.colorscheme.cursor_focused : view->config.colorscheme.cursor_unfocused,
            .border = view->config.colorscheme.highlight_secondary,
            .selection = view->config.colorscheme.selection,
            .tint = view->config.colorscheme.tint_secondary,
        }
    };
}

void update_scroll(struct editor_view *view) {
    struct text_editor_ui_data data = editor_view_get_ui_data(view, NULL);
    text_editor_ui_adjust_scroll(&data, (struct scroll_underscan){100, 100}, &view->scroll);
}

void editor_view_keydown(struct editor_view *view, SDL_Keycode keycode, bool ctrl) {
    if (keycode == SDLK_L && ctrl) {
        view->show_lines = !view->show_lines;
    }

    if (keycode == SDLK_BACKSPACE) {
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_DELETE
        });
        update_scroll(view);
    }
    else if (keycode == SDLK_RETURN) {
        char s[2] = { '\n', 0 };
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_INSERT,
            .p1 = 0,
            .p2 = 0,
            .text = s,
        });
        update_scroll(view);
    }
    else if (keycode == SDLK_TAB) {
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_INSERT,
            .p1 = 0,
            .p2 = 0,
            .text = "\t",
        });
        update_scroll(view);
    }
    else if (keycode == SDLK_UP) {
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_MOVE_BY,
            .p1 = -1,
            .p2 = 0,
        });
        update_scroll(view);
    }
    else if (keycode == SDLK_DOWN) {
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_MOVE_BY,
            .p1 = 1,
            .p2 = 0,
        });
        update_scroll(view);
    }
    else if (keycode == SDLK_LEFT) {
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_MOVE_BY,
            .p1 = 0,
            .p2 = -1,
        });
        update_scroll(view);
    }
    else if (keycode == SDLK_RIGHT) {
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_MOVE_BY,
            .p1 = 0,
            .p2 = 1,
        });
        update_scroll(view);
    }
    else if (keycode == SDLK_LSHIFT || keycode == SDLK_RSHIFT) {
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_SHIFT_DOWN,
        });
    }
    else if (keycode == SDLK_LCTRL || keycode == SDLK_RCTRL) {
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_CTRL_DOWN,
        });
    }
    else if (keycode == SDLK_V && ctrl) {
        char *clipboard = SDL_GetClipboardText();
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_INSERT,
            .text = clipboard,
        });
        SDL_free(clipboard);
        update_scroll(view);
    }
    else if (keycode == SDLK_C && ctrl) {
        char *clipboard = editor_copy(&view->editor);
        SDL_SetClipboardText(clipboard);
        SDL_free(clipboard);
    }
    else if (keycode == SDLK_Z && ctrl) {
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_UNDO,
        });
        update_scroll(view);
    }
    else if (keycode == SDLK_X && ctrl) {
        char *clipboard = editor_copy(&view->editor);
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_DELETE,
        });
        SDL_SetClipboardText(clipboard);
        SDL_free(clipboard);
        update_scroll(view);
    }
    else if (keycode == SDLK_A && ctrl) {
        editor_do_command(&view->editor, (struct editor_command){
            .type = EDITOR_COMMAND_SELECT_ALL,
        });
    }
}

void editor_view_keyup(struct editor_view *view, SDL_Keycode keycode) {
    if (keycode == SDLK_LSHIFT || keycode == SDLK_RSHIFT) {
        editor_do_command(&view->editor, (struct editor_command){.type = EDITOR_COMMAND_SHIFT_UP});
    }
    if (keycode == SDLK_LCTRL || keycode == SDLK_RCTRL) {
        editor_do_command(&view->editor, (struct editor_command){.type = EDITOR_COMMAND_CTRL_UP});
    }
}

bool editor_view_handle_event(struct editor_view *view, SDL_Event *event) {
    if (!view->focused && !(event->type == SDL_EVENT_MOUSE_WHEEL && view->hovered)) {
        return false;
    }

    switch (event->type) {
        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            if (event->button.button == SDL_BUTTON_LEFT) {
                struct text_editor_ui_data data = editor_view_get_ui_data(view, NULL);
                struct buffer_marker marker = text_editor_ui_map_point(&data, (SDL_FPoint){event->button.x, event->button.y});

                editor_do_command(&view->editor, (struct editor_command){
                    .type = EDITOR_COMMAND_PRESS,
                    .p1 = marker.line,
                    .p2 = marker.column,
                });
            }
            return true;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            if (event->button.button == SDL_BUTTON_LEFT) {
                editor_do_command(&view->editor, (struct editor_command){
                    .type = EDITOR_COMMAND_RELEASE,
                });
            }
            return true;
        }
        case SDL_EVENT_MOUSE_MOTION: {
            struct text_editor_ui_data data = editor_view_get_ui_data(view, NULL);
            struct buffer_marker marker = text_editor_ui_map_point(&data, (SDL_FPoint){event->motion.x, event->motion.y});

            editor_do_command(&view->editor, (struct editor_command){
                .type = EDITOR_COMMAND_HOVER,
                .p1 = marker.line,
                .p2 = marker.column,
            });
            return true;
        }
        case SDL_EVENT_MOUSE_WHEEL: {
            if (view->hovered) {
                struct text_editor_ui_data data = editor_view_get_ui_data(view, NULL);
                text_editor_set_scroll(&data, (SDL_FPoint){0, view->scroll.y - event->wheel.y*50});
                view->scroll = data.scroll;
            }
            return true;
        }
        case SDL_EVENT_KEY_DOWN: {
            SDL_Keycode keycode = event->key.key;
            SDL_Keymod mod = SDL_GetModState();
            bool ctrl = (mod & SDL_KMOD_CTRL);
            editor_view_keydown(view, keycode, ctrl);
            return true;
        }
        case SDL_EVENT_KEY_UP: {
            editor_view_keyup(view, event->key.key);
            return true;
        }
        case SDL_EVENT_TEXT_INPUT: {
            const char* text = event->text.text;
            editor_do_command(&view->editor, (struct editor_command){
                .type = EDITOR_COMMAND_INSERT,
                .text = (char*)text,
            });
            update_scroll(view);
            return true;
        }
        default:
            break;
    }

    return false;
}

void editor_view_draw(struct editor_view *view, struct gfx_state *gfx)
{
    gfx_fill_rect(gfx, view->dest, view->config.colorscheme.background_secondary);
    struct text_editor_ui_data data = editor_view_get_ui_data(view, gfx);
    text_editor_ui_draw(&data);
}

void editor_view_deinit(struct editor_view *view)
{
    editor_deinit(&view->editor);
}
