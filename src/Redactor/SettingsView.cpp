#include "SettingsView.hpp"
#include "Redactor.hpp"
#include "Button.hpp"

void SettingsView::Draw(Redactor &redactor, UiBuilder &ui) {
  ui.BeginColumn();
    ui.SetID("settings_view_scroll");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetInteractive(false);
    ui.SetPadding(40, 40);

    ui.MediaText("font.ui", "Settings", redactor.hl.GetOr(redactor.hl.Map("ui.text"), {0xFFFFFFFF}).color);
    ui.InsertGap(0, 30);

    ui.MediaText("font.ui", "UI Scale", redactor.hl.GetOr(redactor.hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);
    ui.BeginRow();
      ui.MediaText("font.ui", std::to_string(redactor.config.ui_scale).substr(0, 4), redactor.hl.GetOr(redactor.hl.Map("ui.text"), {0xFFFFFFFF}).color);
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
      if (Button(ui, "Light Mode")) {
        redactor.config.SetTheme("light");
        redactor.hl = HighlightScopes(redactor.config.GetHighlightScopes());
        redactor.config.Save("redactor.toml");
        auto term_c = redactor.config.GetTermColorscheme();
        if (std::holds_alternative<TermColorscheme>(term_c) && redactor.terminal_ui) {
          redactor.terminal_ui->colorscheme = std::get<TermColorscheme>(term_c);
        }
        for (auto &ed : redactor.editor_controller.editors) {
          ed->hl = redactor.hl;
        }
      }
      ui.InsertGap(10, 0);
      if (Button(ui, "Dark Mode")) {
        redactor.config.SetTheme("dark");
        redactor.hl = HighlightScopes(redactor.config.GetHighlightScopes());
        redactor.config.Save("redactor.toml");
        auto term_c = redactor.config.GetTermColorscheme();
        if (std::holds_alternative<TermColorscheme>(term_c) && redactor.terminal_ui) {
          redactor.terminal_ui->colorscheme = std::get<TermColorscheme>(term_c);
        }
        for (auto &ed : redactor.editor_controller.editors) {
          ed->hl = redactor.hl;
        }
      }
    ui.End();

  ui.End();
}
