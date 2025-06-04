#ifndef REDACTOR_FILE_TREE_HPP
#define REDACTOR_FILE_TREE_HPP

#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"

struct file_tree
{
    struct node 
    {
        Str Name;
        Str Path;
        bool IsDirectory;
        bool IsOpen;
        node *Parent;
        node *FirstChild;
        node *NextSibling;
    };

    StrBuf str_buf;
    node *NodeList;
    UZ NodeCount;
    node *Root;
    
    static file_tree Open(Str Path);
    void Close();
};

#endif

