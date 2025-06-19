#pragma once

#include "Basics/Types.hpp"
#include <string>
#include <vector>

struct ErrCtx 
{
  struct Err {
    std::string msg;
  };

  struct Ref {
    UZ index;
  };

  std::vector<Err> m_errors;

  auto HasErrors() -> bool;
  auto Emit(const std::string &msg) -> Ref;
};