#include "Diff.hpp"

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
  IZ i;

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
      if (i<src.size()) {
        i++;
      }
    }
  }

  auto GetNumber() -> IZ 
  {
    IZ result = 0;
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

    while (Get(0) != '\n') {
      s += Get(0);
      Next(1);
    }
    Next(1);

    return s;
  }


  auto NextLine()
  {
    while (Get(0) != '\n') {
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
  Lexer lexer{diff, 0};
  UZ hunk_size = 0;
  DiffHunk hunk;

  while (lexer.Get(0)) {
    if (hunk_size > 0) {
      DiffLine line;
      while (hunk_size) {
        if (lexer.Get(0) == '+') {
          lexer.Next(1);
          line.kind = DiffLine::Kind::ADD;
        } else if (lexer.Get(0) == '-') {
          lexer.Next(1);
          line.kind = DiffLine::Kind::REMOVE;
        } else {
          lexer.Next(1);
          line.kind = DiffLine::Kind::ORIGINAL;
        }
        line.value = lexer.GetLine();
        hunk.lines.push_back(line);
      }

      hunk = {};
    }

    std::string token = lexer.GetToken();
    if (token == "+++") {
      result.file_b = lexer.GetToken();
      lexer.NextLine();
    } else if (token == "---") {
      result.file_a = lexer.GetToken();
      lexer.NextLine();
    } else if (token == "@@") {
      lexer.SkipSpaces();

      lexer.Next(1);
      hunk.line_from_a = lexer.GetNumber();
      lexer.Next(1);
      hunk.line_to_a = lexer.GetNumber();

      lexer.SkipSpaces();

      lexer.Next(1);
      hunk.line_from_b = lexer.GetNumber();
      lexer.Next(1);
      hunk.line_to_b = lexer.GetNumber();

      lexer.NextLine();
    }
  }

  return result;
}