#include "Allocator.hpp"

AllocMalloc AllocMalloc::INSTANCE;

void *AllocMalloc::Alloc(UZ Size)
{
    return malloc(Size);
}

void AllocMalloc::Free(void *Ptr)
{
    free(Ptr);
}



