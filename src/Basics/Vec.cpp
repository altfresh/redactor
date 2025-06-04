#include "Vec.hpp"
#include <assert.h>

static UZ _RoundUpToPowerOf2(UZ number)
{
    constexpr UZ LAST_BIT = UZ(1)<<(sizeof(UZ)*8-1);

    if ((LAST_BIT & number) && ((LAST_BIT-1) & number)) {
        assert(false && "Vec: Reached the `UZ` limit");
    }

    UZ power = 1;
    while (power < number) power <<= 1;
    return power;
}

static UZ _Heur_InitialCapacity(UZ Sizeof)
{
    assert(Sizeof != 0 && "Vec: Invalid `Sizeof` (element size)");

    const UZ BIG_ELEMENT = 2048; // in bytes
    UZ capacity = _RoundUpToPowerOf2(BIG_ELEMENT / Sizeof);
    return capacity;
}

static void _ResizeUp(Vec_Impl *impl)
{
    if (impl->capacity == 0)  {
        impl->capacity = _Heur_InitialCapacity(impl->size_of);
    } else {
        impl->capacity *= 2;
    }

    
    void *temp = realloc(impl->ptr, impl->capacity*impl->size_of);
    if (temp == nullptr) {
        assert(false && "Vec: realloc failed");
    }
    impl->ptr = temp;
}

Vec_Impl Vec_Impl::Create(UZ size_of)
{
    Vec_Impl impl = { 0 };
    impl.size_of = size_of;
    impl.capacity = 0;
    return impl;
}

void Vec_Impl::Destroy()
{
    free(this->ptr);
    this->size_of = 0;
    this->capacity = 0;
    this->count = 0;
}

void Vec_Impl::Append(void *element)
{
    Insert(element, this->count);
}

void Vec_Impl::Insert(void *element, UZ at)
{
    assert(this->size_of != 0 && "Vec: Invalid `Sizeof` (element size)");

    if (at > this->count) {
        assert(false && "Vec: Invalid index `At`");
    }

    if (this->count + 1 > this->capacity) {
        _ResizeUp(this);
    }

    U8 *dest      = ((U8*)this->ptr) + this->size_of * at;
    U8 *dest_next = ((U8*)this->ptr) + this->size_of * (at + 1);
    UZ  move_size = (this->count - at) * this->size_of;

    if (at < this->count)
    {
        memmove(dest_next, dest, move_size);
    }
    
    memcpy(dest, element, this->size_of);
    this->count++;
}

void Vec_Impl::Remove(UZ at)
{
    assert(this->size_of != 0 && "Vec: Invalid `Sizeof` (element size)");

    if (at >= this->count) {
        assert(false && "Vec: Invalid index `At`");
    }   

    U8 *dest      = ((U8*)this->ptr) + this->size_of * at;
    U8 *dest_next = ((U8*)this->ptr) + this->size_of * (at + 1); 
    UZ  move_size = (this->count - at - 1) * this->size_of;
    memmove(dest, dest_next, move_size);
    this->count--;
}

void Vec_Impl::RemoveRange(UZ from, UZ to)
{
    assert(from <= to && "Vec: Invalid range `From` <= `To`");
    assert(to < this->count && "Vec: Invalid range `To` > `Count`");
    assert(this->size_of != 0 && "Vec: Invalid `Sizeof` (element size)");

    // TODO: Optimize
    for (UZ I = from; I <= to; I++) {
        Remove(from);
    }
}

void *Vec_Impl::Get(UZ At)
{
    assert(At < this->count && "Vec: Invalid index `At`");
    return ((U8*)this->ptr) + this->size_of * At;
}

void Vec_Impl::Reset()
{
    this->count = 0;
}
