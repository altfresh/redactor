#ifndef REDACTOR_EXTENSION_HPP
#define REDACTOR_EXTENSION_HPP

#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"

struct Ext
{
  Str name;
  Str path;
  bool is_enabled;
};

struct ExtHost
{
  Ext *extensions;
  UZ extensions_count;
  StrBuf str_buf;

  static ExtHost Create();
  void Destroy();
  void LoadDirectory(Str path);
};

#endif 