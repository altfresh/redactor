#ifndef REDACTOR_ORDERED_TABLE_HPP
#define REDACTOR_ORDERED_TABLE_HPP

#include "Defines.hpp"

struct Vec_Impl
{
  void *ptr;
  UZ size_of;
  UZ count;
  UZ capacity;

  static Vec_Impl Create(UZ size_of);
  void Destroy();
  void Append(void *element);
  void Insert(void *element, UZ at);
  void Remove(UZ index);
  void RemoveRange(UZ from, UZ to);
  void *Get(UZ index);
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

  inline void Append(T element)
  {
    impl.Append(&element);
  }

  inline void Insert(T element, UZ at)
  {
    impl.Insert(&element, at);
  }

  inline void Remove(UZ index)
  {
    impl.Remove(index);
  }

  inline void RemoveRange(UZ from, UZ to)
  {
    impl.RemoveRange(from, to);
  }

  inline UZ Count()
  {
    return impl.count;
  }

  inline T &Get(UZ index)
  {
    return *(T*)impl.Get(index);
  }

  inline auto Reset() -> void 
  {
    impl.Reset();
  }
};

#endif