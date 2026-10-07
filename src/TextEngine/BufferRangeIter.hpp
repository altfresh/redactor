#pragma once
#include "Buffer.hpp"

struct BufferRangeIter
{
  const Buffer &buffer;
  BufferRange range;
  I32 line;

  inline
  BufferRangeIter(BufferRange unsanitized, const Buffer &buf) : buffer(buf), range(buf.SanitizeRange(unsanitized))
  {
    line = range.from.line;
  }

  inline
  auto Going() -> bool 
  {
    return line <= range.to.line;
  }

  inline
  auto Next() -> BufferRange
  {
    BufferRange result;

    if (line > range.to.line)
      return {};
   
    if (range.from.line == range.to.line && line == range.from.line) 
      result = range;
    else if (line == range.from.line)
      result = buffer.GetPostRange(range.from);
    else if (line == range.to.line)
      result = buffer.GetPreRange(range.to);
    else
      result = buffer.GetPostRange({line, 0});

    line++;

    return result;
  }
};
