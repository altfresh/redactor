#include "focus_sys.hpp"
#include "core/arena.hpp"
#include <cassert>

void _do_node_append(FocusRegion *parent, FocusRegion *child)
{
    child->parent = parent;
    child->next = NULL;

    if (parent->first_child == NULL)
    {
        parent->first_child = child;
        parent->last_child = child;
    }
    else
    {
        parent->last_child->next = child;
        parent->last_child = child;
    }
}

void _do_node_update_recursive(FocusRegion *region, FocusAction action)
{
    if (SDL_PointInRect(&action.location, &region->rect))
    {
        region->is_hovered = true;
    }
}

FocusSys FocusSys::init(AllocGeneric *allocator)
{
    FocusSys focus_sys = {};
    // TODO: Maybe make this dynamic
    focus_sys.region_arena = Arena::mk(1024 * 1024);
    focus_sys.event_arena = Arena::mk(1024 * 1024);
    focus_sys.string_arena = Arena::mk(1024 * 1024);

    return focus_sys;
}

void FocusSys::begin()
{
    this->region_arena->reset();
    this->event_arena->reset();
    this->string_arena->reset();
    this->root = this->region_arena->alloc_type<FocusRegion>();
    this->current = this->root;
}

void FocusSys::begin_region(Rect rect, Str name)
{
    FocusRegion *region = this->region_arena->alloc_type<FocusRegion>();
    region->rect = rect;
    region->name = name;
    _do_node_append(this->current, region);
    this->current = region;
}

void FocusSys::end_region()
{
    if (this->current->parent == NULL)
    {
        assert(false && "Improperly closed nodes (no parent)");
    }
    this->current = this->current->parent;
}

void FocusSys::end()
{
    if (this->current != this->root)
    {
        assert(false && "Improperly closed nodes (not root)");
    }
    this->current = NULL;
}

void FocusSys::handle_action(FocusAction action)
{
}
