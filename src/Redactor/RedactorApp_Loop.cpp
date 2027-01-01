#include "Redactor/RedactorApp.hpp"
#include "Redactor/RedactorWindow.hpp"
#include "SDL3/SDL.h"
#include "Ext/UmkaHostApi.hpp"
#include <cctype>
#include <string>

// "ctrl+shift+p": modifiers in a fixed order, then the key name in lower case.
static std::string KeyChordName(const SDL_KeyboardEvent &key)
{
  std::string chord;
  if (key.mod & SDL_KMOD_CTRL) chord += "ctrl+";
  if (key.mod & SDL_KMOD_ALT) chord += "alt+";
  if (key.mod & SDL_KMOD_SHIFT) chord += "shift+";
  if (key.mod & SDL_KMOD_GUI) chord += "super+";
  std::string name = SDL_GetKeyName(key.key) ? SDL_GetKeyName(key.key) : "";
  for (char &c : name) c = (char)std::tolower((unsigned char)c);
  return chord + name;
}

auto RedactorApp::HandleEvent(SDL_Event &event) -> SDL_AppResult
{
  // Any input wakes the renderer (render-on-demand); a no-op in default mode.
  this->RequestFrame();

  // Route event to the appropriate window
  if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
      event.type == SDL_EVENT_WINDOW_RESIZED ||
      event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
      event.type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
      event.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
      event.type == SDL_EVENT_WINDOW_MINIMIZED ||
      event.type == SDL_EVENT_WINDOW_RESTORED) {
    // Window events have a window ID
    RedactorWindow *window = this->GetWindowByID(event.window.windowID);
    if (window && event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) this->last_focused_window = event.window.windowID;
    if (window) {
      return window->Event(event);
    }
  } else if (event.type == SDL_EVENT_MOUSE_MOTION ||
             event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
             event.type == SDL_EVENT_MOUSE_BUTTON_UP ||
             event.type == SDL_EVENT_MOUSE_WHEEL) {
    // Mouse events - dispatch directly to the event's target windowID, falling back to mouse focus
    RedactorWindow *window = nullptr;
    if (event.type == SDL_EVENT_MOUSE_WHEEL && event.wheel.windowID != 0) {
      window = this->GetWindowByID(event.wheel.windowID);
    } else if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.windowID != 0) {
      window = this->GetWindowByID(event.motion.windowID);
    } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) && event.button.windowID != 0) {
      window = this->GetWindowByID(event.button.windowID);
    }
    if (!window) {
      SDL_Window *focused = SDL_GetMouseFocus();
      if (focused) {
        SDL_WindowID id = SDL_GetWindowID(focused);
        window = this->GetWindowByID(id);
      }
    }
    if (window) {
      return window->Event(event);
    }
  } else if (event.type == SDL_EVENT_KEY_DOWN ||
             event.type == SDL_EVENT_KEY_UP ||
             event.type == SDL_EVENT_TEXT_INPUT ||
             event.type == SDL_EVENT_TEXT_EDITING) {
    // Plugins' events.on_key listeners see each key press first; they never consume it.
    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
      ScriptHost::DispatchKeyEvent(KeyChordName(event.key));
    }
    // Keyboard events - dispatch directly to target windowID, falling back to keyboard focus
    RedactorWindow *window = nullptr;
    if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) && event.key.windowID != 0) {
      window = this->GetWindowByID(event.key.windowID);
    } else if (event.type == SDL_EVENT_TEXT_INPUT && event.text.windowID != 0) {
      window = this->GetWindowByID(event.text.windowID);
    } else if (event.type == SDL_EVENT_TEXT_EDITING && event.edit.windowID != 0) {
      window = this->GetWindowByID(event.edit.windowID);
    }
    if (!window) {
      SDL_Window *focused = SDL_GetKeyboardFocus();
      if (focused) {
        SDL_WindowID id = SDL_GetWindowID(focused);
        window = this->GetWindowByID(id);
      }
    }
    if (window) {
      return window->Event(event);
    }
  } else if (event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_MOTION ||
             event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) {
    // Touch events carry no window ID: the window with keyboard focus, else the first.
    SDL_Window *focused = SDL_GetKeyboardFocus();
    RedactorWindow *window = focused ? this->GetWindowByID(SDL_GetWindowID(focused)) : nullptr;
    if (!window && !this->windows.empty()) window = this->windows.front().get();
    if (window) window->HandleTouchFinger(event);
    return SDL_APP_CONTINUE;
  } else if (event.type == SDL_EVENT_QUIT) {
    // Genuine quit (SIGTERM, platform quit menu, etc.)
    // SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE is disabled — we handle
    // last-window termination ourselves via windows.empty() in Iterate.
    this->quit = true;
  } else if (event.type == SDL_EVENT_DROP_FILE ||
             event.type == SDL_EVENT_DROP_POSITION ||
             event.type == SDL_EVENT_DROP_BEGIN ||
             event.type == SDL_EVENT_DROP_COMPLETE) {
    // Drop file/position - route to window with mouse focus or drop windowID
    SDL_WindowID id = event.drop.windowID;
    RedactorWindow *window = id ? this->GetWindowByID(id) : nullptr;
    if (!window) {
      SDL_Window *focused = SDL_GetMouseFocus();
      if (focused) {
        window = this->GetWindowByID(SDL_GetWindowID(focused));
      }
    }
    if (window) {
      return window->Event(event);
    }
  } else if (event.type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event.type == SDL_EVENT_DID_ENTER_BACKGROUND) {
    // Mobile lifecycle suspend: auto-save dirty buffers
    this->crash_recovery.SaveDirtyBuffers(this->editor_controller);
  } else if (event.type == SDL_EVENT_WILL_ENTER_FOREGROUND ||
             event.type == SDL_EVENT_DID_ENTER_FOREGROUND) {
    // Mobile lifecycle resume: refresh files and reconnect remote client if needed
    this->FilesChanged();
    if (this->remote_client && !this->remote_client->IsConnected() && this->remote_client->port > 0) {
      // The LSP bridges' threads call through the client, and their sessions
      // were the old connection's: they go first. (Job-pool tasks may still
      // Call meanwhile; RemoteClient guards its socket for that.)
      if (this->lsp_service) this->lsp_service->DropRemoteBridges();
      this->remote_client->Connect(this->remote_client->host, this->remote_client->port, this->remote_client->token, this->remote_client->secure);
    }
  }

  return SDL_APP_CONTINUE;
}

