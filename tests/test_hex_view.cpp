// A read-only hex view for files that aren't text: detection by content,
// hexdump-style rows read a page at a time, a byte cursor, Go to offset, and
// reopening any file as hex and back (#468).
//
// ---------------------------------------------------------------------------
// Contract for the implementation (every new symbol, command and behavior
// these tests assume, one line each):
//
//   DocDetect.hpp: constexpr UZ DOC_SNIFF_BYTES = 8192;  how much of a file's head is sniffed
//   DocDetect.hpp: auto DocIsBinary(std::string_view head) -> bool;  NUL byte, or not valid UTF-8 (a multi-byte character cut off at the end of `head` doesn't count)
//   src/TextEngine/HexView.hpp/.cpp (in TextEngine/_amalgam.cpp, like ImageView): struct HexView
//   HexView::BYTES_PER_ROW: static constexpr U64 = 16
//   HexView::FormatRow(U64 offset, std::span<const U8> bytes) -> std::string  (static) one `hexdump -C` row: "%08llx", two spaces, "xx " per byte with one extra space after the 8th, a partial row padded so '|' is at column 60 (more offset digits push it right), then "|ascii|" with '.' for anything outside 0x20..0x7e
//   HexView::ParseOffset(std::string_view) -> std::optional<U64>  (static) decimal or 0x/0X hex, surrounding spaces ignored, anything else nullopt
//   HexView::Open(std::string_view path) -> bool; fields file_path, file_size (U64), loaded, error_msg
//   HexView::ByteAt(U64 offset) -> std::optional<U8>   reads (and caches) only the page holding it; nullopt past the end
//   HexView::RowCount() const -> U64                   ceil(file_size / 16)
//   HexView::RowText(U64 row) -> std::string           FormatRow of that row's bytes
//   HexView::bytes_read (U64)                           total bytes read from the file so far (never the whole of a big file)
//   HexView::cursor, HexView::anchor (U64)              the byte cursor and the selection's other end; selection is [min, max] inclusive
//   HexView::SelectionSize() const -> U64               |cursor - anchor| + 1
//   HexView::GotoOffset(U64) -> void                    clamps to the last byte, collapses the selection, scrolls the byte into view
//   HexView::top_row (U64), HexView::VisibleRows() const -> U64   first row shown, rows that fit the last drawn rect
//   HexView::CellRect(U64 offset) const -> Rect         the byte's hex cell in window coordinates, as last drawn
//   HexView::StatusText() -> std::string                "Offset 0x10 (16): 0x41 = 65 'A'"; no quoted char for a byte outside 0x20..0x7e; " (N bytes sel)" appended when N > 1; "Empty file" for 0 bytes
//   HexView : ContentView (ContentKind::HEX); Draw(Editor&, Rect, GfxBuilder&, ResourcePack&) / Event(Editor&, SDL_Event&, ResourcePack&) -> bool overrides
//   HexView keys: Left/Right +-1 byte, Up/Down +-16, Home/End to the row's first/last byte, PageDown/PageUp a screen of rows; Shift extends the selection
//   Editor: content_view holds it; bool IsHex() const; HexView *Hex() const; HasTextContent() false (no scrollbars, minimap, autosave)
//   Editor(lsp, hl, res, registry, path) on a binary file makes a hex editor (no BinaryFileError, no buffer of the file, never the system app); images keep ImageView
//   Editor::ReopenAsHex() -> bool / Editor::ReopenAsText() -> bool  in place, same tab
//   Command "view.reopenAsHex", title "Reopen Editor as Hex": any file tab not already hex and not dirty (else not enabled: Execute returns false)
//   Command "view.reopenAsText", title "Reopen Editor as Text": a hex tab whose file is text (else not enabled)
//   Ctrl+G (workbench.action.gotoLine) in a hex tab: the ":" prompt takes an offset (ParseOffset) and Enter moves the cursor there
//   Status bar for a hex tab shows HexView::StatusText() instead of Ln/Col, indentation and line endings
//   Typing, Backspace, Delete, Undo and Save change nothing in a hex tab: not dirty, file untouched
// ---------------------------------------------------------------------------

#include "test_app.hpp"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/HexView.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <vector>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/resource.h>
#endif

namespace fs = std::filesystem;

