#include "ScratchArena.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Mem.hpp"
#include <cstdlib>

ScratchArena::ScratchArena(UZ capacity)
{
  this->data = (U8*)malloc(capacity);
  this->size = capacity;
  this->used = 0;
}

auto ScratchArena::Alloc(UZ requested_size) -> U8*
{
  UZ aligned_size = Mem::AlignUp(requested_size, 16);

  if (this->used + aligned_size > this->size) {
    Doctor::Fatal("ScratchArena: Out of memory");
  }

  U8 *ptr = this->data + this->used;
  this->used += aligned_size;
  return ptr;
}

ScratchArena::~ScratchArena()
{
  free(this->data);
}
