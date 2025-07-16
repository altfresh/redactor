#pragma once

#include "Basics/Types.hpp"
#include <vector>

struct Segmenter
{
  struct Segment
  {
    U64 size;
    U64 id;
  };

  std::vector<U64> m_cells;

  Segmenter(U64 source_length);
  auto Paint(I64 start, I64 end, U64 id) -> void;
  auto GetSegments() const -> std::vector<Segment>;
};