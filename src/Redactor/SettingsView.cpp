#include "SettingsView.hpp"
#include "Basics/Paths.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Redactor_Views.hpp"
#include "Button.hpp"
#include "AgentFeature.hpp"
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

void SettingsView::PutTerminalSettings(RedactorWindow &window, UiBuilder &ui)
{
  auto &config = window.app->config;
  ExactColor heading_color{window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color};
  Rgba text_color    = 0xCCCCCCFF;
  Rgba bright_color  = 0xFFFFFFFF;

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

  PutSettingsRow(ui, "Letter Spacing", text_color);
    ui.MediaText("font.ui", TempStringBuf::Fmt("%g", (double)config.terminal_letter_spacing).c_str(), bright_color);
    ui.InsertGap(10, 0);
    // In halves, so steps land on 0, 0.5, 1, ...
    auto set_spacing = [&](int halves) {
      config.terminal_letter_spacing = Math::Clamp(halves / 2.0f, Config::TERMINAL_LETTER_SPACING_MIN, Config::TERMINAL_LETTER_SPACING_MAX);
      window.app->SaveConfig();
    };
    int halves = (int)std::lround(config.terminal_letter_spacing * 2.0f);
    if (Button(ui, "terminal_letter_spacing_down", "-")) set_spacing(halves - 1);
    ui.InsertGap(5, 0);
    if (Button(ui, "terminal_letter_spacing_up", "+")) set_spacing(halves + 1);
  ui.End();

  // One of a few values, as buttons; the chosen one in brackets.
  auto put_choice = [&](const char *id, const char *label, std::string &setting, const char *value) {
    bool active = setting == value;
    std::string text = active ? "[" + std::string(label) + "]" : label;
    if (Button(ui, id, text)) {
      setting = value;
      window.app->SaveConfig();
    }
    ui.InsertGap(6, 0);
  };
  auto put_toggle = [&](const char *id, bool &setting) {
    if (PutToggle(ui, id, setting)) {
      setting = !setting;
      window.app->SaveConfig();
    }
  };

  PutSettingsRow(ui, "Bold Text in Bright Colors", text_color);
    put_toggle("toggle_terminal_bold_is_bright", config.terminal_bold_is_bright);
  ui.End();

  // Colours: the theme's, or a preset over them, from a list under the row.
  const TerminalTheme *current_theme = nullptr;
  for (const TerminalTheme &theme : TerminalThemes()) {
    if (theme.id == config.terminal_theme) current_theme = &theme;
  }
  PutSettingsRow(ui, "Terminal Colors", text_color);
    if (Button(ui, "terminal_theme_row", current_theme ? current_theme->name : "Same as Theme", terminal_theme_open)) {
      terminal_theme_open = !terminal_theme_open;
    }
  ui.End();
  if (terminal_theme_open) {
    ui.BeginColumn();
      ui.SetID("terminal_theme_list");
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetColor(0x2A2A2AFF);
      ui.SetBorder(0x444444FF);
      ui.SetPadding(6, 6);
      auto put_item = [&](const char *id, const char *name) {
        bool selected = config.terminal_theme == id;
        ui.BeginRow();
          ui.SetID(std::string("terminal_theme_") + (*id ? id : "same"));
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8, 3);
          ui.SetPointerCursor();
          if (selected) ui.SetColor(0x334466FF);
          else if (ui.IsHovered()) ui.SetColor(0x444444FF);
          if (ui.IsClicked()) {
            config.terminal_theme = id;
            window.app->SaveConfig();
            window.app->ApplyTerminalColors();
            terminal_theme_open = false;
          }
          ui.MediaText("font.ui", name, selected ? 0xFFFFFFFF : 0xCCCCCCFF);
        ui.End();
      };
      put_item("", "Same as Theme");
      for (const TerminalTheme &theme : TerminalThemes()) put_item(theme.id, theme.name);
    ui.End();
    ui.InsertGap(0, 6);
  }

  PutSettingsRow(ui, "Cursor", text_color);
    put_choice("terminal_cursor_block", "Block", config.terminal_cursor_style, "block");
    put_choice("terminal_cursor_bar", "Bar", config.terminal_cursor_style, "bar");
    put_choice("terminal_cursor_underline", "Underline", config.terminal_cursor_style, "underline");
  ui.End();

  PutSettingsRow(ui, "Blinking Cursor", text_color);
    put_toggle("toggle_terminal_cursor_blink", config.terminal_cursor_blink);
  ui.End();

  PutSettingsRow(ui, "Scrollback Lines", text_color);
    ui.MediaText("font.ui", TempStringBuf::Fmt("%d", (int)config.terminal_scrollback).c_str(), bright_color);
    ui.InsertGap(10, 0);
    // In thousands, from none.
    auto set_scrollback = [&](I32 lines) {
      config.terminal_scrollback = Math::Clamp<I32>(lines, 0, Config::TERMINAL_SCROLLBACK_MAX);
      window.app->SaveConfig();
    };
    I32 thousands = (config.terminal_scrollback + 500) / 1000;
    if (Button(ui, "terminal_scrollback_down", "-")) set_scrollback((thousands - 1) * 1000);
    ui.InsertGap(5, 0);
    if (Button(ui, "terminal_scrollback_up", "+")) set_scrollback((thousands + 1) * 1000);
  ui.End();

  PutSettingsRow(ui, "Copy on Select", text_color);
    put_choice("terminal_copy_off", "Off", config.terminal_copy_on_select, "off");
    put_choice("terminal_copy_clipboard", "Clipboard", config.terminal_copy_on_select, "clipboard");