namespace {

std::string _Bytes(std::initializer_list<int> bytes)
{
  std::string s;
  for (int b : bytes) s.push_back((char)b);
  return s;
}

std::span<const U8> _Span(const std::string &s) { return {(const U8 *)s.data(), s.size()}; }

// The active tab once it is a hex view.
Editor *_OpenHex(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->IsHex(); }));
  t.Frames(3);
  return t.ActiveEditor();
}

Editor *_OpenText(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(3);
  return t.ActiveEditor();
}

bool _BufferEmpty(const Editor &ed) { return TestApp::Text(ed).empty(); }

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
// The most memory this process has held at once, in bytes.
U64 _PeakRss()
{
  rusage usage{};
  getrusage(RUSAGE_SELF, &usage);
#ifdef __APPLE__
  return (U64)usage.ru_maxrss;          // bytes on macOS
#else
  return (U64)usage.ru_maxrss * 1024;   // KiB on Linux
#endif
}
#endif

} // namespace

// What counts as binary, from a file's head alone: a NUL, or bytes that aren't
// UTF-8. Non-ASCII UTF-8 is text, and a character cut in two by the end of the
// sniffed chunk mustn't make a text file look binary.
void test_hex_detects_binary_by_content()
{
  assert(DOC_SNIFF_BYTES == 8192);
  assert(!DocIsBinary(""));
  assert(!DocIsBinary("plain text\nwith lines\r\n\ttabs\n"));
  assert(!DocIsBinary("P\xc5\x99\xc3\xadli\xc5\xa1 \xc5\xbelu\xc5\xa5ou\xc4\x8dk\xc3\xbd k\xc5\xaf\xc5\x88 \xf0\x9f\x90\x8e\n"));
  assert(DocIsBinary(std::string("text\0more text", 14)));
  assert(DocIsBinary(_Bytes({0x7f, 'E', 'L', 'F', 2, 1, 1, 0})));
  assert(DocIsBinary("\xc0\xc1\xf5\xff\x80 not utf-8"));

  // "é" is two bytes; the sniffed head ends after the first.
  std::string cut = std::string(DOC_SNIFF_BYTES - 1, 'a') + "\xc3\xa9";
  assert(!DocIsBinary(std::string_view(cut).substr(0, DOC_SNIFF_BYTES)));
  // A lead byte in the middle with no continuation is not a cut character.
  assert(DocIsBinary("ab\xc3" "cd"));
}
REGISTER_TEST(test_hex_detects_binary_by_content);

// Rows are `hexdump -C` rows: easy to read, easy to compare against the tool.
// A short last row is padded so its ASCII column lines up with the others.
void test_hex_format_row()
{
  assert(HexView::BYTES_PER_ROW == 16);
  std::string full = std::string("Hello, world!\n", 14) + _Bytes({0x00, 0xff});
  assert(HexView::FormatRow(0, _Span(full)) ==
         "00000000  48 65 6c 6c 6f 2c 20 77  6f 72 6c 64 21 0a 00 ff  |Hello, world!...|");

  std::string abc = "ABC";
  std::string row = HexView::FormatRow(0x10, _Span(abc));
  assert(row == "00000010  41 42 43" + std::string(42, ' ') + "|ABC|");
  assert(row.find('|') == 60);

  // Past the 8th byte the extra gap is there, and the padding still lands '|' at 60.
  std::string ten = "0123456789";
  row = HexView::FormatRow(0x20, _Span(ten));
  assert(row.rfind("00000020  30 31 32 33 34 35 36 37  38 39 ", 0) == 0);
  assert(row.find('|') == 60 && row.substr(60) == "|0123456789|");

  // DEL, high bytes and controls are dots; space and '~' print.
  std::string edges = _Bytes({0x1f, 0x20, 0x7e, 0x7f, 0x80});
  assert(HexView::FormatRow(0, _Span(edges)).substr(60) == "|. ~..|");

  // Offsets past 4 GiB get more digits rather than wrapping.
  std::string one = "Z";
  assert(HexView::FormatRow(0x100000000ull, _Span(one)).rfind("100000000  5a ", 0) == 0);
}
REGISTER_TEST(test_hex_format_row);

