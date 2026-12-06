#include "Print.hpp"
#include "Config.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Basics/Box.hpp"
#include "Basics/FS.hpp"
#include "Doctor/Doctor.hpp"
#include "Ext/TreeSitterExtension.hpp"
#include "Ext/Treesitter.hpp"
#include "TextEngine/MdCodeHighlight.hpp"
#include "TextEngine/Editor.hpp"
#include "md4c-html.h"
#include "SDL3/SDL_dialog.h"
#include "SDL3/SDL_init.h"
#include "SDL3/SDL_misc.h"
#include "SDL3/SDL_timer.h"
#include <algorithm>
#include <climits>
#include <cstdio>
#include <filesystem>

// `text` into `out` with & < > " as entities. UTF-8 stays as it is: the page
// says it's UTF-8.
static void _PrintEscape(std::string &out, std::string_view text)
{
  for (char c : text) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      default: out += c;
    }
  }
}

// `text` escaped into `out`, each tab as spaces to the next tab stop, as the
// editor draws it. `column` counts the code points of the line so far.
static void _PrintText(std::string &out, std::string_view text, int tab_size, int &column)
{
  for (size_t i = 0; i < text.size(); i++) {
    char c = text[i];
    if (c == '\t') {
      int spaces = tab_size - column % tab_size;
      out.append(spaces, ' ');
      column += spaces;
      continue;
    }
    if (((unsigned char)c & 0xC0) != 0x80) column++;
    _PrintEscape(out, text.substr(i, 1));
  }
}

static auto _PrintName(const Editor &editor) -> std::string
{
  if (!editor.file_target.is_file || editor.file_target.filename.empty()) return "Untitled";
  return FS::GetFileName(editor.file_target.filename);
}

// The light theme's colors as scopes, for coloring the text again: the
// editor's own segments hold the app theme's colors, and the dark one gives
// strings and variables the same color, so they can't be mapped back.
static auto _PrintScopes() -> HighlightScopes
{
  HighlightScopes hl;
  for (auto &[scope, color] : Config::ThemeColors("light")) hl.Register(scope, {.color = color});
  return hl;
}

static void _PrintMdOutput(const MD_CHAR *text, MD_SIZE size, void *userdata)
{
  ((std::string *)userdata)->append(text, size);
}

// What md_html wrote for `html`'s fenced code blocks with a language tag
// (<pre><code class="language-x">), colored with the light theme through the
// same highlighter as the editor's preview. A block of an unknown language
// stays as md_html wrote it.
static auto _PrintHighlightFences(const std::string &html) -> std::string
{
  static const std::string_view OPEN = "<pre><code class=\"language-", CLOSE = "</code></pre>";
  HighlightScopes hl = _PrintScopes();
  Rgba plain = hl.GetOr(hl.Map("ui.text"), {0x222222FF}).color;
  std::string out;
  size_t at = 0;
  while (true) {
    size_t open = html.find(OPEN, at);
    size_t lang_end = open == std::string::npos ? open : html.find("\">", open + OPEN.size());
    size_t close = lang_end == std::string::npos ? lang_end : html.find(CLOSE, lang_end);
    if (close == std::string::npos) break;
    std::string lang = html.substr(open + OPEN.size(), lang_end - open - OPEN.size());
    std::string_view body(html.data() + lang_end + 2, close - lang_end - 2);

    // The code as lines, md_html's entities undone.
    std::vector<std::string> lines;
    std::string line;
    static const std::pair<std::string_view, char> ENTITIES[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}};
    for (size_t i = 0; i < body.size(); i++) {
      if (body[i] == '\n') {
        lines.push_back(std::move(line));
        line.clear();
        continue;
      }
      bool entity = false;
      for (auto &[name, c] : ENTITIES) {
        if (body.substr(i, name.size()) == name) {
          line += c;
          i += name.size() - 1;
          entity = true;
          break;
        }
      }
      if (!entity) line += body[i];
    }
    if (!line.empty()) lines.push_back(std::move(line));

    auto runs = MdHighlightCode(hl, lang, lines);
    out.append(html, at, open - at);
    if (runs.empty()) {
      out.append(html, open, close + CLOSE.size() - open);
    } else {
      out += OPEN;
      out += lang;
      out += "\">";
      for (size_t n = 0; n < lines.size(); n++) {
        std::string_view text = lines[n];
        size_t printed = 0;
        for (const MdCodeRun &run : runs[n]) {
          size_t from = std::min((size_t)run.start, text.size()), to = std::min((size_t)run.end, text.size());
          if (from < printed || to <= from) continue;
          _PrintEscape(out, text.substr(printed, from - printed));
          if (run.color != plain) {
            char span[40];
            snprintf(span, sizeof span, "<span style=\"color:#%06x\">", (unsigned)(run.color >> 8));
            out += span;
          }
          _PrintEscape(out, text.substr(from, to - from));
          if (run.color != plain) out += "</span>";
          printed = to;
        }
        _PrintEscape(out, text.substr(printed));
        out += '\n';
      }
      out += CLOSE;
    }
    at = close + CLOSE.size();
  }
  out.append(html, at, std::string::npos);
  return out;
}

