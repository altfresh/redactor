#include "SettingsView.hpp"
#include "Basics/Paths.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Redactor_Views.hpp"
#include "Button.hpp"
#include "Basics/FS.hpp"
#include "Gfx/SystemFonts.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

static bool PutToggle(UiBuilder &ui, const char *id, bool value)
{
  bool clicked = false;
  ui.BeginRow();
    ui.SetID(id);
    ui.SetDims(ui.DimPx(40), ui.DimPx(20));
    ui.SetColor(value ? 0x4C9A2AFF : 0x555555FF);
    ui.SetBorder(value ? 0x5CB832FF : 0x666666FF);
    ui.SetPointerCursor();
    ui.SetAlign(value ? 1.0f : 0.0f, 0.5f);
    clicked = ui.IsClicked();
    ui.BeginRow();
      ui.SetDims(ui.DimPx(16), ui.DimPx(14));
      ui.SetColor(ExactColor{0xFFFFFFFF}); // a white knob, on either track
    ui.End();
  ui.End();
  return clicked;
}

static void PutSettingsRow(UiBuilder &ui, const char *label, Rgba color)
{
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(0, 4);
    ui.SetAlign(0.0f, 0.5f);
    ui.MediaText("font.ui", label, color);
    ui.Spring(1);
}

static auto _Lower(std::string text) -> std::string
{
  for (char &c : text) c = (char)std::tolower((unsigned char)c);
  return text;
}

auto SettingsView::FontName(const std::string &path) -> const std::string &
{
  auto it = font_names.find(path);
  if (it == font_names.end()) {
    auto face = ReadFontFace(Paths::Resource(path));
    it = font_names.emplace(path, face ? face->family : FS::GetFileName(path)).first;
  }
  return it->second;
}

void SettingsView::CloseFontPicker()
{
  font_picker = FontPicker::NONE;
  font_filter.focused = false;
}

void SettingsView::PutFontRow(RedactorWindow &window, UiBuilder &ui, FontPicker which, const char *label)
{
  const Config &config = window.app->config;
  std::string name = which == FontPicker::UI   ? FontName(config.font_ui)
                   : which == FontPicker::CODE ? FontName(config.font_code)
                   : config.terminal_font.empty() ? "Same as Code Font"
                   : FontName(config.terminal_font);

  // An ID of its own: two rows can show the same font.
  const char *id = which == FontPicker::UI ? "font_row_ui" : which == FontPicker::CODE ? "font_row_code" : "font_row_terminal";

  PutSettingsRow(ui, label, 0xCCCCCCFF);
    if (Button(ui, id, name, font_picker == which)) {
      if (font_picker == which) {
        CloseFontPicker();
      } else {
        font_picker = which;
        font_filter.buf.clear();
        font_filter.cursor = 0;
        font_filter.focused = true;
      }
    }
  ui.End();
  if (font_picker == which) PutFontList(window, ui, which);
}

