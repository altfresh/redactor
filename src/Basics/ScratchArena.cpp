#include "ScratchArena.hpp"
#include "Doctor/Doctor.hpp"

auto ScratchArena::New(UZ size) -> ScratchArena*
{
  ScratchArena *arena = (ScratchArena*)malloc(sizeof(ScratchArena));
  arena->data = (U8*)malloc(size);
  arena->size = size;
  arena->used = 0;
  return arena;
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

auto ScratchArena::Del() -> void
{
  free(this->data);
  free(this);
}