// Offsets as typed into Go to: decimal or 0x hex; anything else is no offset.
void test_hex_parse_offset()
{
  assert(HexView::ParseOffset("0") == 0u);
  assert(HexView::ParseOffset("64") == 64u);
  assert(HexView::ParseOffset("0x40") == 64u);
  assert(HexView::ParseOffset("0XfF") == 255u);
  assert(HexView::ParseOffset("  0x10 ") == 16u);
  assert(HexView::ParseOffset("0x1000000000") == 0x1000000000ull);
  assert(!HexView::ParseOffset(""));
  assert(!HexView::ParseOffset("0x"));
  assert(!HexView::ParseOffset("12abc"));
  assert(!HexView::ParseOffset("-5"));
  assert(!HexView::ParseOffset("zz"));
}
REGISTER_TEST(test_hex_parse_offset);

// Opening a binary file gives a hex tab, not a refusal or a hand-off to the
// system's app; text, UTF-8 and images open as before. The hex tab holds no
// text buffer of the file.
void test_hex_binary_file_opens_as_hex_tab()
{
  std::string blob = _Bytes({0x00, 0x01, 0x02, 0x03}) + "hello";
  std::string png = _Bytes({0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 0x0d, 'I', 'H', 'D', 'R'});
  TestApp t({{"blob.bin", blob},
             {"garbage.dat", "\xc0\xc1\xf5\xff\x80 not utf-8"},
             {"plain.txt", "just text\n"},
             {"czech.txt", "P\xc5\x99\xc3\xadli\xc5\xa1 \xc5\xbelu\xc5\xa5ou\xc4\x8dk\xc3\xbd\n"},
             {"logo.png", png}},
            "blob.bin");
  Editor *ed = _OpenHex(t);
  assert(fs::path(ed->file_target.filename).filename() == "blob.bin");
  assert(!ed->IsImage() && !ed->is_dirty && _BufferEmpty(*ed));
  HexView *hex = ed->Hex();
  assert(hex->loaded && hex->error_msg.empty());
  assert(hex->file_size == blob.size() && hex->RowCount() == 1);
  assert(hex->ByteAt(0) == 0x00 && hex->ByteAt(4) == (U8)'h' && !hex->ByteAt(blob.size()));
  assert(hex->RowText(0) == HexView::FormatRow(0, _Span(blob)));
  assert(hex->cursor == 0 && hex->anchor == 0);

  OpenFile(t.Window(), (t.workspace / "garbage.dat").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != ed; }));
  assert(t.ActiveEditor()->IsHex());

  for (const char *name : {"plain.txt", "czech.txt"}) {
    OpenFile(t.Window(), (t.workspace / name).string());
    assert(t.FramesUntil([&] {
      return t.ActiveEditor() && fs::path(t.ActiveEditor()->file_target.filename).filename() == name;
    }));
    assert(!t.ActiveEditor()->IsHex() && !t.ActiveEditor()->IsImage());
    assert(TestApp::Text(*t.ActiveEditor()) == TestApp::ReadFile(t.workspace / name));
  }

  // A PNG holds NULs too, but by its name it stays an image.
  OpenFile(t.Window(), (t.workspace / "logo.png").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->IsImage(); }));
  assert(!t.ActiveEditor()->IsHex());
}
REGISTER_TEST(test_hex_binary_file_opens_as_hex_tab);

// The Editor itself, outside the app: a binary file makes a hex editor where
// it used to throw BinaryFileError, also when the NUL comes after the sniffed
// head (the whole-file check that follows must not throw either).
void test_hex_editor_constructor_makes_hex_view()
{
  fs::path dir = TestTempDir("hex_ctor");
  fs::path head_bin = dir / "head.bin";
  fs::path late_bin = dir / "late.bin";
  std::ofstream(head_bin, std::ios::binary) << std::string("\x00\x01\x02\x03", 4);
  std::ofstream(late_bin, std::ios::binary) << std::string(DOC_SNIFF_BYTES * 2, 'a') + std::string("\0tail", 5);

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  {
    Editor ed(lsp, hl, res, registry, head_bin.string());
    assert(ed.IsHex() && !ed.IsImage() && !ed.is_dirty && _BufferEmpty(ed));
    assert(ed.Hex()->file_size == 4 && ed.Hex()->ByteAt(3) == 0x03);
  }
  {
    Editor ed(lsp, hl, res, registry, late_bin.string());
    assert(ed.IsHex() && _BufferEmpty(ed));
    assert(ed.Hex()->file_size == DOC_SNIFF_BYTES * 2 + 5);
    assert(ed.Hex()->ByteAt(DOC_SNIFF_BYTES * 2) == 0x00);
  }
}
REGISTER_TEST(test_hex_editor_constructor_makes_hex_view);

