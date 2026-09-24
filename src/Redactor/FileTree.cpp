#include "FileTree.hpp"
#include "Basics/FS.hpp"
#include "Doctor/Doctor.hpp"
#include <cassert>

static
auto _GetNode(FileTree &tree, FileTree::ID id) -> FileTree::Node*
{
  if (id == 0 || id > (FileTree::ID)tree.nodes.size())
    return nullptr;
  return &tree.nodes[id-1];
}

static
auto _AllocNode(FileTree &tree, FileTree::Node node) -> FileTree::ID
{
  tree.nodes.push_back(node);
  return tree.nodes.size();
}

static
auto _AddNode(FileTree &tree, FileTree::ID parent, std::filesystem::path path, bool is_directory) -> FileTree::ID
{
  FileTree::Node node = {
    .path = std::filesystem::absolute(path),
    .is_directory = is_directory,
    .is_open = false,
    .parent = parent,
    .first_child = 0,
    .last_child = 0,
    .next_sibling = 0,
  };

  FileTree::ID child_id = _AllocNode(tree, std::move(node));

  FileTree::Node *parent_node = _GetNode(tree, parent);
  if (parent_node) {
    if (parent_node->last_child == 0) {
      parent_node->first_child = child_id;
      parent_node->last_child = child_id;
    } else {
      auto *sibling = _GetNode(tree, parent_node->last_child);
      assert(sibling);
      sibling->next_sibling = child_id;
      parent_node->last_child = child_id;
    }
  }
  return child_id;
}

static
auto _OpenDir(FileTree &tree, FileTree::ID parent_id, std::string_view path) -> FileTree::ID
{
  if (!FS::IsDir(path)) {
    return 0;
  }

  FileTree::ID my_id = _AddNode(tree, parent_id, path, true);

  try {
    std::vector<FS::Entry> list = FS::ListDir(path);
    for (auto &entry : list) {
      bool excluded = false;
      std::string filename = std::filesystem::path(entry.path).filename().string();
      for (const auto &ex : tree.exclude_dirs) {
        if (filename == ex) {
          excluded = true;
          break;
        }
      }
      if (excluded) continue;

      if (entry.is_dir) {
        _OpenDir(tree, my_id, std::move(entry.path));
      } else {
        _AddNode(tree, my_id, std::move(entry.path), false);
      }
    }
  } catch (const std::exception &e) {
    Doctor::LogError("Failed listing directory %s: %s", std::string(path).c_str(), e.what());
  }

  return my_id;
}

FileTree::FileTree(std::string_view path, std::vector<std::string> excludes)
{
  this->root_path = std::string(path);
  this->exclude_dirs = std::move(excludes);
  root = _OpenDir(*this, 0, path);
  if (auto *r = GetRoot()) {
    r->is_open = true;
  }
  Doctor::LogInfo("Indexing finished: %d entries", (int)nodes.size());
}

auto FileTree::GetRoot() -> Node*
{
  return _GetNode(*this, this->root);
}

auto FileTree::GetChild(FileTree::Node &node) -> Node*
{
  return _GetNode(*this, node.first_child);
}

auto FileTree::GetSibling(FileTree::Node &node) -> Node*
{
  return _GetNode(*this, node.next_sibling);
}

auto FileTree::Refresh() -> void
{
  std::vector<std::string> open_paths;
  for (const auto &n : nodes) {
    if (n.is_directory && n.is_open) {
      open_paths.push_back(n.path.string());
    }
  }

  nodes.clear();
  root = _OpenDir(*this, 0, root_path);

  for (auto &n : nodes) {
    if (n.is_directory) {
      std::string s = n.path.string();
      for (const auto &op : open_paths) {
        if (s == op) {
          n.is_open = true;
          break;
        }
      }
    }
  }
}

auto FileTree::MovePath(std::string_view src, std::string_view dst_dir) -> bool
{
  try {
    std::filesystem::path src_path(src);
    std::filesystem::path dst_dir_path(dst_dir);

    if (!std::filesystem::exists(src_path) || !std::filesystem::exists(dst_dir_path)) {
      return false;
    }

    std::filesystem::path target_path = dst_dir_path / src_path.filename();
    if (target_path == src_path) {
      return false;
    }

    std::filesystem::rename(src_path, target_path);
    Refresh();
    return true;
  } catch (const std::exception &e) {
    Doctor::LogInfo("MovePath error: %s", e.what());
    return false;
  }
}