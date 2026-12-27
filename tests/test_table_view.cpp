#include "test_common.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/TableView.hpp"
#include "Redactor/CrashRecovery.hpp"
#include "Redactor/EditorController.hpp"
#include <cstdio>
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"
#include <cassert>
#include <string>

// An editor showing `text` as a table in an 800x600 pane, with no fonts
// loaded (text measures 8 px per byte, 16 px high).
struct TableFixture
{
  LspService lsp{std::vector<LspLaunch>{}};
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed{lsp, hl, res, registry};
  GfxBuffer gfx_buf = {};

  explicit TableFixture(std::string_view text)
  {
    ed.buffer.Insert({0, 0}, text);
    ed.SetCanShowTable(true);
    ed.is_focused = true;
    ed.rect = {0, 0, 800, 600};
    ed.ToggleTableView(res);
    Draw();
  }
  TableView &tv() { return *ed.Table(); }
  void Draw()
  {
    GfxBuilder gfx = GfxBuilder::Begin(&gfx_buf);
    tv().Draw(ed, ed.rect, gfx, res);
  }
  std::string Text() { return ed.buffer.GetRange(ed.buffer.GetWholeRange()); }
  void Key(SDL_Keycode key, SDL_Keymod mod = 0)
  {
    SDL_Event e{};
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.key = key;
    e.key.mod = mod;
    ed.Event(e, res);
    Draw();
  }
  void Type(const char *text)
  {
    SDL_Event e{};
    e.type = SDL_EVENT_TEXT_INPUT;
    e.text.text = text;
    ed.Event(e, res);
    Draw();
  }
  void Mouse(Uint32 type, Uint8 button, Vector2f at, Uint8 clicks = 1, SDL_Keymod mod = 0)
  {
    SDL_Event e{};
    e.type = type;
    if (type == SDL_EVENT_MOUSE_MOTION) {
      e.motion.x = at.x;
      e.motion.y = at.y;
      e.motion.state = button ? SDL_BUTTON_MASK(button) : 0;
    } else {
      e.button.button = button;
      e.button.x = at.x;
      e.button.y = at.y;
      e.button.clicks = clicks;
    }
    SDL_SetModState(mod);
    ed.Event(e, res);
    SDL_SetModState(SDL_KMOD_NONE);
    Draw();
  }
  void Click(Vector2f at, SDL_Keymod mod = 0, Uint8 clicks = 1)
  {
    Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, at, clicks, mod);
    Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, at, clicks, mod);
  }
  Vector2f CellCenter(I32 row, I32 col)
  {
    Rect r = tv().CellRect(row, col);
    return {r.x + r.w / 2, r.y + r.h / 2};
  }
};

void test_table_view_reads_csv()
{
  TableFixture f("name,note\nann,\"a, b\"\nbob,\"two\nlines\"\n");
  assert(f.tv().index.RowCount() == 3);
  assert(f.tv().index.ColCount() == 2);
  assert(f.tv().index.Cell(f.ed.buffer, 1, 1) == "a, b");
  // The view follows edits made to the text.
  f.ed.buffer.Insert({0, 0}, "x,y\n");
  f.Draw();
  assert(f.tv().index.RowCount() == 4);
}
REGISTER_TEST(test_table_view_reads_csv);

void test_table_view_hit_test()
{
  TableFixture f("a,b\n1,2\n3,4\n");
  TableView &tv = f.tv();
  Rect cell = tv.CellRect(1, 1);
  assert(cell.x >= f.ed.rect.x + tv.gutter_w && cell.y >= f.ed.rect.y + tv.row_h);
  TableHit hit = tv.HitTest(f.CellCenter(1, 1));
  assert(hit.kind == TableHit::Kind::CELL && hit.row == 1 && hit.col == 1);
  hit = tv.HitTest({f.ed.rect.x + 2, cell.y + 2});
  assert(hit.kind == TableHit::Kind::ROW && hit.row == 1);
  hit = tv.HitTest({cell.x + cell.w / 2, f.ed.rect.y + 2});
  assert(hit.kind == TableHit::Kind::COLUMN && hit.col == 1);
  hit = tv.HitTest({cell.x + cell.w, f.ed.rect.y + tv.row_h * 0.75f});
  assert(hit.kind == TableHit::Kind::COLUMN_BORDER && hit.col == 1);
  hit = tv.HitTest({f.ed.rect.x + 2, f.ed.rect.y + 2});
  assert(hit.kind == TableHit::Kind::CORNER);
  hit = tv.HitTest({f.ed.rect.x + 700, f.ed.rect.y + 500});
  assert(hit.kind == TableHit::Kind::NONE);
}
REGISTER_TEST(test_table_view_hit_test);

void test_table_view_scrolls_within_the_table()
{
  std::string text;
  for (int i = 0; i < 1000; i++) text += std::to_string(i) + ",x\n";
  TableFixture f(text);
  SDL_Event wheel{};
  wheel.type = SDL_EVENT_MOUSE_WHEEL;
  wheel.wheel.y = -5;  // down
  wheel.wheel.mouse_x = 100;
  wheel.wheel.mouse_y = 100;
  f.ed.Event(wheel, f.res);
  f.Draw();
  assert(f.tv().scroll.y > 0);
  f.tv().scroll.y = 1e9f;  // far past the end: pulled back
  f.Draw();
  F32 max_y = 1000 * f.tv().row_h - (f.ed.rect.h - f.tv().row_h);
  assert(f.tv().scroll.y <= max_y + 0.5f && f.tv().scroll.y >= max_y - 0.5f);
  wheel.wheel.y = 1000;
  f.ed.Event(wheel, f.res);
  f.Draw();
  assert(f.tv().scroll.y == 0);
}
REGISTER_TEST(test_table_view_scrolls_within_the_table);

