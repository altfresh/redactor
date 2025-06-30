#include "Teletype.hpp"
#ifdef _WIN32
#include "Teletype_Win32.cpp"
#else
#include "Teletype_Unix.cpp"
#endif

Teletype::Teletype(I16 w, I16 h)
{
  this->size = {w, h};
  this->impl = new TeletypeImpl(w, h);
}

auto Teletype::Resize(I16 w, I16 h) -> void
{
  this->size = {w, h};
  this->impl->Resize(w, h);
}

Teletype::~Teletype()
{
  delete this->impl;
}