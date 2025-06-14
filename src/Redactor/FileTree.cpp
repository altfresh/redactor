#include "FileTree.hpp"
#include "FS.hpp"
#include <assert.h>

FileTree::Node *_AllocNode(FileTree *tree)
{
  if (tree->node_count >= 1024) {
    assert(false && "Node list is full");
  }

  return &tree->node_list[tree->node_count++];
}

FileTree::Node *_AddNode(FileTree *tree, Str path, bool IsDirectory)
{
  FileTree::Node *node = _AllocNode(tree);
  *node = {};
  node->path = tree->str_buf.AddStr(path);
  int last_slash = 0;
  #ifdef _WIN32
  for (UZ i = 0; i < node->path.size; i++)
    if (node->path.data[i] == '\\')
      node->path.data[i] = '/';
  #endif
  for (UZ i = 0; i < node->path.size; i++)
    if (node->path.data[i] == '/')
      last_slash = i;
  node->name = {node->path.data+last_slash+1, node->path.size-last_slash-1};
  node->is_directory = IsDirectory;
  return node;
}

FileTree::Node *_OpenDir(FileTree *tree, Str path)
{
  FsEntryList list = FS_ListDir(path);
  FileTree::Node *parent = _AddNode(tree, path, true);
  FileTree::Node *current = parent->first_child;
  for (UZ i = 0; i < list.count; i++) {
    FileTree::Node *node;
    
    if (list.entries[i].is_dir) {
      node = _OpenDir(tree, Str::FromCStr(list.entries[i].path));
    } else {
      node = _AddNode(tree, Str::FromCStr(list.entries[i].path), list.entries[i].is_dir);
    }

    if (parent->first_child == nullptr) {
      parent->first_child = node;
    } else {
      current->next_sibling = node;
    }
    current = node;
  }
  return parent;
}

FileTree FileTree::Open(Str path)
{
  FileTree tree = {};
  tree.str_buf = StrBuf::Create(1<<17);
  tree.node_count = 0;
  tree.node_list = (Node*)malloc(sizeof(Node) * 1024);
  tree.root = _OpenDir(&tree, path);
  return tree;
}

void FileTree::Close()
{
  free(node_list);
  str_buf.Destroy();
}
