#include "KeybindingsView.hpp"
#include "Basics/Paths.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Button.hpp"
#include <algorithm>

void KeybindingsView::Draw(RedactorWindow &window, UiBuilder &ui) {
  Config &config = window.app->config;
  ExactColor heading_color{window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color};
  Rgba text_color = 0xCCCCCCFF;

  ui.BeginColumn();
    ui.SetID("keybindings_view_scroll");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.KeepScroll(); // where it was when its tab is shown again
    ui.SetInteractive(false);
    ui.SetPadding(20, 20);

    ui.MediaText("font.ui", "KEYBOARD SHORTCUTS", heading_color);
    ui.InsertGap(0, 12);

    // Actions row: Link to redactor.toml & Presets
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetAlign(0, 0.5f);
      if (Button(ui, "Edit in redactor.toml")) {
        TryOpenFile(window, Paths::ConfigFile());
      }
      ui.InsertGap(12, 0);

      ui.MediaText("font.ui", "Preset: ", text_color);
      auto PutPresetBtn = [&](const char *name, const char *label) {
        bool active = (config.keymap_preset == name);
        std::string btn_text = active ? ("[" + std::string(label) + "]") : label;
        if (Button(ui, btn_text.c_str())) {
          config.ApplyKeymapPreset(name);
          config.Save(Paths::ConfigFile());
        }
        ui.InsertGap(6, 0);
      };

      PutPresetBtn("standard", "Standard");
      PutPresetBtn("vim", "Vim");
      PutPresetBtn("emacs", "Emacs");
      PutPresetBtn("sublime", "Sublime");
    ui.End();

    ui.InsertGap(0, 12);

    // Filter input
    filter_input.Render(ui, "Filter keybindings (command, shortcut, category)...", true);

    ui.InsertGap(0, 16);

    std::string filter = filter_input.buf;
    std::transform(filter.begin(), filter.end(), filter.begin(), ::tolower);

    const auto &all_cmds = window.app->commands.GetAll();
    Keymap &keymap = window.Keys();
    int shown_count = 0;

    for (const auto &cmd : all_cmds) {
      std::string shortcut = keymap.ShortcutText(cmd.id);
      auto it = config.keybindings.find(cmd.id);
      bool is_custom = (it != config.keybindings.end());
      // Set in redactor.toml, but not to anything that's a shortcut.
      bool is_invalid = is_custom && shortcut.empty() && !it->second.empty();
      if (is_invalid) shortcut = it->second + " (not a shortcut)";

      if (!filter.empty()) {
        std::string lower_title = cmd.title;
        std::transform(lower_title.begin(), lower_title.end(), lower_title.begin(), ::tolower);
        std::string lower_cat = cmd.category;
        std::transform(lower_cat.begin(), lower_cat.end(), lower_cat.begin(), ::tolower);
        std::string lower_sc = shortcut;
        std::transform(lower_sc.begin(), lower_sc.end(), lower_sc.begin(), ::tolower);
        std::string lower_id = cmd.id;
        std::transform(lower_id.begin(), lower_id.end(), lower_id.begin(), ::tolower);

        if (lower_title.find(filter) == std::string::npos &&
            lower_cat.find(filter) == std::string::npos &&
            lower_sc.find(filter) == std::string::npos &&
            lower_id.find(filter) == std::string::npos) {
          continue;
        }
      }

      shown_count++;

      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("kb_row_%s", cmd.id.c_str()));
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 3);
        ui.SetBorder(0, 0x33333388, 0, 0);
        if (ui.IsHovered()) ui.SetColor(0x33333344);

        std::string cat_tag = cmd.category.empty() ? "" : ("[" + cmd.category + "] ");
        ui.MediaText("font.ui", cat_tag + cmd.title, 0xDDDDDDFF);

        ui.Spring(1);

        if (editing_command_id == cmd.id && waiting_for_key) {
          ui.MediaText("font.ui", "Press key combo (Esc to cancel)...", 0xFFCC00FF);
        } else {
          std::string sc_display = shortcut.empty() ? "\xe2\x80\x94" : shortcut;
          uint32_t sc_color = is_invalid ? 0xE06C75FF : is_custom ? 0xFFAA44FF : (shortcut.empty() ? 0x666666FF : 0x7AA2F7FF);
          ui.MediaText("font.ui", sc_display, sc_color);
        }

        ui.InsertGap(10, 0);

        if (Button(ui, "Change")) {
          editing_command_id = cmd.id;
          waiting_for_key = true;
        }

        if (is_custom) {
          ui.InsertGap(6, 0);
          if (Button(ui, "Reset")) {
            config.keybindings.erase(cmd.id);
            config.Save(Paths::ConfigFile());
          }
        }
      ui.End();
    }

    if (shown_count == 0) {
      ui.BeginRow();
        ui.SetPadding(10, 10);
        ui.MediaText("font.ui", "No matching keybindings found.", 0x888888FF);
      ui.End();
    }

  ui.End();
}
