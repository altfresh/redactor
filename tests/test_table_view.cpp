#include "test_common.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/TableView.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "LSP/LspService.hpp"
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
    ed.is_table = true;
    ed.is_focused = true;
    ed.rect = {0, 0, 800, 600};
    ed.ToggleTableView(res);
    Draw();
  }
  TableView &tv() { return *ed.table_view; }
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
