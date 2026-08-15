#include "Diff.hpp"
#include <stdexcept>

struct Line
{
  enum class Kind {
    FILE_A,
    FILE_B,
  };

  std::string value;
};

struct Lexer
{
  std::string_view src;
  IZ i=0;
  IZ line=0;
  IZ column=0;

  Lexer(std::string_view src) : src(src)
  {}

  auto Error(std::string_view msg) -> void
  {
    throw ParsingError(line, column, msg);
  }

  auto Get(IZ p) -> char
  {
    if ((i+p)>=src.size()) {
      return 0;
    }
    return src.data()[i+p];
  }

  auto Next(IZ p) -> void
  {
    while (p--)
    {
      column++;
      if (Get(0) == '\n') {
        line++;
        column = 0;
      }
      if (i<src.size()) {
        i++;
      }
    }
  }

  auto GetNumber() -> IZ 
  {
    IZ result = 0;
    if (!isdigit(Get(0))) {
      Error("Expected a digit");
    }

    while (isdigit(Get(0))) {
      result = result*10 + (Get(0)-'0');
      Next(1);
    }
    return result;
  }

  auto GetToken() -> std::string
  {
    while (isspace(Get(0))) {
      Next(1);
    }

    if (Get(0) == '\0') {
      Error("Unexpected EOF");
    }
   
    std::string value;
    while (!isspace(Get(0))) {
      value += Get(0);
      Next(1);
    }

    return value;
  }

  auto GetLine() -> std::string
  {
    std::string s;

    while (Get(0) && Get(0) != '\n') {
      s += Get(0);
      Next(1);
    }
    Next(1);

    return s;
  }

  auto NextLine() -> void
  {
    while (Get(0) && Get(0) != '\n') {
      Next(1);
    }
    Next(1);
  }

  auto SkipSpaces() -> void
  {
    while (isspace(Get(0))) {
      Next(1);
    }
  }
};

auto DiffParse(std::string_view diff) -> DiffParsed
{
  DiffParsed result;
  DiffHunk current_hunk;
  bool in_hunk = false;

  size_t pos = 0;
  while (pos < diff.size()) {
    size_t next_newline = diff.find('\n', pos);
    std::string_view line = (next_newline == std::string_view::npos)
      ? diff.substr(pos)
      : diff.substr(pos, next_newline - pos);
    
    pos = (next_newline == std::string_view::npos) ? diff.size() : next_newline + 1;

    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }

    if (line.rfind("--- ", 0) == 0) {
      if (in_hunk) {
        result.diff.push_back(std::move(current_hunk));
        current_hunk = {};
        in_hunk = false;
      }
      std::string_view f = line.substr(4);
      while (!f.empty() && (f.front() == ' ' || f.front() == '\t')) f.remove_prefix(1);
      size_t tab = f.find('\t');
      if (tab != std::string_view::npos) f = f.substr(0, tab);
      result.file_a = std::string(f);
      continue;
    }

    if (line.rfind("+++ ", 0) == 0) {
      if (in_hunk) {
        result.diff.push_back(std::move(current_hunk));
        current_hunk = {};
        in_hunk = false;
      }
      std::string_view f = line.substr(4);
      while (!f.empty() && (f.front() == ' ' || f.front() == '\t')) f.remove_prefix(1);
      size_t tab = f.find('\t');
      if (tab != std::string_view::npos) f = f.substr(0, tab);
      result.file_b = std::string(f);
      continue;
    }

    if (line.rfind("@@ ", 0) == 0 || line.rfind("@@-", 0) == 0 || (line.size() >= 2 && line[0] == '@' && line[1] == '@')) {
      if (in_hunk) {
        result.diff.push_back(std::move(current_hunk));
        current_hunk = {};
      }
      in_hunk = true;

      // Parse hunk header: @@ -from,count +from,count @@
      size_t at2 = line.find("@@", 2);
      std::string_view hdr = (at2 != std::string_view::npos) ? line.substr(2, at2 - 2) : line.substr(2);
      
      size_t minus = hdr.find('-');
      size_t plus = hdr.find('+');
      if (minus != std::string_view::npos && plus != std::string_view::npos) {
        std::string_view part_a = hdr.substr(minus + 1, plus - (minus + 1));
        std::string_view part_b = hdr.substr(plus + 1);

        auto parse_range = [](std::string_view s, IZ &from, IZ &to) {
          while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
          size_t comma = s.find(',');
          if (comma != std::string_view::npos) {
            from = std::strtol(std::string(s.substr(0, comma)).c_str(), nullptr, 10);
            IZ count = std::strtol(std::string(s.substr(comma + 1)).c_str(), nullptr, 10);
            to = from + count;
          } else {
            from = std::strtol(std::string(s).c_str(), nullptr, 10);
            to = from + 1;
          }
        };

        parse_range(part_a, current_hunk.line_from_a, current_hunk.line_to_a);
        parse_range(part_b, current_hunk.line_from_b, current_hunk.line_to_b);
      }
      continue;
    }

    if (in_hunk) {
      if (line.empty()) {
        current_hunk.lines.push_back({ DiffLine::Kind::ORIGINAL, "" });
      } else if (line[0] == '+') {
        current_hunk.lines.push_back({ DiffLine::Kind::ADD, std::string(line.substr(1)) });
      } else if (line[0] == '-') {
        current_hunk.lines.push_back({ DiffLine::Kind::REMOVE, std::string(line.substr(1)) });
      } else if (line[0] == ' ') {
        current_hunk.lines.push_back({ DiffLine::Kind::ORIGINAL, std::string(line.substr(1)) });
      } else if (line[0] == '\\') {
        // \ No newline at end of file
        continue;
      } else {
        // Metadata or other header - end hunk
        result.diff.push_back(std::move(current_hunk));
        current_hunk = {};
        in_hunk = false;
      }
    }
  }

  if (in_hunk) {
    result.diff.push_back(std::move(current_hunk));
  }

  return result;
}

