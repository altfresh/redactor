#pragma once
#include "GameEngine/Rendering/3d/pbr.hpp"
#include "generator.hpp"

struct GenResources
{
    Model box;
    Model box_shaded;
};

void genobj_render_object(Renderer &renderer, const GenResources &resources,
                          const GeneratedObject &object,
                          Matrix4 matrix = Matrix4::identity());
