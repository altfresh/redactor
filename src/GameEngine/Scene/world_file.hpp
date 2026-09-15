#pragma once

#include "GameEngine/Scene/dispatcher.hpp"
struct WorldFile
{
    static void spy(const char *path);
    static void save(const char *path, Dispatcher &dispatcher);
    static Dispatcher load(const char *path);
};
