#pragma once

// Markdown drawn into the UI -- the Agent panel's replies, hover docs: parsed
// and laid out by UI/Markdown, cached per key (a reply, a popup), with code
// blocks colored by their language's tree-sitter grammar and links clickable.

#include "Basics/Types.hpp"
#include "TextEngine/MdCodeHighlight.hpp"
#include "UI/Markdown.hpp"
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct RedactorWindow;
struct UiBuilder;

struct MarkdownView
{
  using CodeRun = MdCodeRun;
  struct Cache
  {
    std::string text;
    F32 width = 0;
    MdDoc doc;
    std::vector<MdLine> lines;
    // Syntax colors of code blocks with a language Redactor knows: per block
    // (MdDoc::blocks index; empty for others), per code line, colored byte runs.
    std::vector<std::vector<std::vector<CodeRun>>> code_colors;
  };
  std::unordered_map<U64, Cache> cache;
  // Text widths by style and text: a streaming reply is laid out again on
  // every chunk, mostly from the same words. Depends on the UI scale.
  std::unordered_map<std::string, F32> measure_cache;
  F32 measure_scale = 0;

  struct Options
  {
    Rgba color = 0xDDDDDDFF;
    // Dimmed (thinking, tool output): one gray, code blocks not colored.
    bool dim = false;
    size_t max_lines = (size_t)-1;
    // A link was clicked; null: links aren't clickable.
    std::function<void(const std::string &target)> on_link;
  };

  // Draws `text` wrapped to `width` (layout units). Returns how many lines it
  // has in all (max_lines may have cut some).
  auto Put(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width,
           const Options &options) -> size_t;
  // Lays `text` out for `key` as Put would, and returns how wide its widest
  // line is (at most `width`): for a popup that fits its content.
  auto ContentWidth(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width,
                    bool dim = false) -> F32;
  // About how tall Put draws it, for placing a popup before it's drawn.
  auto ContentHeight(UiBuilder &ui, U64 key, size_t max_lines = (size_t)-1) -> F32;
  // How far down `key`'s text (as last put) the heading a "#slug" link
  // names starts (below the gap above it), measured like ContentHeight;
  // none if no heading has it.
  auto HeadingTop(UiBuilder &ui, U64 key, std::string_view slug) -> std::optional<F32>;

  // How wide `text` is in layout units: the layout font's width, or the drawn
  // width over `scale` if that's more, so the next segment isn't drawn over it.
  auto Measure(UiBuilder &ui, F32 scale, U8 style, std::string_view text) -> F32;
  // How wide the UI builder makes a text element: its layout font's width.
  auto ElementWidth(UiBuilder &ui, U8 style, std::string_view text) -> F32;
  static auto FontFor(U8 style) -> const char *;

  // Opens a clicked link: web and mailto addresses in the browser, a file
  // path (with an optional :line, :line:col or #Lline) in the editor. A
  // relative path is looked for under each of `bases` in turn.
  static void OpenLink(RedactorWindow &window, std::string href, const std::vector<std::string> &bases);

private:
  auto Layout(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width, bool dim)
      -> Cache &;
};
