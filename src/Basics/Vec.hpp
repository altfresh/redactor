#ifndef REDACTOR_ORDERED_TABLE_HPP
#define REDACTOR_ORDERED_TABLE_HPP

#include "Defines.hpp"

struct Vec_Impl
{
    void *ptr;
    UZ size_of;
    UZ count;
    UZ capacity;

    static Vec_Impl Create(UZ Sizeof);
    void Destroy();
    void Append(void *Element);
    void Insert(void *Element, UZ At);
    void Remove(UZ Index);
    void RemoveRange(UZ From, UZ To);
    void *Get(UZ Index);
    void Reset();
};

template <class T>
struct Vec
{
    Vec_Impl impl;

    static inline Vec<T> Create()
    {
        Vec result = { };
        result.impl = Vec_Impl::Create(sizeof(T));
        return result;
    }

    inline void Destroy()
    {
        impl.Destroy();
    }

    inline void Append(T Element)
    {
        impl.Append(&Element);
    }

    inline void Insert(T Element, UZ At)
    {
        impl.Insert(&Element, At);
    }

    inline void Remove(UZ Index)
    {
        impl.Remove(Index);
    }

    inline void RemoveRange(UZ From, UZ To)
    {
        impl.RemoveRange(From, To);
    }

    inline UZ Count()
    {
        return impl.count;
    }

    inline T *Get(UZ Index)
    {
        return (T*)impl.Get(Index);
    }

    inline auto Reset() -> void 
    {
        impl.Reset();
    }
};

#endif