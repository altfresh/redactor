// GameEngine unity build — includes all .cpp files except SokolImpl.cpp
// (which defines SOKOL_IMPL/STB_IMAGE_IMPLEMENTATION and must be a separate TU).

#include "GameViewport.cpp"

// Core
#include "Core/alloc/allocator.cpp"
#include "Core/alloc/arena.cpp"
#include "Core/math/coordinates.cpp"
#include "Core/math/point_intersect.cpp"
#include "Core/math/superellipse.cpp"
#include "Core/memory/serial_mem.cpp"
#include "Core/text_editing/text_editing.cpp"

// Filesystem
#include "Fs/file_buffer.cpp"

// Rendering
#include "Rendering/2d/generate_mesh.cpp"
#include "Rendering/3d/camera.cpp"
#include "Rendering/3d/model.cpp"
#include "Rendering/3d/pbr.cpp"
#include "Rendering/mesh_generator.cpp"
#include "Rendering/render_buffer.cpp"
#include "Rendering/resource_spec.cpp"
#include "Rendering/texture.cpp"

// Scene
#include "Scene/basic_tilemap.cpp"
#include "Scene/dispatcher.cpp"
#include "Scene/physics.cpp"
#include "Scene/render_world.cpp"
#include "Scene/script.cpp"
#include "Scene/space.cpp"
#include "Scene/world.cpp"
#include "Scene/world_file.cpp"

// GenObj
#include "GenObj/bounds.cpp"
#include "GenObj/building.cpp"
#include "GenObj/deleter.cpp"
#include "GenObj/generator.cpp"
#include "GenObj/grid.cpp"
#include "GenObj/ground.cpp"
#include "GenObj/player.cpp"
#include "GenObj/render.cpp"
#include "GenObj/road.cpp"
#include "GenObj/tree.cpp"
#include "GenObj/wall.cpp"

// Resources
#include "Resources/resources.cpp"

// Misc
#include "SgTricks.cpp"
#include "Util.cpp"