#if defined(__linux__) && !defined(__ANDROID__)
    // Only X11 and Wayland have a primary selection.
    put_choice("terminal_copy_primary", "Primary Selection", config.terminal_copy_on_select, "primary");
#endif
  ui.End();

#if defined(__APPLE__)
  PutSettingsRow(ui, "Option as Alt", text_color);
    put_choice("terminal_option_none", "None", config.terminal_option_as_alt, "none");
    put_choice("terminal_option_left", "Left", config.terminal_option_as_alt, "left");
    put_choice("terminal_option_right", "Right", config.terminal_option_as_alt, "right");
    put_choice("terminal_option_both", "Both", config.terminal_option_as_alt, "both");
  ui.End();
#endif

  // Text fields: what's saved, while they don't have the keyboard.
  if (!shell_input.focused) {
    std::vector<std::string> cmd = config.terminal_cmd;
    shell_input.buf = cmd.empty() ? "" : JoinCommand(cmd);
  }
  if (!delimiters_input.focused) delimiters_input.buf = config.terminal_word_delimiters;

  PutSettingsRow(ui, "Shell (new tabs)", text_color);
    ui.BeginRow();
      ui.SetDims(ui.DimPx(320), ui.DimAuto());
      if (shell_input.Render(ui, "Default shell")) {
        delimiters_input.focused = false;
        font_filter.focused = false;
      }
    ui.End();
  ui.End();

  PutSettingsRow(ui, "Word Delimiters", text_color);
    ui.BeginRow();
      ui.SetDims(ui.DimPx(320), ui.DimAuto());
      if (delimiters_input.Render(ui, "Double-click stops at blanks only")) {
        shell_input.focused = false;
        font_filter.focused = false;
      }
    ui.End();
  ui.End();
  if (shell_input.focused || delimiters_input.focused) {
    ui.MediaText("font.ui.small", "Enter saves, Escape puts back what's saved.", 0x888888FF);
  }
}

