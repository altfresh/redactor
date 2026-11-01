// Spellcheck for comments and text files (#468): a word list from a file (the
// system dictionary where there is one) plus the user's own dictionary; the
// misspelled words of text files, Markdown prose and code comments underlined;
// commands to add a word, step between misspellings and pick a correction.
//
// Contract for the implementation (what these tests assume):
//
//   src/TextEngine/SpellChecker.hpp: SpellRange { I32 col_start, col_end; }: a misspelled word's byte columns [start, end) in a line.
//   src/TextEngine/SpellChecker.hpp: SpellMark { I32 line, col_start, col_end; }: the same, in an editor's buffer.
//   src/TextEngine/SpellChecker.hpp: struct SpellChecker (a plain value; no std::unique_ptr/shared_ptr, see AGENTS.md).
//   SpellChecker::UseWords(std::string_view list): replaces the base word list with `list` (one word per line; blank lines and a trailing \r ignored); counts as loaded, so the app's lazy system-dictionary load never runs over it.
//   SpellChecker::LoadWordFile(std::string_view path) -> bool: UseWords with that file's text; false (list unchanged) if it can't be read.
//   SpellChecker::LoadSystemDictionary(const std::vector<std::string> &candidates) -> bool: LoadWordFile of the first candidate that exists; false if none does.
//   SpellChecker::SYSTEM_DICTIONARY_PATHS (static constexpr array of std::string_view): the default candidates ("/usr/share/dict/words", "/usr/dict/words"), what the app passes.
//   SpellChecker::HasDictionary() const -> bool: false while the base list is empty; then nothing is ever reported misspelled.
//   SpellChecker::SetUserDictionary(std::string path): the user's dictionary file; its words are read now (a missing file: none) and added words are appended to it.
//   SpellChecker::AddToUserDictionary(std::string_view word) -> bool: accepted from now on, and appended to the file as its own line (dirs created); false for an empty word.
//   SpellChecker::IsCorrect(std::string_view word) const -> bool: a lowercase entry accepts any of lower / Capitalised / ALL CAPS; an entry with capitals ("London") only itself and ALL CAPS.
//   SpellChecker::CheckLine(std::string_view text) const -> std::vector<SpellRange>: the misspelled words of one line of prose, in order. Skipped, never reported: words under 3 letters; tokens with digits or '_'; camelCase/PascalCase (a capital after a lowercase letter); URLs (scheme://..., www....) and e-mail addresses; words with non-ASCII letters. A trailing "'s" is dropped before the lookup.
//   SpellChecker::Suggest(std::string_view word, size_t max = 5) const -> std::vector<std::string>: dictionary words by (Damerau-)Levenshtein distance <= 2, nearest first, ties alphabetical; the word's case pattern (Capitalised, ALL CAPS) carried over.
//   SpellChecker::Revision() const -> U64: bumped by every change of the words (UseWords, Load*, SetUserDictionary, AddToUserDictionary): editors recheck when it moves.
//   RedactorApp::spellchecker (SpellChecker): the app's one checker; base list from LoadSystemDictionary(SYSTEM_DICTIONARY_PATHS), loaded lazily (not on startup's path); user dictionary Paths::UserStateFile("dictionary.txt").
//   Editor::spellcheck (bool): this editor's spellcheck is on; set from config.editor.spellcheck by Editor::apply_default_settings.
//   Editor::spell_checker (static inline SpellChecker *): the checker editors use; the app points it at RedactorApp::spellchecker.
//   Editor::SpellMarks() const -> const std::vector<SpellMark> &: the misspellings found so far, by line then column. Empty while spellcheck is off.
//       What is checked: a file with no highlighter (plain text): every line. Markdown: the prose, not code spans or fenced/indented code blocks or link targets. Any other highlighted file: only the text under the tree-sitter "comment" capture (not strings, not code).
//       When: never inside an edit (Insert/Remove leave the marks to the next frame); per frame, only the lines in view plus a small margin, each line's result kept until it changes or Revision() moves. A 20,000-line file is not checked all at once.
//   Editor::NextMisspelling(bool forward) -> bool: selects the next/previous misspelled word from cursor_a (cursor_b at its start, cursor_a at its end), wrapping around, scanning lines not yet checked as needed; false if there is none (cursor unchanged).
//   EditorConfig::spellcheck (bool, default true): [editor] spellcheck in redactor.toml; loaded, and saved when not the default.
//   Theme scope "editor.spellcheck.underline" (both palettes): the underline's color.
//   Drawing: in DrawContent, each mark of a line in view is underlined with one or more RECTs, all within the word's columns horizontally and in the lower part of its line (a squiggle may be made of several small rects).
//   Command "editor.action.toggleSpellcheck": flips the active editor's spellcheck.
//   Command "editor.action.spellcheck.addToDictionary": adds the misspelled word at (or touching) cursor_a to the user dictionary; its marks go in every editor. False when the cursor isn't on a misspelled word.
//   Command "editor.action.spellcheck.next" / "editor.action.spellcheck.previous": Editor::NextMisspelling(true/false) on the active editor, and scrolls to it.
//   Command "editor.action.spellcheck.suggest": opens the window's code-action menu (RedactorWindow::lsp_code_actions) for the misspelled word at the cursor: one LspCodeAction per Suggest() result, titled with the word, whose edit replaces the misspelling; then a last entry titled "Add \"<word>\" to dictionary" doing addToDictionary. Works with no language server. False when the cursor isn't on a misspelled word.
#include "test_app.hpp"
#include "Basics/Paths.hpp"
#include "Redactor/Config.hpp"
#include "TextEngine/SpellChecker.hpp"

