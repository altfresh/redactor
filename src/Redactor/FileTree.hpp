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
    ID parent;
    ID first_child;
    ID last_child;
    ID next_sibling;
  };

  std::vector<Node> nodes;
  ID root;
  
  FileTree(std::string_view path);

  auto GetRoot() -> Node*;
  auto GetChild(Node &node) -> Node*;
  auto GetSibling(Node &node) -> Node*;
};
