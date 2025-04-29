#ifndef RED_CORE_ARENA_HPP
#define RED_CORE_ARENA_HPP

#include "allocator.hpp"

struct Arena : AllocArena
{
    void *memory;
    size_t size;
    size_t alignment;
    size_t used;

    static Arena from_generic(AllocGeneric *allocator, size_t size, size_t alignment);
    void *alloc(size_t size) override;
    void reset() override;
};

#endif

