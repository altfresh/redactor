#include "ErrCtx.hpp"
#include "Doctor/Doctor.hpp"

auto ErrCtx::HasErrors() -> bool
{
  return !m_errors.empty();
}

auto ErrCtx::Emit(const std::string &error) -> ErrCtx::Ref
{
  Doctor::LogError("%s", error.c_str());
  m_errors.push_back({error});

  return {m_errors.size()};
}