#include "xdiff.h"

struct XdiffOutputContext
{
  std::string result;
};

static int _XdiffOutHunk(void *priv,
                         long old_begin, long old_nr,
                         long new_begin, long new_nr,
                         const char *func, long funclen)
{
  auto *ctx = (XdiffOutputContext*)priv;
  if (!ctx) return 0;

  char hdr[256];
  if (func && funclen > 0) {
    snprintf(hdr, sizeof(hdr), "@@ -%ld,%ld +%ld,%ld @@ %.*s\n", old_begin, old_nr, new_begin, new_nr, (int)funclen, func);
  } else {
    snprintf(hdr, sizeof(hdr), "@@ -%ld,%ld +%ld,%ld @@\n", old_begin, old_nr, new_begin, new_nr);
  }
  ctx->result.append(hdr);
  return 0;
}

static int _XdiffOutLine(void *priv, mmbuffer_t *mb, int count)
{
  auto *ctx = (XdiffOutputContext*)priv;
  if (!ctx || !mb) return 0;
  for (int i = 0; i < count; i++) {
    ctx->result.append(mb[i].ptr, mb[i].size);
  }
  return 0;
}

auto DiffComputeUnified(std::string_view text_a, std::string_view text_b, std::string_view file_a, std::string_view file_b, long ctxlen) -> std::string
{
  mmfile_t mf1 = { .ptr = (char*)text_a.data(), .size = (long)text_a.size() };
  mmfile_t mf2 = { .ptr = (char*)text_b.data(), .size = (long)text_b.size() };

  xpparam_t xpp = {};
  xpp.flags = 0;

  xdemitconf_t xecfg = {};
  xecfg.ctxlen = ctxlen;

  XdiffOutputContext out_ctx;
  xdemitcb_t ecb = {};
  ecb.priv = &out_ctx;
  ecb.out_hunk = _XdiffOutHunk;
  ecb.out_line = _XdiffOutLine;

  int status = xdl_diff(&mf1, &mf2, &xpp, &xecfg, &ecb);
  if (status != 0) {
    return "";
  }

  if (out_ctx.result.empty()) {
    return "";
  }

  std::string full_diff;
  full_diff += "--- " + std::string(file_a) + "\n";
  full_diff += "+++ " + std::string(file_b) + "\n";
  full_diff += out_ctx.result;

  return full_diff;
}

auto DiffCompute(std::string_view text_a, std::string_view text_b, std::string_view file_a, std::string_view file_b, long ctxlen) -> DiffParsed
{
  std::string unified = DiffComputeUnified(text_a, text_b, file_a, file_b, ctxlen);
  if (unified.empty()) {
    DiffParsed res;
    res.file_a = std::string(file_a);
    res.file_b = std::string(file_b);
    return res;
  }
  return DiffParse(unified);
}