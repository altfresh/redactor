#pragma once

#include "Basics/Types.hpp"
#include <string>
#include <vector>

class ParsingError : public std::exception
{
  char msg[128];
  U32 line;
  U32 column;
public:
  explicit ParsingError(U32 line, U32 column, std::string_view msg) :
    line(line), column(column)
  {
    snprintf(this->msg, 128, "%.*s (at %d:%d)", (int)msg.size(), msg.data(), line+1, column+1);
  }

  virtual ~ParsingError() noexcept {}
  virtual const char *what() const noexcept
  {
    return msg;
  }
};

struct DiffLine
{
  enum class Kind {
    ORIGINAL,
    REMOVE,
    ADD,
  };

  Kind kind;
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
  std::vector<DiffHunk> diff;
};

enum class GutterDiffKind : uint8_t
{
  NONE = 0,
  ADDED,
  MODIFIED,
  DELETED,
};

auto DiffParse(std::string_view diff) -> DiffParsed;
auto DiffComputeUnified(std::string_view text_a, std::string_view text_b, std::string_view file_a = "a", std::string_view file_b = "b", long ctxlen = 3) -> std::string;
auto DiffCompute(std::string_view text_a, std::string_view text_b, std::string_view file_a = "a", std::string_view file_b = "b", long ctxlen = 3) -> DiffParsed;
auto ComputeGutterDiff(std::string_view baseline_text, std::string_view current_text, size_t current_line_count) -> std::vector<GutterDiffKind>;