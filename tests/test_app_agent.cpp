// The Agent panel on a real window (test_app.hpp), talking to the offline
// fake agent in fake_acp_agent.py.
#include "test_app.hpp"
#include "Redactor/AgentFeature.hpp"
#include "Redactor/AgentView.hpp"

#include <cstdlib>

namespace {

namespace fs = std::filesystem;

// Starts the fake agent in the panel of `t`'s window, shown in the sidebar,
// and waits until it's ready for a prompt.
AgentView &_StartFakeAgent(TestApp &t)
{
  if (std::system("python3 --version > /dev/null 2>&1") != 0) TestSkip("no python3 for the fake agent");
  fs::path script = fs::path(__FILE__).parent_path() / "fake_acp_agent.py";
  t.app->config.agent_cmd = {"python3", "-I", script.string()};
  RedactorWindow &w = t.Window();
  w.layout.show_sidebar = true;
  w.layout.show_sidebar_panel = true;
  w.sidebar_view = SidebarViewKind::AGENT;
  StartAgent(w, "Custom");
  AgentView &view = w.ActiveAgentView();
  bool ready = t.FramesUntil([&] { return view.client && view.client->state == AcpState::READY; }, 3000);
  if (!ready) printf("agent state %d: %s\n", view.client ? (int)view.client->state : -1, view.client ? view.client->status.c_str() : "");
  assert(ready);
  return view;
}

// Types `text` into the prompt box and presses Enter, as a user would.
void _Prompt(TestApp &t, AgentView &view, const std::string &text)
{
  view.prompt_input.focused = true;
  t.Type(text);
  t.Key(SDLK_RETURN);
}

// Waits for the turn to end; whether it did.
bool _TurnEnds(TestApp &t, AgentView &view)
{
  t.Frames(2);
  return t.FramesUntil([&] { return view.client->state == AcpState::READY && !view.client->IsBusy(); }, 3000);
}

// The text of the transcript's entries of `kind`, joined.
std::string _Said(const AgentView &view, AcpEntryKind kind)
{
  std::string all;
  for (const AcpEntry &entry : view.client->entries) {
    if (entry.kind == kind) all += entry.text + "\n";
  }
  return all;
}

} // namespace

void test_app_agent_prompt_and_reply()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "hello there");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::USER).find("hello there") != std::string::npos);
  assert(_Said(view, AcpEntryKind::AGENT).find("Echo: hello there") != std::string::npos);
  assert(view.prompt_input.buf.empty());
}
REGISTER_TEST(test_app_agent_prompt_and_reply);

// A reply in markdown is drawn as such (headings, lists, code, a table).
void test_app_agent_markdown_reply_draws()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "markdown please");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("| alpha | 1 |") != std::string::npos);
  t.Frames(3);
  assert(!view.markdown.cache.empty());
}
REGISTER_TEST(test_app_agent_markdown_reply_draws);

// The agent changes a file the editor has open: the tab shows its change.
void test_app_agent_edit_reaches_open_tab()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *editor = t.ActiveEditor();
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "edit the notes");
  assert(_TurnEnds(t, view));
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "alpha\nbeta, edited\n");
  assert(t.FramesUntil([&] { return TestApp::Text(*editor) == "alpha\nbeta, edited\n"; }));
}
REGISTER_TEST(test_app_agent_edit_reaches_open_tab);

// A file in the turn's changed-files list opens at the topmost line the turn
// changed: "delta" (line 4) was edited first, then "beta" (line 2), which
// pushed the first edit down. Line 2 is where the file now first differs.
void test_app_agent_turn_changes_open_at_changed_line()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\ngamma\ndelta\n"}, {"other.txt", "x\n"}}, "other.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "two edits please");
  assert(_TurnEnds(t, view));
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "alpha\nbeta, edited\nbeta again\ngamma\ndelta, edited\n");
  t.Frames(3);
  // The list's only row ("notes.txt  +3 -2"); no ID scope in the panel.
  U64 hash = Fnv64::HashStr(Fnv64::HashInit(), "agent_turn_file_0");
  auto &elements = t.Window().focus.elements;
  assert(elements.count(hash));
  Rect r = elements[hash].rect;
  assert(r.w > 0 && r.h > 0);
  t.Click(r.x + 10, r.y + r.h / 2);
  assert(t.FramesUntil([&] {
    Editor *editor = t.ActiveEditor();
    return editor && editor->IsFile((t.workspace / "notes.txt").string());
  }));
  Editor *editor = t.ActiveEditor();
  assert(editor->cursor_a.line == 1);
  assert(editor->cursor_b.line == 1);
}
REGISTER_TEST(test_app_agent_turn_changes_open_at_changed_line);

