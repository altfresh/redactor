#ifndef REDACTOR_ORDERED_TABLE_HPP
#define REDACTOR_ORDERED_TABLE_HPP

#include "Defines.hpp"

struct vec_impl
{
    void *Ptr;
    usz Sizeof;
    usz Count;
    usz Capacity;

    static vec_impl Create(usz Sizeof);
    void Destroy();
    void Append(void *Element);
    void Insert(void *Element, usz At);
    void Remove(usz Index);
    void RemoveRange(usz From, usz To);
    void *Get(usz Index);
    void Reset();
};

template <class tt>
struct vec
{
    vec_impl Impl;

    static inline vec<tt> Create()
    {
        vec Result = { };
        Result.Impl = vec_impl::Create(sizeof(tt));
        return Result;
    }

    inline void Destroy()
    {
        Impl.Destroy();
    }

    inline void Append(tt Element)
    {
        Impl.Append(&Element);
    }

    inline void Insert(tt Element, usz At)
    {
        Impl.Insert(&Element, At);
    }

    inline void Remove(usz Index)
    {
        Impl.Remove(Index);
    }

    inline void RemoveRange(usz From, usz To)
    {
        Impl.RemoveRange(From, To);
    }

    inline usz Count()
    {
        return Impl.Count;
    }

    inline tt *Get(usz Index)
    {
        return (tt *)Impl.Get(Index);
    }

    inline auto Reset() -> void 
    {
        Impl.Reset();
    }
};

#endif