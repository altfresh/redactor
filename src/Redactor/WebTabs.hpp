#pragma once
#include <SDL3/SDL.h>
#include <string_view>

struct RedactorApp;
struct RedactorWindow;
struct UiBuilder;
struct Editor;

// Web tabs: a page rendered by the redactor-web helper (see WebPageView).

// Opens `url` in a new tab; an empty url opens a blank tab with the address bar focused.
void OpenWebTab(RedactorWindow &window, std::string_view url);
// The back/forward/reload buttons and the address bar above a web tab's page.
void PutWebToolbar(RedactorWindow &window, UiBuilder &ui, Editor &editor);
// The focused web tab's address bar, while it is being typed in.
bool WebAddressHasKeys(RedactorWindow &window);
// Keys for that address bar: Enter loads, Escape gives up. True if used.
bool WebTabHandleEvent(RedactorWindow &window, SDL_Event &event);
// The mouse cursor the page under the mouse asks for, or nullptr.
SDL_Cursor *WebTabCursor(RedactorWindow &window, Editor &editor);
void RegisterWebCommands(RedactorApp &app);
