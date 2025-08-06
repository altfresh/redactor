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
  Lexer lexer{diff};
  UZ hunk_size_a = 0;
  UZ hunk_size_b = 0;
  DiffHunk hunk;

  while (lexer.Get(0)) {
    if (hunk_size_a > 0 || hunk_size_b > 0) {
      DiffLine line;
      while (hunk_size_a > 0 || hunk_size_b > 0) {
        if (lexer.Get(0) == '+') {
          lexer.Next(1);
          line.kind = DiffLine::Kind::ADD;
          if (hunk_size_b == 0) {
            lexer.Error("Hunk B size is invalid");
          }
          hunk_size_b--;
        } else if (lexer.Get(0) == '-') {
          lexer.Next(1);
          line.kind = DiffLine::Kind::REMOVE;
          if (hunk_size_a == 0) {
            lexer.Error("Hunk A size is invalid");
          }
          hunk_size_a--;
        } else if (lexer.Get(0) == ' ') {
          lexer.Next(1);
          line.kind = DiffLine::Kind::ORIGINAL;
          if (hunk_size_a == 0) {
            lexer.Error("Hunk A size is invalid");
          }
          hunk_size_a--;
          if (hunk_size_b == 0) {
            lexer.Error("Hunk B size is invalid");
          }
          hunk_size_b--;
        } else {
          lexer.Error("Invalid hunk prefix");
        }
        line.value = lexer.GetLine();
        hunk.lines.push_back(line);
      }

      result.diff.push_back(std::move(hunk));
      hunk = {};
    } else {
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
        hunk.line_to_a = hunk.line_from_a+lexer.GetNumber();

        lexer.SkipSpaces();

        lexer.Next(1);
        hunk.line_from_b = lexer.GetNumber();
        lexer.Next(1);
        hunk.line_to_b = hunk.line_from_b+lexer.GetNumber();
        
        hunk_size_a = hunk.line_to_a-hunk.line_from_a;
        hunk_size_b = hunk.line_to_b-hunk.line_from_b;

        lexer.NextLine();
      } else {
        lexer.Error("Unexpected command");
      }
    }
  }

  return result;
}