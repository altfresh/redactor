#ifndef RED_CORE_ARENA_HPP
#define RED_CORE_ARENA_HPP

#include "allocator.hpp"

struct Arena : AllocArena
{
    void *memory;
    size_t size;
    size_t alignment;
    size_t used;

    inline Arena() {};
    static Arena *mk(size_t size, size_t alignment = 16);
    void *alloc(size_t size) override;
    void reset() override;
    void free() override;
};

#endif