void test_table_selection_mouse_and_keys()
{
  TableFixture f("a,b,c\n1,2,3\n4,5,6\n7,8,9\n");
  f.tv().SetHeader(false);
  f.Draw();
  TableView &tv = f.tv();
  f.Click(f.CellCenter(1, 1));
  assert(tv.active_row == 1 && tv.active_col == 1 && tv.sel_mode == TableView::SelMode::CELLS);
  f.Click(f.CellCenter(2, 2), SDL_KMOD_SHIFT);
  TableView::Sel s = tv.Selection();
  assert(s.row0 == 1 && s.col0 == 1 && s.row1 == 2 && s.col1 == 2);

  f.Key(SDLK_DOWN);
  assert(tv.active_row == 3 && tv.active_col == 2);
  s = tv.Selection();
  assert(s.row0 == 3 && s.row1 == 3);                // moving collapses the selection
  f.Key(SDLK_DOWN);
  assert(tv.active_row == 3);                         // stays on the last row
  f.Key(SDLK_LEFT, SDL_KMOD_SHIFT);
  s = tv.Selection();
  assert(s.col0 == 1 && s.col1 == 2);
  f.Key(SDLK_TAB);
  assert(tv.active_col == 2);
  f.Key(SDLK_TAB, SDL_KMOD_SHIFT);
  assert(tv.active_col == 1);
  f.Key(SDLK_HOME, SDL_KMOD_CTRL);
  assert(tv.active_row == 0 && tv.active_col == 0);

  // Rows and columns from the strips.
  f.Click({f.ed.rect.x + 2, f.CellCenter(2, 0).y});
  assert(tv.sel_mode == TableView::SelMode::ROWS);
  s = tv.Selection();
  assert(s.row0 == 2 && s.row1 == 2 && s.col0 == 0 && s.col1 == 2);
  f.Click({f.CellCenter(0, 1).x, f.ed.rect.y + 2});
  assert(tv.sel_mode == TableView::SelMode::COLUMNS);
  s = tv.Selection();
  assert(s.col0 == 1 && s.col1 == 1 && s.row0 == 0 && s.row1 == 3);

  // Dragging across cells selects a block.
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, f.CellCenter(0, 0));
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, f.CellCenter(2, 1));
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, f.CellCenter(2, 1));
  s = tv.Selection();
  assert(s.row0 == 0 && s.col0 == 0 && s.row1 == 2 && s.col1 == 1);

  f.Key(SDLK_A, SDL_KMOD_CTRL);
  s = tv.Selection();
  assert(s.row0 == 0 && s.col0 == 0 && s.row1 == 3 && s.col1 == 2);
}
REGISTER_TEST(test_table_selection_mouse_and_keys);

void test_table_copy()
{
  TableFixture f("a,b,c\n1,\"x\"\"y\",3\n4,5,6\n");
  f.tv().SetHeader(false);
  f.Draw();
  TableView &tv = f.tv();
  tv.Select(1, 0, false);
  tv.Select(2, 1, true);
  assert(tv.CopyText(f.ed) == "1\t\"x\"\"y\"\n4\t5");   // a quote in a value gets quoted
  tv.SelectRows(2, false);
  assert(tv.CopyText(f.ed) == "4\t5\t6");
  tv.SelectColumns(2, false);
  assert(tv.CopyText(f.ed) == "c\n3\n6");
}
REGISTER_TEST(test_table_copy);

void test_table_toggle_off_puts_cursor_on_active_cell()
{
  TableFixture f("a,b\n1,\xC3\xA9x\n");
  f.tv().Select(1, 1, false);
  f.ed.ToggleTableView(f.res);
  assert(!f.ed.IsTableShown());
  assert(f.ed.cursor_a.line == 1 && f.ed.cursor_a.column == 2);
}
REGISTER_TEST(test_table_toggle_off_puts_cursor_on_active_cell);

void test_table_header()
{
  TableFixture numbers("name,age\nann,31\nbob,42\n");
  assert(numbers.tv().header);                        // labels over a numeric column
  assert(numbers.tv().FirstDataRow() == 1);
  TableHit hit = numbers.tv().HitTest(numbers.CellCenter(1, 0));
  assert(hit.kind == TableHit::Kind::CELL && hit.row == 1);   // row 0 is in the strip
  TableFixture text("a,b\nc,d\n");
  assert(!text.tv().header);                          // nothing numeric: no guess
  text.tv().SetHeader(true);
  assert(text.tv().settings_changed && text.tv().FirstDataRow() == 1);
  assert(text.tv().active_row >= 1);
  TableFixture blank("x,y\n1,2\n");
  assert(TableView::GuessHeader(blank.tv().index, blank.ed.buffer));
  TableFixture first_numeric("1,2\n3,4\n");
  assert(!TableView::GuessHeader(first_numeric.tv().index, first_numeric.ed.buffer));
}
REGISTER_TEST(test_table_header);

