#ifndef REDACTOR_ALLOCATOR_HPP
#define REDACTOR_ALLOCATOR_HPP

#include "Defines.hpp"

class AllocGeneric
{
    public:
    virtual void *Alloc(UZ Size) = 0;
    virtual void Free(void *Ptr) = 0;
};

class AllocMalloc : public AllocGeneric
{
    public:
    void *Alloc(UZ Size) override;
    void Free(void *Ptr) override;
    static AllocMalloc INSTANCE;
};

#endif

