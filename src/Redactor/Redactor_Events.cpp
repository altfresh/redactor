#include "Redactor.hpp"
#include "Basics/FS.hpp"
#include <SDL3/SDL.h>

bool Redactor::HandleActionMenuEvent(SDL_Event &event)
{
  if (this->action_menu.open) {
    if (this->action_menu.search.HandleEvent(event)) {
      this->action_menu.selected = 0;
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->action_menu.open = false;
        return true;
      } else if (event.key.key == SDLK_DOWN) {
        if (this->action_menu.selected + 1 < this->action_menu.item_count) {
          this->action_menu.selected++;
        }
        return true;
      } else if (event.key.key == SDLK_UP) {
        if (this->action_menu.selected > 0) {
          this->action_menu.selected--;
        }
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        this->action_menu.execute = true;
        return true;
      }
    }
  }
  return false;
}

bool Redactor::HandleFileSwitcherEvent(SDL_Event &event)
{
  if (this->file_switcher.open) {
    if (this->file_switcher.search.HandleEvent(event)) {
      this->file_switcher.selected = 0;
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_switcher.open = false;
        return true;
      } else if (event.key.key == SDLK_DOWN) {
        if (this->file_switcher.selected + 1 < this->file_switcher.item_count) {
          this->file_switcher.selected++;
        }
        return true;
      } else if (event.key.key == SDLK_UP) {
        if (this->file_switcher.selected > 0) {
          this->file_switcher.selected--;
        }
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        this->file_switcher.execute = true;
        return true;
      }
    }
  }
  return false;
}

bool Redactor::HandleFilePickerEvent(SDL_Event &event)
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
            // Disabled during Redactor -> RedactorWindow transition
            // OpenFile(*this, p.string());
            this->file_picker.mode = FilePickerMode::NONE;
          }
        } else if (this->file_picker.mode == FilePickerMode::OPEN_FOLDER) {
          // Disabled during Redactor -> RedactorWindow transition
          // OpenFile(*this, this->file_picker.current_dir);
          this->file_picker.mode = FilePickerMode::NONE;
        }
        return true;
      }
    }
  }
  return false;
}

bool Redactor::HandleSearchEvent(SDL_Event &event)
{
  if (this->search.show) {
    if (this->search.buf.focused && this->search.buf.HandleEvent(event)) {
      this->UpdateSearchMatches();
      return true;
    }
    if (this->search.replace_buf.focused && this->search.replace_buf.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->search.show = false;
        this->search.buf.focused = false;
        this->search.replace_buf.focused = false;
        this->search.replace_mode = false;
        return true;
      } else if (event.key.key == SDLK_TAB) {
        if (this->search.replace_mode) {
          if (this->search.buf.focused) {
            this->search.buf.focused = false;
            this->search.replace_buf.focused = true;
          } else {
            this->search.replace_buf.focused = false;
            this->search.buf.focused = true;
          }
          return true;
        }
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->search.replace_buf.focused) {
          if (event.key.mod & SDL_KMOD_ALT) {
            this->ReplaceAllMatches();
          } else {
            this->ReplaceCurrentMatch();
          }
        } else {
          if (event.key.mod & SDL_KMOD_SHIFT) {
            this->SearchPrevMatch();
          } else {
            this->SearchNextMatch();
          }
        }
        return true;
      } else if (event.key.key == SDLK_F3) {
        if (event.key.mod & SDL_KMOD_SHIFT) {
          this->SearchPrevMatch();
        } else {
          this->SearchNextMatch();
        }
        return true;
      }
    }
  }
  return false;
}

bool Redactor::HandleGitCommitEvent(SDL_Event &event)
{
  if (this->git.commit_input_active) {
    if (this->git.commit_buf.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->git.commit_input_active = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->git.commit_buf.buf.empty() && !this->git.info.repo_root.empty()) {
          bool ok = GitService::Commit(this->git.info.repo_root, this->git.commit_buf.buf.c_str());
          if (ok) {
            this->git.commit_buf.buf.clear();
            this->git.commit_buf.cursor = 0;
            this->git.commit_input_active = false;
            for (auto &ed : this->editor_controller.editors) {
              if (ed) ed->RefreshGitBaseline();
            }
          } else {
            this->error_view.Error("Git commit failed", "Could not create commit. Check staged files.");
          }
          this->git.info = GitService::GetRepoInfo(this->git.info.repo_root);
        }
        return true;
      }
    }
  }
  return false;
}

bool Redactor::HandleFileRenameEvent(SDL_Event &event)
{
  if (this->file_ops.rename_open) {
    if (this->file_ops.rename_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_ops.rename_open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->file_ops.rename_input.buf.empty()) {
          std::string dir = std::filesystem::path(this->file_ops.rename_target).parent_path().string();
          std::string new_path = dir + "/" + this->file_ops.rename_input.buf;
          std::error_code ec;
          std::filesystem::rename(this->file_ops.rename_target, new_path, ec);
          if (ec) {
            this->error_view.Error("Rename failed", ec.message());
          }
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_ops.rename_open = false;
        return true;
      }
    }
  }
  return false;
}

bool Redactor::HandleFileCreateEvent(SDL_Event &event)
{
  if (this->file_ops.create_open) {
    if (this->file_ops.create_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_ops.create_open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->file_ops.create_input.buf.empty()) {
          std::string new_path = this->file_ops.create_target_dir + "/" + this->file_ops.create_input.buf;
          if (FS::WriteRawFile(new_path, {})) {
            // Disabled during Redactor -> RedactorWindow transition
            // OpenFile(*this, new_path);
          } else {
            this->error_view.Error("File creation failed", "Could not create " + new_path);
          }
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_ops.create_open = false;
        return true;
      }
    }
  }
  return false;
}

bool Redactor::HandleLspRenameEvent(SDL_Event &event)
{
  if (this->lsp_rename.open) {
    if (this->lsp_rename.new_name_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->lsp_rename.open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->lsp_rename.new_name_input.buf.empty()) {
          if (auto *ed = this->GetEditor()) {
            ed->RequestRename(this->lsp_rename.new_name_input.buf);
          }
        }
        this->lsp_rename.open = false;
        return true;
      }
    }
  }
  return false;
}

bool Redactor::HandleLspCodeActionsEvent(SDL_Event &event)
{
  if (this->lsp_code_actions.open) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->lsp_code_actions.open = false;
        return true;
      }
      int count = (int)this->lsp_code_actions.actions.size();
      if (count > 0) {
        if (event.key.key == SDLK_DOWN) {
          this->lsp_code_actions.selected = (this->lsp_code_actions.selected + 1) % count;
          return true;
        } else if (event.key.key == SDLK_UP) {
          this->lsp_code_actions.selected = (this->lsp_code_actions.selected - 1 + count) % count;
          return true;
        } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
          if (this->lsp_code_actions.selected >= 0 && this->lsp_code_actions.selected < count) {
            auto &action = this->lsp_code_actions.actions[this->lsp_code_actions.selected];
            if (action.edit.has_value()) {
              this->ApplyWorkspaceEdit(*action.edit);
            }
          }
          this->lsp_code_actions.open = false;
          return true;
        }
      }
    }
  }
  return false;
}
