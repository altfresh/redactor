#ifndef REDACTOR_FILE_TREE_HPP
#define REDACTOR_FILE_TREE_HPP

#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"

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

    strbuf StrBuf;
    node *NodeList;
    usz NodeCount;
    node *Root;
    
    static file_tree Open(str Path);
    void Close();
};

#endif

