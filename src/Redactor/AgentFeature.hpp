#pragma once

#include "Basics/RefCnt.hpp"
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

// The user saved `content` to `path`: every session's running turn notes it,
// so the turn doesn't count the change as its own (AcpClient::NoteUserSave).
void AgentNoteSave(RedactorApp &app, const std::string &path, RefCnt<const std::string> content);

// Hands the user saves still queued in the editors (EditorEvent::Saved) to
// the sessions now, taking them out of the queues. AgentTick does it before
// a turn can end: a save made earlier in the frame isn't drained until the
// next one (RedactorApp::DrainEditorEvents).
void AgentNoteQueuedSaves(RedactorApp &app);

// Whether the panel has the keyboard: the prompt box, the Find bar, or an
// open picker.
bool AgentWantsKeyboard(const RedactorWindow &window);

// Before the shortcuts: the keys an open picker (or the Find bar) uses. True when taken.
bool AgentHandlePickerKey(RedactorWindow &window, SDL_Event &event);

// A press outside an open picker closes it; true when it did (the press goes no further).
bool AgentPressOutsidePicker(RedactorWindow &window, F32 x, F32 y);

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
