#include "arena.hpp"
#include "types.hpp"
#include <stdio.h>

Arena *Arena::mk(size_t size, size_t alignment)
{
    Arena *arena = placement_new<Arena>(malloc(sizeof(Arena)+size));
    arena->memory = (char *)arena + sizeof(Arena);
    arena->size = size;
    arena->alignment = alignment;
    arena->used = 0;
    return arena;
}

void *Arena::alloc(size_t size)
{
    size = align_up(size, this->alignment);

    if (this->used + size > this->size)
    {
        return NULL;
    }

    void *ptr = (char *)this->memory + this->used;
    this->used += size;
    return ptr;
}

void Arena::reset()
{
    this->used = 0;
}

void Arena::free()
{
    ::free(this);
}
