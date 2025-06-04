#include "ResourcePack.hpp"
#include <SDL3_image/SDL_image.h>
#include <stdio.h>

#define MAX_FILES 1024

static void InitResourcePack(resource_pack *Pack)
{
    Pack->StrBuf = StrBuf::Create(1<<16);
    Pack->Files = (resource_pack_file *)malloc(MAX_FILES * sizeof(resource_pack_file));
    Pack->FileCount = 0;
}

static void AddFileToPack(resource_pack *Pack, resource_pack_file File)
{
    if (Pack->FileCount >= MAX_FILES)
    {
        return;
    }

    File.Hash = Fnv64::HashStr(Fnv64::HashInit(), File.ID);
    Pack->Files[Pack->FileCount++] = File;
}

static void DisplayLoadErrorAndExit()
{
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to load resource: %s", SDL_GetError());
    exit(1);
}

static void *GetFileFromPack(resource_pack *Pack, Str ID, resource_pack_file::type Type)
{
    U64 Hash = Fnv64::HashStr(Fnv64::HashInit(), ID);
    for (UZ i = 0; i < Pack->FileCount; i++)
    {
        resource_pack_file *File = &Pack->Files[i];
        if (File->Hash == Hash && File->Type == Type)
        {
            return File->Data;
        }
    }
    return nullptr;
}

resource_loader resource_loader::Create()
{
    resource_loader Loader = {};
    InitResourcePack(&Loader.Pack);
    return Loader;
}

void resource_loader::Destroy()
{
    for (UZ i = 0; i < Pack.FileCount; i++)
    {
        resource_pack_file *File = &Pack.Files[i];
        switch (File->Type)
        {
        case resource_pack_file::type::None:
            break;
        case resource_pack_file::type::Image:
            {
                resource_image *Image = (resource_image*)File->Data;
                // Original image
                if (!Image->Trim)
                {
                    SDL_DestroyTexture(Image->Texture);
                }
                
                free(Image);
            }
            break;
        case resource_pack_file::type::Font:
            TTF_CloseFont((TTF_Font *)File->Data);
            break;
        }
    }
}

void resource_loader::AddImage(ConstCStr ID, ConstCStr Path)
{
    resource_pack_file File = {};
    File.Type = resource_pack_file::type::Image;
    File.ID = Pack.StrBuf.AddCstr(ID);
    File.Path = Pack.StrBuf.AddCstr(Path);
    AddFileToPack(&Pack, File);
}
    
void resource_loader::AddSubImage(ConstCStr ID, ConstCStr Ref_ID, rect ClipRect)
{
    resource_pack_file File = {};
    File.Type = resource_pack_file::type::Image;
    File.ID = Pack.StrBuf.AddCstr(ID);
    File.IsSubImage = true;
    File.Ref_ID = Pack.StrBuf.AddCstr(Ref_ID);
    File.ClipRect = ClipRect;
    AddFileToPack(&Pack, File);
}

void resource_loader::AddFont(ConstCStr ID, ConstCStr Path, F32 Size)
{
    resource_pack_file File = {};
    File.Type = resource_pack_file::type::Font;
    File.ID = Pack.StrBuf.AddCstr(ID);
    File.Path = Pack.StrBuf.AddCstr(Path);
    File.Size = Size;
    AddFileToPack(&Pack, File);
}

void resource_loader::Load(SDL_Renderer *Renderer)
{
    for (UZ i = 0; i < Pack.FileCount; i++)
    {
        resource_pack_file *File = &Pack.Files[i];
        switch (File->Type)
        {
        case resource_pack_file::type::None:
            break;
        case resource_pack_file::type::Image:
            {
                resource_image *Image = (resource_image*)malloc(sizeof(resource_image));
                *Image = {};
                if (File->IsSubImage)
                {
                    Image->Texture = Pack.GetImage(File->Ref_ID)->Texture;
                    Image->Trim = true;
                    Image->ClipRect = File->ClipRect;
                    File->Data = Image;
                }
                else
                {
                    Image->Texture = IMG_LoadTexture(Renderer, (char*)File->Path.data);
                    if (Image->Texture)
                    {
                        File->Data = Image;
                    }
                }
            }
            break;
        case resource_pack_file::type::Font:
            File->Data = TTF_OpenFont((char*)File->Path.data, (int)File->Size);
            break;
        }

        if (!File->Data)
        {
            DisplayLoadErrorAndExit();
        }
    }
}

resource_image *resource_pack::GetImage(Str ID)
{
    return (resource_image *)GetFileFromPack(this, ID, resource_pack_file::type::Image);
}

TTF_Font *resource_pack::GetFont(Str ID)
{
    return (TTF_Font *)GetFileFromPack(this, ID, resource_pack_file::type::Font);
}