void RedactorApp::RequestFrame()
{
  this->render_wake_until = (Uint64)SDL_GetTicks() + this->render_settle_ms;
}

bool RedactorApp::WantsFrameNow(Uint64 now)
{
  if (!this->render_on_demand) return true;        // default: always draw
  if (now < this->render_wake_until) return true;  // inside the settle window
  for (auto &w : this->windows) {                  // a window still animating
    if (w->WantsContinuousFrame()) return true;
  }
  return false;
}

auto RedactorApp::Iterate() -> SDL_AppResult
{
  // Check if quit was requested
  if (this->quit || this->windows.empty()) {
    return SDL_APP_SUCCESS;
  }

  // Reload plugin scripts whose files changed on disk. Throttled — this
  // runs once per frame otherwise, and a plugin's mtime doesn't need
  // checking that often.
  Uint64 now = SDL_GetTicks();
  if (now - this->last_plugin_poll_time > 1000) {
    this->ext_host.PollForChanges();
    this->last_plugin_poll_time = now;
  }

  // Open files changed on disk by something else.
  this->CheckFilesOnDisk(now);

  // Files whose last edit is older than the autosave delay.
  this->autosaver.Tick(*this, now);

  // Requests the editors raised (close, split, open, a save that made a file).
  this->DrainEditorEvents();

  // What background work handed back (MainInbox), once per frame for all
  // windows. Tasks find their own window: none is current here.
  // Anything delivered (LLM output, async jobs, Claude bridge) changes the UI,
  // so wake the renderer when something arrived.
  if (this->main_inbox.Drain() > 0) this->RequestFrame();

  this->PumpServices();

  // Render-on-demand gate: decide whether this tick draws. Default mode always
  // draws (unchanged behaviour). In render-on-demand we present only when there
  // is something to show, so an idle e-ink panel refreshes zero times.
  Uint64 now_ticks = (Uint64)SDL_GetTicks();
  bool draw = this->WantsFrameNow(now_ticks);
  if (this->render_on_demand && !draw) {
    // Idle: still service screen-reader (AT) requests so the UI stays operable
    // without a mouse; a queued activation (an AT "activate") wakes the renderer
    // so the synthetic click is applied on the very next tick.
    for (auto &w : this->windows) {
      if (w->a11y.Running()) {
        w->a11y.Pump();
        if (w->a11y.HasPendingActivation()) { this->RequestFrame(); draw = true; }
      }
    }
  }

  if (!draw) {
    // Nothing to render: sleep briefly instead of spinning. Events arriving in
    // this window call RequestFrame (HandleEvent), so input latency is bounded
    // by render_idle_poll_ms.
    SDL_Delay((Uint32)this->render_idle_poll_ms);
    return SDL_APP_CONTINUE;
  }

  this->frames_drawn++;

  // Iterate by index — Frame() may call CreateWindow() which push_back's
  // to the vector, invalidating range-for iterators. Index-based loop is
  // safe because we re-index into the (possibly reallocated) vector.
  // Only iterate windows that existed at the start of this frame.
  size_t window_count = this->windows.size();
  for (size_t i = 0; i < window_count; i++) {
    SDL_AppResult result = this->windows[i]->Frame();
    if (result != SDL_APP_CONTINUE) {
      return result;
    }
  }

  // Close windows that were marked for closing during this frame
  for (auto it = this->windows.begin(); it != this->windows.end(); ) {
    if ((*it)->pending_close) {
      it = this->windows.erase(it);
    } else {
      ++it;
    }
  }

  if (this->windows.empty()) {
    return SDL_APP_SUCCESS;
  }

  this->UpdateClaudeBridge();

  return SDL_APP_CONTINUE;
}