// md_html's <img src="..."> with a relative path made a file:// URL under
// `dir` (the printed file's folder): the page is written somewhere else, so
// "docs/arch.png" would point next to it. URLs with a scheme ("https:",
// "data:"), absolute paths' "//host" form and "#..." stay as they are. md_html
// has already percent-encoded the value, so only the folder is encoded here.
static auto _PrintResolveImages(const std::string &html, const std::string &dir) -> std::string
{
  static const std::string_view OPEN = "<img src=\"";
  std::string base = FileUrl(dir);
  if (base.empty() || base.back() != '/') base += '/';
  std::string out;
  size_t at = 0;
  while (true) {
    size_t open = html.find(OPEN, at);
    if (open == std::string::npos) break;
    size_t start = open + OPEN.size();
    size_t end = html.find('"', start);
    if (end == std::string::npos) break;
    std::string_view src(html.data() + start, end - start);
    out.append(html, at, start - at);

    size_t colon = src.find(':'), slash = src.find('/');
    bool has_scheme = colon != std::string_view::npos && colon > 0 && (slash == std::string_view::npos || colon < slash);
    if (src.empty() || has_scheme || src[0] == '#' || src.substr(0, 2) == "//") {
      out += src;
    } else if (src[0] == '/') {
      out += "file://";
      out += src;
    } else {
      out += base;
      out += src;
    }
    at = end;
  }
  out.append(html, at, std::string::npos);
  return out;
}

static const char *_PRINT_CSS = R"(
body { margin: 0; background: #ffffff; color: #222222;
       font-family: -apple-system, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
       -webkit-print-color-adjust: exact; print-color-adjust: exact; }
