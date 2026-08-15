#include "ScratchArena.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Mem.hpp"
#include <cstdlib>

ScratchArena::ScratchArena(UZ size)
{
  this->data = (U8*)malloc(size);
  this->size = size;
  this->used = 0;
}

auto ScratchArena::Alloc(UZ size) -> U8*
{
  size = Mem::AlignUp(size, 16); 

  if (this->used + size > this->size) {
    Doctor::Fatal("ScratchArena: Out of memory");
  }

  U8 *ptr = this->data + this->used;
  this->used += size;
  return ptr;
}

ScratchArena::~ScratchArena()
{
  free(this->data);
}
