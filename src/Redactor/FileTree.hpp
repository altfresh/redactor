#ifndef REDACTOR_FILE_TREE_HPP
#define REDACTOR_FILE_TREE_HPP

#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"

struct FileTree
{
  struct node 
  {
    Str Name;
    Str path;
    bool IsDirectory;
    bool IsOpen;
    node *Parent;
    node *first_child;
    node *NextSibling;
  };

  StrBuf str_buf;
  node *node_list;
  UZ node_count;
  node *root;
  
  static FileTree Open(Str Path);
  void Close();
};

#endif