#include <algorithm>

namespace {

// The fixture word list: the tests never depend on the machine's dictionary.
const char *WORDS =
  "hello\nworld\nthe\nquick\nbrown\nfox\njumps\nover\nlazy\ndog\nspelling\n"
  "help\nword\ntext\nsome\nand\nthis\ncomment\nvalue\nLondon\nwhere\nsee\n"
  "file\nlink\nreturn\nint\ncode\nfirst\nline\nlast\nmore\n";

Editor *_Open(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(3);
  return t.ActiveEditor();
}

// The app's checker on the fixture list, before any editor checks a word.
void _UseFixture(TestApp &t)
{
  t.app->spellchecker.UseWords(WORDS);
}

bool _HasMark(const Editor *ed, I32 line, I32 col_start, I32 col_end)
{
  for (const SpellMark &m : ed->SpellMarks()) {
    if (m.line == line && m.col_start == col_start && m.col_end == col_end) return true;
  }
  return false;
}

bool _HasMarkOnLine(const Editor *ed, I32 line)
{
  for (const SpellMark &m : ed->SpellMarks()) {
    if (m.line == line) return true;
  }
  return false;
}

// Frames until the editor has checked its text (some marks, or `n` of them).
bool _WaitMarks(TestApp &t, Editor *ed, size_t n = 1)
{
  return t.FramesUntil([&] { return ed->SpellMarks().size() >= n; });
}

std::vector<GfxCmd> _Rects(TestApp &t, Editor *ed)
{
  GfxBuffer buf = {};
  GfxBuilder gfx = GfxBuilder::Begin(&buf);
  ed->DrawContent(gfx, t.Window().res.pack);
  std::vector<GfxCmd> rects;
  for (const GfxCmd &cmd : buf.commands) {
    if (cmd.type == GfxCmd::Type::RECT) rects.push_back(cmd);
  }
  return rects;
}

// The rects in `with` that `without` has none like: what a setting added.
// Colors are compared without their alpha: the focused cursor pulses (its
// alpha follows the clock), and isn't something a setting added.
std::vector<GfxCmd> _Added(const std::vector<GfxCmd> &without, const std::vector<GfxCmd> &with)
{
  std::vector<GfxCmd> pool = without, added;
  for (const GfxCmd &cmd : with) {
    auto same = [&](const GfxCmd &o) {
      return (o.color | 0xFF) == (cmd.color | 0xFF) && o.rect.x == cmd.rect.x && o.rect.y == cmd.rect.y && o.rect.w == cmd.rect.w && o.rect.h == cmd.rect.h;
    };
    auto it = std::find_if(pool.begin(), pool.end(), same);
    if (it != pool.end()) pool.erase(it);
    else added.push_back(cmd);
  }
  return added;
}

std::vector<std::string> _Lines(const std::string &text)
{
  std::vector<std::string> lines;
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    if (end > start) lines.push_back(text.substr(start, end - start));
    start = end + 1;
  }
  return lines;
}

} // namespace

