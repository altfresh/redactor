#include "Doctor/Doctor.hpp"
#include "Basics/Types.hpp"

struct TeletypeImpl
{
  TeletypeImpl(const std::vector<std::string> &args, const std::string &cwd, I16 w, I16 h)
  {
    Doctor::LogInfo("TeletypeImpl[Wasm]: Initialized dummy terminal size=%d,%d", w, h);
  }

  auto Resize(I16 w, I16 h) -> void
  {
    Doctor::LogInfo("TeletypeImpl[Wasm]: Resized dummy terminal size=%d,%d", w, h);
  }

  auto Read(UZ n, U8 *buf) -> std::pair<bool, UZ>
  {
    return {true, 0};
  }

  auto Write(UZ n, U8 *buf) -> std::pair<bool, UZ>
  {
    return {true, n};
  }

  auto HasExited(int *out_exit_code) -> bool
  {
    return false;
  }

  auto Restart() -> void {}

  ~TeletypeImpl()
  {
    Doctor::LogInfo("TeletypeImpl[Wasm]: Destroyed dummy terminal");
  }
};
