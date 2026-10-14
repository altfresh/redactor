#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include "UI/Builder.hpp"
#include "SDL3/SDL_dialog.h"
#include <filesystem>
#include <algorithm>

void RedactorWindow::OpenFilePicker(FilePickerMode mode, std::string initial_dir)
{
  this->file_picker.mode = mode;
  if (!initial_dir.empty() && FS::IsDir(initial_dir)) {
    this->file_picker.current_dir = initial_dir;
  } else if (this->file_tree.has_value() && this->file_tree->GetRoot()) {
    this->file_picker.current_dir = GetProjectRoot(*this);
  } else {
    std::error_code ec;
    auto cur = std::filesystem::current_path(ec);
    this->file_picker.current_dir = ec ? "." : cur.string();
  }
  this->file_picker.path_input.buf.clear(); this->file_picker.path_input.cursor = 0;
  this->file_picker.path_input.focused = true;
  this->file_picker.selected_index = 0;
}

void RedactorWindow::DisplayFilePicker(UiBuilder &ui)
{
  if (this->file_picker.mode == FilePickerMode::NONE) return;

  auto PickerButton = [](UiBuilder &builder, const char *label) -> bool {
    bool pressed = false;
    builder.BeginRow();
      builder.SetID(label);
      builder.SetColor(0x3A3A3AFF);
      builder.SetBorder(0x444444FF);
      if (builder.IsHovered()) {
        builder.SetColor(0x555555FF);
      }
      builder.SetPointerCursor();
      pressed = builder.IsClicked();
      builder.SetPadding(10, 5);
      builder.MediaText("font.ui", label, 0xCCCCCCFF);
    builder.End();
    return pressed;
  };

  ui.BeginScreen();
    ui.SetID("file_picker_overlay");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetColor(0x000000AA);
    ui.SetAlign(0.5f, 0.5f);

    ui.BeginColumn();
      ui.SetID("file_picker_container");
      ui.SetDims(ui.DimPx(650), ui.DimPx(480));
      ui.SetBorder(0x555555FF);
      ui.SetColor(0x222222FF);
      ui.SetPadding(12, 12);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        std::string title = (this->file_picker.mode == FilePickerMode::OPEN_FILE) ? "Open File (Built-in Picker)" : "Open Folder (Built-in Picker)";
        ui.MediaText("font.ui", title, 0xFFFFFFFF);
        ui.Spring(1.0f);
        if (PickerButton(ui, " X ")) {
          this->file_picker.mode = FilePickerMode::NONE;
        }
      ui.End();

      ui.InsertGap(8, 8);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(0.0f, 0.5f);
        if (PickerButton(ui, " [.. Up] ")) {
          std::filesystem::path p(this->file_picker.current_dir);
          if (p.has_parent_path()) {
            this->file_picker.current_dir = p.parent_path().string();
            this->file_picker.path_input.buf.clear(); this->file_picker.path_input.cursor = 0;
          }
        }
        ui.InsertGap(8, 8);
        std::string dir_display = "Location: " + this->file_picker.current_dir;
        ui.MediaText("font.ui", dir_display, 0xCCCCCCFF);
      ui.End();

      ui.InsertGap(8, 8);

      this->file_picker.path_input.Render(ui, "Type path or filter...", true);

      ui.InsertGap(8, 8);

      ui.BeginColumn();
        ui.SetID("file_picker_list");
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        ui.SetColor(0x1A1A1AFF);
        ui.SetBorder(0x333333FF);
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        ui.SetInteractive(false); // scroll container must not steal hover from child rows
        ui.SetPadding(4, 4);

        std::vector<FS::Entry> entries;
        try {
          entries = FS::ListDir(this->file_picker.current_dir);
        } catch (...) {}

        std::string filter_q = this->file_picker.path_input.buf;
        std::vector<FS::Entry> filtered;
        for (auto &e : entries) {
          std::string name = FS::GetFileName(e.path);
          if (!filter_q.empty()) {
            if (name.find(filter_q) == std::string::npos) continue;
          }
          filtered.push_back(e);
        }

        std::sort(filtered.begin(), filtered.end(), [](const FS::Entry &a, const FS::Entry &b) {
          if (a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
          return a.path < b.path;
        });

        for (auto &entry : filtered) {
          std::string name = FS::GetFileName(entry.path);
          ui.BeginRow();
            ui.SetID(entry.path);
            ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
            ui.SetPadding(4, 4);
            if (ui.IsHovered()) {
              ui.SetColor(0x333333FF);
            }
            ui.SetPointerCursor();
            if (entry.is_dir) {
              ui.MediaImage("img.icons.expand", 16, 0xFFD700FF);
              ui.InsertGap(6, 6);
              ui.MediaText("font.ui", name + "/", 0xFFFFFFFF);
            } else {
              ui.MediaImage("img.icons.open_file", 16, 0xAAAAAAFF);
              ui.InsertGap(6, 6);
              ui.MediaText("font.ui", name, 0xDDDDDDFF);
            }

            if (ui.IsClicked()) {
              if (entry.is_dir) {
                this->file_picker.current_dir = entry.path;
                this->file_picker.path_input.buf.clear(); this->file_picker.path_input.cursor = 0;
              } else {
                if (this->file_picker.mode == FilePickerMode::OPEN_FILE) {
                  OpenFile(*this, entry.path);
                  this->file_picker.mode = FilePickerMode::NONE;
                }
              }
            }
          ui.End();
        }
      ui.End();

      ui.InsertGap(8, 8);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(1.0f, 0.5f);
        if (this->file_picker.mode == FilePickerMode::OPEN_FOLDER) {
          if (PickerButton(ui, "Select This Folder")) {
            OpenFile(*this, this->file_picker.current_dir);
            this->file_picker.mode = FilePickerMode::NONE;
          }
          ui.InsertGap(8, 8);
        }
        if (!this->file_picker.path_input.buf.empty()) {
          std::string target_path = (std::filesystem::path(this->file_picker.current_dir) / this->file_picker.path_input.buf).string();
          if (!FS::IsDir(target_path) && FS::IsDir(this->file_picker.path_input.buf)) {
            target_path = this->file_picker.path_input.buf;
          }
          if (PickerButton(ui, "Open Typed Path")) {
            OpenFile(*this, target_path);
            this->file_picker.mode = FilePickerMode::NONE;
          }
          ui.InsertGap(8, 8);
        }
        if (PickerButton(ui, "Cancel")) {
          this->file_picker.mode = FilePickerMode::NONE;
        }
      ui.End();

    ui.End();
  ui.End();
}


void RedactorWindow::OpenFileDialog()
{
  this->pending_dialog_mode = FilePickerMode::OPEN_FILE;
#ifdef REDACTOR_WEB
  this->OpenFilePicker(FilePickerMode::OPEN_FILE);
#else
  SDL_ShowOpenFileDialog(OpenFileCallback, this, this->sdl_window, NULL, 0, NULL, true);
#endif
}


void OpenFolderDialog(RedactorWindow &window)
{
  window.pending_dialog_mode = FilePickerMode::OPEN_FOLDER;
#ifdef REDACTOR_WEB
  window.OpenFilePicker(FilePickerMode::OPEN_FOLDER);
#else
  SDL_ShowOpenFolderDialog(OpenFileCallback, &window, window.sdl_window, NULL, false);
#endif
}


bool RedactorWindow::HandleFilePickerEvent(SDL_Event &event)
{
  if (this->file_picker.mode != FilePickerMode::NONE) {
    if (this->file_picker.path_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_picker.mode = FilePickerMode::NONE;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->file_picker.path_input.buf.empty()) {
          std::string typed = this->file_picker.path_input.buf;
          std::filesystem::path p = std::filesystem::path(this->file_picker.current_dir) / typed;
          if (FS::IsDir(p.string())) {
            this->file_picker.current_dir = p.string();
            this->file_picker.path_input.buf.clear();
            this->file_picker.path_input.cursor = 0;
          } else if (FS::IsDir(typed)) {
            this->file_picker.current_dir = typed;
            this->file_picker.path_input.buf.clear();
            this->file_picker.path_input.cursor = 0;
          } else {
            OpenFile(*this, p.string());
            this->file_picker.mode = FilePickerMode::NONE;
          }
        } else if (this->file_picker.mode == FilePickerMode::OPEN_FOLDER) {
          OpenFile(*this, this->file_picker.current_dir);
          this->file_picker.mode = FilePickerMode::NONE;
        }
        return true;
      }
    }
  }
  return false;
}