void SettingsView::Draw(RedactorWindow &window, UiBuilder &ui, bool terminal_only) {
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

    // A --terminal window's own settings first.
    if (terminal_only) {
      PutTerminalSettings(window, ui);
      ui.InsertGap(0, 25);
    }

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
      bool is_hacker = (config.theme == "hacker");
      std::string dark_label  = !is_light && !is_hacker ? "[Dark Mode]" : "Dark Mode";
      std::string hacker_label = is_hacker ? "[Hacker]" : "Hacker";

      auto ApplyTheme = [&](const char *theme) {
        config.SetTheme(theme);
        window.app->hl = HighlightScopes(config.GetHighlightScopes());
        window.app->SaveConfig();
        window.app->ApplyTerminalColors();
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
      ui.InsertGap(10, 0);
      if (Button(ui, hacker_label.c_str())) {
        ApplyTheme("hacker");
      }
    ui.End();

    PutFontRow(window, ui, FontPicker::UI, "UI Font");
    PutFontRow(window, ui, FontPicker::CODE, "Code Font");

    ui.InsertGap(0, 25);

    // 2. Terminal
    if (!terminal_only) PutTerminalSettings(window, ui);

    ui.InsertGap(0, 25);

    // The rest isn't for a --terminal window.
    if (!terminal_only) {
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

    if (AgentEnabled(*window.app)) {
      ui.InsertGap(0, 10);
      PutSettingsRow(ui, "Review agent changes after a turn", text_color);
        if (PutToggle(ui, "toggle_agent_review_after_turn", config.agent_review_after_turn)) {
          config.agent_review_after_turn = !config.agent_review_after_turn;
          window.app->SaveConfig();
        }
      ui.End();
    }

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
    }

  ui.End();
}

auto SettingsView::FocusedInput() -> TextInput *
{
  if (font_picker != FontPicker::NONE && font_filter.focused) return &font_filter;
  if (shell_input.focused) return &shell_input;
  if (delimiters_input.focused) return &delimiters_input;
  return nullptr;
}

bool SettingsView::HandleEvent(RedactorWindow &window, SDL_Event &event)
{
  TextInput *input = FocusedInput();
  if (!input) return false;
  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
    if (input == &font_filter) CloseFontPicker();
    else input->focused = false;  // the next frame shows what's saved
    return true;
  }
  if (input != &font_filter && event.type == SDL_EVENT_KEY_DOWN &&
      (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER)) {
    CommitInput(window, *input);
    return true;
  }
  return input->HandleEvent(event);
}

void SettingsView::CommitInput(RedactorWindow &window, TextInput &input)
{
  Config &config = window.app->config;
  if (&input == &shell_input) {
    // Empty: the default (the user's login shell).
    config.terminal_cmd = SplitCommand(input.buf);
    if (config.terminal_cmd.empty()) config.terminal_cmd = Config().terminal_cmd;
  } else if (&input == &delimiters_input) {
    config.terminal_word_delimiters = input.buf;
  }
  input.focused = false;
  window.app->SaveConfig();
}

auto SettingsView::JoinCommand(const std::vector<std::string> &words) -> std::string
{
  std::string line;
  for (const std::string &word : words) {
    if (!line.empty()) line += ' ';
    bool plain = !word.empty() && word.find_first_of(" \t\"'") == std::string::npos;
    if (plain) {
      line += word;
    } else if (word.find('"') == std::string::npos) {
      line += '"' + word + '"';
    } else {
      line += '\'' + word + '\'';
    }
  }
  return line;
}

auto SettingsView::SplitCommand(std::string_view line) -> std::vector<std::string>
{
  std::vector<std::string> words;
  std::string word;
  bool in_word = false;
  char quote = 0;
  for (char c : line) {
    if (quote) {
      if (c == quote) quote = 0;
      else word += c;
    } else if (c == '"' || c == '\'') {
      quote = c;
      in_word = true;
    } else if (c == ' ' || c == '\t') {
      if (in_word) words.push_back(std::move(word));
      word.clear();
      in_word = false;
    } else {
      word += c;
      in_word = true;
    }
  }
  if (in_word) words.push_back(std::move(word));
  return words;
}