// The agent asks before running a command; the answer gets back to it.
void test_app_agent_permission_answered()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "perm please");
  assert(t.FramesUntil([&] { return !view.client->permissions.empty(); }, 3000));
  t.Frames(3);  // the question is drawn
  view.client->AnswerPermission(0, "allow");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Permission: allow") != std::string::npos);
}
REGISTER_TEST(test_app_agent_permission_answered);

// A turn left running (a command, a subagent, a plan) draws, and can be stopped.
void test_app_agent_running_turn_and_cancel()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "run the tests");
  assert(t.FramesUntil([&] { return !view.client->plan.empty(); }, 3000));
  t.Frames(5);
  assert(view.client->IsBusy());
  view.client->Cancel();
  t.Frames(5);
}
REGISTER_TEST(test_app_agent_running_turn_and_cancel);

// Every picker of the panel opens on a session with some history, draws, and
// closes on Escape; and a second tab runs its own session.
void test_app_agent_pickers_and_tabs()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "markdown please");
  assert(_TurnEnds(t, view));
  _Prompt(t, view, "fail now");
  assert(_TurnEnds(t, view));

  for (int picker : {AgentView::PICKER_AGENT, AgentView::PICKER_SESSIONS, AgentView::PICKER_USAGE,
                     AgentView::PICKER_RULES, AgentView::PICKER_CONFIG, AgentView::PICKER_TEMPLATES,
                     AgentView::PICKER_ERRORS, AgentView::PICKER_CONTEXT, AgentView::PICKER_MORE,
                     AgentView::PICKER_ATTACH}) {
    printf("picker %d\n", picker);
    view.open_picker = picker;
    assert(t.Frames(3) == SDL_APP_CONTINUE);
    // Escape goes back a level: to "More" first for the pickers opened from it.
    for (int presses = 0; presses < 2 && view.open_picker != AgentView::PICKER_NONE; presses++) {
      t.Key(SDLK_ESCAPE);
    }
    assert(view.open_picker == AgentView::PICKER_NONE);
  }

  assert(t.Command("agent.addFile"));
  Editor *editor = t.ActiveEditor();
  assert(editor);
  editor->cursor_b = {1, 0};  // "beta" selected
  editor->cursor_a = {1, 4};
  assert(t.Command("agent.addSelection"));
  t.Frames(2);
  assert(t.Command("agent.newSession"));
  RedactorWindow &w = t.Window();
  assert(w.agent_views.size() == 2);
  AgentView &second = w.ActiveAgentView();
  assert(&second != &view);
  assert(t.FramesUntil([&] { return second.client && second.client->state == AcpState::READY; }, 3000));
  _Prompt(t, second, "second tab");
  assert(_TurnEnds(t, second));
  assert(_Said(second, AcpEntryKind::AGENT).find("Echo: second tab") != std::string::npos);
  assert(_Said(view, AcpEntryKind::AGENT).find("second tab") == std::string::npos);
}
REGISTER_TEST(test_app_agent_pickers_and_tabs);

// A long command is cut to its first lines in its card until unfolded.
void test_app_agent_long_command_folds()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "long command");
  assert(_TurnEnds(t, view));
  t.Frames(3);
  size_t index = 0;
  while (index < view.client->entries.size() && view.client->entries[index].kind != AcpEntryKind::TOOL_CALL) index++;
  assert(index < view.client->entries.size());
  // The card's title: all six lines wrapped, fewer drawn.
  U64 key = index * 8 + 0;
  assert(view.wrap_cache.count(key) && view.wrap_cache[key].lines.size() >= 6);
  assert(!view.unfolded.count(key));
  view.unfolded.insert(key); // "Show all 6 lines"
  assert(t.Frames(3) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_app_agent_long_command_folds);

// The agent's options sit under the prompt as chips; those that don't fit a
// narrow panel are rows of "More" instead, and come back when it's wider.
void test_app_agent_option_chips_overflow_to_more()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  RedactorWindow &w = t.Window();
  assert(view.client->config_options.size() == 3);
  auto in_more = [&](const char *label) {
    for (const AgentView::MoreEntry &entry : view.MoreEntries(*view.client)) {
      if (entry.label.starts_with(label)) return true;
    }
    return false;
  };
  w.layout.sidebar_width = 900;
  t.Frames(3);
  assert(view.chips_shown == 3);
  assert(!in_more("Effort: "));
  // Cut to fit before any moves.
  w.layout.sidebar_width = 340;
  t.Frames(3);
  assert(view.chips_shown == 3);
  w.layout.sidebar_width = 220;
  t.Frames(3);
  assert(view.chips_shown < 3);
  assert(in_more("Effort: High"));
  // Picked from "More", an option opens its picker under the header.
  view.open_picker = AgentView::PICKER_MORE;
  t.Frames(2);
  assert(!view.picker_below);
}
REGISTER_TEST(test_app_agent_option_chips_overflow_to_more);