RedactorWindow *RedactorApp::ActiveWindow()
{
  if (this->windows.empty()) return nullptr;
  if (RedactorWindow *focused = this->last_focused_window ? this->GetWindowByID(this->last_focused_window) : nullptr) {
    return focused;
  }
  return this->windows[0].get();
}

void RedactorApp::PumpServices()
{
  // Panel clicks don't say which window they came from, but the user
  // clicked in the window they work in. A click's handler may open a file,
  // whose editor takes that window's fonts.
  if (RedactorWindow *window = this->ActiveWindow()) {
    this->editor_controller.SetResources(window->res.pack);
    this->ext_host.PumpPanelEvents(window);
  }
  // Their answers only update state (the debugger's, an editor's lsp_*
  // fields); each window acts on what is its own in its Frame. When either
  // applied a UI-visible change, wake the renderer so render-on-demand repaints
  // even if the change lands after the input that triggered it (e.g. a slow
  // diagnostic arriving once the editor has gone idle).
  bool work = this->dap.Update();
  if (this->lsp_service && this->lsp_service->Update()) work = true;
  if (work) this->RequestFrame();
  this->editor_controller.SaveTableSettings();
}

void RedactorApp::UpdateClaudeBridge()
{
  if (!this->claude_bridge.running) return;
  RedactorWindow *window = this->ActiveWindow();
  if (!window) return;
  // The workspace Claude Code is told about is the active window's project
  // (it started out as wherever the app was launched from), once it has one.
  std::string root = GetProjectRoot(*window);
  if (root != ".") this->claude_bridge.SetWorkspaceDir(root);

  // Building the selection copies strings every frame, so only do it while
  // a client is connected to receive the push. One window's, so two windows
  // don't take turns (each a "change") every frame.
  if (!this->claude_bridge.HasClient()) return;
  ClaudeSelectionInfo sel = GetClaudeSelectionInfo(*window);
  if (sel.has_file) {
    this->claude_bridge.NotifySelectionChanged(sel.file, sel.start_line, sel.start_col,
                                               sel.end_line, sel.end_col, sel.text);
  }
}