// A lowercase entry stands for its Capitalised (sentence start) and ALL CAPS
// (heading, emphasis) forms too, but not for a random mix; an entry with
// capitals, a proper noun, isn't accepted in lowercase.
void test_spellchecker_word_list_and_case()
{
  SpellChecker sc;
  assert(!sc.HasDictionary());
  sc.UseWords("hello\r\n\nworld\nLondon\n");
  assert(sc.HasDictionary());
  assert(sc.IsCorrect("hello") && sc.IsCorrect("Hello") && sc.IsCorrect("HELLO"));
  assert(!sc.IsCorrect("hELLo"));
  assert(sc.IsCorrect("world"));            // the \r and the blank line are no words
  assert(!sc.IsCorrect("wrold") && !sc.IsCorrect(""));
  assert(sc.IsCorrect("London") && sc.IsCorrect("LONDON"));
  assert(!sc.IsCorrect("london"));

  // Regular inflections of a listed word, for lists with stems only.
  sc.UseWords("include\nreturn\nfile\nparse\nstop\ncopy\nquick\nbig\nclass\n");
  assert(sc.IsCorrect("includes") && sc.IsCorrect("Returns") && sc.IsCorrect("FILES"));
  assert(sc.IsCorrect("parsed") && sc.IsCorrect("parsing") && sc.IsCorrect("stopped"));
  assert(sc.IsCorrect("copies") && sc.IsCorrect("copied") && sc.IsCorrect("quickly"));
  assert(sc.IsCorrect("bigger") && sc.IsCorrect("classes"));
  assert(!sc.IsCorrect("includs") && !sc.IsCorrect("parsd") && !sc.IsCorrect("filess"));
  assert(!sc.IsCorrect("hELLo") && !sc.IsCorrect("es") && !sc.IsCorrect("s"));

  // UseWords replaces the list rather than adding to it.
  U64 before = sc.Revision();
  sc.UseWords("dog\n");
  assert(sc.Revision() != before);
  assert(sc.IsCorrect("dog") && !sc.IsCorrect("hello"));
}
REGISTER_TEST(test_spellchecker_word_list_and_case);

// In prose only real words are judged: identifiers, numbers, short words, URLs
// and addresses quoted in a comment would otherwise drown it in false marks.
// The columns are the misspelled word's own, in bytes.
void test_spellchecker_check_line_skips_non_words()
{
  SpellChecker sc;
  sc.UseWords(WORDS);

  std::vector<SpellRange> r = sc.CheckLine("hello wrold, the quikc brown fox");
  assert(r.size() == 2);
  assert(r[0].col_start == 6 && r[0].col_end == 11);     // wrold
  assert(r[1].col_start == 17 && r[1].col_end == 22);    // quikc

  // Capitalised at a sentence start, ALL CAPS, possessive: all fine.
  assert(sc.CheckLine("Hello. THE dog's world").empty());
  // ALL CAPS words not in the list are acronyms and markers, left alone.
  assert(sc.CheckLine("TODO: FIXME the HTTP JSON").empty());
  // Under 3 letters; digits; snake_case; camelCase / PascalCase.
  assert(sc.CheckLine("xq zz v2 abc123 snake_cse parseConfg HttpServr").empty());
  // URLs and e-mail addresses.
  assert(sc.CheckLine("see https://exmaple.com/pth and www.exmaple.org or me@exmaple.com").empty());
  // Non-ASCII words are left alone (no dictionary for them yet).
  assert(sc.CheckLine("hello na\xC3\xAFve world").empty());
  // Punctuation and quotes around a word don't count as part of it.
  r = sc.CheckLine("(wrold) \"wrold\" wrold.");
  assert(r.size() == 3);
  assert(r[0].col_start == 1 && r[0].col_end == 6);
  assert(r[1].col_start == 9 && r[1].col_end == 14);
  assert(r[2].col_start == 16 && r[2].col_end == 21);
}
REGISTER_TEST(test_spellchecker_check_line_skips_non_words);

