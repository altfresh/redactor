#pragma once

#include "Basics/Types.hpp"
#include <string_view>
#include <vector>

struct CmdBuf
{
  std::vector<U8> data;

  void PutCmd(std::string_view str);
  void PutStr(std::string_view str);
  void PutInt(I64 value);

  auto Flush() -> std::vector<U8>;
};

struct CmdBufRead
{
  I64 offset;
  std::vector<U8> data;
  CmdBufRead(CmdBuf& buf);

  auto HasCmd() -> bool;
  auto GetCmd() -> std::string_view;
  auto GetStr() -> std::string_view;
  auto GetInt() -> I64;
};
