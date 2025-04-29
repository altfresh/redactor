#ifndef RED_EDITOR_H
#define RED_EDITOR_H

#include "buffer.hpp"

#define EDITOR_STATE_COUNT 128

enum editor_command_type {
    EDITOR_COMMAND_NONE,
    EDITOR_COMMAND_INSERT,
    EDITOR_COMMAND_DELETE,
    EDITOR_COMMAND_UNDO,
    EDITOR_COMMAND_PRESS,
    EDITOR_COMMAND_HOVER,
    EDITOR_COMMAND_RELEASE,
    EDITOR_COMMAND_GOTO,
    EDITOR_COMMAND_MOVE_BY,
    EDITOR_COMMAND_SHIFT_DOWN,
    EDITOR_COMMAND_SHIFT_UP,
    EDITOR_COMMAND_CTRL_DOWN,
    EDITOR_COMMAND_CTRL_UP,
    EDITOR_COMMAND_SELECT_ALL,
};

struct editor_command {
    enum editor_command_type type;
    int p1, p2;
    const char *text;
};

struct editor_state {
    bool is_insert;
    char *text;
    char *removed_text;
    
    struct buffer_range range;
    struct buffer_range inserted_range;
};

struct editor
{
    bool cursor_down;
    bool shift_down;
    bool ctrl_down;

    struct editor_state states[EDITOR_STATE_COUNT];
    int state_index;
    int state_count;

    struct buffer buffer;
    struct buffer_range range;
};

struct editor editor_init(const char *source);
void editor_deinit(struct editor *editor);
char *editor_copy(struct editor *editor);
void editor_do_command(struct editor *editor, struct editor_command command);

#endif