// Corrections are the nearest dictionary words by edit distance (a swapped
// pair of letters is one edit), nearest first and alphabetical among equals,
// written the way the misspelling was capitalised.
void test_spellchecker_suggestions_by_edit_distance()
{
  SpellChecker sc;
  sc.UseWords(WORDS);

  std::vector<std::string> s = sc.Suggest("helo");
  assert(s.size() >= 2);
  assert(s[0] == "hello" && s[1] == "help");             // both one edit away
  s = sc.Suggest("wrold");
  assert(!s.empty() && s[0] == "world");                 // a transposition: one edit
  assert(std::find(s.begin(), s.end(), "word") != s.end()); // two edits: still offered, later
  assert(std::find(s.begin(), s.end(), "word") > std::find(s.begin(), s.end(), "world"));
  s = sc.Suggest("Wrold");
  assert(!s.empty() && s[0] == "World");
  s = sc.Suggest("WROLD");
  assert(!s.empty() && s[0] == "WORLD");
  // Nothing within reach: nothing offered; and never more than asked.
  assert(sc.Suggest("xyzzyplugh").empty());
  assert(sc.Suggest("helo", 1).size() == 1);
}
REGISTER_TEST(test_spellchecker_suggestions_by_edit_distance);

// The user's words go to their dictionary file, one per line, so the next
// start (another checker reading the file) still accepts them.
void test_spellchecker_user_dictionary_persists()
{
  std::filesystem::path dir = TestTempDir("spell_user");
  std::string path = (dir / "nested" / "dictionary.txt").string();

  SpellChecker sc;
  sc.UseWords(WORDS);
  sc.SetUserDictionary(path);                 // no file yet: no words, no error
  assert(!sc.IsCorrect("redactor"));
  U64 before = sc.Revision();
  assert(sc.AddToUserDictionary("redactor"));
  assert(sc.AddToUserDictionary("tokenizer"));
  assert(!sc.AddToUserDictionary(""));
  assert(sc.Revision() != before);
  assert(sc.IsCorrect("redactor") && sc.IsCorrect("Redactor"));
  assert(_Lines(TestApp::ReadFile(path)) == (std::vector<std::string>{"redactor", "tokenizer"}));

  SpellChecker next;
  next.UseWords(WORDS);
  next.SetUserDictionary(path);
  assert(next.IsCorrect("redactor") && next.IsCorrect("tokenizer"));
  // The user's words count for suggestions too.
  std::vector<std::string> s = next.Suggest("redactr");
  assert(!s.empty() && s[0] == "redactor");
}
REGISTER_TEST(test_spellchecker_user_dictionary_persists);