header.file { padding: 10px 16px; border-bottom: 1px solid #cccccc; font-weight: bold; font-size: 14px; }
pre.code { margin: 0; padding: 12px 16px; font-family: "SF Mono", Menlo, Consolas, "DejaVu Sans Mono", monospace;
           font-size: 12px; line-height: 1.4; white-space: pre-wrap; overflow-wrap: anywhere; }
.ln { color: #888888; user-select: none; -webkit-user-select: none; }
.markdown { padding: 0 16px 16px; max-width: 46em; font-size: 15px; line-height: 1.5; }
.markdown code, .markdown pre { font-family: "SF Mono", Menlo, Consolas, "DejaVu Sans Mono", monospace; font-size: 0.9em; }
.markdown pre { background: #f5f5f5; padding: 8px 12px; white-space: pre-wrap; overflow-wrap: anywhere; }
.markdown table { border-collapse: collapse; }
.markdown th, .markdown td { border: 1px solid #cccccc; padding: 4px 8px; }
.markdown img { max-width: 100%; }
.markdown blockquote { margin-left: 0; padding-left: 12px; border-left: 3px solid #cccccc; color: #555555; }
@media print {
  @page { margin: 15mm; }
  header.file { padding: 0 0 6px; }
  pre.code { padding: 6px 0 0; font-size: 9pt; }
  .markdown { padding: 0; max-width: none; font-size: 11pt; }
  .markdown pre, .markdown tr, .markdown img { break-inside: avoid; }
  .markdown h1, .markdown h2, .markdown h3 { break-after: avoid; }
}
)";

auto RenderPrintHtml(Editor &editor, const PrintOptions &options) -> std::string
{
  const Buffer &buffer = editor.buffer;
  BufferRange range = buffer.GetWholeRange();
  if (options.selection_only && editor.cursor_a != editor.cursor_b) {
    BufferCurs a = buffer.SanitizeCursor(editor.cursor_a), b = buffer.SanitizeCursor(editor.cursor_b);
    range = {std::min(a, b), std::max(a, b)};
  }
  int tab_size = std::max(1, options.tab_size);
  std::string title = options.title.empty() ? _PrintName(editor) : options.title;

  std::string out = "<!doctype html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<title>";
  _PrintEscape(out, title);
  out += "</title>\n<style>";
  out += _PRINT_CSS;
  out += "</style>\n</head>\n<body>\n<header class=\"file\">";
  _PrintEscape(out, title);
  out += "</header>\n";

  if (editor.is_markdown && options.render_markdown) {
    // The same Markdown the editor's preview reads; raw HTML in it shows as text.
    std::string text = buffer.GetRange(range);
    out += "<div class=\"markdown\">\n";
    std::string rendered;
    md_html(text.data(), (MD_SIZE)text.size(), _PrintMdOutput, &rendered,
            MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS | MD_FLAG_PERMISSIVEURLAUTOLINKS |
            MD_FLAG_PERMISSIVEWWWAUTOLINKS | MD_FLAG_NOHTML,
            MD_HTML_FLAG_SKIP_UTF8_BOM);
    if (editor.file_target.is_file && !editor.file_target.filename.empty()) {
      std::string dir = std::filesystem::absolute(std::filesystem::path(editor.file_target.filename)).parent_path().string();
      rendered = _PrintResolveImages(rendered, dir);
    }
    out += _PrintHighlightFences(rendered);
    out += "</div>\n";
  } else {
    HighlightScopes hl = _PrintScopes();
    Rgba plain = hl.GetOr(hl.Map("ui.text"), {0x222222FF}).color;
    Box<TreeSitter> ts;
    if (auto *ts_ext = dynamic_cast<TreeSitterExtension *>(editor.extension)) {
      ts = Box<TreeSitter>::Make(ts_ext->lang);
      ts->Reparse(hl, buffer);
    }

    int last_number = range.to.line + 1;
    int number_width = (int)std::to_string(last_number).size();
    out += "<pre class=\"code\">";
    for (int line = range.from.line; line <= range.to.line; line++) {
      if (line > range.from.line) out += '\n';
      if (options.line_numbers) {
        char number[32];
        snprintf(number, sizeof number, "<span class=\"ln\">%*d  </span>", number_width, line + 1);
        out += number;
      }
      if (line >= (int)buffer.lines.size()) continue;

      int from = line == range.from.line ? range.from.column : 0;
      int to = line == range.to.line ? range.to.column : buffer.LineLength(line);
      int column = 0;
      if (from > 0) {
        std::string skipped;
        _PrintText(skipped, buffer.GetLineText(line, 0, from), tab_size, column);
      }
      // Prints from `at` up to `end` in `color`; the plain color needs no span.
      int at = from;
      auto print = [&](int end, Rgba color) {
        end = std::min(end, to);
        if (end <= at) return;
        if (color != plain) {
          char span[40];
          snprintf(span, sizeof span, "<span style=\"color:#%06x\">", (unsigned)(color >> 8));
          out += span;
        }
        _PrintText(out, buffer.GetLineText(line, at, end), tab_size, column);
        if (color != plain) out += "</span>";
        at = end;
      };
      if (ts && line < (int)ts->GetSegments().size()) {
        for (const TextSeg &seg : ts->GetSegments()[line].segments) {
          if (seg.range.from.line != line) continue;
          print(seg.range.from.column, plain);
          print(seg.range.to.line == line ? seg.range.to.column : INT_MAX, seg.color);
        }
      }
      print(to, plain);
    }
    out += "</pre>\n";
  }

  if (options.auto_print) {
    out += "<script>window.addEventListener(\"load\", function () { window.print(); });</script>\n";
  }
  out += "</body>\n</html>\n";
  return out;
}

auto PrintOptionsFor(RedactorWindow &window) -> PrintOptions
{
  PrintOptions options;
  const Config &config = window.app->config;
  options.line_numbers = config.editor.line_numbers;
  options.tab_size = config.editor.tab_size;
  Editor *editor = window.GetEditor();
  options.selection_only = editor && editor->cursor_a != editor->cursor_b;
  options.auto_print = true;
  return options;
}

auto FileUrl(const std::string &path) -> std::string
{
  std::string generic = std::filesystem::path(path).generic_string();
  std::string url = "file://";
  if (generic.empty() || generic[0] != '/') url += '/';  // C:/... -> file:///C:/...
  for (unsigned char c : generic) {
    if (isalnum(c) || strchr("/-._~:", c)) {
      url += (char)c;
    } else {
      char hex[4];
      snprintf(hex, sizeof hex, "%%%02X", c);
      url += hex;
    }
  }
  return url;
}

bool SystemOpenUrl(const std::string &url)
{
  if (!SDL_OpenURL(url.c_str())) {
    Doctor::LogError("Can't open %s: %s", url.c_str(), SDL_GetError());
    return false;
  }
  return true;
}

namespace {
  // A save dialog's answer, taken from SDL's callback to the main thread.
  struct _SavePathPick
  {
    std::function<void(std::string)> done;
    std::string path;
    std::string filter_name, filter_pattern;  // SDL reads the filter until it answers
    SDL_DialogFileFilter filter;
  };
}

static void _SavePathPicked(void *userdata)
{
  Box<_SavePathPick> pick((_SavePathPick *)userdata);
  pick->done(pick->path);
}

void SystemPickSavePath(RedactorWindow &window, std::string suggested_name, std::function<void(std::string path)> done)
{
#ifndef REDACTOR_WEB
  // Files like the suggested one: by its extension, upper-cased for the name.
  std::string ext = std::filesystem::path(suggested_name).extension().string();
  if (!ext.empty()) ext.erase(0, 1);
  _SavePathPick *pick = Box<_SavePathPick>::Make(_SavePathPick{std::move(done), "", "", ext, {}}).Release();
  for (char c : ext) pick->filter_name += (char)toupper((unsigned char)c);
  if (ext == "html") pick->filter_pattern = "html;htm";
  pick->filter = {pick->filter_name.c_str(), pick->filter_pattern.c_str()};
  auto picked = [](void *userdata, const char *const *filelist, int /*filter*/) {
    // SDL calls this once per dialog, maybe on another thread.
    auto *picking = (_SavePathPick *)userdata;
    if (filelist && filelist[0]) picking->path = filelist[0];
    if (!SDL_RunOnMainThread(_SavePathPicked, picking, false)) {
      Box<_SavePathPick> dropped(picking);
    }
  };
  SDL_ShowSaveFileDialog(picked, pick, window.sdl_window, ext.empty() ? nullptr : &pick->filter, ext.empty() ? 0 : 1, suggested_name.c_str());
#else
  (void)window; (void)suggested_name;
  done("");
#endif
}

static bool _CanPrint(const CommandContext &ctx)
{
  Editor *editor = ctx.window ? ctx.Editor() : nullptr;
  return editor && !editor->IsSpecialTab() && editor->HasTextContent();
}

static bool _WriteText(const std::filesystem::path &path, const std::string &text)
{
  bool ok = FS::WriteRawFile(path.string(), {(const U8 *)text.data(), text.size()});
  if (!ok) Doctor::LogError("Can't write %s", path.string().c_str());
  return ok;
}

void RegisterPrintCommands(RedactorApp &app)
{
  CommandRegistry &reg = app.commands;

  reg.Register({
    .id = "workbench.action.print",
    .title = "Print...",
    .category = "File",
    .default_shortcut = "Ctrl+Alt+P",
    .execute = [](CommandContext &ctx) {
      // The browser prints: a page in a new temp file, opened there, prints itself on load.
      Editor &editor = *ctx.Editor();
      std::string html = RenderPrintHtml(editor, PrintOptionsFor(*ctx.window));
      std::string stem;
      for (char c : std::filesystem::path(_PrintName(editor)).stem().string()) {
        stem += isalnum((unsigned char)c) || c == '-' || c == '_' ? c : '_';
      }
      std::error_code ec;
      std::filesystem::path dir = std::filesystem::temp_directory_path(ec), path;
      if (ec) return false;
      U64 stamp = SDL_GetTicksNS();
      do {
        path = dir / ("redactor-print-" + stem + "-" + std::to_string(stamp++) + ".html");
      } while (std::filesystem::exists(path, ec));
      if (!_WriteText(path, html)) return false;
      return ctx.window->app->open_url(FileUrl(path.string()));
    },
    .is_enabled = _CanPrint,
  });

  reg.Register({
    .id = "workbench.action.exportHtml",
    .title = "Export as HTML...",
    .category = "File",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      Editor &editor = *ctx.Editor();
      PrintOptions options = PrintOptionsFor(*ctx.window);
      options.auto_print = false;
      // Rendered now: the editor may be closed by the time the dialog answers.
      std::string html = RenderPrintHtml(editor, options);
      std::string name = std::filesystem::path(_PrintName(editor)).stem().string() + ".html";
      ctx.window->app->pick_save_path(*ctx.window, name, [html](std::string path) {
        if (!path.empty()) _WriteText(path, html);
      });
      return true;
    },
    .is_enabled = _CanPrint,
  });
}
