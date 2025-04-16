#include "editor.h"
#include <ctype.h>
#include <string.h>

bool _is_cursor_locked(struct editor *editor)
{
    return editor->cursor_down || editor->shift_down;
}

struct editor editor_init(const char *source)
{
    struct editor editor = {0};
    editor.buffer = buffer_init();
    buffer_insert(&editor.buffer, editor.range.from, source);
    return editor;
}

void editor_deinit(struct editor *editor)
{
    buffer_deinit(&editor->buffer);
}

void _buffer_goto(struct editor *editor, int line, int column)
{
    if (_is_cursor_locked(editor))
    {
        editor->range.to = (struct buffer_marker){
            .line = line,
            .column = column,
        };
        editor->range.to = buffer_sanitize_marker(&editor->buffer, editor->range.to);
        return;
    }
    
    struct buffer_marker marker = {0};
    marker.line = line;
    marker.column = column;
    marker = buffer_sanitize_marker(&editor->buffer, marker);
    editor->range = buffer_range_from_marker(&editor->buffer, marker);
}

struct buffer_marker _find_word_boundary(struct editor *editor, struct buffer_marker marker, int delta)
{
    struct buffer_marker boundary = marker;
    boundary.column += delta;

    int c;
    while (c = buffer_get_char(&editor->buffer, boundary), isspace(c) && c != '\0')
    {
        boundary.column += delta;
    }

    bool found_word = false;
    while (c = buffer_get_char(&editor->buffer, boundary), !isspace(c) && c != '\0')
    {
        boundary.column += delta;
        found_word = true;
    }

    if (delta < 0 && found_word) 
    {
        boundary.column += 1;
    }

    boundary = buffer_sanitize_marker(&editor->buffer, boundary);
    return boundary;
}

void _buffer_move_by(struct editor *editor, int line, int column)
{
    if (editor->ctrl_down && line == 0 && column != 0)
    {
        editor->range.to = _find_word_boundary(editor, editor->range.to, column > 0 ? 1 : -1);
    }
    else
    {
        editor->range.to = buffer_move_marker(&editor->buffer, editor->range.to, column, line);
    }
    _buffer_goto(editor, editor->range.to.line, editor->range.to.column);
}

char *editor_copy(struct editor *editor)
{
    return buffer_get_range(&editor->buffer, editor->range);
}

void editor_push_state(struct editor *editor, bool is_insert, char *text)
{
    struct smart_buffer_info smart_buffer_info = {0};
    smart_buffer_info.tab_size = 4;

    editor->states[editor->state_index] = (struct editor_state){
        .range = editor->range,
        .removed_text = buffer_get_range(&editor->buffer, editor->range),
        .is_insert = is_insert,
        .text = text,
    };

    if (is_insert)
    {
        struct buffer_marker from = buffer_normalize_range(editor->range).from;
        editor->range = buffer_smart_insert(&editor->buffer, &smart_buffer_info, editor->range, text);
        editor->states[editor->state_index].inserted_range = (struct buffer_range){
            .from = from,
            .to = editor->range.to,
        };
    }
    else
    {
        editor->range = buffer_smart_remove(&editor->buffer, &smart_buffer_info, editor->range);
    }

    editor->state_count += 1;
    if (editor->state_count > EDITOR_STATE_COUNT)
    {
        editor->state_count = EDITOR_STATE_COUNT;
    }
    editor->state_index += 1;
    editor->state_index %= EDITOR_STATE_COUNT;
}

void editor_pop_state(struct editor *editor)
{
    if (editor->state_count == 0)
    {
        return;
    }

    editor->state_index -= 1;
    if (editor->state_index < 0)
    {
        editor->state_index = EDITOR_STATE_COUNT - 1;
    }
    editor->state_count -= 1;

    struct editor_state state = editor->states[editor->state_index];
    
    if (state.is_insert)
    {
        struct buffer_marker marker = buffer_remove(&editor->buffer, state.inserted_range);
        buffer_insert(&editor->buffer, marker, state.removed_text);
    }
    else
    {
        buffer_insert(&editor->buffer, state.range.to, state.text);
    }

    editor->range = state.range;
}

char *_copy_under_cursor(struct editor *editor)
{
    struct buffer_range range = editor->range;

    if (buffer_range_empty(range))
    {
        range.from = buffer_move_marker(&editor->buffer, range.from, -1, 0);
    }

    return buffer_get_range(&editor->buffer, range);
}

char *_copy_string(char *str)
{
    char *copy = malloc(strlen(str) + 1);
    strcpy(copy, str);
    return copy;
}

void editor_do_command(struct editor *editor, struct editor_command command)
{
    switch (command.type)
    {
        case EDITOR_COMMAND_NONE:
            break;
        case EDITOR_COMMAND_INSERT:
            editor_push_state(editor, true, _copy_string(command.text));
            break;
        case EDITOR_COMMAND_DELETE:
            editor_push_state(editor, false, _copy_under_cursor(editor));
            break;
        case EDITOR_COMMAND_PRESS:
            _buffer_goto(editor, command.p1, command.p2);
            editor->cursor_down = true;
            break;
        case EDITOR_COMMAND_HOVER:
            if (editor->cursor_down)
            {
                _buffer_goto(editor, command.p1, command.p2);
            }
            break;
        case EDITOR_COMMAND_RELEASE:
            editor->cursor_down = false;
            break;
        case EDITOR_COMMAND_GOTO:
            _buffer_goto(editor, command.p1, command.p2);
            break;
        case EDITOR_COMMAND_MOVE_BY:
            _buffer_move_by(editor, command.p1, command.p2);
            break;
        case EDITOR_COMMAND_SHIFT_DOWN:
            editor->shift_down = true;
            break;
        case EDITOR_COMMAND_SHIFT_UP:
            editor->shift_down = false;
            break;
        case EDITOR_COMMAND_CTRL_DOWN:
            editor->ctrl_down = true;
            break;
        case EDITOR_COMMAND_CTRL_UP:
            editor->ctrl_down = false;
            break;
        case EDITOR_COMMAND_UNDO:
            editor_pop_state(editor);
            break;
        case EDITOR_COMMAND_SELECT_ALL:
            editor->range = buffer_range_from_marker(&editor->buffer, (struct buffer_marker){0, 0});
            editor->range.to = (struct buffer_marker){
                .line = (int)editor->buffer.line_count - 1,
                .column = (int)editor->buffer.lines[editor->buffer.line_count - 1].length,
            };
            break;
    }
}