// The agent refusing a prompt is reported, and the panel goes on.
void test_app_agent_prompt_refused()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "fail now");
  assert(_TurnEnds(t, view));
  t.Frames(3);
  assert(_Said(view, AcpEntryKind::NOTICE).find("Overloaded") != std::string::npos);
  _Prompt(t, view, "and again");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Echo: and again") != std::string::npos);
}
REGISTER_TEST(test_app_agent_prompt_refused);

// An agent that crashes mid-turn is restarted, with its session reopened.
void test_app_agent_crash_restarts_and_resumes()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "crash now");
  assert(t.FramesUntil([&] { return !view.recovery_note.empty(); }, 3000));
  assert(view.recovery_note.find("Reopened the earlier session") != std::string::npos);
  assert(t.FramesUntil([&] { return _Said(view, AcpEntryKind::AGENT).find("earlier answer") != std::string::npos; }, 3000));
  assert(t.Frames(3) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_app_agent_crash_restarts_and_resumes);

namespace {

// Clicks the panel element with ID `id` (the panel has no ID scope).
void _ClickElement(TestApp &t, const char *id)
{
  U64 hash = Fnv64::HashStr(Fnv64::HashInit(), id);
  auto &elements = t.Window().focus.elements;
  assert(elements.count(hash));
  Rect r = elements[hash].rect;
  assert(r.w > 0 && r.h > 0);
  t.Click(r.x + r.w / 2, r.y + r.h / 2);
}

} // namespace

// Up and Down in the prompt step through what was sent, and Down past the
// newest brings back what was being typed.
void test_app_agent_prompt_history()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "first one");
  assert(_TurnEnds(t, view));
  _Prompt(t, view, "second one");
  assert(_TurnEnds(t, view));
  _Prompt(t, view, "second one"); // sent again: not a new step
  assert(_TurnEnds(t, view));

  t.Type("half typed");
  t.Key(SDLK_UP);
  assert(view.prompt_input.buf == "second one");
  t.Key(SDLK_UP);
  assert(view.prompt_input.buf == "first one");
  t.Key(SDLK_UP); // the oldest stays
  assert(view.prompt_input.buf == "first one");
  t.Key(SDLK_DOWN);
  assert(view.prompt_input.buf == "second one");
  t.Key(SDLK_DOWN);
  assert(view.prompt_input.buf == "half typed");
  assert(view.history_pos == -1);
}
REGISTER_TEST(test_app_agent_prompt_history);

// Prompts sent while a turn runs wait as one queued prompt, and go when the
// turn ends; a command isn't added to them and stays in the box.
void test_app_agent_prompt_queued_while_busy()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "perm please");
  assert(t.FramesUntil([&] { return !view.client->permissions.empty(); }, 3000));
  _Prompt(t, view, "after this");
  assert(view.client->queued_prompt == "after this");
  assert(view.prompt_input.buf.empty());
  _Prompt(t, view, "and this");
  assert(view.client->queued_prompt == "after this\n\nand this");
  _Prompt(t, view, "/compact");
  assert(view.prompt_input.buf == "/compact");
  assert(!view.queue_note.empty());
  t.Frames(3); // the queued prompt and the note are drawn
  view.prompt_input.SetText("");

  view.client->AnswerPermission(0, "allow");
  assert(t.FramesUntil([&] { return _Said(view, AcpEntryKind::AGENT).find("Echo: after this\n\nand this") != std::string::npos; }, 3000));
  assert(_Said(view, AcpEntryKind::AGENT).find("Permission: allow") != std::string::npos);
  assert(view.client->queued_prompt.empty());
}
REGISTER_TEST(test_app_agent_prompt_queued_while_busy);

// Stop ends the turn and puts the queued prompt back in the box, unsent.
void test_app_agent_stop_returns_queued_prompt()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "perm please");
  assert(t.FramesUntil([&] { return !view.client->permissions.empty(); }, 3000));
  _Prompt(t, view, "later");
  t.Frames(2);
  _ClickElement(t, "agent_stop");
  assert(view.client->queued_prompt.empty());
  assert(view.prompt_input.buf == "later");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Permission: cancelled") != std::string::npos);
  t.Frames(5);
  assert(_Said(view, AcpEntryKind::USER).find("later") == std::string::npos);
}
REGISTER_TEST(test_app_agent_stop_returns_queued_prompt);

