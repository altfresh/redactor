#include "SettingsView.hpp"
#include "Basics/Paths.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Button.hpp"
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

void SettingsView::Draw(RedactorWindow &window, UiBuilder &ui) {
  auto &config = window.app->config;
  ExactColor heading_color{window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color};
  Rgba text_color    = 0xCCCCCCFF;
  Rgba bright_color  = 0xFFFFFFFF;

  ui.BeginColumn();
    ui.SetID("settings_view_scroll");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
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
        config.ui_scale -= 0.05f;
        if (config.ui_scale < 0.5f) config.ui_scale = 0.5f;
        window.scale = config.ui_scale * window.pixel_ratio;
        config.Save(Paths::ConfigFile());
      }
      ui.InsertGap(5, 0);
      if (Button(ui, "+")) {
        config.ui_scale += 0.05f;
        if (config.ui_scale > 3.0f) config.ui_scale = 3.0f;
        window.scale = config.ui_scale * window.pixel_ratio;
        config.Save(Paths::ConfigFile());
      }
    ui.End();

    PutSettingsRow(ui, "Theme", text_color);
      bool is_light = (config.theme == "light");
      std::string light_label = is_light ? "[Light Mode]" : "Light Mode";
      std::string dark_label  = !is_light ? "[Dark Mode]" : "Dark Mode";

      auto ApplyTheme = [&](const char *theme) {
        config.SetTheme(theme);
        window.app->hl = HighlightScopes(config.GetHighlightScopes());
        config.Save(Paths::ConfigFile());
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

    ui.InsertGap(0, 25);

    // 2. Editor Preferences
    ui.MediaText("font.ui", "EDITOR PREFERENCES", heading_color);
    ui.InsertGap(0, 10);

    PutSettingsRow(ui, "Word Wrap", text_color);
      if (PutToggle(ui, "toggle_word_wrap", config.editor.word_wrap)) {
        config.editor.word_wrap = !config.editor.word_wrap;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->word_wrap = config.editor.word_wrap;
        }
        config.Save(Paths::ConfigFile());
      }
    ui.End();

    PutSettingsRow(ui, "Auto-Close Pairs", text_color);
      if (PutToggle(ui, "toggle_auto_close", config.editor.auto_close_pairs)) {
        config.editor.auto_close_pairs = !config.editor.auto_close_pairs;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->auto_close_pairs = config.editor.auto_close_pairs;
        }
        config.Save(Paths::ConfigFile());
      }
    ui.End();

    PutSettingsRow(ui, "Format on Save", text_color);
      if (PutToggle(ui, "toggle_format_on_save", config.editor.format_on_save)) {
        config.editor.format_on_save = !config.editor.format_on_save;
        window.app->lsp_service->format_on_save = config.editor.format_on_save;
        config.Save(Paths::ConfigFile());
      }
    ui.End();

    PutSettingsRow(ui, "Minimap", text_color);
      if (PutToggle(ui, "toggle_minimap", config.editor.minimap)) {
        config.editor.minimap = !config.editor.minimap;
        window.minimap.show = config.editor.minimap;
        config.Save(Paths::ConfigFile());
      }
    ui.End();

    PutSettingsRow(ui, "Font Ligatures", text_color);
      if (PutToggle(ui, "toggle_ligatures", config.editor.font_ligatures)) {
        config.editor.font_ligatures = !config.editor.font_ligatures;
        window.res.pack.SetLigatures(config.editor.font_ligatures);
        config.Save(Paths::ConfigFile());
      }
    ui.End();

    ui.InsertGap(0, 25);

    // 3. AI Assistant
    ui.MediaText("font.ui", "AI ASSISTANT", heading_color);
    ui.InsertGap(0, 10);

    PutSettingsRow(ui, "Inline Completions", text_color);
      if (PutToggle(ui, "toggle_ai", config.llm.enabled)) {
        config.llm.enabled = !config.llm.enabled;
        window.app->llm_service.Init(config.llm);
        config.Save(Paths::ConfigFile());
      }
    ui.End();

    ui.MediaText("font.ui", "Provider: " + config.llm.provider + " (" + config.llm.model + ")", 0xAAAAAAFF);

    ui.InsertGap(0, 25);

    // 4. Vim Mode
    ui.MediaText("font.ui", "VIM MODE", heading_color);
    ui.InsertGap(0, 10);

    PutSettingsRow(ui, "Vim Mode", text_color);
      if (PutToggle(ui, "toggle_vim", config.vim_mode)) {
        config.vim_mode = !config.vim_mode;
        config.Save(Paths::ConfigFile());
        for (auto &ed : window.app->editor_controller.editors) {
          ed->vim_mode = config.vim_mode;
        }
      }
    ui.End();

    ui.InsertGap(0, 25);

    // 5. Keymap Presets
    ui.MediaText("font.ui", "KEYMAP PRESETS", heading_color);
    ui.InsertGap(0, 10);

    ui.BeginRow();
      ui.MediaText("font.ui", "Active Profile: ", text_color);
      auto PutPresetBtn = [&](const char *name, const char *label) {
        bool active = (config.keymap_preset == name);
        std::string btn_text = active ? ("[" + std::string(label) + "]") : label;
        if (Button(ui, btn_text.c_str())) {
          config.ApplyKeymapPreset(name);
          config.Save(Paths::ConfigFile());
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
        TryOpenFile(window, Paths::ConfigFile());
      }
    ui.End();

  ui.End();
}
