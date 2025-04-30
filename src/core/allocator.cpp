#include <stdlib.h>
#include "allocator.hpp"

Malloc Malloc::instance = Malloc();

void *Malloc::alloc(size_t size)
{
    return ::malloc(size);
}

void *Malloc::realloc(void *ptr, size_t size)
{
    return ::realloc(ptr, size);
}

void Malloc::free(void *ptr)
{
    ::free(ptr);
}








