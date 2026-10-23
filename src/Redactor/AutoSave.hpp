#pragma once

#include "Basics/Types.hpp"
#include <SDL3/SDL_stdinc.h>
#include <unordered_map>

struct RedactorApp;
struct Editor;

// What the app does once a file has been written: the crash-recovery snapshot
// is stale and goes, and the save is recorded in the file's history.
void NoteFileSaved(RedactorApp &app, Editor &editor);

// Writes files with unsaved changes without being asked, as the `autosave`
// editor setting says: after a pause in editing, or when a window loses focus.
// It writes the buffer as it is (no format on save, no trimming: someone may
// still be typing) and leaves alone a file that changed on disk behind the
// editor's back, which the user has to settle. The mode is read each time, so
// a change in Settings applies at once.
class AutoSaver
{
public:
  // Once per frame: saves the files whose last edit is older than the delay.
  void Tick(RedactorApp &app, Uint64 now);
  // A window lost the focus.
  void OnFocusLost(RedactorApp &app);

private:
  struct State
  {
    U64 revision = 0;   // the buffer's, when last looked at
    Uint64 since = 0;   // when it got that revision
  };
  std::unordered_map<const Editor *, State> states_;
  Uint64 last_check_ = 0;
};
