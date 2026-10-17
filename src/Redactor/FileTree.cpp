#include "FileTree.hpp"
#include "Basics/FS.hpp"
#include "Doctor/Doctor.hpp"
#include <algorithm>
#include <cassert>
#include <cctype>
#include <tuple>
#include <unordered_set>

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
auto _AddNode(FileTree &tree, FileTree::ID parent, std::filesystem::path path, bool is_directory, bool is_symlink = false) -> FileTree::ID
{
  FileTree::Node node = {
    .path = std::filesystem::absolute(path),
    .is_directory = is_directory,
    .is_open = false,
    .is_ignored = false,
    .is_symlink = is_symlink,
    .children_populated = !is_directory,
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
  if (auto *n = _GetNode(tree, my_id)) {
    n->children_populated = true;
  }

  try {
    std::vector<FS::Entry> list = FS::ListDir(path);
    // Folders first, then by name ignoring case, so a new file lands where
    // it's expected rather than wherever the filesystem lists it.
    auto key = [](const FS::Entry &e) {
      std::string name = std::filesystem::path(e.path).filename().string();
      std::string folded = name;
      for (char &c : folded) c = (char)std::tolower((unsigned char)c);
      return std::tuple(!e.is_dir, folded, name);
    };
    std::sort(list.begin(), list.end(), [&](const FS::Entry &a, const FS::Entry &b) { return key(a) < key(b); });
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
        if (entry.is_symlink) {
          _AddNode(tree, my_id, std::move(entry.path), true, /*is_symlink=*/true);
        } else {
          _OpenDir(tree, my_id, std::move(entry.path));
        }
      } else {
        _AddNode(tree, my_id, std::move(entry.path), false, entry.is_symlink);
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

auto FileTree::GetNode(FileTree::ID id) -> Node*
{
  return _GetNode(*this, id);
}

auto FileTree::PopulateChildren(FileTree::ID parent_id) -> void
{
  Node *parent = _GetNode(*this, parent_id);
  if (!parent || !parent->is_directory || parent->children_populated) {
    return;
  }

  parent->children_populated = true;

  // Cycle check: verify whether parent resolves to an ancestor's canonical path
  std::error_code ec;
  auto parent_canon = std::filesystem::canonical(parent->path, ec);
  if (ec) {
    Doctor::LogWarning("Cannot resolve canonical path for %s: %s", parent->path.string().c_str(), ec.message().c_str());
    return;
  }

  ID cur_anc = parent->parent;
  while (cur_anc != 0) {
    Node *anc = _GetNode(*this, cur_anc);
    if (!anc) break;
    std::error_code a_ec;
    auto anc_canon = std::filesystem::canonical(anc->path, a_ec);
    if (!a_ec && (anc_canon == parent_canon || std::filesystem::equivalent(parent_canon, anc_canon, a_ec))) {
      Doctor::LogWarning("Cycle detected in file tree: %s loops to ancestor %s", parent->path.string().c_str(), anc->path.string().c_str());
      return;
    }
    cur_anc = anc->parent;
  }

  try {
    std::vector<FS::Entry> list = FS::ListDir(parent->path.string());
    auto key = [](const FS::Entry &e) {
      std::string name = std::filesystem::path(e.path).filename().string();
      std::string folded = name;
      for (char &c : folded) c = (char)std::tolower((unsigned char)c);
      return std::tuple(!e.is_dir, folded, name);
    };
    std::sort(list.begin(), list.end(), [&](const FS::Entry &a, const FS::Entry &b) { return key(a) < key(b); });
    for (auto &entry : list) {
      bool excluded = false;
      std::string filename = std::filesystem::path(entry.path).filename().string();
      for (const auto &ex : this->exclude_dirs) {
        if (filename == ex) {
          excluded = true;
          break;
        }
      }
      if (excluded) continue;

      _AddNode(*this, parent_id, std::move(entry.path), entry.is_dir, entry.is_symlink);
    }
  } catch (const std::exception &e) {
    Doctor::LogError("Failed listing directory %s: %s", parent->path.string().c_str(), e.what());
  }
}

auto FileTree::Refresh() -> void
{
  std::unordered_set<std::string> open_paths;
  for (const auto &n : nodes) {
    if (n.is_directory && n.is_open) {
      open_paths.insert(n.path.string());
    }
  }

  nodes.clear();
  root = _OpenDir(*this, 0, root_path);

  for (size_t i = 0; i < nodes.size(); ++i) {
    if (nodes[i].is_directory && open_paths.contains(nodes[i].path.string())) {
      nodes[i].is_open = true;
      if (!nodes[i].children_populated) {
        PopulateChildren((ID)(i + 1));
      }
    }
  }
}

// Absolute, normalized, and without a trailing separator, so parent_path()
// and filename() mean the same thing for "dir" and "dir/".
static auto _Normalize(std::string_view path) -> std::filesystem::path
{
  std::error_code ec;
  std::filesystem::path p = std::filesystem::absolute(path, ec).lexically_normal();
  if (!p.has_filename()) p = p.parent_path();
  return p;
}

// Why a new name can't be used in a folder, or "": it must be a name, not a
// path, and nothing there may have it already.
static auto _NameError(const std::filesystem::path &dir, std::string_view name) -> std::string
{
  std::string n(name);
  if (n.empty() || n == "." || n == ".." || std::filesystem::path(n).filename().string() != n) {
    return "\"" + n + "\" isn't a valid name";
  }
  std::error_code ec;
  if (std::filesystem::exists(dir / n, ec)) {
    return n + " already exists";
  }
  return "";
}

// Whether `inner` is `outer` or inside it; both normalized.
static auto _IsWithin(const std::filesystem::path &inner, const std::filesystem::path &outer) -> bool
{
  std::filesystem::path rel = inner.lexically_relative(outer);
  return !rel.empty() && *rel.begin() != "..";
}

auto FileTree::TargetDir(std::string_view path) -> std::string
{
  std::filesystem::path p = _Normalize(path);
  return FS::IsDir(p.string()) ? p.string() : p.parent_path().string();
}

auto FileTree::NewFile(std::string_view dir, std::string_view name) -> OpResult
{
  std::filesystem::path to_dir = _Normalize(dir);
  if (std::string error = _NameError(to_dir, name); !error.empty()) {
    return {.error = error};
  }
  std::string path = (to_dir / name).string();
  if (!FS::WriteRawFile(path, {})) {
    return {.error = "Could not create " + path};
  }
  return {.path = path};
}

auto FileTree::NewFolder(std::string_view dir, std::string_view name) -> OpResult
{
  std::filesystem::path to_dir = _Normalize(dir);
  if (std::string error = _NameError(to_dir, name); !error.empty()) {
    return {.error = error};
  }
  std::filesystem::path path = to_dir / name;
  std::error_code ec;
  if (!std::filesystem::create_directory(path, ec) || ec) {
    return {.error = ec ? ec.message() : ("Could not create " + path.string())};
  }
  return {.path = path.string()};
}

auto FileTree::Rename(std::string_view path, std::string_view new_name) -> OpResult
{
  std::filesystem::path from = _Normalize(path);
  if (from.filename().string() == new_name) {
    return {.path = from.string()};
  }
  if (std::string error = _NameError(from.parent_path(), new_name); !error.empty()) {
    return {.error = error};  // rename() would silently replace an existing one
  }
  std::filesystem::path to = from.parent_path() / new_name;
  std::error_code ec;
  std::filesystem::rename(from, to, ec);
  if (ec) {
    return {.error = ec.message()};
  }
  return {.path = to.string()};
}

auto FileTree::Copy(std::string_view src, std::string_view dst_dir) -> OpResult
{
  std::filesystem::path from = _Normalize(src);
  std::filesystem::path to_dir = _Normalize(dst_dir);
  std::error_code ec;
  bool from_exists = std::filesystem::exists(from, ec) || std::filesystem::is_symlink(std::filesystem::symlink_status(from, ec));
  if (!from_exists) {
    return {.error = from.filename().string() + " no longer exists"};
  }
  if (_IsWithin(to_dir, from)) {
    return {.error = "Can't copy a folder into itself"};
  }
  if (std::string error = _NameError(to_dir, from.filename().string()); !error.empty()) {
    return {.error = error};
  }
  std::filesystem::path to = to_dir / from.filename();
  std::filesystem::copy(from, to, std::filesystem::copy_options::recursive, ec);
  if (ec) {
    return {.error = ec.message()};
  }
  return {.path = to.string()};
}

auto FileTree::CanMove(std::string_view src, std::string_view dst_dir) -> bool
{
  std::error_code ec;
  std::filesystem::path from = _Normalize(src);
  std::filesystem::path to_dir = _Normalize(dst_dir);
  bool from_exists = std::filesystem::exists(from, ec) || std::filesystem::is_symlink(std::filesystem::symlink_status(from, ec));
  if (!from_exists || !std::filesystem::is_directory(to_dir, ec)) return false;
  if (to_dir == from.parent_path()) return false;

  if (_IsWithin(to_dir, from)) return false;  // into itself or one of its subfolders

  // rename() would silently replace an existing file of the same name.
  return !std::filesystem::exists(to_dir / from.filename(), ec);
}

auto FileTree::Move(std::string_view src, std::string_view dst_dir) -> OpResult
{
  std::filesystem::path from = _Normalize(src);
  if (!CanMove(src, dst_dir)) {
    return {.error = "Couldn't move " + from.filename().string() + " to " + std::string(dst_dir)};
  }
  std::filesystem::path to = _Normalize(dst_dir) / from.filename();
  std::error_code ec;
  std::filesystem::rename(from, to, ec);
  if (ec) {
    return {.error = ec.message()};
  }
  return {.path = to.string()};
}

auto FileTree::Remove(std::string_view path) -> OpResult
{
  std::error_code ec;
  std::filesystem::remove_all(_Normalize(path), ec);
  if (ec) {
    return {.error = ec.message()};
  }
  return {};
}
