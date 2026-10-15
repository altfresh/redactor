#include "ScratchArena.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Mem.hpp"
#include <cstdlib>
#include <algorithm>

ScratchArena::ScratchArena(UZ capacity)
{
  if (capacity > 0) {
    this->data = (U8*)malloc(capacity);
    this->size = capacity;
    this->used = 0;
    if (this->data) {
      this->chunks.push_back({this->data, capacity});
    }
  } else {
    this->data = nullptr;
    this->size = 0;
    this->used = 0;
  }
}

ScratchArena::ScratchArena(ScratchArena &&other) noexcept
  : data(other.data), size(other.size), used(other.used), chunks(std::move(other.chunks))
{
  other.data = nullptr;
  other.size = 0;
  other.used = 0;
}

ScratchArena &ScratchArena::operator=(ScratchArena &&other) noexcept
{
  if (this != &other) {
    for (auto &chunk : this->chunks) {
      free(chunk.data);
    }
    this->chunks = std::move(other.chunks);
    this->data = other.data;
    this->size = other.size;
    this->used = other.used;
    other.data = nullptr;
    other.size = 0;
    other.used = 0;
  }
  return *this;
}

auto ScratchArena::Alloc(UZ requested_size) -> U8*
{
  UZ aligned_size = Mem::AlignUp(requested_size, 16);
  if (aligned_size == 0) aligned_size = 16;

  if (this->data == nullptr || this->used + aligned_size > this->size) {
    UZ next_capacity = std::max(this->size * 2, aligned_size);
    if (next_capacity < 4096) next_capacity = 4096;

    U8 *new_data = (U8*)malloc(next_capacity);
    if (!new_data) {
      Doctor::Fatal("ScratchArena: Out of memory (failed to allocate chunk)");
    }

    this->chunks.push_back({new_data, next_capacity});
    this->data = new_data;
    this->size = next_capacity;
    this->used = 0;
  }

  U8 *ptr = this->data + this->used;
  this->used += aligned_size;
  return ptr;
}

void ScratchArena::Reset()
{
  if (!this->chunks.empty()) {
    for (size_t i = 1; i < this->chunks.size(); i++) {
      free(this->chunks[i].data);
    }
    this->chunks.resize(1);
    this->data = this->chunks[0].data;
    this->size = this->chunks[0].size;
    this->used = 0;
  } else {
    this->data = nullptr;
    this->size = 0;
    this->used = 0;
  }
}

ScratchArena::~ScratchArena()
{
  for (auto &chunk : this->chunks) {
    free(chunk.data);
  }
  this->chunks.clear();
  this->data = nullptr;
  this->size = 0;
  this->used = 0;
}