void test_table_hidden_columns_skipped()
{
  TableFixture f("a,b,c,d\n1,2,3,4\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.HideColumns(1, 2);
  f.Draw();
  assert(tv.IsHidden(1) && tv.IsHidden(2) && tv.ColWidth(1) == 0);
  tv.Select(0, 0, false);
  f.Key(SDLK_RIGHT);
  assert(tv.active_col == 3);                          // skips b and c
  f.Key(SDLK_LEFT);
  assert(tv.active_col == 0);
  tv.Select(0, 0, false);
  tv.Select(1, 3, true);
  assert(tv.CopyText(f.ed) == "a\td\n1\t4");
  // The marker where they were shows them again.
  Rect d = tv.CellRect(0, 3);
  TableHit hit = tv.HitTest({d.x, f.ed.rect.y + 2});
  assert(hit.kind == TableHit::Kind::HIDDEN_MARKER && hit.col == 1);
  f.Click({d.x, f.ed.rect.y + 2});
  assert(!tv.IsHidden(1) && !tv.IsHidden(2));
  // At least one column stays visible.
  tv.HideColumns(0, 3);
  assert(!tv.IsHidden(0) || !tv.IsHidden(3));
}
REGISTER_TEST(test_table_hidden_columns_skipped);

void test_table_resize_columns()
{
  TableFixture f("a,b\n1,2\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  f.Draw();
  F32 before = tv.ColWidth(0);
  Rect a = tv.CellRect(0, 0);
  Vector2f border = {a.x + a.w, f.ed.rect.y + tv.row_h * 0.75f};
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, border);
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, {border.x + 50, border.y});
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, {border.x + 50, border.y});
  assert(tv.ColWidth(0) == before + 50 && tv.settings_changed);
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, {border.x + 50, border.y});
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, {border.x - 500, border.y});
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, {border.x - 500, border.y});
  assert(tv.ColWidth(0) == TableView::MIN_COL_W);
  // Double-click fits the widest cell (8 px per byte without fonts, plus padding).
  f.ed.buffer.Insert({1, 1}, "23456789");
  f.Draw();
  Rect a2 = tv.CellRect(0, 0);
  f.Click({a2.x + a2.w, f.ed.rect.y + tv.row_h * 0.75f}, SDL_KMOD_NONE, 2);
  assert(tv.ColWidth(0) == 9 * 8 + TableView::PAD * 2);
}
REGISTER_TEST(test_table_resize_columns);


