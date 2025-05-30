#include "Vec.hpp"
#include <assert.h>

static usz _RoundUpToPowerOf2(usz Number)
{
    constexpr usz LAST_BIT = usz(1)<<(sizeof(usz)*8-1);

    if ((LAST_BIT & Number) && ((LAST_BIT-1) & Number))
    {
        assert(false && "vec: Reached the `usz` limit");
    }

    usz Power = 1;
    while (Power < Number) Power <<= 1;
    return Power;
}

static usz _Heur_InitialCapacity(usz Sizeof)
{
    assert(Sizeof != 0 && "vec: Invalid `Sizeof` (element size)");

    const usz BIG_ELEMENT = 2048; // in bytes
    usz Capacity = _RoundUpToPowerOf2(BIG_ELEMENT / Sizeof);
    return Capacity;
}

static void _ResizeUp(vec_impl *Impl)
{
    if (Impl->Capacity == 0) 
    {
        Impl->Capacity = _Heur_InitialCapacity(Impl->Sizeof);
    }
    else
    {
        Impl->Capacity *= 2;
    }

    
    void *temp = realloc(Impl->Ptr, Impl->Capacity*Impl->Sizeof);
    if (temp == nullptr)
    {
        assert(false && "vec: realloc failed");
    }
    Impl->Ptr = temp;
}

vec_impl vec_impl::Create(usz Sizeof)
{
    vec_impl Impl = { 0 };
    Impl.Sizeof = Sizeof;
    Impl.Capacity = 0;
    return Impl;
}

void vec_impl::Destroy()
{
    free(this->Ptr);
    this->Sizeof = 0;
    this->Capacity = 0;
    this->Count = 0;
}

void vec_impl::Append(void *Element)
{
    Insert(Element, this->Count);
}

void vec_impl::Insert(void *Element, usz At)
{
    assert(this->Sizeof != 0 && "vec: Invalid `Sizeof` (element size)");

    if (At > this->Count)
    {
        assert(false && "vec: Invalid index `At`");
    }

    if (this->Count + 1 > this->Capacity)
    {
        _ResizeUp(this);
    }

    u8 *Dest     = ((u8*)this->Ptr) + this->Sizeof * At;
    u8 *DestNext = ((u8*)this->Ptr) + this->Sizeof * (At + 1);
    usz MoveSize = (this->Count - At) * this->Sizeof;

    if (At < this->Count)
    {
        memmove(DestNext, Dest, MoveSize);
    }
    
    memcpy(Dest, Element, this->Sizeof);
    this->Count++;
}

void vec_impl::Remove(usz At)
{
    assert(this->Sizeof != 0 && "vec: Invalid `Sizeof` (element size)");

    if (At >= this->Count)
    {
        assert(false && "vec: Invalid index `At`");
    }   

    u8 *Dest     = ((u8*)this->Ptr) + this->Sizeof * At;
    u8 *DestNext = ((u8*)this->Ptr) + this->Sizeof * (At + 1); 
    usz MoveSize = (this->Count - At - 1) * this->Sizeof;
    memmove(Dest, DestNext, MoveSize);
    this->Count--;
}

void vec_impl::RemoveRange(usz From, usz To)
{
    assert(From <= To && "vec: Invalid range `From` <= `To`");
    assert(To < this->Count && "vec: Invalid range `To` > `Count`");
    assert(this->Sizeof != 0 && "vec: Invalid `Sizeof` (element size)");

    // TODO: Optimize
    for (usz I = From; I <= To; I++)
    {
        Remove(From);
    }
}

void *vec_impl::Get(usz At)
{
    assert(At < this->Count && "vec: Invalid index `At`");
    return ((u8*)this->Ptr) + this->Sizeof * At;
}

void vec_impl::Reset()
{
    this->Count = 0;
}
