#include "Segmenter.hpp"
#include <cstring>

Segmenter::Segmenter(U64 source_length)
{ 
  m_cells.resize(source_length);
  memset(m_cells.data(), 0, sizeof(U64)*m_cells.size());
}

auto Segmenter::Paint(I64 start, I64 end, U64 id) -> void
{
  for (I64 i=start; i<end; i++) {
    m_cells[i] = id;
  }
}

auto Segmenter::GetSegments() const -> std::vector<Segment>
{
  std::vector<Segment> segments;
  segments.reserve(32);

  UZ rle_start = 0;
  U64 rle_type = 0;

  UZ i;
  for (i=0; i<m_cells.size(); i++) {
    if (rle_type != m_cells[i]) {
      if (i-rle_start != 0) {
        segments.push_back({i-rle_start, rle_type});
      }
      rle_start = i;
      rle_type = m_cells[i];
    }
  }

  if (i-rle_start != 0) {
    segments.push_back({i-rle_start, 0});
  }

  printf("SegmentCount: %d\n", int(segments.size()));

  return std::move(segments);
}