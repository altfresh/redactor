#pragma once
#include "GameEngine/Core/storage/table.hpp"
#include "GameEngine/Rendering/3d/model.hpp"
#include "GameEngine/Rendering/texture.hpp"

struct SpecModel
{
    const char *name;
    Model model;
    bool if_editor_only;
};

struct SpecTile
{
    const char *name;
    TableId model_id;
    bool if_obstacle;
    int rotation;
};

struct ResourceSpec
{
    Texture tileset;
    Table<SpecModel> models;
    Table<SpecTile> tiles;

    TableId find_model_by_name(const char *name);
    TableId find_tile_by_name(const char *name);
    void deinit();
};
