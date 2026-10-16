#pragma once

#include "Basics/Types.hpp"

#include <SDL3/SDL_events.h>
#include <string>

struct RedactorApp;
struct RedactorWindow;

// The Agent panel as a feature that can be switched off (Config::agent_enabled).
// Core code goes through these instead of reaching for the AgentView: while
// the feature is off they do nothing, and they never create a session
// themselves. `--agent` mode counts as on for that run.

bool AgentEnabled(const RedactorApp &app);

// Per frame: advances the sessions' clients.
void AgentTick(RedactorWindow &window);

// Whether the prompt box has the keyboard.
bool AgentWantsKeyboard(const RedactorWindow &window);

// Takes the keyboard from the prompt box, unless `hovered_hash` is part of it.
void AgentBlur(RedactorWindow &window, U64 hovered_hash);
void AgentBlur(RedactorWindow &window);

// Routes an event to the panel; true when it took it.
bool AgentHandleEvent(RedactorWindow &window, SDL_Event &event);

// Whether a file dropped at (x, y) goes to the panel, and putting it in the prompt.
bool AgentDropTarget(const RedactorWindow &window, F32 x, F32 y);
void AgentAttachFile(RedactorWindow &window, const std::string &path);

// After the setting changed: when off, stops the agents, closes their review
// tabs and moves every window off the Agent sidebar.
void AgentApplyEnabled(RedactorApp &app);

void RegisterAgentCommands(RedactorApp &app);