// The installed fonts (monospaced ones for code and the terminal) matching
// the filter, the bundled one first (for the terminal, after "Same as Code
// Font"); choosing one applies it.
void SettingsView::PutFontList(RedactorWindow &window, UiBuilder &ui, FontPicker which)
{
  RedactorApp &app = *window.app;
  Config &config = app.config;
  bool code = which != FontPicker::UI;
  bool terminal = which == FontPicker::TERMINAL;
  const char *bundled = code ? Config::BUNDLED_FONT_CODE : Config::BUNDLED_FONT_UI;
  const std::string &current = terminal ? config.terminal_font : code ? config.font_code : config.font_ui;

  // Regular, bold and italic; empty bold and italic: found next to the
  // regular one, or made from it. For the terminal, an empty regular one:
  // the code font.
  auto apply = [&](const std::string &regular, const std::string &bold, const std::string &italic) {
    if (terminal) {
      config.terminal_font = regular;
    } else if (code) {
      config.font_code = regular;
    } else {
      config.font_ui = regular;
      config.font_ui_bold = bold;
      config.font_ui_italic = italic;
    }
    app.SaveConfig();
    app.ApplyFonts();
    CloseFontPicker();
  };

  auto put_item = [&](const std::string &id, const std::string &name, bool selected) {
    bool clicked = false;
    ui.BeginRow();
      ui.SetID(id);
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(8, 3);
      ui.SetPointerCursor();
      if (selected) ui.SetColor(0x334466FF);
      else if (ui.IsHovered()) ui.SetColor(0x444444FF);
      clicked = ui.IsClicked();
      ui.MediaText("font.ui", name, selected ? 0xFFFFFFFF : 0xCCCCCCFF);
    ui.End();
    return clicked;
  };

  ui.BeginColumn();
    ui.SetID(terminal ? "font_list_terminal" : code ? "font_list_code" : "font_list_ui");
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetColor(0x2A2A2AFF);
    ui.SetBorder(0x444444FF);
    ui.SetPadding(6, 6);

    font_filter.Render(ui, code ? "Filter monospaced fonts..." : "Filter fonts...", true);
    ui.InsertGap(0, 4);

    ui.BeginColumn();
      ui.SetID("font_list_items");
      ui.SetDims(ui.DimProp(1.0f), ui.DimPx(240));
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);

      std::string filter = _Lower(font_filter.buf);
      if (terminal) {
        std::string same_name = "Same as Code Font (" + FontName(config.font_code) + ")";
        if (filter.empty() || _Lower(same_name).find(filter) != std::string::npos) {
          if (put_item("font_same_as_code", same_name, current.empty())) apply("", "", "");
        }
      }
      std::string bundled_name = "Default (" + FontName(bundled) + ")";
      if (filter.empty() || _Lower(bundled_name).find(filter) != std::string::npos) {
        if (put_item("font_default", bundled_name, current == bundled)) apply(bundled, "", "");
      }

      const std::vector<FontFamily> *families = app.FontFamilies();
      if (!families) {
        ui.MediaText("font.ui", "Looking for installed fonts...", 0x888888FF);
      } else {
        int shown = 0;
        for (const FontFamily &family : *families) {
          if (code && !family.monospace) continue;
          if (!filter.empty() && _Lower(family.name).find(filter) == std::string::npos) continue;
          if (put_item("font_" + family.regular, family.name, current == family.regular)) {
            apply(family.regular, family.bold, family.italic);
          }
          shown++;
        }
        if (shown == 0) {
          ui.MediaText("font.ui", code ? "No monospaced fonts match." : "No fonts match.", 0x888888FF);
        }
      }
    ui.End();
  ui.End();
  ui.InsertGap(0, 6);
}