// A file whose size isn't a multiple of 16 ends in a short row; the rows
// drawn carry the offsets of the rows.
void test_hex_last_partial_row()
{
  std::string data;
  for (int i = 0; i < 35; i++) data.push_back((char)(i == 0 ? 0 : 'A' + i % 26));
  TestApp t({{"data.bin", data}}, "data.bin");
  Editor *ed = _OpenHex(t);
  HexView *hex = ed->Hex();
  assert(hex->file_size == 35 && hex->RowCount() == 3);
  assert(hex->RowText(2) == HexView::FormatRow(32, _Span(data.substr(32))));
  assert(hex->RowText(2).find('|') == 60);
  assert(hex->ByteAt(34) == (U8)data[34] && !hex->ByteAt(35));

  // The cursor can't go past the last byte.
  hex->GotoOffset(1000);
  assert(hex->cursor == 34 && hex->anchor == 34);

  // A frame of the hex tab shows each row's offset.
  GfxBuffer buf = {};
  GfxBuilder gfx = GfxBuilder::Begin(&buf);
  ed->DrawContent(gfx, t.Window().res.pack);
  bool row1 = false, row2 = false;
  for (const GfxCmd &cmd : buf.commands) {
    if (cmd.type != GfxCmd::Type::TEXT) continue;
    if (cmd.text.find("00000010") != std::string_view::npos) row1 = true;
    if (cmd.text.find("00000020") != std::string_view::npos) row2 = true;
  }
  assert(row1 && row2);
}
REGISTER_TEST(test_hex_last_partial_row);

// A big binary file opens without being read whole: only the pages shown (and
// the sniffed head) come off the disk, even after jumping to the end, and no
// text buffer or full copy of the file is ever made.
void test_hex_large_file_reads_by_page()
{
  const U64 size = 128ull * 1024 * 1024;
  fs::path big = TestTempDir("hex_big") / "big.bin";
  {
    std::ofstream out(big, std::ios::binary);
    out << _Bytes({0x7f, 'E', 'L', 'F', 2, 1, 1, 0});
  }
  fs::resize_file(big, size);  // sparse: the rest reads as zeros
  {
    std::fstream out(big, std::ios::binary | std::ios::in | std::ios::out);
    out.seekp((std::streamoff)(size - 5));
    out.put((char)0xab);
  }

  TestApp t({{"a.txt", "x\n"}}, "a.txt");
  _OpenText(t);
  t.Frames(10);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
  U64 rss_before = _PeakRss();
#endif

  OpenFile(t.Window(), big.string());
  Editor *ed = _OpenHex(t);
  HexView *hex = ed->Hex();
  assert(hex->file_size == size && hex->RowCount() == size / 16);
  assert(_BufferEmpty(*ed));
  assert(hex->ByteAt(0) == 0x7f && hex->ByteAt(1) == (U8)'E');

  hex->GotoOffset(size - 1);
  t.Frames(3);
  assert(hex->cursor == size - 1);
  assert(hex->top_row <= size / 16 - 1 && size / 16 - 1 < hex->top_row + hex->VisibleRows());
  assert(hex->ByteAt(size - 5) == 0xab && hex->ByteAt(size - 1) == 0x00 && !hex->ByteAt(size));
  std::string tail(16, '\0');
  tail[11] = (char)0xab;
  assert(hex->RowText(size / 16 - 1) == HexView::FormatRow(size - 16, _Span(tail)));

  assert(hex->bytes_read < 1024 * 1024);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
  // Reading the file whole, even once to sniff or hash it, would show here.
  assert(_PeakRss() - rss_before < 48ull * 1024 * 1024);
#endif
}
REGISTER_TEST(test_hex_large_file_reads_by_page);

