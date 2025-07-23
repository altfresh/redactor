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

  auto GetToken() -> std::string
  {
    while (isspace(Get(0))) {
      Next(0);
    }
   
    std::string value;
    while (!isspace(Get(0))) {
      value += Get(0);
      Next(0);
    }

    return value;
  }

  auto NextLine()
  {
    while (Get(0) != '\n') {
      Next(0);
    }
    Next(0);
  }

  auto SkipSpaces() -> void
  {
    while (isspace(Get(0))) {
      Next(0);
    }
  }
};

auto DiffParse(std::string_view diff) -> DiffParsed
{
  DiffParsed result;
  Lexer lexer{diff, 0};

  while (lexer.Get(0)) {
    std::string token = lexer.GetToken();
    if (token == "+++") {
      result.file_b = lexer.GetToken();
      lexer.NextLine();
    } else if (token == "---") {
      result.file_a = lexer.GetToken();
      lexer.NextLine();
    } else if (token == "@@") {
      result.file_a = lexer.GetToken();
    }
  }

  return result;
}