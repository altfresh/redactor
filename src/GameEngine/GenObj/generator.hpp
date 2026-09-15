#pragma once
#include "GameEngine/Core/math/math.hpp"
#include "GameEngine/Rendering/color.hpp"

enum
{
    COMPONENT_COUNT = 128
};

struct GeneratedObjectComponent
{
    Box3 box;
    Color color;
    bool shaded;
};

struct GeneratedObject
{
    GeneratedObjectComponent components[COMPONENT_COUNT];
    size_t num_components;

    void push(GeneratedObjectComponent);
    void push_colored_box(Box3 box, Color color, bool shaded = false);
};
