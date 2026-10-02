#pragma once

#include "TextEngine/Editor.hpp"
#include "TextEngine/MergeAlign.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include <string>
#include <vector>

// 3-pane merge view: the current version (ours / the original) on the left,
// the result — the editor that owns this view, still editable — in the
// middle, and the incoming version (theirs / Claude's proposal) on the
// right. The sides are read-only snapshots taken when the view opens; their
// lines are aligned to the result (see MergeAlign) and scroll with it.
//
// Owned by the result Editor (Editor::merge_view). The editor hands it Draw,
// SetRect and mouse input; while open, the editor's `rect` is the middle pane.
struct MergeView
{
  Editor current;
  Editor incoming;
  std::string current_text;
  std::string incoming_text;
  std::string current_label;
  std::string incoming_label;
  bool is_review = false;

  Rect full{}, header{}, left{}, gap_left{}, mid{}, gap_right{}, right{}, bar{};

  bool aligned = false;
  U64 aligned_revision = 0;
  std::vector<AlignChunk> left_chunks;
  std::vector<AlignChunk> right_chunks;

  enum class HitKind { TAKE_CURRENT, TAKE_INCOMING, ALL_CURRENT, ALL_INCOMING, CLOSE, SAVE, DISCARD };
  struct Hit
  {
    Rect rect;
    HitKind kind;
    int chunk = -1; // into left_chunks (TAKE_CURRENT) or right_chunks (TAKE_INCOMING)
  };
  std::vector<Hit> hits; // controls drawn last frame

  enum class Input { NONE, HANDLED, CLOSE };

  MergeView(Editor &result, ExtensionRegistry &ext_registry);

  void Layout(Editor &result, Rect bounds);
  void Draw(Editor &result, GfxBuilder &gfx, ResourcePack &res);
  // NONE: not ours, let the result editor handle it. CLOSE: the user asked
  // to close the view (the caller destroys it, after this returns).
  Input Event(Editor &result, SDL_Event &event);

private:
  void Realign(Editor &result);
  void SyncScroll(Editor &result, Editor &side, const std::vector<AlignChunk> &chunks, F32 line_height);
  void DrawConnectors(Editor &result, Editor &side, const std::vector<AlignChunk> &chunks,
                      Rect gap, bool side_is_left, GfxBuilder &gfx, ResourcePack &res, F32 line_height);
  void Take(Editor &result, HitKind kind, int chunk_index);
};
