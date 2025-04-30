#ifndef RED_FOCUS_SYS_HPP
#define RED_FOCUS_SYS_HPP

#include "core/allocator.hpp"
#include "core/types.hpp"

struct FocusRegion
{
    Str name;
    Rect rect;

    bool is_hovered;

    FocusRegion *parent;
    FocusRegion *first_child;
    FocusRegion *last_child;
    FocusRegion *next;
};

struct FocusAction
{
    bool is_mouse_moved;
    Point2D location;
};

struct FocusSys
{
    AllocGeneric *allocator;
    AllocArena *region_arena;
    AllocArena *event_arena;
    AllocArena *string_arena;
    FocusRegion *root;
    FocusRegion *current;

    FocusSys init(AllocGeneric *allocator);

    void begin();
    void begin_region(Rect rect, Str name);
    void end_region();
    void end();

    void handle_action(FocusAction action);
};

#endif // RED_FOCUS_SYS_HPP
