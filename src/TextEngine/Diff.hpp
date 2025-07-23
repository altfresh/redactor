#pragma once

#include "Basics/Types.hpp"
#include <string>
#include <vector>

struct DiffLine
{
  enum Kind {
    ORIGINAL,
    REMOVE,
    ADD,
  };
  std::string value;
};

struct DiffHunk
{
  IZ line_from_a, line_to_a;
  IZ line_from_b, line_to_b;
  std::vector<DiffLine> lines;
};

struct DiffParsed
{
  std::string file_a;
  std::string file_b;
  DiffHunk diff;
};

auto DiffParse(std::string_view diff) -> DiffParsed;