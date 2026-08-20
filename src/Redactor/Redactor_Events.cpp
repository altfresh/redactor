#include "Redactor.hpp"
#include "Basics/FS.hpp"
#include <SDL3/SDL.h>

bool Redactor::HandleActionMenuEvent(SDL_Event &event)
{
  if (this->action_menu.open) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->action_menu.search);
      if (len + strlen(event.text.text) < sizeof(this->action_menu.search)) {
        strcat(this->action_menu.search, event.text.text);
        this->action_menu.selected = 0;
      }
      return true;
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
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
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->action_menu.search);
        if (len > 0) {
          this->action_menu.search[len - 1] = '\0';
          this->action_menu.selected = 0;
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
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_picker.mode = FilePickerMode::NONE;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->file_picker.path_input[0] != '\0') {
          std::string typed = this->file_picker.path_input;
          std::filesystem::path p = std::filesystem::path(this->file_picker.current_dir) / typed;
          if (FS::IsDir(p.string())) {
            this->file_picker.current_dir = p.string();
            this->file_picker.path_input[0] = '\0';
          } else if (FS::IsDir(typed)) {
            this->file_picker.current_dir = typed;
            this->file_picker.path_input[0] = '\0';
          } else {
            OpenFile(*this, p.string());
            this->file_picker.mode = FilePickerMode::NONE;
          }
        } else if (this->file_picker.mode == FilePickerMode::OPEN_FOLDER) {
          OpenFile(*this, this->file_picker.current_dir);
          this->file_picker.mode = FilePickerMode::NONE;
        }
        return true;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->file_picker.path_input);
        if (len > 0) {
          this->file_picker.path_input[len - 1] = '\0';
        }
        return true;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->file_picker.path_input);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->file_picker.path_input) - 1) {
        strcat(this->file_picker.path_input, event.text.text);
      }
      return true;
    }
  }
  return false;
}

bool Redactor::HandleSearchEvent(SDL_Event &event)
{
  if (this->search.show) {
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
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->search.buf);
        if (len > 0) {
          this->search.buf[len - 1] = '\0';
          UpdateSearchMatches(*this);
        }
        return true;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->search.buf);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->search.buf) - 1) {
        strcat(this->search.buf, event.text.text);
        UpdateSearchMatches(*this);
      }
      return true;
    }
  }
  return false;
}

bool Redactor::HandleGitCommitEvent(SDL_Event &event)
{
  if (this->git.commit_input_active) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->git.commit_input_active = false;
        return true;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->git.commit_buf);
        if (len > 0) {
          this->git.commit_buf[len - 1] = '\0';
        }
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->git.commit_buf[0] != '\0' && !this->git.info.repo_root.empty()) {
          GitService::Commit(this->git.info.repo_root, this->git.commit_buf);
          this->git.commit_buf[0] = '\0';
          this->git.commit_input_active = false;
          this->git.info = GitService::GetRepoInfo(this->git.info.repo_root);
        }
        return true;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->git.commit_buf);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->git.commit_buf) - 1) {
        strcat(this->git.commit_buf, event.text.text);
      }
      return true;
    }
  }
  return false;
}

bool Redactor::HandleFileRenameEvent(SDL_Event &event)
{
  if (this->file_ops.rename_open) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_ops.rename_open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->file_ops.rename_input[0] != '\0') {
          std::string dir = std::filesystem::path(this->file_ops.rename_target).parent_path().string();
          std::string new_path = dir + "/" + this->file_ops.rename_input;
          std::error_code ec;
          std::filesystem::rename(this->file_ops.rename_target, new_path, ec);
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_ops.rename_open = false;
        return true;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->file_ops.rename_input);
        if (len > 0) this->file_ops.rename_input[len - 1] = '\0';
        return true;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->file_ops.rename_input);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->file_ops.rename_input) - 1) {
        strcat(this->file_ops.rename_input, event.text.text);
      }
      return true;
    }
  }
  return false;
}

bool Redactor::HandleFileCreateEvent(SDL_Event &event)
{
  if (this->file_ops.create_open) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_ops.create_open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->file_ops.create_input[0] != '\0') {
          std::string new_path = this->file_ops.create_target_dir + "/" + this->file_ops.create_input;
          FS::WriteRawFile(new_path, {});
          OpenFile(*this, new_path);
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_ops.create_open = false;
        return true;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->file_ops.create_input);
        if (len > 0) this->file_ops.create_input[len - 1] = '\0';
        return true;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->file_ops.create_input);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->file_ops.create_input) - 1) {
        strcat(this->file_ops.create_input, event.text.text);
      }
      return true;
    }
  }
  return false;
}

