// SokolImpl.cpp — Defines implementations for Sokol, stb_image, and cgltf.
// This file must be compiled as a separate translation unit (NOT included in _amalgam.cpp).

#define SOKOL_IMPL
#define SOKOL_GLCORE
#include "sokol/sokol_gfx.h"
#include "sokol/sokol_log.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"

#define CGLTF_IMPLEMENTATION
#include "cgltf/cgltf.h"
