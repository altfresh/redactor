#include "AgentFeature.hpp"
#include "AgentHost.hpp"
#include "AgentView.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"

bool AgentEnabled(const RedactorApp &app)
{
  return app.agent_only || app.config.agent_enabled;
}

void AgentNoteSave(RedactorApp &app, const std::string &path, RefCnt<const std::string> content)
{
  if (!AgentEnabled(app)) return;
  for (auto &window : app.windows) {
    for (auto &view : window->agent_views) {
      if (view->client) view->client->NoteUserSave(path, content);
    }
  }
}

void AgentNoteQueuedSaves(RedactorApp &app)
{
  for (auto &editor : app.editor_controller.editors) {
    auto &events = editor->events;
    for (size_t i = 0; i < events.size();) {
      if (events[i].kind != EditorEvent::Kind::Saved) {
        i++;
        continue;
      }
      EditorEvent event = std::move(events[i]);
      events.erase(events.begin() + (std::ptrdiff_t)i);
      AgentNoteSave(app, event.path, std::move(event.saved));
    }
  }
}

void AgentTick(RedactorWindow &window)
{
  if (!AgentEnabled(*window.app)) return;
  AgentNoteQueuedSaves(*window.app);
  UpdateAgentViews(window);
}

bool AgentWantsKeyboard(const RedactorWindow &window)
{
  if (!AgentEnabled(*window.app) || window.agent_views.empty()) return false;
  const AgentView &view = *window.agent_views[std::min(window.active_agent, window.agent_views.size() - 1)];
  return view.prompt_input.focused || view.OwnsKeyboard(window);
}

bool AgentHandlePickerKey(RedactorWindow &window, SDL_Event &event)
{
  if (!AgentEnabled(*window.app) || window.agent_views.empty()) return false;
  return window.ActiveAgentView().HandlePickerKey(window, event);
}

bool AgentPressOutsidePicker(RedactorWindow &window, F32 x, F32 y)
{
  if (!AgentEnabled(*window.app) || window.agent_views.empty()) return false;
  return window.ActiveAgentView().PressOutsidePicker(window, x, y);
}

void AgentBlur(RedactorWindow &window, U64 hovered_hash)
{
  if (!AgentEnabled(*window.app) || window.agent_views.empty()) return;
  AgentView &view = window.ActiveAgentView();
  if (!view.KeepsPromptFocus(hovered_hash)) view.prompt_input.focused = false;
}

void AgentBlur(RedactorWindow &window)
{
  if (!AgentEnabled(*window.app) || window.agent_views.empty()) return;
  window.ActiveAgentView().prompt_input.focused = false;
}

bool AgentHandleEvent(RedactorWindow &window, SDL_Event &event)
{
  // No session yet means the panel was never drawn, so nothing is focused.
  if (!AgentEnabled(*window.app) || window.agent_views.empty()) return false;
  return window.ActiveAgentView().HandleEvent(window, event);
}

bool AgentDropTarget(const RedactorWindow &window, F32 x, F32 y)
{
  return AgentEnabled(*window.app) && window.IsOverAgentPanel(x, y);
}

void AgentAttachFile(RedactorWindow &window, const std::string &path)
{
  if (!AgentEnabled(*window.app)) return;
  AgentView &view = window.ActiveAgentView();
  view.AttachFile(path);
}

void AgentApplyEnabled(RedactorApp &app)
{
  if (AgentEnabled(app)) return;
  for (auto &window : app.windows) {
    // Closing a session stops its agent and closes its review tabs.
    while (!window->agent_views.empty()) CloseAgentView(*window, window->agent_views.size() - 1);
    if (window->sidebar_view == SidebarViewKind::AGENT) window->sidebar_view = SidebarViewKind::FILE_TREE;
  }
}

// The commands are hidden from the palette (and refuse to run) while the feature is off.
static bool _CommandEnabled(const CommandContext &ctx)
{
  return !ctx.window || AgentEnabled(*ctx.window->app);
}

static void _ShowPanel(RedactorWindow &window)
{
  window.layout.show_sidebar = true;
  window.layout.show_sidebar_panel = true;
  window.sidebar_view = SidebarViewKind::AGENT;
  window.ActiveAgentView().prompt_input.focused = true;
}

void RegisterAgentCommands(RedactorApp &app)
{
  auto &reg = app.commands;

  reg.Register({
    .id = "agent.open",
    .title = "Open Agent",
    .category = "Agent",
    .execute = [](CommandContext &ctx) {
      _ShowPanel(*ctx.window);
      if (Editor *ed = ctx.Editor()) ed->is_focused = false;
      return true;
    },
    .is_enabled = _CommandEnabled
  });

  // From the editor: put the file or selection in the Agent panel's next prompt.
  for (bool selection : {false, true}) {
    reg.Register({
      .id = selection ? "agent.addSelection" : "agent.addFile",
      .title = selection ? "Add Selection to Prompt" : "Add File to Prompt",
      .category = "Agent",
      .execute = [selection](CommandContext &ctx) {
        RedactorWindow &window = *ctx.window;
        bool added = selection ? window.ActiveAgentView().AddSelection() : window.ActiveAgentView().AddCurrentFile();
        if (!added) return false;
        _ShowPanel(window);
        if (Editor *ed = window.GetEditor()) ed->is_focused = false;
        return true;
      },
      .is_enabled = _CommandEnabled
    });
  }

  reg.Register({
    .id = "agent.newSession",
    .title = "New Session",
    .category = "Agent",
    .execute = [](CommandContext &ctx) {
      if (!NewAgentView(*ctx.window)) StartAgent(*ctx.window);
      _ShowPanel(*ctx.window);
      return true;
    },
    .is_enabled = _CommandEnabled
  });

  reg.Register({
    .id = "agent.find",
    .title = "Find in Transcript",
    .category = "Agent",
    .execute = [](CommandContext &ctx) {
      _ShowPanel(*ctx.window);
      ctx.window->ActiveAgentView().OpenFind();
      return true;
    },
    .is_enabled = _CommandEnabled
  });

  reg.Register({
    .id = "agent.stop",
    .title = "Stop",
    .category = "Agent",
    .execute = [](CommandContext &ctx) {
      if (AcpClient *agent = ctx.window->ActiveAgentView().client.get()) agent->Cancel();
      return true;
    },
    .is_enabled = [](const CommandContext &ctx) {
      if (!ctx.window || ctx.window->agent_views.empty() || !AgentEnabled(*ctx.window->app)) return false;
      AcpClient *agent = ctx.window->ActiveAgentView().client.get();
      return agent && agent->IsBusy();
    }
  });
}
