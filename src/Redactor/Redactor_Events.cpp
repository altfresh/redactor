#include "Redactor.hpp"
#include "Basics/FS.hpp"
#include <SDL3/SDL.h>

bool Redactor::HandleActionMenuEvent(SDL_Event &event)
{
  if (this->action_menu_open) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->action_menu_search);
      if (len + strlen(event.text.text) < sizeof(this->action_menu_search)) {
        strcat(this->action_menu_search, event.text.text);
        this->action_menu_selected = 0;
      }
      return true;
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->action_menu_open = false;
        return true;
      } else if (event.key.key == SDLK_DOWN) {
        if (this->action_menu_selected + 1 < this->action_menu_item_count) {
          this->action_menu_selected++;
        }
        return true;
      } else if (event.key.key == SDLK_UP) {
        if (this->action_menu_selected > 0) {
          this->action_menu_selected--;
        }
        return true;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->action_menu_search);
        if (len > 0) {
          this->action_menu_search[len - 1] = '\0';
          this->action_menu_selected = 0;
        }
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        this->action_menu_execute = true;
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
  if (this->show_search) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->show_search = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->search_matches.empty()) {
          if (event.key.mod & SDL_KMOD_SHIFT) {
            if (this->search_match_index == 0) {
              this->search_match_index = this->search_matches.size() - 1;
            } else {
              this->search_match_index--;
            }
          } else {
            this->search_match_index = (this->search_match_index + 1) % this->search_matches.size();
          }
          auto *editor = this->GetEditor();
          if (editor) {
            auto m = this->search_matches[this->search_match_index];
            editor->cursor_b = m.from;
            editor->cursor_a = m.to;
          }
        }
        return true;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->search_buf);
        if (len > 0) {
          this->search_buf[len - 1] = '\0';
          UpdateSearchMatches(*this);
        }
        return true;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->search_buf);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->search_buf) - 1) {
        strcat(this->search_buf, event.text.text);
        UpdateSearchMatches(*this);
      }
      return true;
    }
  }
  return false;
}

bool Redactor::HandleGitCommitEvent(SDL_Event &event)
{
  if (this->git_commit_input_active) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->git_commit_input_active = false;
        return true;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->git_commit_buf);
        if (len > 0) {
          this->git_commit_buf[len - 1] = '\0';
        }
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->git_commit_buf[0] != '\0' && !this->git_info.repo_root.empty()) {
          GitService::Commit(this->git_info.repo_root, this->git_commit_buf);
          this->git_commit_buf[0] = '\0';
          this->git_commit_input_active = false;
          this->git_info = GitService::GetRepoInfo(this->git_info.repo_root);
        }
        return true;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->git_commit_buf);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->git_commit_buf) - 1) {
        strcat(this->git_commit_buf, event.text.text);
      }
      return true;
    }
  }
  return false;
}

bool Redactor::HandleFileRenameEvent(SDL_Event &event)
{
  if (this->file_rename_popup_open) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_rename_popup_open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->file_rename_input[0] != '\0') {
          std::string dir = std::filesystem::path(this->file_rename_target).parent_path().string();
          std::string new_path = dir + "/" + this->file_rename_input;
          std::error_code ec;
          std::filesystem::rename(this->file_rename_target, new_path, ec);
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_rename_popup_open = false;
        return true;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->file_rename_input);
        if (len > 0) this->file_rename_input[len - 1] = '\0';
        return true;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->file_rename_input);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->file_rename_input) - 1) {
        strcat(this->file_rename_input, event.text.text);
      }
      return true;
    }
  }
  return false;
}

bool Redactor::HandleFileCreateEvent(SDL_Event &event)
{
  if (this->file_create_popup_open) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_create_popup_open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->file_create_input[0] != '\0') {
          std::string new_path = this->file_create_target_dir + "/" + this->file_create_input;
          FS::WriteRawFile(new_path, {});
          OpenFile(*this, new_path);
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_create_popup_open = false;
        return true;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->file_create_input);
        if (len > 0) this->file_create_input[len - 1] = '\0';
        return true;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->file_create_input);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->file_create_input) - 1) {
        strcat(this->file_create_input, event.text.text);
      }
      return true;
    }
  }
  return false;
}

