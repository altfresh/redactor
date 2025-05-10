#ifndef REDACTOR_FILE_TREE_HPP
#define REDACTOR_FILE_TREE_HPP

#include "Basics/Defines.hpp"
#include "Basics/StringBuf.hpp"

struct file_tree
{
    struct node 
    {
        str Name;
        str Path;
        bool IsDirectory;
        bool IsOpen;
        node *Parent;
        node *FirstChild;
        node *NextSibling;
    };

    stringbuf StrBuf;
    node *NodeList;
    usz NodeCount;
    node *Root;
    
    static file_tree Open(str Path);
    void Close();
};

#endif