// The system dictionary is optional: the first candidate that exists is read,
// and with none (Windows, a minimal container) nothing is flagged, rather than
// every word.
void test_spellchecker_system_dictionary_is_optional()
{
  std::filesystem::path dir = TestTempDir("spell_sys");
  std::string missing = (dir / "no-such-words").string();
  std::string fixture = (dir / "words").string();
  std::ofstream(fixture, std::ios::binary) << WORDS;

  SpellChecker none;
  assert(!none.LoadSystemDictionary({missing}));
  assert(!none.HasDictionary());
  assert(none.CheckLine("wrold quikc").empty());
  assert(!none.LoadWordFile(missing));

  SpellChecker sc;
  assert(sc.LoadSystemDictionary({missing, fixture}));
  assert(sc.HasDictionary() && sc.IsCorrect("world"));
  assert(sc.CheckLine("wrold").size() == 1);
  // The default candidates are the usual Unix places.
  bool has_usr_share = false;
  for (std::string_view p : SpellChecker::SYSTEM_DICTIONARY_PATHS) has_usr_share |= p == "/usr/share/dict/words";
  assert(has_usr_share);
}
REGISTER_TEST(test_spellchecker_system_dictionary_is_optional);

// In a plain text file every line is prose: each misspelling is marked, at its
// columns, and an edit fixing one takes its mark away (on a later frame, not
// inside the edit).
void test_spellcheck_marks_plain_text()
{
  TestApp t({{"notes.txt", "hello wrold\nthe quikc brown fox\nthis is some more text\n"}}, "notes.txt");
  _UseFixture(t);
  Editor *ed = _Open(t);
  assert(ed->spellcheck);                     // on by default
  assert(_WaitMarks(t, ed, 2));
  t.Frames(2);
  assert(_HasMark(ed, 0, 6, 11));
  assert(_HasMark(ed, 1, 4, 9));
  assert(ed->SpellMarks().size() == 2);       // "is": too short to judge

  // Fix "quikc": select it, type the right word.
  ed->cursor_b = {1, 4};
  ed->cursor_a = {1, 9};
  ed->Insert("quick");
  assert(TestApp::Text(*ed).find("the quick brown") != std::string::npos);
  assert(t.FramesUntil([&] { return !_HasMarkOnLine(ed, 1); }));
  assert(_HasMark(ed, 0, 6, 11));
}
REGISTER_TEST(test_spellcheck_marks_plain_text);

// In code only comments are prose: a misspelled identifier or string is the
// program's business (and usually on purpose), a misspelled comment is not.
void test_spellcheck_code_checks_only_comments()
{
  TestApp t({{"a.cpp",
              "// the wrold value\n"           // 0: comment, marked
              "int wrold = 1;\n"               // 1: identifier
              "const char *s = \"wrold\";\n"   // 2: string
              "/* first line\n"                // 3
              "   more quikc text */\n"        // 4: block comment, marked
              "int x = 2; // see wrold\n"}},   // 5: trailing comment, marked
            "a.cpp");
  _UseFixture(t);
  Editor *ed = _Open(t);
  assert(ed->spellcheck);
  assert(_WaitMarks(t, ed, 3));
  t.Frames(2);
  assert(_HasMark(ed, 0, 7, 12));
  assert(_HasMark(ed, 4, 8, 13));
  assert(_HasMark(ed, 5, 18, 23));
  assert(!_HasMarkOnLine(ed, 1) && !_HasMarkOnLine(ed, 2));
  // Nothing on the code's own words ("int", "const", "char"...), either.
  assert(ed->SpellMarks().size() == 3);
}
REGISTER_TEST(test_spellcheck_code_checks_only_comments);

// Markdown is prose, except its code: spans, fenced blocks and link targets
// are code or addresses, not words.
void test_spellcheck_markdown_skips_code()
{
  TestApp t({{"doc.md",
              "Some wrold text\n"                       // 0: marked
              "\n"
              "Code `wrold` and [link](quikc.html)\n"  // 2: span and link target skipped
              "\n"
              "```\n"
              "wrold quikc\n"                           // 5: fenced block skipped
              "```\n"
              "\n"
              "the last quikc\n"}},                     // 8: marked
            "doc.md");
  _UseFixture(t);
  Editor *ed = _Open(t);
  assert(_WaitMarks(t, ed, 2));
  t.Frames(2);
  assert(_HasMark(ed, 0, 5, 10));
  assert(_HasMark(ed, 8, 9, 14));
  assert(!_HasMarkOnLine(ed, 2) && !_HasMarkOnLine(ed, 5));
  assert(ed->SpellMarks().size() == 2);
}
REGISTER_TEST(test_spellcheck_markdown_skips_code);

