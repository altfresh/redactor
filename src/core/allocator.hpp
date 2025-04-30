#ifndef RED_CORE_ALLOCATOR_H
#define RED_CORE_ALLOCATOR_H

#include <stddef.h>
#include <string.h>
struct AllocGeneric
{
    virtual void *alloc(size_t size) = 0;
    void *alloc_zero(size_t size)
    {
        void *ptr = alloc(size);
        if (ptr)
        {
            memset(ptr, 0, size);
        }
        return ptr;
    }
    template <typename T>
    T *alloc_type()
    {
        return (T *)alloc_zero(sizeof(T));
    }
};

struct AllocGeneralPurpose : AllocGeneric
{
    virtual void *realloc(void *ptr, size_t size) = 0;
    virtual void free(void *ptr) = 0;
};

struct AllocArena : AllocGeneric
{
    virtual void reset() = 0;
    virtual void free() = 0;
};

struct Malloc : AllocGeneralPurpose
{
    static Malloc instance;
    void *alloc(size_t size) override;
    void *realloc(void *ptr, size_t size) override;
    void free(void *ptr) override;
};

#endif

