#ifndef     REDACTOR_SHORTCUT_HPP
#define     REDACTOR_SHORTCUT_HPP

#include "Basics/StrBuf.hpp"
#include "SDL3/SDL_keycode.h"
#include "Basics/Vec.hpp"
#include <functional>

enum class keymod
{
    CTRL,
    SHIFT,
    ALT,
    _COUNT
};

struct shortcut_def
{
    SDL_Keymod  Modifier;
    SDL_Keycode KeyCode;
    str         Command;
};

struct shortcut_map
{
    strbuf StrBuf;
    vec<shortcut_def> List;
};

struct shortcut_handler
{
    shortcut_map Map;
    bool Mod[(int)keymod::_COUNT];
    vec<str> CommandQueue;

    static shortcut_handler Create();
    void Destroy();
    void Register(SDL_Keymod Modifier, SDL_Keycode KeyCode, str Command);
    bool Event(SDL_Event Event);
    void Drain(std::function<void(str)> Callback);
};

#endif //   REDACTOR_SHORTCUT_HPP