// A misspelling is underlined under its own letters only, in the bottom part of
// its line; spellcheck off draws exactly the plain frame again.
void test_spellcheck_draws_underline()
{
  TestApp t({{"a.txt", "hello wrold\n"}}, "a.txt");
  _UseFixture(t);
  Editor *ed = _Open(t);
  ResourcePack &res = t.Window().res.pack;
  const F32 cell = GetTextSize(res, "font.code", std::string(64, 'M')).x / 64.0f;
  assert(_WaitMarks(t, ed));

  ed->spellcheck = false;
  t.Frames(1);
  std::vector<GfxCmd> off = _Rects(t, ed);
  ed->spellcheck = true;
  assert(_WaitMarks(t, ed));
  std::vector<GfxCmd> added = _Added(off, _Rects(t, ed));
  assert(!added.empty());

  Rect line = ed->LineRect(res, 0);
  F32 word_x0 = line.x + 6 * cell, word_x1 = line.x + 11 * cell;
  F32 covered = 0;
  for (const GfxCmd &cmd : added) {
    assert(cmd.rect.x >= word_x0 - 1.0f && cmd.rect.x + cmd.rect.w <= word_x1 + 1.0f);
    assert(cmd.rect.y >= line.y + line.h / 2 && cmd.rect.y + cmd.rect.h <= line.y + line.h + 2.0f);
    assert(cmd.rect.h <= 4.0f);
    covered += cmd.rect.w;
  }
  assert(covered >= (word_x1 - word_x0) * 0.8f);   // the whole word, not a dot

  ed->spellcheck = false;
  t.Frames(1);
  assert(ed->SpellMarks().empty());
  assert(_Added(off, _Rects(t, ed)).empty());
}
REGISTER_TEST(test_spellcheck_draws_underline);

