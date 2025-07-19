#include "FileTree.hpp"
#include "Basics/FS.hpp"
#include "Doctor/Doctor.hpp"
#include <cassert>

static
auto _GetNode(FileTree &tree, FileTree::ID id) -> FileTree::Node*
{
  if (id == 0 || id > tree.nodes.size())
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

  std::vector<FS::Entry> list = FS::ListDir(path);
  for (auto &entry : list) {
    FileTree::ID node;
    
    if (entry.is_dir) {
      _OpenDir(tree, my_id, std::move(entry.path));
    } else {
      _AddNode(tree, my_id, std::move(entry.path), false);
    }
  }

  return my_id;
}

FileTree::FileTree(std::string_view path)
{
  root = _OpenDir(*this, 0, path);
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