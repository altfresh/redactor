#include "SettingsView.hpp"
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
      ui.SetColor(0xFFFFFFFF);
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
  Rgba heading_color = window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color;
  Rgba text_color    = window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xCCCCCCFF}).color;
  Rgba bright_color  = window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xFFFFFFFF}).color;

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
        config.Save("redactor.toml");
      }
      ui.InsertGap(5, 0);
      if (Button(ui, "+")) {
        config.ui_scale += 0.05f;
        if (config.ui_scale > 3.0f) config.ui_scale = 3.0f;
        window.scale = config.ui_scale * window.pixel_ratio;
        config.Save("redactor.toml");
      }
    ui.End();

    PutSettingsRow(ui, "Theme", text_color);
      bool is_light = (config.theme == "light");
      std::string light_label = is_light ? "[Light Mode]" : "Light Mode";
      std::string dark_label  = !is_light ? "[Dark Mode]" : "Dark Mode";

      if (Button(ui, light_label.c_str())) {
        config.SetTheme("light");
        window.app->hl = HighlightScopes(config.GetHighlightScopes());
        config.Save("redactor.toml");
        auto term_c = config.GetTermColorscheme();
        if (std::holds_alternative<TermColorscheme>(term_c)) {
          for (auto &term : window.terminals) {
            term->colorscheme = std::get<TermColorscheme>(term_c);
          }
        }
        for (auto &ed : window.app->editor_controller.editors) {
          ed->hl = window.app->hl;
        }
      }
      ui.InsertGap(10, 0);
      if (Button(ui, dark_label.c_str())) {
        config.SetTheme("dark");
        window.app->hl = HighlightScopes(config.GetHighlightScopes());
        config.Save("redactor.toml");
        auto term_c = config.GetTermColorscheme();
        if (std::holds_alternative<TermColorscheme>(term_c)) {
          for (auto &term : window.terminals) {
            term->colorscheme = std::get<TermColorscheme>(term_c);
          }
        }
        for (auto &ed : window.app->editor_controller.editors) {
          ed->hl = window.app->hl;
        }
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
        config.Save("redactor.toml");
      }
    ui.End();

    PutSettingsRow(ui, "Auto-Close Pairs", text_color);
      if (PutToggle(ui, "toggle_auto_close", config.editor.auto_close_pairs)) {
        config.editor.auto_close_pairs = !config.editor.auto_close_pairs;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->auto_close_pairs = config.editor.auto_close_pairs;
        }
        config.Save("redactor.toml");
      }
    ui.End();

    PutSettingsRow(ui, "Minimap", text_color);
      if (PutToggle(ui, "toggle_minimap", config.editor.minimap)) {
        config.editor.minimap = !config.editor.minimap;
        window.minimap.show = config.editor.minimap;
        config.Save("redactor.toml");
      }
    ui.End();

    PutSettingsRow(ui, "Font Ligatures", text_color);
      if (PutToggle(ui, "toggle_ligatures", config.editor.font_ligatures)) {
        config.editor.font_ligatures = !config.editor.font_ligatures;
        window.res.pack.SetLigatures(config.editor.font_ligatures);
        config.Save("redactor.toml");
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
        config.Save("redactor.toml");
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
        config.Save("redactor.toml");
        for (auto &ed : window.app->editor_controller.editors) {
          ed->vim_mode = config.vim_mode;
        }
      }
    ui.End();

    ui.InsertGap(0, 25);

    // 5. Keymap Presets & Keybindings
    ui.MediaText("font.ui", "KEYMAP PRESETS & KEYBINDINGS", heading_color);
    ui.InsertGap(0, 10);

    ui.BeginRow();
      ui.MediaText("font.ui", "Active Profile: ", text_color);
      auto PutPresetBtn = [&](const char *name, const char *label) {
        bool active = (config.keymap_preset == name);
        std::string btn_text = active ? ("[" + std::string(label) + "]") : label;
        if (Button(ui, btn_text.c_str())) {
          config.ApplyKeymapPreset(name);
          config.Save("redactor.toml");
        }
        ui.InsertGap(8, 0);
      };

      PutPresetBtn("standard", "Standard");
      PutPresetBtn("vim", "Vim");
      PutPresetBtn("emacs", "Emacs");
      PutPresetBtn("sublime", "Sublime");
    ui.End();

    ui.InsertGap(0, 15);

    const auto &all_cmds = window.app->commands.GetAll();
    for (const auto &cmd : all_cmds) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(4, 2);
        std::string cat_tag = cmd.category.empty() ? "" : ("[" + cmd.category + "] ");
        ui.MediaText("font.ui", cat_tag + cmd.title, 0xDDDDDDFF);

        ui.Spring(1);

        if (editing_command_id == cmd.id && waiting_for_key) {
          ui.MediaText("font.ui", "Press key combo...", 0xFFCC00FF);
        } else {
          std::string shortcut = cmd.default_shortcut;
          auto it = config.keybindings.find(cmd.id);
          if (it != config.keybindings.end()) shortcut = it->second;
          ui.MediaText("font.ui", shortcut.empty() ? "\xe2\x80\x94" : shortcut, 0x7AA2F7FF);
        }
        ui.InsertGap(10, 0);

        std::string edit_id = "bind_" + cmd.id;
        if (Button(ui, edit_id.c_str())) {
          editing_command_id = cmd.id;
          waiting_for_key = true;
        }
      ui.End();
    }

  ui.End();
}