void test_table_settings_round_trip()
{
  TableFixture f("a,b,c\n1,2,3\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.HideColumns(1, 1);
  tv.SetColumnWidth(2, 123);
  std::string json = tv.SettingsJson();

  TableFixture g("a,b,c\n1,2,3\n");
  g.tv().LoadSettingsJson(json);
  assert(!g.tv().header && g.tv().IsHidden(1) && g.tv().ColWidth(2) == 123);
  assert(!g.tv().settings_changed);                    // loading isn't a change to save
  g.tv().LoadSettingsJson("{\"hidden\":[7],\"widths\":{\"9\":50}}");  // columns that don't exist
  g.Draw();
  assert(!g.tv().IsHidden(7) || g.tv().index.ColCount() <= 7);
  g.tv().LoadSettingsJson("not json");                 // ignored
}
REGISTER_TEST(test_table_settings_round_trip);

void test_table_sort_and_filter_round_trip()
{
  TableFixture f("name,age\nann,31\nbob,42\ncarol,25\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  // Sort by age column (1) descending.
  tv.SortBy(f.ed, 1, true);
  assert(tv.settings_changed);
  tv.settings_changed = false;
  // Show the filter row and filter the name column to rows containing 'a'.
  tv.filter_row = true;
  tv.SetFilter(f.ed, 0, "a");
  assert(tv.settings_changed && tv.filter_row);
  tv.settings_changed = false;
  f.Draw();
  // Capture the sorted and filtered order.
  std::vector<I32> order_f;
  for (I32 r = 0; r < tv.ShownRowCount(); r++) order_f.push_back(tv.FileRow(r));
  assert(tv.Reordered());
  std::string json = tv.SettingsJson();

  TableFixture g("name,age\nann,31\nbob,42\ncarol,25\n");
  g.tv().LoadSettingsJson(json);
  assert(!g.tv().settings_changed);  // loading isn't a change to save
  assert(g.tv().sort_col == 1 && g.tv().sort_desc && g.tv().filter_row);
  assert(g.tv().filters.size() > 0 && g.tv().filters[0] == "a");
  g.Draw();
  // The order should match after loading.
  std::vector<I32> order_g;
  for (I32 r = 0; r < g.tv().ShownRowCount(); r++) order_g.push_back(g.tv().FileRow(r));
  assert(order_f == order_g && g.tv().Reordered());
  // No header: "name" is text, so first when descending; bob has no 'a'.
  assert((order_g == std::vector<I32>{0, 1, 3}));
  // Keys the file can't have are ignored.
  g.tv().LoadSettingsJson(R"({"filters":{"-1":"x","99999999":"y","1":"3"},"sort":{"col":-4}})");
  assert(g.tv().sort_col == -1 && g.tv().filters.size() == 2 && g.tv().filters[1] == "3");
  // Verify settings_changed becomes true after sort and filter changes.
  g.tv().SortBy(g.ed, 0, false);
  assert(g.tv().settings_changed);
  g.tv().settings_changed = false;
  g.tv().SetFilter(g.ed, 1, "4");
  assert(g.tv().settings_changed);
  g.tv().settings_changed = false;
  g.tv().ShowFilterRow(g.ed, false);
  assert(g.tv().settings_changed);
}
REGISTER_TEST(test_table_sort_and_filter_round_trip);

void test_table_settings_saved_per_file()
{
  std::string db = "test_table_settings.db";
  std::remove(db.c_str());
  CrashRecovery cr;
  assert(cr.InitWithDbPath(db));
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  EditorController controller;
  controller.crash_recovery = &cr;
  auto open = [&](const char *path = "/proj/data.csv") {
    auto ed = Box<Editor>::Make(lsp, hl, res, registry, path, std::string_view("a,b\n1,2\n"));
    ed->SetCanShowTable(true);
    ed->ToggleTableView(res);
    controller.editors.push_back(std::move(ed));
    return controller.editors.back().get();
  };

  Editor *first = open();
  first->Table()->HideColumns(0, 0);
  controller.SaveTableSettings();
  assert(!first->Table()->settings_changed);
  controller.editors.clear();

  Editor *again = open();
  assert(!again->Table()->IsHidden(0));
  controller.LoadTableSettings(*again);
  assert(again->Table()->IsHidden(0));             // the same file: its settings come back
  controller.editors.clear();

  Editor *spelled = open("/proj/./sub/../data.csv");
  controller.LoadTableSettings(*spelled);
  assert(spelled->Table()->IsHidden(0));           // the same file by another path
  controller.editors.clear();
  std::remove(db.c_str());
}
REGISTER_TEST(test_table_settings_saved_per_file);

// The window opens the menu on a right-click and keeps the press from the
// editors, so it asks the table to select what was clicked first.
void test_table_select_for_menu()
{
  TableFixture f("a,b,c\n1,2,3\n4,5,6\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  f.Draw();
  tv.Select(1, 0, false);
  tv.SelectForMenu(f.ed, {f.CellCenter(0, 2).x, f.ed.rect.y + 2});    // a column heading
  assert(tv.sel_mode == TableView::SelMode::COLUMNS && tv.Selection().col0 == 2);
  tv.SelectForMenu(f.ed, {f.ed.rect.x + 2, f.CellCenter(1, 0).y});    // a row number
  assert(tv.sel_mode == TableView::SelMode::ROWS && tv.Selection().row0 == 1);
  tv.Select(0, 0, false);
  tv.Select(1, 1, true);
  tv.SelectForMenu(f.ed, f.CellCenter(1, 1));                          // inside the selection: kept
  assert(tv.Selection().row0 == 0 && tv.Selection().col1 == 1);
  tv.SelectForMenu(f.ed, f.CellCenter(2, 2));                          // outside: that cell
  assert(tv.Selection().row0 == 2 && tv.Selection().col0 == 2 && tv.Selection().row1 == 2);
}
REGISTER_TEST(test_table_select_for_menu);

void test_table_cell_editing()
{
  TableFixture f("a,b\n1,2\n3,4\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  f.Draw();
  tv.Select(1, 1, false);
  f.Key(SDLK_RETURN);                                  // edit, keeping the text
  assert(tv.editing && tv.edit_input.buf == "2");
  f.Type("5");
  f.Key(SDLK_RETURN);                                  // commit, move down
  assert(!tv.editing && f.Text() == "a,b\n1,25\n3,4\n" && tv.active_row == 2);
  f.Type("x");                                         // typing replaces
  assert(tv.editing && tv.edit_input.buf == "x");
  f.Key(SDLK_RETURN, SDL_KMOD_SHIFT);                  // a line break in the cell
  f.Type("y");
  f.Key(SDLK_TAB);                                     // commit, move right (none: stays)
  assert(f.Text() == "a,b\n1,25\n3,\"x\ny\"\n");
  f.Key(SDLK_F2);
  f.Type("zzz");
  f.Key(SDLK_ESCAPE);                                  // cancel
  assert(!tv.editing && f.Text() == "a,b\n1,25\n3,\"x\ny\"\n");
  f.Key(SDLK_Z, SDL_KMOD_CTRL);                        // undo is the editor's
  assert(f.Text() == "a,b\n1,25\n3,4\n");
  f.Key(SDLK_Y, SDL_KMOD_CTRL);
  assert(f.Text() == "a,b\n1,25\n3,\"x\ny\"\n");
}
REGISTER_TEST(test_table_cell_editing);

void test_table_edit_commit_after_rows_vanish()
{
  TableFixture f("a,b\n1,2\n3,4\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.Select(2, 0, false);
  f.Key(SDLK_RETURN);
  f.Type("9");
  f.ed.buffer.Remove({{1, 0}, {3, 0}});               // rows 1-2 go underneath
  f.Key(SDLK_RETURN);
  assert(f.Text() == "a,b\n");                         // nothing written into another cell
  assert(!tv.editing);
}
REGISTER_TEST(test_table_edit_commit_after_rows_vanish);

void test_table_delete_paste_insert()
{
  TableFixture f("a,b,c\n1,2,3\n4,5,6\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.Select(1, 1, false);
  tv.Select(2, 2, true);
  f.Key(SDLK_DELETE);                                  // clears cells
  assert(f.Text() == "a,b,c\n1,,\n4,,\n");
  tv.SelectRows(1, false);
  f.Key(SDLK_DELETE);                                  // whole rows: deletes them
  assert(f.Text() == "a,b,c\n4,,\n");
  tv.SelectColumns(0, false);
  f.Key(SDLK_DELETE);
  assert(f.Text() == "b,c\n,\n");
  tv.Select(0, 0, false);
  tv.Paste(f.ed, "x\ty\nz\tw\n");
  assert(f.Text() == "x,y\nz,w\n");
  tv.Select(0, 0, false);
  tv.InsertRows(f.ed, true);
  assert(f.Text() == "x,y\n,\nz,w\n");
  tv.InsertColumns(f.ed, false);
  assert(f.Text() == ",x,y\n,,\n,z,w\n");

  // Read-only: nothing changes.
  f.ed.read_only = true;
  f.Key(SDLK_DELETE);
  f.Key(SDLK_RETURN);
  assert(!tv.editing && f.Text() == ",x,y\n,,\n,z,w\n");
}
REGISTER_TEST(test_table_delete_paste_insert);

// A column widens to fit a value made longer by an edit, as for one scrolled into view.
void test_table_column_grows_after_edit()
{
  TableFixture f("a,b\n1,2\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  f.Draw();
  F32 before = tv.ColWidth(1);
  tv.Select(1, 1, false);
  f.Type("a much longer value");
  f.Key(SDLK_RETURN);
  assert(tv.ColWidth(1) > before);
}
REGISTER_TEST(test_table_column_grows_after_edit);

void test_table_move_rows_keys()
{
  TableFixture f("h\n1\n2\n3\n");
  TableView &tv = f.tv();
  tv.SetHeader(true);
  tv.SelectRows(1, false);
  tv.SelectRows(2, true);
  f.Key(SDLK_DOWN, SDL_KMOD_ALT);
  assert(f.Text() == "h\n3\n1\n2\n");
  TableView::Sel s = tv.Selection();
  assert(tv.sel_mode == TableView::SelMode::ROWS && s.row0 == 2 && s.row1 == 3);   // the rows stay selected
  f.Key(SDLK_DOWN, SDL_KMOD_ALT);                      // already last: nothing
  assert(f.Text() == "h\n3\n1\n2\n");
  f.Key(SDLK_UP, SDL_KMOD_ALT);
  f.Key(SDLK_UP, SDL_KMOD_ALT);                        // not above the header
  assert(f.Text() == "h\n1\n2\n3\n");
  f.Key(SDLK_Z, SDL_KMOD_CTRL);
  assert(f.Text() == "h\n3\n1\n2\n");                  // one move, one undo step
}
REGISTER_TEST(test_table_move_rows_keys);

void test_table_drag_rows()
{
  TableFixture f("h\n1\n2\n3\n4\n");
  TableView &tv = f.tv();
  tv.SetHeader(true);
  f.Draw();
  F32 gx = f.ed.rect.x + 2;
  tv.SelectRows(1, false);
  Vector2f from = {gx, f.CellCenter(1, 0).y};
  Rect row4 = tv.CellRect(4, 0);
  Vector2f to = {gx, row4.y + row4.h * 0.9f};          // low in row 4: before row 5 (the end)
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, from);
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, {gx, from.y + 10});
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, to);
  assert(tv.drop_before == 5);
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, to);
  assert(f.Text() == "h\n2\n3\n4\n1\n");
  assert(tv.sel_mode == TableView::SelMode::ROWS && tv.Selection().row0 == 4);

  // A click without moving just selects.
  f.Click({gx, f.CellCenter(2, 0).y});
  assert(f.Text() == "h\n2\n3\n4\n1\n" && tv.Selection().row0 == 2);

  // Not above the header.
  tv.SelectRows(2, false);
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, {gx, f.CellCenter(2, 0).y});
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, {gx, f.ed.rect.y + 2});
  assert(tv.drop_before >= 1);
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, {gx, f.ed.rect.y + 2});
  assert(f.Text().rfind("h\n", 0) == 0);
}
REGISTER_TEST(test_table_drag_rows);

