#include "Teletype.hpp"
#ifdef __EMSCRIPTEN__
#include "Teletype_Web.cpp"
#elif defined(_WIN32)
#include "Teletype_Win32.cpp"
#elif defined(__EMSCRIPTEN__)
#include "Teletype_Wasm.cpp"
#else
#include "Teletype_Unix.cpp"
#endif

Teletype::Teletype(const std::vector<std::string> &args, const std::string &cwd, I16 w, I16 h)
{
  this->size = {w, h};
  this->impl = std::make_unique<TeletypeImpl>(args, cwd, w, h);
}

auto Teletype::Resize(I16 w, I16 h) -> void
{
  this->size = {w, h};
  this->impl->Resize(w, h);
}

auto Teletype::Read(UZ n, U8 *buf) -> std::pair<bool, UZ>
{
  return this->impl->Read(n, buf);
}

auto Teletype::Write(UZ n, U8 *buf) -> std::pair<bool, UZ>
{
  return this->impl->Write(n, buf);
}

auto Teletype::HasExited(int *out_exit_code) -> bool
{
  return this->impl->HasExited(out_exit_code);
}

auto Teletype::Restart() -> void
{
  this->impl->Restart();
}

Teletype::~Teletype() = default;