void SettingsView::Draw(RedactorWindow &window, UiBuilder &ui) {
  auto &config = window.app->config;
  ExactColor heading_color{window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color};
  Rgba text_color    = 0xCCCCCCFF;
  Rgba bright_color  = 0xFFFFFFFF;

  ui.BeginColumn();
    ui.SetID("settings_view_scroll");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.KeepScroll(); // where it was when its tab is shown again
    ui.SetInteractive(false);
    ui.SetPadding(40, 40);

    ui.MediaText("font.ui", "Settings & Configuration", bright_color);
    ui.InsertGap(0, 25);

    // 1. Appearance
    ui.MediaText("font.ui", "APPEARANCE", heading_color);
    ui.InsertGap(0, 10);

    PutSettingsRow(ui, "UI Scale", text_color);
      char scale_buf[32];
      snprintf(scale_buf, sizeof(scale_buf), "%.2f", config.ui_scale);
      ui.MediaText("font.ui", scale_buf, bright_color);
      ui.InsertGap(10, 0);
      if (Button(ui, "-")) {
        window.SetUiScale(config.ui_scale - 0.05f);
      }
      ui.InsertGap(5, 0);
      if (Button(ui, "+")) {
        window.SetUiScale(config.ui_scale + 0.05f);
      }
    ui.End();

    PutSettingsRow(ui, "Theme", text_color);
      bool is_light = (config.theme == "light");
      std::string light_label = is_light ? "[Light Mode]" : "Light Mode";
      std::string dark_label  = !is_light ? "[Dark Mode]" : "Dark Mode";

      auto ApplyTheme = [&](const char *theme) {
        config.SetTheme(theme);
        window.app->hl = HighlightScopes(config.GetHighlightScopes());
        window.app->SaveConfig();
        auto term_c = config.GetTermColorscheme();
        if (std::holds_alternative<TermColorscheme>(term_c)) {
          for (auto &other : window.app->windows) {
            for (auto &term : other->terminals) {
              term->colorscheme = std::get<TermColorscheme>(term_c);
            }
          }
        }
        // Their colors were set when they were highlighted.
        for (auto &ed : window.app->editor_controller.editors) {
          ed->Rehighlight();
        }
      };

      if (Button(ui, light_label.c_str())) {
        ApplyTheme("light");
      }
      ui.InsertGap(10, 0);
      if (Button(ui, dark_label.c_str())) {
        ApplyTheme("dark");
      }
    ui.End();

    PutFontRow(window, ui, FontPicker::UI, "UI Font");
    PutFontRow(window, ui, FontPicker::CODE, "Code Font");

    ui.InsertGap(0, 25);

    // 2. Terminal
    ui.MediaText("font.ui", "TERMINAL", heading_color);
    ui.InsertGap(0, 10);

    PutFontRow(window, ui, FontPicker::TERMINAL, "Terminal Font");

    PutSettingsRow(ui, "Terminal Font Size", text_color);
      ui.MediaText("font.ui", TempStringBuf::Fmt("%g", (double)config.terminal_font_size).c_str(), bright_color);
      ui.InsertGap(10, 0);
      auto set_terminal_size = [&](F32 size) {
        config.terminal_font_size = Math::Clamp(size, Config::TERMINAL_FONT_SIZE_MIN, Config::TERMINAL_FONT_SIZE_MAX);
        window.app->SaveConfig();
      };
      if (Button(ui, "terminal_font_size_down", "-")) set_terminal_size(std::round(config.terminal_font_size) - 1.0f);
      ui.InsertGap(5, 0);
      if (Button(ui, "terminal_font_size_up", "+")) set_terminal_size(std::round(config.terminal_font_size) + 1.0f);
    ui.End();

    PutSettingsRow(ui, "Terminal Line Height", text_color);
      ui.MediaText("font.ui", TempStringBuf::Fmt("%.1f", (double)config.terminal_line_height).c_str(), bright_color);
      ui.InsertGap(10, 0);
      // In tenths, so steps land on 1.0, 1.1, ... and not near them.
      auto set_line_height = [&](int tenths) {
        config.terminal_line_height = Math::Clamp(tenths / 10.0f, Config::TERMINAL_LINE_HEIGHT_MIN, Config::TERMINAL_LINE_HEIGHT_MAX);
        window.app->SaveConfig();
      };
      int tenths = (int)std::lround(config.terminal_line_height * 10.0f);
      if (Button(ui, "terminal_line_height_down", "-")) set_line_height(tenths - 1);
      ui.InsertGap(5, 0);
      if (Button(ui, "terminal_line_height_up", "+")) set_line_height(tenths + 1);
    ui.End();

    PutSettingsRow(ui, "Terminal Padding", text_color);
      ui.MediaText("font.ui", TempStringBuf::Fmt("%g", (double)config.terminal_padding).c_str(), bright_color);
      ui.InsertGap(10, 0);
      auto set_padding = [&](F32 padding) {
        config.terminal_padding = Math::Clamp(padding, 0.0f, Config::TERMINAL_PADDING_MAX);
        window.app->SaveConfig();
      };
      if (Button(ui, "terminal_padding_down", "-")) set_padding(std::round(config.terminal_padding) - 2.0f);
      ui.InsertGap(5, 0);
      if (Button(ui, "terminal_padding_up", "+")) set_padding(std::round(config.terminal_padding) + 2.0f);
    ui.End();

    ui.InsertGap(0, 25);

    // 3. Editor Preferences
    ui.MediaText("font.ui", "EDITOR PREFERENCES", heading_color);
    ui.InsertGap(0, 10);

    PutSettingsRow(ui, "Word Wrap", text_color);
      if (PutToggle(ui, "toggle_word_wrap", config.editor.word_wrap)) {
        config.editor.word_wrap = !config.editor.word_wrap;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->word_wrap = config.editor.word_wrap;
        }
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Show Whitespace", text_color);
      if (PutToggle(ui, "toggle_show_whitespace", config.editor.show_whitespace)) {
        config.editor.show_whitespace = !config.editor.show_whitespace;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->show_whitespace = config.editor.show_whitespace;
        }
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Indent Guides", text_color);
      if (PutToggle(ui, "toggle_indent_guides", config.editor.indent_guides)) {
        config.editor.indent_guides = !config.editor.indent_guides;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->show_indent_guides = config.editor.indent_guides;
        }
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Spellcheck", text_color);
      if (PutToggle(ui, "toggle_spellcheck", config.editor.spellcheck)) {
        config.editor.spellcheck = !config.editor.spellcheck;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->spellcheck = config.editor.spellcheck;
        }
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Auto-Close Pairs", text_color);
      if (PutToggle(ui, "toggle_auto_close", config.editor.auto_close_pairs)) {
        config.editor.auto_close_pairs = !config.editor.auto_close_pairs;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->auto_close_pairs = config.editor.auto_close_pairs;
        }
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Format on Save", text_color);
      if (PutToggle(ui, "toggle_format_on_save", config.editor.format_on_save)) {
        config.editor.format_on_save = !config.editor.format_on_save;
        window.app->lsp_service->format_on_save = config.editor.format_on_save;
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Trim Trailing Whitespace on Save", text_color);
      if (PutToggle(ui, "toggle_trim_trailing_whitespace", config.editor.trim_trailing_whitespace)) {
        config.editor.trim_trailing_whitespace = !config.editor.trim_trailing_whitespace;
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Final Newline on Save", text_color);
      if (PutToggle(ui, "toggle_insert_final_newline", config.editor.insert_final_newline)) {
        config.editor.insert_final_newline = !config.editor.insert_final_newline;
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Autosave", text_color);
      auto put_autosave = [&](const char *mode, const char *label) {
        bool active = config.editor.autosave == mode;
        std::string text = active ? "[" + std::string(label) + "]" : label;
        if (Button(ui, text.c_str())) {
          config.editor.autosave = mode;
          window.app->SaveConfig();
        }
        ui.InsertGap(6, 0);
      };
      put_autosave("off", "Off");
      put_autosave("after_delay", "After Delay");
      put_autosave("on_focus_change", "On Focus Change");
    ui.End();

    PutSettingsRow(ui, "Minimap", text_color);
      if (PutToggle(ui, "toggle_minimap", config.editor.minimap)) {
        config.editor.minimap = !config.editor.minimap;
        window.minimap.show = config.editor.minimap;
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Sticky Scroll", text_color);
      if (PutToggle(ui, "toggle_sticky_scroll", config.editor.sticky_scroll)) {
        config.editor.sticky_scroll = !config.editor.sticky_scroll;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->sticky_scroll = config.editor.sticky_scroll;
        }
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Breadcrumbs", text_color);
      if (PutToggle(ui, "toggle_breadcrumbs", config.editor.breadcrumbs)) {
        config.editor.breadcrumbs = !config.editor.breadcrumbs;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->show_breadcrumbs = config.editor.breadcrumbs;
        }
        window.app->SaveConfig();
      }
    ui.End();

    PutSettingsRow(ui, "Font Ligatures", text_color);
      if (PutToggle(ui, "toggle_ligatures", config.editor.font_ligatures)) {
        config.editor.font_ligatures = !config.editor.font_ligatures;
        window.res.pack.SetLigatures(config.editor.font_ligatures);
        window.app->SaveConfig();
      }
    ui.End();

    ui.InsertGap(0, 25);

    // 4. AI Assistant
    ui.MediaText("font.ui", "AI ASSISTANT", heading_color);
    ui.InsertGap(0, 10);

    PutSettingsRow(ui, "Inline Completions", text_color);
      if (PutToggle(ui, "toggle_ai", config.llm.enabled)) {
        config.llm.enabled = !config.llm.enabled;
        window.app->llm_service.Init(config.llm);
        window.app->SaveConfig();
      }
    ui.End();

    ui.MediaText("font.ui", "Provider: " + config.llm.provider + " (" + config.llm.model + ")", 0xAAAAAAFF);

    ui.InsertGap(0, 25);

    // 5. Vim Mode
    ui.MediaText("font.ui", "VIM MODE", heading_color);
    ui.InsertGap(0, 10);

    PutSettingsRow(ui, "Vim Mode", text_color);
      if (PutToggle(ui, "toggle_vim", config.vim_mode)) {
        config.vim_mode = !config.vim_mode;
        window.app->SaveConfig();
        for (auto &ed : window.app->editor_controller.editors) {
          ed->vim_mode = config.vim_mode;
        }
      }
    ui.End();

    ui.InsertGap(0, 25);

    // Sidebar: its side, and which views get an icon on the activity bar
    ui.MediaText("font.ui", "SIDEBAR", heading_color);
    ui.InsertGap(0, 10);

    PutSettingsRow(ui, "On the right side", text_color);
      if (PutToggle(ui, "toggle_sidebar_right", config.sidebar_side == "right")) {
        config.sidebar_side = config.sidebar_side == "right" ? "left" : "right";
        window.app->SaveConfig();
      }
    ui.End();

    // Every activity bar entry but the File Tree, Extensions and Settings, which are always there.
    ui.MediaText("font.ui", "File Tree, Extensions, Settings always show", 0x888888FF);
    ui.InsertGap(0, 4);
    std::vector<SidebarEntry> entries = SidebarEntries(window);
    for (size_t i = 0; i < entries.size(); i++) {
      const SidebarEntry &entry = entries[i];
      bool shown = SidebarEntryShown(*window.app, entry.id);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(0, 2);
        ui.SetAlign(0.0f, 0.5f);
        ui.MediaImage(entry.icon.c_str(), 16, shown ? 0xCCCCCCFF : 0x777777FF);
        ui.InsertGap(8, 0);
        ui.MediaText("font.ui", entry.title, shown ? text_color : 0x888888FF);
        ui.Spring(1);
        // Built per frame, so a move or toggle below only shows next frame.
        // The first has no up and the last no down; a gap of a button's width keeps the columns.
        if (i == 0) {
          ui.InsertGap(14 + 20, 0);
        } else if (PutIconButton(ui, "img.icons.up", 14, TempStringBuf::Fmt("sidebar_up_%s", entry.id.c_str()).data,
                                 false, "Move up", true)) {
          MoveSidebarEntry(window, entry.id, -1);
        }
        if (i + 1 == entries.size()) {
          ui.InsertGap(14 + 20, 0);
        } else if (PutIconButton(ui, "img.icons.down", 14, TempStringBuf::Fmt("sidebar_down_%s", entry.id.c_str()).data,
                                 false, "Move down", true)) {
          MoveSidebarEntry(window, entry.id, 1);
        }
        ui.InsertGap(8, 0);
        if (PutToggle(ui, TempStringBuf::Fmt("toggle_sidebar_view_%s", entry.id.c_str()).data, shown)) {
          SetSidebarEntryShown(window, entry.id, !shown);
        }
      ui.End();
    }

    ui.InsertGap(0, 25);

    // 6. Keymap Presets
    ui.MediaText("font.ui", "KEYMAP PRESETS", heading_color);
    ui.InsertGap(0, 10);

    ui.BeginRow();
      ui.MediaText("font.ui", "Active Profile: ", text_color);
      auto PutPresetBtn = [&](const char *name, const char *label) {
        bool active = (config.keymap_preset == name);
        std::string btn_text = active ? ("[" + std::string(label) + "]") : label;
        if (Button(ui, btn_text.c_str())) {
          config.ApplyKeymapPreset(name);
          window.app->SaveConfig();
        }
        ui.InsertGap(8, 0);
      };

      PutPresetBtn("standard", "Standard");
      PutPresetBtn("vim", "Vim");
      PutPresetBtn("emacs", "Emacs");
      PutPresetBtn("sublime", "Sublime");
    ui.End();

    ui.InsertGap(0, 15);

    ui.BeginRow();
      if (Button(ui, "Open Keyboard Shortcuts")) {
        window.app->editor_controller.OpenSpecialEditor(*window.app->lsp_service, window.app->hl, SpecialEditorKind::KEYBINDINGS);
        auto &editors = window.app->editor_controller.editors;
        for (int i = 0; i < (int)editors.size(); i++) {
          if (editors[i]->is_keybindings) { EnsureEditorInTabs(window, i); break; }
        }
      }
      ui.InsertGap(10, 0);
      if (Button(ui, "Edit in redactor.toml")) {
        TryOpenFile(window, window.app->UserConfigForEditing());
      }
    ui.End();

  ui.End();
}
