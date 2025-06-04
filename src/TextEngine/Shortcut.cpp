#include "Shortcut.hpp"
#include "Basics/StrBuf.hpp"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_keycode.h"

#define DEFAULT_STRBUF_CAPACITY 0x8000

keymod KeyCodeToKeyMod(SDL_Keycode KeyCode)
{
    keymod KeyMod = keymod::_COUNT;

    switch (KeyCode) {
    case SDLK_LCTRL:
    case SDLK_RCTRL:  KeyMod = keymod::CTRL; break;
    case SDLK_LSHIFT:
    case SDLK_RSHIFT: KeyMod = keymod::SHIFT; break;  
    case SDLK_LALT:
    case SDLK_RALT: KeyMod = keymod::SHIFT; break;
    }

    return KeyMod;
}

bool IsAnyKeyMod(bool Mod[(int)keymod::_COUNT])
{
    for (int I = 0; I < (int)keymod::_COUNT; I++)
        if (Mod[I])
            return true;

    return false;
}

shortcut_handler shortcut_handler::Create()
{
    shortcut_handler Handler    = {};
    Handler.CommandQueue        = Vec<Str>::Create();
    Handler.Map.List            = Vec<shortcut_def>::Create();
    Handler.Map.StrBuf          = StrBuf::Create(DEFAULT_STRBUF_CAPACITY);
    return Handler;
}

void shortcut_handler::Destroy()
{
    this->CommandQueue.Destroy();
    this->Map.List.Destroy();
    this->Map.StrBuf.Destroy();
}

void shortcut_handler::Register(SDL_Keymod Modifier, SDL_Keycode KeyCode, Str Command)
{

}

bool shortcut_handler::Event(SDL_Event Event)
{
    if (Event.type == SDL_EVENT_KEY_DOWN || Event.type == SDL_EVENT_KEY_UP) {
        keymod KeyMod = KeyCodeToKeyMod(Event.key.key);

        if (KeyMod != keymod::_COUNT) {
            this->Mod[(int)KeyMod] = Event.type == SDL_EVENT_KEY_DOWN || Event.type == SDL_EVENT_KEY_UP;
            return true;
        } else {
            return IsAnyKeyMod(this->Mod);
        }
    }

    return false;
}

void shortcut_handler::Drain(Closure<void(Str)> Callback)
{

}

