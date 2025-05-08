#include "editor_view.hpp"
#include "ui/text_editor.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

struct editor_view editor_view_init(const char *initial_text, resources_t resources, config_t config)
{
    struct editor_view view = {};
    view.scroll = SDL_FPoint{0, 0};
    view.show_lines = true;
    view.editor = editor_init(initial_text);
    view.resources = resources;
    view.config = config;
    return view;
}

text_editor_ui_data_t editor_view_get_ui_data(struct editor_view *view, graphics_builder *GraphicsBuilder) {
    text_editor_ui_data_t data = {};
    data.dest = view->dest;
    data.buffer = &view->editor.buffer;
    data.line_height = 35;
    data.scroll = view->scroll;
    data.range = view->editor.range;
    data.font = view->resources.font_mono;
    data.font_big = view->resources.font_mono_big;
    data.show_lines = view->show_lines;
    data.gfx = GraphicsBuilder;
    data.colorscheme = view->config.colorscheme;
    return data;
}

void update_scroll(struct editor_view *view) {
    // text_editor_ui_data_t data = editor_view_get_ui_data(view, NULL);
    // text_editor_ui_adjust_scroll(&data, (scroll_underscan_t){100, 100}, &view->scroll);
}

void editor_view_keydown(struct editor_view *view, SDL_Keycode keycode, bool ctrl) {
    if (keycode == SDLK_L && ctrl) {
        view->show_lines = !view->show_lines;
    }

    if (keycode == SDLK_BACKSPACE) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_DELETE;

        editor_do_command(&view->editor, command);
        update_scroll(view);
    }
    else if (keycode == SDLK_RETURN) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_INSERT;
        command.p1 = 0;
        command.p2 = 0;
        command.text = "\n";

        editor_do_command(&view->editor, command);
        update_scroll(view);
    }
    else if (keycode == SDLK_TAB) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_INSERT;
        command.p1 = 0;
        command.p2 = 0;
        command.text = "\t";

        editor_do_command(&view->editor, command);
        update_scroll(view);
    }
    else if (keycode == SDLK_UP) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_MOVE_BY;
        command.p1 = -1;
        command.p2 = 0;

        editor_do_command(&view->editor, command);
        update_scroll(view);
    }
    else if (keycode == SDLK_DOWN) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_MOVE_BY;
        command.p1 = 1;
        command.p2 = 0;

        editor_do_command(&view->editor, command);
        update_scroll(view);
    }
    else if (keycode == SDLK_LEFT) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_MOVE_BY;
        command.p1 = 0;
        command.p2 = -1;

        editor_do_command(&view->editor, command);
        update_scroll(view);
    }
    else if (keycode == SDLK_RIGHT) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_MOVE_BY;
        command.p1 = 0;
        command.p2 = 1;

        editor_do_command(&view->editor, command);
        update_scroll(view);
    }
    else if (keycode == SDLK_LSHIFT || keycode == SDLK_RSHIFT) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_SHIFT_DOWN;

        editor_do_command(&view->editor, command);
    }
    else if (keycode == SDLK_LCTRL || keycode == SDLK_RCTRL) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_CTRL_DOWN;

        editor_do_command(&view->editor, command);
    }
    else if (keycode == SDLK_V && ctrl) {
        char *clipboard = SDL_GetClipboardText();
        editor_command command = { };
        command.type = EDITOR_COMMAND_INSERT;
        command.text = clipboard;

        editor_do_command(&view->editor, command);
        SDL_free(clipboard);
        update_scroll(view);
    }
    else if (keycode == SDLK_C && ctrl) {
        char *clipboard = editor_copy(&view->editor);
        SDL_SetClipboardText(clipboard);
        SDL_free(clipboard);
    }
    else if (keycode == SDLK_Z && ctrl) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_UNDO;

        editor_do_command(&view->editor, command);
        update_scroll(view);
    }
    else if (keycode == SDLK_X && ctrl) {
        char *clipboard = editor_copy(&view->editor);
        editor_command command = { };
        command.type = EDITOR_COMMAND_DELETE;

        editor_do_command(&view->editor, command);
        SDL_SetClipboardText(clipboard);
        SDL_free(clipboard);
        update_scroll(view);
    }
    else if (keycode == SDLK_A && ctrl) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_SELECT_ALL;

        editor_do_command(&view->editor, command);
    }
}

void editor_view_keyup(struct editor_view *view, SDL_Keycode keycode) {
    if (keycode == SDLK_LSHIFT || keycode == SDLK_RSHIFT) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_SHIFT_UP;

        editor_do_command(&view->editor, command);
    }
    if (keycode == SDLK_LCTRL || keycode == SDLK_RCTRL) {
        editor_command command = { };
        command.type = EDITOR_COMMAND_CTRL_UP;

        editor_do_command(&view->editor, command);
    }
}

bool editor_view_handle_event(struct editor_view *view, SDL_Event *event) {
    if (!view->focused && !(event->type == SDL_EVENT_MOUSE_WHEEL && view->hovered)) {
        return false;
    }

    switch (event->type) {
        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            if (event->button.button == SDL_BUTTON_LEFT) {
                text_editor_ui_data_t data = editor_view_get_ui_data(view, NULL);
                text_layout_data_t layout = text_layout_data_generate(data);
                struct buffer_marker marker = text_layout_map_point(layout, {event->button.x, event->button.y});
                text_layout_data_free(&layout);

                editor_command command = { };
                command.type = EDITOR_COMMAND_PRESS;
                command.p1 = marker.line;
                command.p2 = marker.column;

                editor_do_command(&view->editor, command);
            }
            return true;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            if (event->button.button == SDL_BUTTON_LEFT) {
                editor_command command = { };
                command.type = EDITOR_COMMAND_RELEASE;

                editor_do_command(&view->editor, command);
            }
            return true;
        }
        case SDL_EVENT_MOUSE_MOTION: {
            text_editor_ui_data_t data = editor_view_get_ui_data(view, NULL);
            text_layout_data_t layout = text_layout_data_generate(data);
            struct buffer_marker marker = text_layout_map_point(layout, {event->motion.x, event->motion.y});
            text_layout_data_free(&layout);

            editor_command command = { };
            command.type = EDITOR_COMMAND_HOVER;
            command.p1 = marker.line;
            command.p2 = marker.column;

            editor_do_command(&view->editor, command);
            return true;
        }
        case SDL_EVENT_MOUSE_WHEEL: {
            if (view->hovered) {
                text_editor_ui_data_t data = editor_view_get_ui_data(view, NULL);
                text_layout_data_t layout = text_layout_data_generate(data);
                text_layout_set_scroll(&layout, {0, view->scroll.y - event->wheel.y*50});
                text_layout_data_free(&layout);
                view->scroll = layout.data.scroll;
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
            editor_command command = { };
            command.type = EDITOR_COMMAND_INSERT;
            command.text = (char*)text;

            editor_do_command(&view->editor, command);
            update_scroll(view);
            return true;
        }
        default:
            break;
    }

    return false;
}

void editor_view_draw(struct editor_view *view, graphics_builder *GraphicsBuilder)
{
    GraphicsBuilder->AddRect(view->config.colorscheme.background_secondary, view->dest);
    text_editor_ui_data_t data = editor_view_get_ui_data(view, GraphicsBuilder);
    text_layout_data_t layout = text_layout_data_generate(data);
    text_layout_data_draw(layout, GraphicsBuilder, &view->editor.buffer);
    text_layout_data_free(&layout);
}

void editor_view_deinit(struct editor_view *view)
{
    editor_deinit(&view->editor);
}
