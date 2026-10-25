#pragma once

#include "Basics/Types.hpp"
#include <string>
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
    bool is_symlink = false;
    bool children_populated = false;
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
  auto GetNode(ID id) -> Node*;
  auto PopulateChildren(ID parent_id) -> void;
  auto Refresh() -> void;

  // The file operations of the tree's context menu and drag and drop. Each
  // gives the new path, or what went wrong for the user (then nothing on
  // disk changed). None of them refresh the tree.
  struct OpResult
  {
    std::string path = "";
    std::string error = "";  // empty: it worked
  };
  // The folder a new or pasted item goes in: path itself, or a file's folder.
  static auto TargetDir(std::string_view path) -> std::string;
  static auto NewFile(std::string_view dir, std::string_view name) -> OpResult;
  static auto NewFolder(std::string_view dir, std::string_view name) -> OpResult;
  static auto Rename(std::string_view path, std::string_view new_name) -> OpResult;
  static auto Copy(std::string_view src, std::string_view dst_dir) -> OpResult;
  static auto Move(std::string_view src, std::string_view dst_dir) -> OpResult;
  static auto Remove(std::string_view path) -> OpResult;
  // Whether src can be moved into dst_dir: it isn't already there, it isn't
  // a folder going into itself, and nothing in dst_dir has its name.
  static auto CanMove(std::string_view src, std::string_view dst_dir) -> bool;
};