// The cursor moves by byte and row with the keys, Shift selects, and a click
// on a byte's hex cell puts the cursor on it.
void test_hex_cursor_keys_and_click()
{
  std::string data(256, '\0');
  for (int i = 0; i < 256; i++) data[i] = (char)i;
  TestApp t({{"all.bin", data}}, "all.bin");
  Editor *ed = _OpenHex(t);
  HexView *hex = ed->Hex();

  t.Key(SDLK_RIGHT);
  assert(hex->cursor == 1 && hex->anchor == 1);
  t.Key(SDLK_DOWN);
  assert(hex->cursor == 17 && hex->SelectionSize() == 1);
  t.Key(SDLK_RIGHT, SDL_KMOD_SHIFT);
  t.Key(SDLK_RIGHT, SDL_KMOD_SHIFT);
  assert(hex->cursor == 19 && hex->anchor == 17 && hex->SelectionSize() == 3);
  t.Key(SDLK_END);
  assert(hex->cursor == 31 && hex->anchor == 31);
  t.Key(SDLK_HOME);
  assert(hex->cursor == 16);
  t.Key(SDLK_UP);
  t.Key(SDLK_LEFT);  // already at the first byte: stays
  assert(hex->cursor == 0);
  // A screen of rows down, but no further than the last byte.
  t.Key(SDLK_PAGEDOWN);
  assert(hex->VisibleRows() > 1);
  assert(hex->cursor == std::min<U64>(hex->VisibleRows() * 16, 255));
  t.Key(SDLK_PAGEUP);
  assert(hex->cursor == 0);

  t.Frames(2);
  Rect cell = hex->CellRect(0x23);
  assert(cell.w > 0 && cell.h > 0);
  t.Click(cell.x + cell.w / 2, cell.y + cell.h / 2);
  assert(hex->cursor == 0x23 && hex->anchor == 0x23);
}
REGISTER_TEST(test_hex_cursor_keys_and_click);

