#include "FileTree.hpp"
#include "FS.hpp"
#include <assert.h>

FileTree::node *_AllocNode(FileTree *tree)
{
  if (tree->node_count >= 1024) {
    assert(false && "Node list is full");
  }

  return &tree->node_list[tree->node_count++];
}

FileTree::node *_AddNode(FileTree *tree, Str path, bool IsDirectory)
{
  FileTree::node *node = _AllocNode(tree);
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
  node->Name = {node->path.data+last_slash+1, node->path.size-last_slash-1};
  node->IsDirectory = IsDirectory;
  return node;
}

FileTree::node *_OpenDir(FileTree *tree, Str path)
{
  FsEntryList list = FS_ListDir(path);
  FileTree::node *parent = _AddNode(tree, path, true);
  FileTree::node *current = parent->first_child;
  for (UZ i = 0; i < list.count; i++) {
    FileTree::node *Node;
    
    if (list.entries[i].is_dir) {
      Node = _OpenDir(tree, Str::FromCStr(list.entries[i].path));
    } else {
      Node = _AddNode(tree, Str::FromCStr(list.entries[i].path), list.entries[i].is_dir);
    }

    if (parent->first_child == nullptr) {
      parent->first_child = Node;
    } else {
      current->NextSibling = Node;
    }
    current = Node;
  }
  return parent;
}

FileTree FileTree::Open(Str Path)
{
  FileTree tree = {};
  tree.str_buf = StrBuf::Create(1<<17);
  tree.node_count = 0;
  tree.node_list = (node*)malloc(sizeof(node) * 1024);
  tree.root = _OpenDir(&tree, Path);
  return tree;
}

void FileTree::Close()
{
  free(node_list);
  str_buf.Destroy();
}
