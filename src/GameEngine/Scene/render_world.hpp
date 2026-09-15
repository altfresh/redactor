#pragma once

#include "GameEngine/GenObj/render.hpp"
#include "GameEngine/Rendering/3d/pbr.hpp"
#include "GameEngine/Rendering/resource_spec.hpp"
#include "world.hpp"

GenResources get_genres(ResourceSpec &resources);
void render_place(Place &place, Renderer &renderer, ResourceSpec &resources);
