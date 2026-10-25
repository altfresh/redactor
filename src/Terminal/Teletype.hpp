#pragma once
#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "Basics/Box.hpp"
#include <vector>
#include <string>

struct TeletypeImpl;

class Teletype
{
  Box<TeletypeImpl> impl; // destroyed in Teletype.cpp, where it's complete
  Vector2i size;
public:
  Teletype(Teletype &&other) = default;
  Teletype &operator=(Teletype &&other) = default;
  Teletype(const Teletype &other) = delete;
  Teletype &operator=(const Teletype &other) = delete;
  Teletype(const std::vector<std::string> &cmd, const std::string &cwd, I16 w, I16 h);
  inline
  Teletype() : Teletype({}, "", 80, 25) {}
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