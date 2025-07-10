#pragma once
#include "Basics/Defines.hpp"

struct Ext
{
  std::string name;
  std::string path;
  bool is_enabled;
};

struct ExtHost
{
  std::vector<Ext> extensions;

  void Destroy();
  void LoadDirectory(std::string_view path);
};