// [editor] spellcheck: on unless turned off; saved only when off; a new editor
// starts with it; the toggle command flips the open one.
void test_spellcheck_setting_and_toggle()
{
  assert(EditorConfig{}.spellcheck);
  Config config;
  config.SetTheme("dark");
  config.editor.spellcheck = false;
  std::string path = (std::filesystem::temp_directory_path() / "test_spellcheck_config.toml").string();
  assert(config.Save(path));
  assert(TestApp::ReadFile(path).find("spellcheck = false") != std::string::npos);
  auto loaded = Config::Load(path);
  if (auto *error = std::get_if<Config::Error>(&loaded)) fprintf(stderr, "%s\n", error->c_str());
  assert(std::holds_alternative<Config>(loaded));
  assert(!std::get<Config>(loaded).editor.spellcheck);
  Config plain;
  plain.SetTheme("dark");
  assert(plain.Save(path));
  assert(TestApp::ReadFile(path).find("spellcheck") == std::string::npos);

  TestApp t({{"a.txt", "hello wrold\n"}, {"b.txt", "quikc\n"}}, "a.txt");
  _UseFixture(t);
  Editor *a = _Open(t);
  assert(a->spellcheck && _WaitMarks(t, a));
  assert(t.Command("editor.action.toggleSpellcheck"));
  assert(!a->spellcheck);
  t.Frames(1);
  assert(a->SpellMarks().empty());
  assert(t.Command("editor.action.toggleSpellcheck"));
  assert(a->spellcheck && _WaitMarks(t, a));

  t.app->config.editor.spellcheck = false;
  OpenFile(t.Window(), (t.workspace / "b.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != a; }));
  Editor *b = t.ActiveEditor();
  t.Frames(3);
  assert(!b->spellcheck && b->SpellMarks().empty());
}
REGISTER_TEST(test_spellcheck_setting_and_toggle);

// Adding the word under the cursor: it's written to the user dictionary next
// to redactor.toml, and its marks go everywhere, in other tabs too.
void test_spellcheck_add_to_dictionary_command()
{
  TestApp t({{"a.txt", "hello wrold\nwrold and quikc\n"}, {"b.txt", "the wrold\n"}}, "b.txt");
  _UseFixture(t);
  Editor *b = _Open(t);
  assert(_WaitMarks(t, b));
  OpenFile(t.Window(), (t.workspace / "a.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != b; }));
  Editor *a = t.ActiveEditor();
  assert(_WaitMarks(t, a, 3));

  // Not on a misspelling: nothing to add.
  a->cursor_a = a->cursor_b = {0, 2};
  assert(!t.Command("editor.action.spellcheck.addToDictionary"));

  a->cursor_a = a->cursor_b = {0, 8};         // inside "wrold"
  assert(t.Command("editor.action.spellcheck.addToDictionary"));
  assert(t.app->spellchecker.IsCorrect("wrold"));
  std::string dict = Paths::UserStateFile("dictionary.txt");
  assert(!dict.empty());
  assert(_Lines(TestApp::ReadFile(dict)) == std::vector<std::string>{"wrold"});

  assert(t.FramesUntil([&] { return a->SpellMarks().size() == 1; }));
  assert(_HasMark(a, 1, 10, 15));             // only "quikc" is left
  // b's marks were for the old word list too: gone once it draws again.
  OpenFile(t.Window(), (t.workspace / "b.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() == b && b->SpellMarks().empty(); }));
}
REGISTER_TEST(test_spellcheck_add_to_dictionary_command);

// Next / previous misspelling select the word and wrap around the file, like
// next/previous problem; with none, the cursor stays put.
void test_spellcheck_next_and_previous()
{
  TestApp t({{"a.txt", "hello wrold\nsome more text\nthe quikc fox\n"}, {"b.txt", "hello world\n"}}, "a.txt");
  _UseFixture(t);
  Editor *ed = _Open(t);
  assert(_WaitMarks(t, ed, 2));
  ed->cursor_a = ed->cursor_b = {0, 0};

  assert(t.Command("editor.action.spellcheck.next"));
  assert(ed->cursor_b == (BufferCurs{0, 6}) && ed->cursor_a == (BufferCurs{0, 11}));
  assert(t.Command("editor.action.spellcheck.next"));
  assert(ed->cursor_b == (BufferCurs{2, 4}) && ed->cursor_a == (BufferCurs{2, 9}));
  assert(t.Command("editor.action.spellcheck.next"));            // wraps to the first
  assert(ed->cursor_b == (BufferCurs{0, 6}) && ed->cursor_a == (BufferCurs{0, 11}));
  assert(t.Command("editor.action.spellcheck.previous"));        // and back round
  assert(ed->cursor_b == (BufferCurs{2, 4}) && ed->cursor_a == (BufferCurs{2, 9}));

  OpenFile(t.Window(), (t.workspace / "b.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != ed; }));
  Editor *clean = t.ActiveEditor();
  t.Frames(3);
  clean->cursor_a = clean->cursor_b = {0, 3};
  assert(!t.Command("editor.action.spellcheck.next"));
  assert(clean->cursor_a == (BufferCurs{0, 3}) && clean->cursor_b == (BufferCurs{0, 3}));
}
REGISTER_TEST(test_spellcheck_next_and_previous);

// Suggestions open in the quick-fix menu (no language server needed): picking
// one replaces the word; the last entry adds the word to the dictionary instead.
void test_spellcheck_suggest_menu()
{
  TestApp t({{"a.txt", "hello wrold\nsee helo\n"}}, "a.txt");
  _UseFixture(t);
  Editor *ed = _Open(t);
  assert(_WaitMarks(t, ed, 2));
  RedactorWindow &w = t.Window();

  ed->cursor_a = ed->cursor_b = {0, 2};       // "hello": nothing to fix
  assert(!t.Command("editor.action.spellcheck.suggest"));
  assert(!w.lsp_code_actions.open);

  ed->cursor_a = ed->cursor_b = {0, 11};      // at the end of "wrold" still counts
  assert(t.Command("editor.action.spellcheck.suggest"));
  assert(w.lsp_code_actions.open);
  const std::vector<LspCodeAction> &actions = w.lsp_code_actions.actions;
  assert(actions.size() >= 2);
  assert(actions[0].title == "world");
  assert(actions.back().title == "Add \"wrold\" to dictionary");
  t.Key(SDLK_RETURN);
  assert(!w.lsp_code_actions.open);
  assert(TestApp::Text(*ed) == "hello world\nsee helo\n");

  // The last entry: the word stays, and is accepted from now on.
  ed->cursor_a = ed->cursor_b = {1, 5};
  assert(t.Command("editor.action.spellcheck.suggest"));
  assert(w.lsp_code_actions.open);
  w.lsp_code_actions.selected = (int)w.lsp_code_actions.actions.size() - 1;
  t.Key(SDLK_RETURN);
  assert(TestApp::Text(*ed) == "hello world\nsee helo\n");
  assert(t.app->spellchecker.IsCorrect("helo"));
  assert(t.FramesUntil([&] { return ed->SpellMarks().empty(); }));
}
REGISTER_TEST(test_spellcheck_suggest_menu);

// Checking stays off the typing path and to what is on screen: a long file's
// far end isn't checked until it is scrolled to, an edit doesn't check inside
// the edit, and next-misspelling still finds what lies beyond the view.
void test_spellcheck_large_file_checks_lazily()
{
  std::string text = "hello wrold\n";
  for (int i = 1; i < 20000; i++) text += (i == 19990) ? "the quikc fox\n" : "the quick brown fox jumps over the lazy dog\n";
  TestApp t({{"big.txt", text}}, "big.txt");
  _UseFixture(t);
  Editor *ed = _Open(t);
  assert(_WaitMarks(t, ed));
  t.Frames(5);
  assert(_HasMark(ed, 0, 6, 11));
  assert(!_HasMarkOnLine(ed, 19990));          // far out of view: not checked yet
  for (const SpellMark &m : ed->SpellMarks()) assert(m.line < 1000);

  // An edit leaves the checking to the next frame.
  ed->cursor_a = ed->cursor_b = {0, (I32)std::string("hello wrold").size()};
  ed->Insert(" quikc");
  assert(!_HasMark(ed, 0, 12, 17));
  assert(t.FramesUntil([&] { return _HasMark(ed, 0, 12, 17); }));

  // Next misspelling scans ahead for it, and brings it into view.
  ed->cursor_a = ed->cursor_b = {1, 0};
  assert(t.Command("editor.action.spellcheck.next"));
  assert(ed->cursor_b == (BufferCurs{19990, 4}) && ed->cursor_a == (BufferCurs{19990, 9}));
  assert(t.FramesUntil([&] { return _HasMark(ed, 19990, 4, 9); }));
}
REGISTER_TEST(test_spellcheck_large_file_checks_lazily);

// End to end with the machine's own dictionary, loaded in the background the
// first time an editor asks: misspelled comments get marked, ALL CAPS markers
// and correct words don't.
void test_spellcheck_with_system_dictionary()
{
  if (!std::filesystem::exists("/usr/share/dict/words")) TestSkip("no /usr/share/dict/words");
  TestApp t({{"a.cpp", "// Parser for the configuraton file: TODO handle includes.\n"
                       "int x = 1;  // a coment line\n"}},
            "a.cpp");
  Editor *ed = _Open(t);
  assert(t.FramesUntil([&] { return ed->SpellMarks().size() >= 2; }, 3000));
  t.Frames(2);
  assert(_HasMark(ed, 0, 18, 30));   // configuraton
  assert(_HasMark(ed, 1, 17, 23));   // coment
  assert(ed->SpellMarks().size() == 2);
}
REGISTER_TEST(test_spellcheck_with_system_dictionary);
