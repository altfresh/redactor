#ifndef REDACTOR_RESOURCE_PACK_HPP
#define REDACTOR_RESOURCE_PACK_HPP

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"
#include "Basics/Fnv64.hpp"

struct resource_pack_file 
{
    enum class type
    {
        None,
        Image,
        Font,
    };

    bool IsSubImage;
    rect ClipRect;
    type Type;
    Str ID;
    Str Ref_ID;
    Str Path;
    F32 Size;
    U64 Hash;
    void *Data;
};

struct resource_image
{
    SDL_Texture *Texture;
    bool Trim;
    rect ClipRect;
};

struct resource_pack
{
    StrBuf StrBuf;
    resource_pack_file *Files;
    UZ FileCount;

    TTF_Font *GetFont(Str ID);
    resource_image *GetImage(Str ID);
};

struct resource_loader
{
    resource_pack Pack;

    static resource_loader Create();
    void Destroy();

    void AddImage(ConstCStr ID, ConstCStr Path);
    void AddSubImage(ConstCStr ID, ConstCStr Ref_ID, rect ClipRect);
    void AddFont(ConstCStr ID, ConstCStr Path, F32 Size);

    void Load(SDL_Renderer *Renderer);
};

#endif
