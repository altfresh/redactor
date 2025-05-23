#ifndef REDACTOR_ALLOCATOR_HPP
#define REDACTOR_ALLOCATOR_HPP

#include "Defines.hpp"

class allocator
{
    public:
    virtual void *Alloc(usz Size) = 0;
    virtual void Free(void *Ptr) = 0;
};

class malloc_allocator : public allocator
{
    public:
    void *Alloc(usz Size) override;
    void Free(void *Ptr) override;
    static malloc_allocator Instance;
};

#endif

