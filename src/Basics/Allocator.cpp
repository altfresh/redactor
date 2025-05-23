#include "Allocator.hpp"

malloc_allocator malloc_allocator::Instance;

void *malloc_allocator::Alloc(usz Size)
{
    return malloc(Size);
}

void malloc_allocator::Free(void *Ptr)
{
    free(Ptr);
}



