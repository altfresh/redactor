// Teletype stub for Emscripten/web builds.
// PTY/subprocess support is not available in the browser.

#include "Terminal/Teletype.hpp"
#include "Doctor/Doctor.hpp"

struct TeletypeImpl
{
  TeletypeImpl(const std::vector<std::string> &, const std::string &, I16, I16)
  {
    Doctor::LogInfo("TeletypeImpl[Web]: Terminal not available on web");
  }

  auto Resize(I16, I16) -> void {}

  auto Read(UZ, U8 *) -> std::pair<bool, UZ>
  {
    return {true, 0};
  }

  auto Write(UZ, U8 *) -> std::pair<bool, UZ>
  {
    return {true, 0};
  }

  auto HasExited(int *out_exit_code) -> bool
  {
    return false;
  }

  auto Restart() -> void {}
};
