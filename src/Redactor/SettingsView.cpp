#include "SettingsView.hpp"
#include "Redactor.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Button.hpp"
#include <cstdio>

void SettingsView::Draw(Redactor &redactor, UiBuilder &ui) {
  ui.BeginColumn();
    ui.SetID("settings_view_scroll");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetInteractive(false);
    ui.SetPadding(40, 40);

    ui.MediaText("font.ui", "Settings & Configuration", redactor.hl.GetOr(redactor.hl.Map("ui.text"), {0xFFFFFFFF}).color);
    ui.InsertGap(0, 25);

    // 1. Appearance & UI Scale
    ui.MediaText("font.ui", "APPEARANCE", redactor.hl.GetOr(redactor.hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);
    ui.BeginRow();
      ui.MediaText("font.ui", "UI Scale: ", redactor.hl.GetOr(redactor.hl.Map("ui.text"), {0xCCCCCCFF}).color);
      char scale_buf[32];
      snprintf(scale_buf, sizeof(scale_buf), "%.2f", redactor.config.ui_scale);
      ui.MediaText("font.ui", scale_buf, redactor.hl.GetOr(redactor.hl.Map("ui.text"), {0xFFFFFFFF}).color);
      ui.InsertGap(15, 0);
      if (Button(ui, "-")) {
        redactor.config.ui_scale -= 0.05f;
        if (redactor.config.ui_scale < 0.5f) redactor.config.ui_scale = 0.5f;
        redactor.scale = redactor.config.ui_scale;
        redactor.config.Save("redactor.toml");
      }
      ui.InsertGap(5, 0);
      if (Button(ui, "+")) {
        redactor.config.ui_scale += 0.05f;
        if (redactor.config.ui_scale > 3.0f) redactor.config.ui_scale = 3.0f;
        redactor.scale = redactor.config.ui_scale;
        redactor.config.Save("redactor.toml");
      }
    ui.End();

    ui.InsertGap(0, 15);
    ui.BeginRow();
      ui.MediaText("font.ui", "Theme: ", redactor.hl.GetOr(redactor.hl.Map("ui.text"), {0xCCCCCCFF}).color);
      bool is_light = (redactor.config.theme == "light");
      std::string light_label = is_light ? "[Light Mode]" : "Light Mode";
      std::string dark_label  = !is_light ? "[Dark Mode]" : "Dark Mode";

      if (Button(ui, light_label.c_str())) {
        redactor.config.SetTheme("light");
        redactor.hl = HighlightScopes(redactor.config.GetHighlightScopes());
        redactor.config.Save("redactor.toml");
        auto term_c = redactor.config.GetTermColorscheme();
        if (std::holds_alternative<TermColorscheme>(term_c)) {
          for (auto &term : redactor.terminals) {
            term->colorscheme = std::get<TermColorscheme>(term_c);
          }
        }
        for (auto &ed : redactor.editor_controller.editors) {
          ed->hl = redactor.hl;
        }
      }
      ui.InsertGap(10, 0);
      if (Button(ui, dark_label.c_str())) {
        redactor.config.SetTheme("dark");
        redactor.hl = HighlightScopes(redactor.config.GetHighlightScopes());
        redactor.config.Save("redactor.toml");
        auto term_c = redactor.config.GetTermColorscheme();
        if (std::holds_alternative<TermColorscheme>(term_c)) {
          for (auto &term : redactor.terminals) {
            term->colorscheme = std::get<TermColorscheme>(term_c);
          }
        }
        for (auto &ed : redactor.editor_controller.editors) {
          ed->hl = redactor.hl;
        }
      }
    ui.End();

    ui.InsertGap(0, 25);


    // 2. Editor Preferences
    ui.MediaText("font.ui", "EDITOR PREFERENCES", redactor.hl.GetOr(redactor.hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);

    ui.BeginRow();
      std::string ww_label = redactor.config.editor.word_wrap ? "Word Wrap: [ON]" : "Word Wrap: [OFF]";
      if (Button(ui, ww_label.c_str())) {
        redactor.config.editor.word_wrap = !redactor.config.editor.word_wrap;
        for (auto &ed : redactor.editor_controller.editors) {
          ed->word_wrap = redactor.config.editor.word_wrap;
        }
        redactor.config.Save("redactor.toml");
      }
      ui.InsertGap(15, 0);

      std::string acp_label = redactor.config.editor.auto_close_pairs ? "Auto-Close Pairs: [ON]" : "Auto-Close Pairs: [OFF]";
      if (Button(ui, acp_label.c_str())) {
        redactor.config.editor.auto_close_pairs = !redactor.config.editor.auto_close_pairs;
        for (auto &ed : redactor.editor_controller.editors) {
          ed->auto_close_pairs = redactor.config.editor.auto_close_pairs;
        }
        redactor.config.Save("redactor.toml");
      }
      ui.InsertGap(15, 0);

      std::string mm_label = redactor.config.editor.minimap ? "Minimap: [ON]" : "Minimap: [OFF]";
      if (Button(ui, mm_label.c_str())) {
        redactor.config.editor.minimap = !redactor.config.editor.minimap;
        redactor.minimap.show = redactor.config.editor.minimap;
        redactor.config.Save("redactor.toml");
      }
      ui.InsertGap(15, 0);

      std::string fl_label = redactor.config.editor.font_ligatures ? "Font Ligatures: [ON]" : "Font Ligatures: [OFF]";
      if (Button(ui, fl_label.c_str())) {
        redactor.config.editor.font_ligatures = !redactor.config.editor.font_ligatures;
        redactor.res.pack.SetLigatures(redactor.config.editor.font_ligatures);
        redactor.config.Save("redactor.toml");
      }
    ui.End();

    ui.InsertGap(0, 25);

    // 3. AI / LLM Engine Settings
    ui.MediaText("font.ui", "AI ASSISTANT (LLM)", redactor.hl.GetOr(redactor.hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);

    ui.BeginRow();
      std::string ai_label = redactor.config.llm.enabled ? "Inline AI Completions: [ENABLED]" : "Inline AI Completions: [DISABLED]";
      if (Button(ui, ai_label.c_str())) {
        redactor.config.llm.enabled = !redactor.config.llm.enabled;
        redactor.llm_service.Init(redactor.config.llm);
        redactor.config.Save("redactor.toml");
      }
      ui.InsertGap(15, 0);
      ui.MediaText("font.ui", "Provider: " + redactor.config.llm.provider + " (" + redactor.config.llm.model + ")", 0xAAAAAAFF);
    ui.End();

    ui.InsertGap(0, 25);

    // 4. Keybindings & Commands Table
    ui.MediaText("font.ui", "KEYMAP PRESETS & KEYBINDINGS", redactor.hl.GetOr(redactor.hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);

    ui.BeginRow();
      ui.MediaText("font.ui", "Active Profile: ", redactor.hl.GetOr(redactor.hl.Map("ui.text"), {0xCCCCCCFF}).color);
      auto PutPresetBtn = [&](const char *name, const char *label) {
        bool active = (redactor.config.keymap_preset == name);
        std::string btn_text = active ? ("[" + std::string(label) + "]") : label;
        if (Button(ui, btn_text.c_str())) {
          redactor.config.ApplyKeymapPreset(name);
          redactor.config.Save("redactor.toml");
        }
        ui.InsertGap(8, 0);
      };

      PutPresetBtn("standard", "Standard");
      PutPresetBtn("vim", "Vim");
      PutPresetBtn("emacs", "Emacs");
      PutPresetBtn("sublime", "Sublime");
    ui.End();

    ui.InsertGap(0, 15);


    const auto &all_cmds = redactor.commands.GetAll();
    for (const auto &cmd : all_cmds) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(4, 2);
        std::string cat_tag = cmd.category.empty() ? "" : ("[" + cmd.category + "] ");
        ui.MediaText("font.ui", cat_tag + cmd.title, 0xDDDDDDFF);

        // Show current shortcut (config override > default)
        std::string shortcut = cmd.default_shortcut;
        auto it = redactor.config.keybindings.find(cmd.id);
        if (it != redactor.config.keybindings.end()) shortcut = it->second;

        ui.InsertGap(20, 0);
        if (editing_command_id == cmd.id && waiting_for_key) {
          ui.MediaText("font.ui", "Press key combo...", 0xFFCC00FF);
        } else {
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

    ui.InsertGap(0, 20);
    ui.BeginRow();
      bool vim_on = redactor.config.vim_mode;
      std::string vim_label = vim_on ? "[Vim Mode (Enabled)]" : "Vim Mode (Disabled)";
      if (Button(ui, vim_label.c_str())) {
        redactor.config.vim_mode = !redactor.config.vim_mode;
        redactor.config.Save("redactor.toml");
        for (auto &ed : redactor.editor_controller.editors) {
          ed->vim_mode = redactor.config.vim_mode;
        }
      }
    ui.End();

  ui.End();
}

void SettingsView::Draw(RedactorWindow &window, UiBuilder &ui) {
  ui.BeginColumn();
    ui.SetID("settings_view_scroll");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetInteractive(false);
    ui.SetPadding(40, 40);

    ui.MediaText("font.ui", "Settings & Configuration", window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xFFFFFFFF}).color);
    ui.InsertGap(0, 25);

    // 1. Appearance & UI Scale
    ui.MediaText("font.ui", "APPEARANCE", window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);
    ui.BeginRow();
      ui.MediaText("font.ui", "UI Scale: ", window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xCCCCCCFF}).color);
      char scale_buf[32];
      snprintf(scale_buf, sizeof(scale_buf), "%.2f", window.app->config.ui_scale);
      ui.MediaText("font.ui", scale_buf, window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xFFFFFFFF}).color);
      ui.InsertGap(15, 0);
      if (Button(ui, "-")) {
        window.app->config.ui_scale -= 0.05f;
        if (window.app->config.ui_scale < 0.5f) window.app->config.ui_scale = 0.5f;
        window.scale = window.app->config.ui_scale;
        window.app->config.Save("redactor.toml");
      }
      ui.InsertGap(5, 0);
      if (Button(ui, "+")) {
        window.app->config.ui_scale += 0.05f;
        if (window.app->config.ui_scale > 3.0f) window.app->config.ui_scale = 3.0f;
        window.scale = window.app->config.ui_scale;
        window.app->config.Save("redactor.toml");
      }
    ui.End();

    ui.InsertGap(0, 15);
    ui.BeginRow();
      ui.MediaText("font.ui", "Theme: ", window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xCCCCCCFF}).color);
      bool is_light = (window.app->config.theme == "light");
      std::string light_label = is_light ? "[Light Mode]" : "Light Mode";
      std::string dark_label  = !is_light ? "[Dark Mode]" : "Dark Mode";

      if (Button(ui, light_label.c_str())) {
        window.app->config.SetTheme("light");
        window.app->hl = HighlightScopes(window.app->config.GetHighlightScopes());
        window.app->config.Save("redactor.toml");
        auto term_c = window.app->config.GetTermColorscheme();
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
        window.app->config.SetTheme("dark");
        window.app->hl = HighlightScopes(window.app->config.GetHighlightScopes());
        window.app->config.Save("redactor.toml");
        auto term_c = window.app->config.GetTermColorscheme();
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
    ui.MediaText("font.ui", "EDITOR PREFERENCES", window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);

    ui.BeginRow();
      std::string ww_label = window.app->config.editor.word_wrap ? "Word Wrap: [ON]" : "Word Wrap: [OFF]";
      if (Button(ui, ww_label.c_str())) {
        window.app->config.editor.word_wrap = !window.app->config.editor.word_wrap;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->word_wrap = window.app->config.editor.word_wrap;
        }
        window.app->config.Save("redactor.toml");
      }
      ui.InsertGap(15, 0);

      std::string acp_label = window.app->config.editor.auto_close_pairs ? "Auto-Close Pairs: [ON]" : "Auto-Close Pairs: [OFF]";
      if (Button(ui, acp_label.c_str())) {
        window.app->config.editor.auto_close_pairs = !window.app->config.editor.auto_close_pairs;
        for (auto &ed : window.app->editor_controller.editors) {
          ed->auto_close_pairs = window.app->config.editor.auto_close_pairs;
        }
        window.app->config.Save("redactor.toml");
      }
      ui.InsertGap(15, 0);

      std::string mm_label = window.app->config.editor.minimap ? "Minimap: [ON]" : "Minimap: [OFF]";
      if (Button(ui, mm_label.c_str())) {
        window.app->config.editor.minimap = !window.app->config.editor.minimap;
        window.minimap.show = window.app->config.editor.minimap;
        window.app->config.Save("redactor.toml");
      }
      ui.InsertGap(15, 0);

      std::string fl_label = window.app->config.editor.font_ligatures ? "Font Ligatures: [ON]" : "Font Ligatures: [OFF]";
      if (Button(ui, fl_label.c_str())) {
        window.app->config.editor.font_ligatures = !window.app->config.editor.font_ligatures;
        window.res.pack.SetLigatures(window.app->config.editor.font_ligatures);
        window.app->config.Save("redactor.toml");
      }
    ui.End();

    ui.InsertGap(0, 25);

    // 3. AI / LLM Engine Settings
    ui.MediaText("font.ui", "AI ASSISTANT (LLM)", window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);

    ui.BeginRow();
      std::string ai_label = window.app->config.llm.enabled ? "Inline AI Completions: [ENABLED]" : "Inline AI Completions: [DISABLED]";
      if (Button(ui, ai_label.c_str())) {
        window.app->config.llm.enabled = !window.app->config.llm.enabled;
        window.app->llm_service.Init(window.app->config.llm);
        window.app->config.Save("redactor.toml");
      }
      ui.InsertGap(15, 0);
      ui.MediaText("font.ui", "Provider: " + window.app->config.llm.provider + " (" + window.app->config.llm.model + ")", 0xAAAAAAFF);
    ui.End();

    ui.InsertGap(0, 25);

    // 4. Keybindings & Commands Table
    ui.MediaText("font.ui", "KEYMAP PRESETS & KEYBINDINGS", window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);

    ui.BeginRow();
      ui.MediaText("font.ui", "Active Profile: ", window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xCCCCCCFF}).color);
      auto PutPresetBtn = [&](const char *name, const char *label) {
        bool active = (window.app->config.keymap_preset == name);
        std::string btn_text = active ? ("[" + std::string(label) + "]") : label;
        if (Button(ui, btn_text.c_str())) {
          window.app->config.ApplyKeymapPreset(name);
          window.app->config.Save("redactor.toml");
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

        // Show current shortcut (config override > default)
        std::string shortcut = cmd.default_shortcut;
        auto it = window.app->config.keybindings.find(cmd.id);
        if (it != window.app->config.keybindings.end()) shortcut = it->second;

        ui.InsertGap(20, 0);
        if (editing_command_id == cmd.id && waiting_for_key) {
          ui.MediaText("font.ui", "Press key combo...", 0xFFCC00FF);
        } else {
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

    ui.InsertGap(0, 20);
    ui.BeginRow();
      bool vim_on = window.app->config.vim_mode;
      std::string vim_label = vim_on ? "[Vim Mode (Enabled)]" : "Vim Mode (Disabled)";
      if (Button(ui, vim_label.c_str())) {
        window.app->config.vim_mode = !window.app->config.vim_mode;
        window.app->config.Save("redactor.toml");
        for (auto &ed : window.app->editor_controller.editors) {
          ed->vim_mode = window.app->config.vim_mode;
        }
      }
    ui.End();

  ui.End();
}
