#include "SettingsView.hpp"
#include "Redactor.hpp"
#include "Button.hpp"
#include <cstdio>

void SettingsView::Draw(Redactor &redactor, UiBuilder &ui) {
  ui.BeginColumn();
    ui.SetID("settings_view_scroll");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetInteractive(false); // scroll container must not steal hover from child rows
    ui.SetPadding(40, 40);

    ui.MediaText("font.ui", "Settings", redactor.hl.GetOr(redactor.hl.Map("ui.text"), {0xFFFFFFFF}).color);
    ui.InsertGap(0, 30);

    ui.MediaText("font.ui", "UI Scale", redactor.hl.GetOr(redactor.hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);
    ui.BeginRow();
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

    ui.InsertGap(0, 30);
    ui.MediaText("font.ui", "Theme", redactor.hl.GetOr(redactor.hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);
    ui.BeginRow();
      bool is_light = (redactor.config.theme == "light");
      std::string light_label = is_light ? "[Light Mode (Experimental)]" : "Light Mode (Experimental)";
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

    ui.InsertGap(0, 30);
    ui.MediaText("font.ui", "Keybindings & Modal Editing", redactor.hl.GetOr(redactor.hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);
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
