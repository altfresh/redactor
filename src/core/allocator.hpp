#ifndef RED_CORE_ALLOCATOR_H
#define RED_CORE_ALLOCATOR_H

#include <stddef.h>

struct AllocGeneric
{
    virtual void *alloc(size_t size) = 0;
};

struct AllocGeneralPurpose : AllocGeneric
{
    virtual void *realloc(void *ptr, size_t size) = 0;
    virtual void free(void *ptr) = 0;
};

struct AllocArena : AllocGeneric
{
    virtual void reset() = 0;
};

struct Malloc : AllocGeneralPurpose
{
    Malloc();
    void *alloc(size_t size) override;
    void *realloc(void *ptr, size_t size) override;
    void free(void *ptr) override;
};

#endif

