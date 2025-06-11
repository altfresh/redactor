#ifndef REDACTOR_FILE_TREE_HPP
#define REDACTOR_FILE_TREE_HPP

#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"

struct FileTree
{
  struct Node 
  {
    Str name;
    Str path;
    bool is_directory;
    bool is_open;
    Node *parent;
    Node *first_child;
    Node *next_sibling;
  };

  StrBuf str_buf;
  Node *node_list;
  UZ node_count;
  Node *root;
  
  static FileTree Open(Str Path);
  void Close();
};

#endif

