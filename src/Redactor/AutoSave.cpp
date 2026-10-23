#include "AutoSave.hpp"
#include "RedactorApp.hpp"
#include "Doctor/Doctor.hpp"
#include "TextEngine/Editor.hpp"
#include <algorithm>

void NoteFileSaved(RedactorApp &app, Editor &editor)
{
  const std::string &fname = editor.file_target.filename;
  Doctor::LogInfo("Saved %s", fname.c_str());
  // A successful save means there's no unsaved-draft to recover anymore;
  // otherwise a stale pre-save snapshot could outlive the save and later
  // get offered back as if it were still unsaved work.
  app.crash_recovery.ClearBuffer(fname);
  app.crash_recovery.RecordHistory(fname, editor.buffer.GetRange(editor.buffer.GetWholeRange()), "Saved file");
}

// A real file with unsaved changes, that the user can save as it is.
static bool _AutoSavable(Editor &editor)
{
  return editor.is_dirty && editor.file_target.is_file && !editor.file_target.filename.empty() &&
         !editor.read_only && !editor.is_diff && !editor.review && !editor.IsSpecialTab();
}

// Saves it unless that would replace a version written elsewhere.
static bool _AutoSave(RedactorApp &app, Editor &editor)
{
  if (editor.SaveWouldOverwrite()) return false;
  if (!editor.Save()) return false;
  NoteFileSaved(app, editor);
  return true;
}

void AutoSaver::Tick(RedactorApp &app, Uint64 now)
{
  if (app.config.editor.autosave != "after_delay") {
    states_.clear();
    return;
  }
  if (now - last_check_ < 100) return;
  last_check_ = now;

  const Uint64 delay = (Uint64)app.config.editor.autosave_delay_ms;
  std::unordered_map<const Editor *, State> live;
  for (auto &owned : app.editor_controller.editors) {
    Editor &editor = *owned;
    if (!_AutoSavable(editor)) continue;
    State state = states_.count(&editor) ? states_[&editor] : State{};
    U64 revision = editor.buffer.revision;
    if (state.since == 0 || state.revision != revision) {
      state = {revision, now};  // edited since last looked at: the wait starts over
    } else if (now - state.since >= delay) {
      if (_AutoSave(app, editor)) continue;  // saved: no longer waiting
      state.since = now;                     // couldn't: try again after another delay
    }
    live[&editor] = state;
  }
  states_ = std::move(live);
}

void AutoSaver::OnFocusLost(RedactorApp &app)
{
  if (app.config.editor.autosave != "on_focus_change") return;
  for (auto &owned : app.editor_controller.editors) {
    if (_AutoSavable(*owned)) _AutoSave(app, *owned);
  }
}
