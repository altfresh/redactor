#pragma once

#include "Basics/Types.hpp"
#include <string_view>
#include <vector>
#include <filesystem>

struct FileTree
{
  using ID = I32;

  struct Node 
  {
    std::filesystem::path path;
    bool is_directory;
    bool is_open;
    bool is_ignored = false;
    ID parent;
    ID first_child;
    ID last_child;
    ID next_sibling;
  };

  std::vector<Node> nodes;
  ID root;
  std::string root_path;
  std::vector<std::string> exclude_dirs;
  
  FileTree(std::string_view path, std::vector<std::string> excludes = {".git", "node_modules", "target", "build", "vendor", "vendored", ".cache"});

  auto GetRoot() -> Node*;
  auto GetChild(Node &node) -> Node*;
  auto GetSibling(Node &node) -> Node*;
  auto Refresh() -> void;
  // Whether src can be moved into dst_dir: it isn't already there, it isn't
  // a folder going into itself, and nothing in dst_dir has its name.
  static auto CanMove(std::string_view src, std::string_view dst_dir) -> bool;
  auto MovePath(std::string_view src, std::string_view dst_dir) -> bool;
};