void test_table_select_drag_scrolls_at_the_edge()
{
  std::string text = "h\n";
  for (int i = 0; i < 200; i++) text += std::to_string(i) + "\n";
  TableFixture f(text);
  TableView &tv = f.tv();
  tv.SetHeader(true);
  f.Draw();

  // Press a cell, then move below the table and hold still: only redraws
  // happen after that, and they keep scrolling and extending the selection.
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, f.CellCenter(1, 0));
  Vector2f below = {f.CellCenter(1, 0).x, f.ed.rect.y + f.ed.rect.h - 2};
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, below);
  F32 start_scroll = tv.scroll.y;
  for (int i = 0; i < 10; i++) f.Draw();
  assert(tv.scroll.y > start_scroll);
  assert(tv.Selection().row1 > 20);

  // Once the button is up, a held-still pointer scrolls nothing more.
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, below);
  F32 end_scroll = tv.scroll.y;
  for (int i = 0; i < 10; i++) f.Draw();
  assert(tv.scroll.y == end_scroll);
}
REGISTER_TEST(test_table_select_drag_scrolls_at_the_edge);

// Final review fixes ----------------------------------------------------------

// The text changed under an open cell editor (undo of a row inserted above):
// the edit belongs to a row that moved, so it's dropped, not written over
// whatever is at its old position now.
void test_table_edit_dropped_when_its_row_moves()
{
  TableFixture f("a,b\n1,2\n3,4\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.Select(1, 0, false);
  tv.InsertRows(f.ed, false);                          // ",\n" above "1,2"
  f.Draw();
  tv.Select(1, 0, false);
  f.Type("X");
  f.ed.Undo();                                         // the inserted row goes; "1,2" is row 1 again
  f.Key(SDLK_RETURN);
  assert(f.Text() == "a,b\n1,2\n3,4\n");
}
REGISTER_TEST(test_table_edit_dropped_when_its_row_moves);

// The right-click menu and switching to text first commit an open edit.
void test_table_menu_and_toggle_commit_the_edit()
{
  TableFixture f("a,b\n1,2\n3,4\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.Select(2, 0, false);
  f.Type("Y");
  tv.SelectForMenu(f.ed, f.CellCenter(0, 0));
  assert(!tv.editing && f.Text() == "a,b\n1,2\nY,4\n");
  tv.DeleteRows(f.ed);
  assert(f.Text() == "1,2\nY,4\n");
  tv.Select(0, 1, false);
  f.Type("Z");
  f.ed.ToggleTableView(f.res);
  assert(f.Text() == "1,Z\nY,4\n");
}
REGISTER_TEST(test_table_menu_and_toggle_commit_the_edit);

void test_table_click_focuses_the_editor()
{
  TableFixture f("a,b\n1,2\n");
  f.ed.is_focused = false;
  f.Click(f.CellCenter(1, 1));
  assert(f.ed.is_focused);
}
REGISTER_TEST(test_table_click_focuses_the_editor);

// Hidden columns and set widths stay with their columns when columns are
// inserted or deleted before them.
void test_table_column_settings_follow_inserts_and_deletes()
{
  TableFixture f("id,secret,name\n1,s,n\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.HideColumns(1, 1);
  tv.SetColumnWidth(2, 150);
  tv.Select(0, 0, false);
  tv.InsertColumns(f.ed, false);                       // a column before "id"
  assert(f.Text() == ",id,secret,name\n,1,s,n\n");
  assert(!tv.IsHidden(1) && tv.IsHidden(2) && tv.ColWidth(3) == 150);
  tv.SelectColumns(0, false);
  tv.DeleteColumns(f.ed);
  assert(tv.IsHidden(1) && !tv.IsHidden(0) && tv.ColWidth(2) == 150);
}
REGISTER_TEST(test_table_column_settings_follow_inserts_and_deletes);

// A header with no rows under it: the active cell is the first row to come,
// and typing adds it rather than editing the header.
void test_table_header_only_file()
{
  TableFixture f("name,qty\n");
  TableView &tv = f.tv();
  tv.SetHeader(true);
  tv.Select(0, 0, false);
  assert(tv.active_row == 1);
  f.Type("Z");
  f.Key(SDLK_RETURN);
  assert(f.Text() == "name,qty\nZ\n");
}
REGISTER_TEST(test_table_header_only_file);

// The active cell never sits on a hidden column, where typing would change
// what can't be seen.
void test_table_active_cell_leaves_hidden_columns()
{
  TableFixture f("a,b,c\n1,2,3\n");
  TableView &tv = f.tv();
  tv.Select(1, 0, false);
  tv.LoadSettingsJson("{\"header\":false,\"hidden\":[0]}");
  assert(!tv.IsHidden(tv.active_col));
  tv.HideColumns(2, 2);
  tv.Select(1, 1, false);
  tv.SelectColumns(1, false);
  tv.DeleteColumns(f.ed);                              // "a" and "c" remain, both hidden
  assert(!tv.IsHidden(tv.active_col));                 // so they're shown again
}
REGISTER_TEST(test_table_active_cell_leaves_hidden_columns);

void test_editor_diagnostics_integration()
{
  TableFixture f("hello world\n");
  Editor &ed = f.ed;

  // Initially no diagnostics
  assert(ed.GetDiagnostics() == nullptr);

  // Set plugin diagnostics
  std::vector<LspDiagnostic> plugin_diags;
  LspDiagnostic d1;
  d1.line_start = 0;
  d1.col_start = 0;
  d1.line_end = 0;
  d1.col_end = 5;
  d1.msg = "Plugin warning";
  d1.severity = 2;
  d1.source = "test-plugin";
  d1.code = "W100";
  plugin_diags.push_back(d1);

  ed.SetPluginDiagnostics(plugin_diags);
  const auto *res1 = ed.GetDiagnostics();
  assert(res1 != nullptr);
  assert(res1->size() == 1);
  assert((*res1)[0].msg == "Plugin warning");
  assert((*res1)[0].source == "test-plugin");
  assert((*res1)[0].code == "W100");

  // Clear plugin diagnostics
  ed.ClearPluginDiagnostics();
  assert(ed.GetDiagnostics() == nullptr);
}
REGISTER_TEST(test_editor_diagnostics_integration);


void test_table_sort()
{
  TableFixture f("name,qty\nb,10\na,9\nc,\nd,x\n");
  TableView &tv = f.tv();
  tv.SetHeader(true);
  f.Draw();
  std::string text = f.Text();

  // Numbers as numbers and before text; empty cells last either way.
  tv.SortBy(f.ed, 1, false);
  f.Draw();
  assert(tv.Reordered() && tv.ShownRowCount() == 5);
  assert(tv.FileRow(0) == 0 && tv.FileRow(1) == 2 && tv.FileRow(2) == 1 && tv.FileRow(3) == 4 && tv.FileRow(4) == 3);
  tv.SelectAll();
  assert(tv.CopyText(f.ed) == "a\t9\nb\t10\nd\tx\nc\t");  // copy follows what's shown
  tv.SortBy(f.ed, 1, true);
  f.Draw();
  assert(tv.FileRow(1) == 4 && tv.FileRow(2) == 1 && tv.FileRow(3) == 2 && tv.FileRow(4) == 3);

  // The arrow at a header cell's right cycles ascending, descending, off.
  Rect cell = tv.CellRect(1, 0);
  Vector2f arrow = {cell.x + cell.w - TableView::SORT_W / 2, f.ed.rect.y + 2};
  assert(tv.HitTest(arrow).kind == TableHit::Kind::SORT && tv.HitTest(arrow).col == 0);
  f.Click(arrow);
  assert(tv.sort_col == 0 && !tv.sort_desc);
  assert(tv.FileRow(1) == 2 && tv.FileRow(2) == 1 && tv.FileRow(3) == 3 && tv.FileRow(4) == 4);
  f.Click(arrow);
  assert(tv.sort_col == 0 && tv.sort_desc && tv.FileRow(1) == 4);
  f.Click(arrow);
  assert(tv.sort_col == -1 && !tv.Reordered() && tv.FileRow(1) == 1);
  // The rest of the header cell still selects the column.
  f.Click({cell.x + 4, f.ed.rect.y + 2});
  assert(tv.sel_mode == TableView::SelMode::COLUMNS && tv.sort_col == -1);

  assert(f.Text() == text);  // only the view changed
}
REGISTER_TEST(test_table_sort);

void test_table_filter()
{
  TableFixture f("name,qty\nann,1\nbob,2\nAnna,3\n");
  TableView &tv = f.tv();
  tv.SetHeader(true);
  f.Draw();
  std::string text = f.Text();

  tv.BeginFilterEdit(0);
  f.Draw();
  assert(tv.filter_row);
  Rect cell = tv.CellRect(1, 1);
  TableHit hit = tv.HitTest({cell.x + 4, f.ed.rect.y + tv.row_h * 1.5f});
  assert(hit.kind == TableHit::Kind::FILTER && hit.col == 1);

  f.Type("AN");  // ignoring case
  assert(tv.filters[0] == "AN" && tv.ShownRowCount() == 3);
  assert(tv.FileRow(1) == 1 && tv.FileRow(2) == 3);
  f.Key(SDLK_DOWN);  // typing into the filter moves nothing
  assert(tv.active_row == 1);
  f.Key(SDLK_ESCAPE);
  assert(tv.editing_filter == -1 && tv.filters[0] == "AN");

  // Filters combine: every column has to contain its own.
  f.Click({cell.x + 4, f.ed.rect.y + tv.row_h * 1.5f});
  assert(tv.editing_filter == 1);
  f.Type("3");
  assert(tv.ShownRowCount() == 2 && tv.FileRow(1) == 3);
  f.Key(SDLK_BACKSPACE);
  assert(tv.ShownRowCount() == 3);

  // Filtered to nothing, the header still shows.
  f.Type("9");
  assert(tv.ShownRowCount() == 1);
  f.Key(SDLK_RETURN);

  tv.ShowFilterRow(f.ed, false);  // hiding the row drops the filters
  f.Draw();
  assert(!tv.Reordered() && tv.ShownRowCount() == 4);
  assert(f.Text() == text);
}
REGISTER_TEST(test_table_filter);

// Ctrl+Shift+L reaches the filter row from the keyboard: it shows the row and
// types into the active column's filter; Esc hands the keys back to the cells.
void test_table_filter_shortcut()
{
  TableFixture f("name,qty\nann,1\nbob,2\nAnna,3\n");
  TableView &tv = f.tv();
  tv.SetHeader(true);
  f.Draw();
  f.Key(SDLK_RIGHT);
  assert(!tv.filter_row && tv.active_col == 1);

  f.Key(SDLK_L, SDL_KMOD_CTRL);  // without Shift: not ours
  assert(!tv.filter_row && tv.editing_filter == -1);
  f.Key(SDLK_L, (SDL_Keymod)(SDL_KMOD_CTRL | SDL_KMOD_SHIFT));
  assert(tv.filter_row && tv.editing_filter == 1);
  f.Type("3");
  assert(tv.filters[1] == "3" && tv.ShownRowCount() == 2);

  f.Key(SDLK_TAB, SDL_KMOD_SHIFT);  // on to the name filter
  assert(tv.editing_filter == 0);
  f.Key(SDLK_ESCAPE);
  assert(tv.editing_filter == -1 && tv.filters[1] == "3");
  f.Key(SDLK_LEFT);  // the arrows move the cell again
  assert(tv.active_col == 0);
}
REGISTER_TEST(test_table_filter_shortcut);

void test_table_edits_through_a_sorted_view()
{
  TableFixture f("k,v\n3,c\n1,a\n2,b\n");
  TableView &tv = f.tv();
  tv.SetHeader(true);
  tv.SortBy(f.ed, 0, false);  // 1,a  2,b  3,c
  f.Draw();

  // A cell edit lands on the row shown.
  tv.Select(1, 1, false);
  f.Type("z");
  f.Key(SDLK_RETURN);
  assert(f.Text() == "k,v\n3,c\n1,z\n2,b\n");

  // Paste goes row by row into the rows as shown.
  tv.Select(2, 1, false);  // 2,b then 3,c
  tv.Paste(f.ed, "p\nq\n");
  f.Draw();
  assert(f.Text() == "k,v\n3,q\n1,z\n2,p\n");

  // Inserting or moving rows has no place in the file: nothing happens.
  tv.InsertRows(f.ed, true);
  tv.SelectRows(1, false);
  tv.MoveSelectedRows(f.ed, 3);
  f.Draw();
  assert(f.Text() == "k,v\n3,q\n1,z\n2,p\n");

  // Rows shown together but apart in the file are deleted together, the
  // file's last one included.
  tv.SortBy(f.ed, 0, true);  // 3,q  2,p  1,z
  f.Draw();
  tv.SelectRows(1, false);
  tv.SelectRows(2, true);
  tv.DeleteRows(f.ed);
  f.Draw();
  assert(f.Text() == "k,v\n1,z\n");
  assert(tv.ShownRowCount() == 2 && tv.FileRow(1) == 1);

  // Clear, likewise.
  f.ed.buffer.Insert({2, 0}, "3,c\n2,b\n");
  f.Draw();
  assert(tv.FileRow(1) == 2 && tv.FileRow(2) == 3 && tv.FileRow(3) == 1);
  tv.SelectRows(2, false);   // 2,b (file row 3)
  tv.SelectRows(3, true);    // 1,z (file row 1)
  tv.ClearSelection(f.ed);
  f.Draw();
  assert(f.Text() == "k,v\n,\n3,c\n,\n");
}
REGISTER_TEST(test_table_edits_through_a_sorted_view);

void test_table_sort_follows_column_edits()
{
  TableFixture f("a,b,c\n1,2,3\n");
  TableView &tv = f.tv();
  tv.SetHeader(true);
  tv.SortBy(f.ed, 2, false);
  tv.SetFilter(f.ed, 2, "3");
  tv.SelectColumns(0, false);
  tv.DeleteColumns(f.ed);
  f.Draw();
  assert(tv.sort_col == 1 && tv.filters.size() == 2 && tv.filters[1] == "3");
  tv.SelectColumns(1, false);
  tv.DeleteColumns(f.ed);
  f.Draw();
  assert(tv.sort_col == -1 && !tv.Reordered());
}
REGISTER_TEST(test_table_sort_follows_column_edits);

void test_table_opens_tsv()
{
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  auto ed = Box<Editor>::Make(lsp, hl, res, registry, "/proj/data.tsv", std::string_view("a\tb, c\n1\t2\n"));
  assert(ed->CanShowTable());
  ed->ToggleTableView(res);
  assert(ed->Table()->index.delimiter == '\t');
  assert(ed->Table()->index.Cell(ed->buffer, 0, 1) == "b, c");
  assert(ed->buffer.GetRange(ed->buffer.GetWholeRange()) == "a\tb, c\n1\t2\n");  // tabs stay tabs
}
REGISTER_TEST(test_table_opens_tsv);

// With columns selected, edits that work on rows (paste, insert) start at the
// first data row: the header strip is labels, not data.
void test_table_column_selection_leaves_the_header()
{
  TableFixture f("name,age\nann,31\nbob,42\n");
  TableView &tv = f.tv();
  assert(tv.header);
  tv.SelectColumns(1, false);
  assert(tv.Selection().row0 == 1);
  tv.Paste(f.ed, "9");
  assert(f.Text() == "name,age\nann,9\nbob,42\n");
  tv.SelectColumns(1, false);
  tv.InsertRows(f.ed, false);
  assert(f.Text() == "name,age\n,\nann,9\nbob,42\n");
  tv.SelectColumns(0, false);
  assert(tv.CopyText(f.ed) == "\nann\nbob");
}
REGISTER_TEST(test_table_column_selection_leaves_the_header);

// Alt+Down in cell mode moves only the active cell's row; the selection
// becomes that one row, not a range stretched by the move.
void test_table_move_row_from_cell_selection()
{
  TableFixture f("1\n2\n3\n4\n");
  TableView &tv = f.tv();
  assert(!tv.header);
  tv.Select(0, 0, false);
  tv.Select(2, 0, true);
  f.Key(SDLK_DOWN, SDL_KMOD_ALT);
  assert(f.Text() == "1\n2\n4\n3\n");
  assert(tv.active_row == 3 && tv.anchor_row == 3);
}
REGISTER_TEST(test_table_move_row_from_cell_selection);

// Back to text, the view scrolls to where the table's active cell was.
void test_table_toggle_off_scrolls_to_the_cell()
{
  std::string text;
  for (int i = 0; i < 300; i++) text += std::to_string(i) + ",x\n";
  TableFixture f(text);
  f.tv().Select(250, 0, false);
  f.ed.ToggleTableView(f.res);
  assert(f.ed.cursor_a.line == 250);
  assert(f.ed.target_scroll > 0 || f.ed.center_on_layout);
}
REGISTER_TEST(test_table_toggle_off_scrolls_to_the_cell);
