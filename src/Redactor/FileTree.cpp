#include "FileTree.hpp"
#include "FS.hpp"
#include <assert.h>

file_tree::node *_AllocNode(file_tree *Tree)
{
    if (Tree->NodeCount >= 1024)
    {
        assert(false && "Node list is full");
    }

    return &Tree->NodeList[Tree->NodeCount++];
}

file_tree::node *_AddNode(file_tree *Tree, Str Path, bool IsDirectory)
{
    file_tree::node *Node = _AllocNode(Tree);
    *Node = {};
    Node->Path = Tree->str_buf.AddStr(Path);
    int LastSlash = 0;
    #ifdef _WIN32
        for (UZ i = 0; i < Node->Path.size; i++)
        {
            if (Node->Path.data[i] == '\\')
            {
                Node->Path.data[i] = '/';
            }
        }
    #endif
    for (UZ i = 0; i < Node->Path.size; i++)
    {
        if (Node->Path.data[i] == '/')
        {
            LastSlash = i;
        }
    }
    Node->Name = {Node->Path.data+LastSlash+1, Node->Path.size-LastSlash-1};
    Node->IsDirectory = IsDirectory;
    return Node;
}

file_tree::node *_OpenDir(file_tree *Tree, Str Path)
{
    fs_entry_list List = FS_ListDir((char*)Path.data);
    file_tree::node *Parent = _AddNode(Tree, Path, true);
    file_tree::node *Current = Parent->FirstChild;
    for (UZ i = 0; i < List.Count; i++)
    {
        file_tree::node *Node;
        
        if (List.Entries[i].IsDirectory)
        {
            Node = _OpenDir(Tree, Str::FromCStr(List.Entries[i].Path));
        }
        else
        {
            Node = _AddNode(Tree, Str::FromCStr(List.Entries[i].Path), List.Entries[i].IsDirectory);
        }

        if (Parent->FirstChild == nullptr)
        {
            Parent->FirstChild = Node;
        }
        else
        {
            Current->NextSibling = Node;
        }
        Current = Node;
    }
    return Parent;
}

file_tree file_tree::Open(Str Path)
{
    file_tree Tree = {};
    Tree.str_buf = StrBuf::Create(1<<17);
    Tree.NodeCount = 0;
    Tree.NodeList = (node*)malloc(sizeof(node) * 1024);
    Tree.Root = _OpenDir(&Tree, Path);
    return Tree;
}

void file_tree::Close()
{
    free(NodeList);
    str_buf.Destroy();
}
