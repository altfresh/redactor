#ifndef REDACTOR_RESOURCE_PACK_HPP
#define REDACTOR_RESOURCE_PACK_HPP

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include "Basics/Defines.hpp"
#include "Basics/StringBuf.hpp"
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
    str ID;
    str Ref_ID;
    str Path;
    f32 Size;
    u64 Hash;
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
    stringbuf StrBuf;
    resource_pack_file *Files;
    usz FileCount;

    TTF_Font *GetFont(str ID);
    resource_image *GetImage(str ID);
};

struct resource_loader
{
    resource_pack Pack;

    static resource_loader Create();
    void Destroy();

    void AddImage(const_cstr ID, const_cstr Path);
    void AddSubImage(const_cstr ID, const_cstr Ref_ID, rect ClipRect);
    void AddFont(const_cstr ID, const_cstr Path, f32 Size);

    void Load(SDL_Renderer *Renderer);
};

#endif
