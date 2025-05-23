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

file_tree::node *_AddNode(file_tree *Tree, str Path, bool IsDirectory)
{
    file_tree::node *Node = _AllocNode(Tree);
    *Node = {};
    Node->Path = Tree->StrBuf.AddStr(Path);
    int LastSlash = 0;
    #ifdef _WIN32
        for (usz i = 0; i < Node->Path.Size; i++)
        {
            if (Node->Path.Data[i] == '\\')
            {
                Node->Path.Data[i] = '/';
            }
        }
    #endif
    for (usz i = 0; i < Node->Path.Size; i++)
    {
        if (Node->Path.Data[i] == '/')
        {
            LastSlash = i;
        }
    }
    Node->Name = {Node->Path.Data+LastSlash+1, Node->Path.Size-LastSlash-1};
    Node->IsDirectory = IsDirectory;
    return Node;
}

file_tree::node *_OpenDir(file_tree *Tree, str Path)
{
    fs_entry_list List = FS_ListDir((char*)Path.Data);
    file_tree::node *Parent = _AddNode(Tree, Path, true);
    file_tree::node *Current = Parent->FirstChild;
    for (usz i = 0; i < List.Count; i++)
    {
        file_tree::node *Node;
        
        if (List.Entries[i].IsDirectory)
        {
            Node = _OpenDir(Tree, str::FromCStr(List.Entries[i].Path));
        }
        else
        {
            Node = _AddNode(Tree, str::FromCStr(List.Entries[i].Path), List.Entries[i].IsDirectory);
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

file_tree file_tree::Open(str Path)
{
    file_tree Tree = {};
    Tree.StrBuf = strbuf::Create(1<<17);
    Tree.NodeCount = 0;
    Tree.NodeList = (node*)malloc(sizeof(node) * 1024);
    Tree.Root = _OpenDir(&Tree, Path);
    return Tree;
}

void file_tree::Close()
{
    free(NodeList);
    StrBuf.Destroy();
}
