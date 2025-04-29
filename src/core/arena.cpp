#include "arena.hpp"

Arena Arena::from_generic(AllocGeneric *allocator, size_t size, size_t alignment)
{
    Arena arena = {};
    arena.memory = allocator->alloc(size);
    arena.size = size;
    arena.alignment = alignment;
    arena.used = 0;
    return arena;
}

void *Arena::alloc(size_t size)
{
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
