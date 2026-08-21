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

bool Redactor::HandleSearchEvent(SDL_Event &event)
{
  if (this->search.show) {
    if (this->search.buf.HandleEvent(event)) {
      UpdateSearchMatches(*this);
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->search.show = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->search.matches.empty()) {
          if (event.key.mod & SDL_KMOD_SHIFT) {
            if (this->search.match_index == 0) {
              this->search.match_index = this->search.matches.size() - 1;
            } else {
              this->search.match_index--;
            }
          } else {
            this->search.match_index = (this->search.match_index + 1) % this->search.matches.size();
          }
          auto *editor = this->GetEditor();
          if (editor) {
            auto m = this->search.matches[this->search.match_index];
            editor->cursor_b = m.from;
            editor->cursor_a = m.to;
          }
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
          GitService::Commit(this->git.info.repo_root, this->git.commit_buf.buf.c_str());
          this->git.commit_buf.buf.clear();
          this->git.commit_buf.cursor = 0;
          this->git.commit_input_active = false;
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
          FS::WriteRawFile(new_path, {});
          OpenFile(*this, new_path);
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_ops.create_open = false;
        return true;
      }
    }
  }
  return false;
}
