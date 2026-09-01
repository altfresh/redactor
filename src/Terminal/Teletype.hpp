#pragma once
#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include <vector>
#include <string>

struct TeletypeImpl;

class Teletype
{
  TeletypeImpl *impl;
  Vector2i size;
public:
  inline
  Teletype(Teletype &&other)
  {
    if (&other==this) {
      return;
    }
    impl = other.impl;
    other.impl = nullptr;
    size = other.size;
  }

  Teletype(const Teletype &other) = delete;
  Teletype(const std::vector<std::string> &cmd, I16 w, I16 h);
  inline
  Teletype() : Teletype({}, 80, 25) {}
  ~Teletype();
  
  constexpr inline
  auto Size() -> Vector2i {
    return this->size;
  }
  
  auto Resize(I16 w, I16 h) -> void;
  auto Read(UZ n, U8 *buf) -> std::pair<bool, UZ>;
  auto Write(UZ n, U8 *buf) -> std::pair<bool, UZ>;
  auto HasExited(int *out_exit_code = nullptr) -> bool;
  auto Restart() -> void;
};