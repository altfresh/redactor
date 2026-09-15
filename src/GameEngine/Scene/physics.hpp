#pragma once

#include "GameEngine/Core/math/math.hpp"
#include "GameEngine/Core/storage/table.hpp"

struct PhysicsBody
{
    Rect area;
    bool solid;
    bool dynamic;
    void *userdata;
};

struct PhysicsManifold
{
    TableId first;
    TableId second;
};

struct PhysicsManifolds
{
    Table<PhysicsManifold> manifolds;
};

struct PhysicsWorld
{
    Table<PhysicsBody> bodies;

    PhysicsManifolds detect_collisions();
    void resolve_physics(PhysicsManifolds &manifolds);
};