// The Stop command and Escape in the prompt both end a running turn; Stop is
// off while nothing runs.
void test_app_agent_stop_command_and_escape()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  assert(!t.Command("agent.stop"));
  _Prompt(t, view, "perm please");
  assert(t.FramesUntil([&] { return !view.client->permissions.empty(); }, 3000));
  assert(t.Command("agent.stop"));
  assert(_TurnEnds(t, view));
  assert(view.client->permissions.empty());

  _Prompt(t, view, "perm again");
  assert(t.FramesUntil([&] { return !view.client->permissions.empty(); }, 3000));
  t.Key(SDLK_ESCAPE);
  assert(_TurnEnds(t, view));
  assert(view.prompt_input.focused); // Escape stopped the turn, not the typing
  _Prompt(t, view, "still here");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Echo: still here") != std::string::npos);
}
REGISTER_TEST(test_app_agent_stop_command_and_escape);

// "/" opens the agent's commands: Down and Tab pick one to type its input
// after, Enter sends one that takes none, Escape closes the list.
void test_app_agent_slash_command_popup()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  assert(t.FramesUntil([&] { return view.client->commands.size() == 2; }));
  view.prompt_input.focused = true;
  t.Type("/");
  assert(view.CommandMatches(*view.client).size() == 2);
  t.Frames(2); // the list is drawn
  t.Key(SDLK_DOWN);
  t.Key(SDLK_TAB);
  assert(view.prompt_input.buf == "/clear ");
  assert(view.CommandMatches(*view.client).empty()); // typing its input now

  view.prompt_input.SetText("");
  t.Type("/co");
  assert(view.CommandMatches(*view.client).size() == 1);
  t.Key(SDLK_ESCAPE);
  assert(view.CommandMatches(*view.client).empty());
  assert(view.prompt_input.buf == "/co");
  assert(view.prompt_input.focused);

  view.prompt_input.SetText("");
  t.Type("/comp");
  t.Key(SDLK_RETURN);
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Echo: /compact") != std::string::npos);
  assert(view.prompt_input.buf.empty());
}
REGISTER_TEST(test_app_agent_slash_command_popup);

// "@" lists the project's files; picking one writes its path and links the
// file to the prompt. The app's own files aren't listed.
void test_app_agent_mention_links_file()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}, {"src/main.cpp", "int main() {}\n"}, {".hidden/secret.txt", "x\n"}},
            "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  view.prompt_input.focused = true;
  t.Type("look at @");
  assert(!view.MentionMatches(*view.client).empty());
  for (const std::string &file : view.mention_files) {
    assert(file.find(".hidden") == std::string::npos);
    assert(file.find(".redactor") == std::string::npos);
  }
  t.Type("mai");
  std::vector<size_t> matches = view.MentionMatches(*view.client);
  assert(!matches.empty() && view.mention_files[matches[0]] == "src/main.cpp");
  t.Frames(2); // the list is drawn
  t.Key(SDLK_TAB);
  assert(view.prompt_input.buf == "look at @src/main.cpp ");
  assert(view.attachments.size() == 1);
  t.Type("please");
  t.Key(SDLK_RETURN);
  assert(_TurnEnds(t, view));
  std::string linked = "Linked: file://" + (t.workspace / "src/main.cpp").string();
  assert(_Said(view, AcpEntryKind::AGENT).find(linked) != std::string::npos);
  assert(_Said(view, AcpEntryKind::USER).find("Attached: src/main.cpp") != std::string::npos);
  assert(view.attachments.empty());
}
REGISTER_TEST(test_app_agent_mention_links_file);

// The open file and a selection in it, added from the editor, go with the
// next prompt; one taken off with its x doesn't.
void test_app_agent_added_file_and_selection_sent()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\ngamma\n"}, {"other.txt", "x\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  Editor *editor = t.ActiveEditor();
  assert(editor);
  assert(t.Command("agent.addFile"));
  editor->cursor_b = {1, 0}; // "beta" to "gamma" selected
  editor->cursor_a = {2, 5};
  assert(t.Command("agent.addSelection"));
  OpenFile(t.Window(), (t.workspace / "other.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->IsFile((t.workspace / "other.txt").string()); }));
  assert(t.Command("agent.addFile"));
  assert(view.attachments.size() == 3);
  t.Frames(2);
  _ClickElement(t, "agent_detach_2");
  assert(view.attachments.size() == 2);

  _Prompt(t, view, "with these");
  assert(_TurnEnds(t, view));
  std::string said = _Said(view, AcpEntryKind::AGENT);
  std::string notes = "file://" + (t.workspace / "notes.txt").string();
  assert(said.find("Linked: " + notes + "\n") != std::string::npos);
  assert(said.find("Linked: " + notes + "#L2-L3") != std::string::npos);
  assert(said.find("other.txt") == std::string::npos);
}
REGISTER_TEST(test_app_agent_added_file_and_selection_sent);