// The status bar's text for a hex tab: where the cursor is and the byte's
// value, plus the size of a selection.
void test_hex_status_text()
{
  std::string data = std::string(16, 'x') + "A" + std::string("\0\n\xff", 3);
  TestApp t({{"s.bin", data}, {"empty.txt", ""}}, "s.bin");
  Editor *ed = _OpenHex(t);
  HexView *hex = ed->Hex();

  hex->GotoOffset(16);
  assert(hex->StatusText() == "Offset 0x10 (16): 0x41 = 65 'A'");
  hex->GotoOffset(17);
  assert(hex->StatusText() == "Offset 0x11 (17): 0x00 = 0");
  hex->GotoOffset(19);
  assert(hex->StatusText() == "Offset 0x13 (19): 0xff = 255");
  hex->anchor = 16;
  assert(hex->StatusText() == "Offset 0x13 (19): 0xff = 255 (4 bytes sel)");

  // An empty file as hex has no rows and says so.
  OpenFile(t.Window(), (t.workspace / "empty.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != ed; }));
  assert(t.Command("view.reopenAsHex"));
  Editor *empty = _OpenHex(t);
  assert(empty->Hex()->RowCount() == 0 && empty->Hex()->StatusText() == "Empty file");
}
REGISTER_TEST(test_hex_status_text);

// Ctrl+G in a hex tab asks for an offset, decimal or 0x, and Enter puts the
// cursor there with its row in view; past the end goes to the last byte.
void test_hex_goto_offset()
{
  std::string data(4096, '\0');
  for (size_t i = 0; i < data.size(); i++) data[i] = (char)(i * 7);
  TestApp t({{"g.bin", data}}, "g.bin");
  Editor *ed = _OpenHex(t);
  HexView *hex = ed->Hex();
  RedactorWindow &w = t.Window();
  assert(hex->top_row == 0 && hex->VisibleRows() > 0 && hex->VisibleRows() < 240);

  t.Key(SDLK_G, SDL_KMOD_CTRL);
  t.Type("");  // the shortcut's own text event is dropped (see test_app_ui_quick_open)
  assert(w.file_switcher.open);
  t.Type("0xf00");
  t.Frames(2);
  assert(w.file_switcher.item_count == 1);
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(!w.file_switcher.open);
  assert(hex->cursor == 0xf00 && hex->anchor == 0xf00);
  assert(hex->top_row <= 0xf0 && 0xf0 < hex->top_row + hex->VisibleRows());

  t.Key(SDLK_G, SDL_KMOD_CTRL);
  t.Type("");
  t.Type("32");
  t.Frames(2);
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(hex->cursor == 32);

  t.Key(SDLK_G, SDL_KMOD_CTRL);
  t.Type("");
  t.Type("999999");
  t.Frames(2);
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(hex->cursor == 4095);

  // Not an offset: nothing to pick, the cursor stays.
  t.Key(SDLK_G, SDL_KMOD_CTRL);
  t.Type("");
  t.Type("zz");
  t.Frames(2);
  assert(w.file_switcher.item_count == 0);
  t.Key(SDLK_ESCAPE);
  t.Frames(2);
  assert(hex->cursor == 4095);
}
REGISTER_TEST(test_hex_goto_offset);

// Any file can be reopened as hex in its own tab and back to text, with the
// text as it was. A tab with unsaved edits can't (the hex view shows the disk,
// the edits would vanish from sight); a binary file has no text to go back to;
// an image can be looked at as hex.
void test_hex_reopen_as_hex_and_text()
{
  std::string png = _Bytes({0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 0x0d});
  TestApp t({{"a.txt", "Hello\n"}, {"b.bin", std::string("\0\1", 2)}, {"i.png", png}}, "a.txt");
  _OpenText(t);
  const Command *to_hex = t.app->commands.Get("view.reopenAsHex");
  const Command *to_text = t.app->commands.Get("view.reopenAsText");
  assert(to_hex && to_hex->title == "Reopen Editor as Hex");
  assert(to_text && to_text->title == "Reopen Editor as Text");
  size_t tabs = t.app->editor_controller.editors.size();

  assert(!t.Command("view.reopenAsText"));  // already text
  assert(t.Command("view.reopenAsHex"));
  Editor *ed = _OpenHex(t);
  assert(t.app->editor_controller.editors.size() == tabs);
  assert(fs::path(ed->file_target.filename).filename() == "a.txt");
  assert(ed->Hex()->file_size == 6 && ed->Hex()->ByteAt(0) == (U8)'H' && ed->Hex()->ByteAt(5) == (U8)'\n');
  assert(!t.Command("view.reopenAsHex"));  // already hex

  assert(t.Command("view.reopenAsText"));
  assert(t.FramesUntil([&] { return t.ActiveEditor() && !t.ActiveEditor()->IsHex(); }));
  ed = t.ActiveEditor();
  assert(t.app->editor_controller.editors.size() == tabs);
  assert(TestApp::Text(*ed) == "Hello\n" && !ed->is_dirty);

  // Unsaved edits: stays text, edits kept.
  t.Type("x");
  assert(ed->is_dirty);
  assert(!t.Command("view.reopenAsHex"));
  assert(!t.ActiveEditor()->IsHex() && TestApp::Text(*t.ActiveEditor()) == "xHello\n");

  // A binary file stays hex.
  OpenFile(t.Window(), (t.workspace / "b.bin").string());
  Editor *bin = _OpenHex(t);
  assert(!t.Command("view.reopenAsText"));
  assert(t.ActiveEditor() == bin && bin->IsHex());

  // An image as hex.
  OpenFile(t.Window(), (t.workspace / "i.png").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->IsImage(); }));
  assert(t.Command("view.reopenAsHex"));
  Editor *img = _OpenHex(t);
  assert(!img->IsImage() && img->Hex()->file_size == png.size() && img->Hex()->ByteAt(1) == (U8)'P');
}
REGISTER_TEST(test_hex_reopen_as_hex_and_text);

// The hex view is read-only: typing, deleting, undo and save leave the tab
// clean and the file's bytes as they were.
void test_hex_is_read_only()
{
  std::string data = _Bytes({0x00, 0x10, 0x20, 0x30, 0x40});
  TestApp t({{"r.bin", data}}, "r.bin");
  Editor *ed = _OpenHex(t);
  ed->Hex()->GotoOffset(2);

  t.Type("zz");
  t.Key(SDLK_BACKSPACE);
  t.Key(SDLK_DELETE);
  t.Key(SDLK_RETURN);
  t.Command("editor.action.undo");          // whether or not it runs here, it mustn't edit
  t.Command("workbench.action.saveFile");
  t.Frames(3);

  ed = t.ActiveEditor();
  assert(ed->IsHex() && !ed->is_dirty && _BufferEmpty(*ed));
  assert(ed->Hex()->file_size == data.size() && ed->Hex()->ByteAt(2) == 0x20);
  assert(TestApp::ReadFile(t.workspace / "r.bin") == data);
}
REGISTER_TEST(test_hex_is_read_only);
