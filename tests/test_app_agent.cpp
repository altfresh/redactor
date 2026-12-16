// The Agent panel on a real window (test_app.hpp), talking to the offline
// fake agent in fake_acp_agent.py.
#include "test_app.hpp"
#include "test_git_repo.hpp"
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

namespace {

const char *REVIEW_ORIGINAL = "alpha\nbeta\ngamma\ndelta\n";
const char *REVIEW_PROPOSED = "alpha\nbeta, edited\ngamma\ndelta, edited\n";

// Starts the fake agent, sends "ask to edit" and waits for the review tab of
// its edit to be the active one; that tab.
Editor *_AskToEdit(TestApp &t, AgentView &view)
{
  _Prompt(t, view, "ask to edit");
  assert(t.FramesUntil([&] { return !view.client->permissions.empty(); }, 3000));
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->review; }));
  Editor *review = t.ActiveEditor();
  assert(review->review->tab_name.starts_with("agent:"));
  assert(review->Hunks().size() == 2);
  t.Frames(2); // drawn
  return review;
}

// Whether a review tab of the agent's is still open.
bool _ReviewOpen(TestApp &t)
{
  for (const auto &view : t.Window().agent_views) {
    if (view->client && view->host.hasOpenReview("agent:" + std::to_string(view->id) + ":r1")) return true;
  }
  return false;
}

} // namespace

// Saving the review with every hunk kept allows the edit as the agent made it,
// and the file's tab shows it.
void test_app_agent_edit_review_saved_allows()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", REVIEW_ORIGINAL}}, "notes.txt");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *notes = t.ActiveEditor();
  AgentView &view = _StartFakeAgent(t);
  _AskToEdit(t, view);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == REVIEW_ORIGINAL); // nothing written while asking
  assert(t.Command("review.save"));
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Permission: allow") != std::string::npos);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == REVIEW_PROPOSED);
  assert(_Said(view, AcpEntryKind::NOTICE).find("reviewed version") == std::string::npos);
  assert(t.FramesUntil([&] { return !_ReviewOpen(t); }));
  assert(t.FramesUntil([&] { return TestApp::Text(*notes) == REVIEW_PROPOSED; }));
}
REGISTER_TEST(test_app_agent_edit_review_saved_allows);

// Discarding the review rejects the edit: the file stays as it was.
void test_app_agent_edit_review_discarded_rejects()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", REVIEW_ORIGINAL}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _AskToEdit(t, view);
  assert(t.Command("review.discard"));
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Permission: reject") != std::string::npos);
  assert(view.client->FindToolCall("r1")->status == "failed");
  assert(t.FramesUntil([&] { return !_ReviewOpen(t); }));
  t.Frames(5);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == REVIEW_ORIGINAL);
}
REGISTER_TEST(test_app_agent_edit_review_discarded_rejects);

// One hunk undone and the rest saved: the edit is allowed, then the file is
// put back to what the review kept, the file's tab shows that, and the
// agent's next prompt says the file isn't what it wrote.
void test_app_agent_edit_review_partly_kept()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", REVIEW_ORIGINAL}}, "notes.txt");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *notes = t.ActiveEditor();
  AgentView &view = _StartFakeAgent(t);
  Editor *review = _AskToEdit(t, view);
  assert(review->cursor_a.line == review->Hunks().front().Start()); // at "beta"
  assert(t.Command("merge.acceptCurrent")); // keep "beta" as it was
  assert(review->Hunks().size() == 1);
  assert(t.Command("review.save"));
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Permission: allow") != std::string::npos);
  const char *kept = "alpha\nbeta\ngamma\ndelta, edited\n";
  assert(t.FramesUntil([&] { return TestApp::ReadFile(t.workspace / "notes.txt") == kept; }));
  assert(_Said(view, AcpEntryKind::NOTICE).find("Saved your reviewed version of notes.txt") != std::string::npos);
  assert(t.FramesUntil([&] { return TestApp::Text(*notes) == kept; }));
  assert(!notes->is_dirty);

  view.prompt_input.focused = true;
  _Prompt(t, view, "go on");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Echo: go on\nNoted: The user changed your edit") != std::string::npos);
  t.Frames(5);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == kept);
}
REGISTER_TEST(test_app_agent_edit_review_partly_kept);

// Saved with every hunk undone, nothing of the edit is wanted: it's rejected,
// not allowed and written back over.
void test_app_agent_edit_review_all_undone_rejects()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", REVIEW_ORIGINAL}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  Editor *review = _AskToEdit(t, view);
  assert(t.Command("merge.acceptAllCurrent"));
  assert(review->Hunks().empty());
  assert(t.Command("review.save"));
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Permission: reject") != std::string::npos);
  t.Frames(5);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == REVIEW_ORIGINAL);
}
REGISTER_TEST(test_app_agent_edit_review_all_undone_rejects);

// Closing the review tab undecided leaves the question to the panel, which
// can still allow the edit.
void test_app_agent_edit_review_closed_panel_still_asks()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", REVIEW_ORIGINAL}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _AskToEdit(t, view);
  assert(t.Command("workbench.action.closeTab"));
  assert(t.FramesUntil([&] { return !_ReviewOpen(t); }));
  t.Frames(5);
  assert(view.client->permissions.size() == 1);
  assert(view.client->IsBusy());
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == REVIEW_ORIGINAL);
  assert(view.client->AnswerPermissionFor("r1", true));
  assert(_TurnEnds(t, view));
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == REVIEW_PROPOSED);
}
REGISTER_TEST(test_app_agent_edit_review_closed_panel_still_asks);

// Answered from the panel, the review tab has nothing left to decide and
// closes; Stop closes it too, and the file stays as it was.
void test_app_agent_edit_review_closes_when_answered_or_stopped()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", REVIEW_ORIGINAL}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _AskToEdit(t, view);
  assert(view.client->AnswerPermissionFor("r1", true));
  assert(t.FramesUntil([&] { return !_ReviewOpen(t); }));
  assert(_TurnEnds(t, view));
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == REVIEW_PROPOSED);

  // Back to the start for the second question.
  std::ofstream(t.workspace / "notes.txt", std::ios::binary) << REVIEW_ORIGINAL;
  _AskToEdit(t, view);
  assert(t.Command("agent.stop"));
  assert(t.FramesUntil([&] { return !_ReviewOpen(t); }));
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Permission: cancelled") != std::string::npos);
  t.Frames(5);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == REVIEW_ORIGINAL);
}
REGISTER_TEST(test_app_agent_edit_review_closes_when_answered_or_stopped);

// Find in transcript: typing goes to the find bar, only the entries holding
// the text (any case) are drawn, and Escape shows them all again.
void test_app_agent_find_in_transcript()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "apple pie");
  assert(_TurnEnds(t, view));
  _Prompt(t, view, "banana split");
  assert(_TurnEnds(t, view));
  size_t apple = 0, banana = 0;
  for (size_t i = 0; i < view.client->entries.size(); i++) {
    const AcpEntry &entry = view.client->entries[i];
    if (entry.kind != AcpEntryKind::USER) continue;
    if (entry.text == "apple pie") apple = i;
    if (entry.text == "banana split") banana = i;
  }
  assert(banana > apple);
  // A user entry's lines are wrapped under key index * 8 when it's drawn.
  auto drawn = [&](size_t index) {
    view.wrap_cache.clear();
    t.Frames(2);
    return view.wrap_cache.count(index * 8) > 0;
  };
  assert(drawn(apple) && drawn(banana));

  assert(t.Command("agent.find"));
  assert(view.find_open && view.find_input.focused && !view.prompt_input.focused);
  t.Type("BANANA");
  assert(view.find_input.buf == "BANANA");
  assert(view.prompt_input.buf.empty());
  assert(!drawn(apple) && drawn(banana));

  t.Key(SDLK_ESCAPE);
  assert(!view.find_open);
  assert(view.prompt_input.focused);
  assert(drawn(apple) && drawn(banana));
}
REGISTER_TEST(test_app_agent_find_in_transcript);

// An agent that has exited past its automatic restarts waits for Restart,
// which starts it again on the same session.
void test_app_agent_restart_button_after_exit()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  std::string session = view.client->session_id;
  AcpClient *exited = view.client.get();
  _Prompt(t, view, "crash soon");
  assert(view.client->state == AcpState::PROMPTING);
  view.auto_restarts = AgentView::MAX_AUTO_RESTARTS; // used up (READY sets it back to 0)
  assert(t.FramesUntil([&] { return view.client->state == AcpState::EXITED; }, 3000));
  t.Frames(5);
  assert(view.client.get() == exited); // not restarted on its own
  _ClickElement(t, "agent_restart");
  assert(t.FramesUntil([&] { return view.client.get() != exited && view.client->state == AcpState::READY; }, 3000));
  assert(t.FramesUntil([&] { return _Said(view, AcpEntryKind::AGENT).find("earlier answer") != std::string::npos; }, 3000));
  assert(view.client->session_id == session);
  assert(view.recovery_note.find("Reopened the earlier session") != std::string::npos);
  _Prompt(t, view, "back again");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Echo: back again") != std::string::npos);
}
REGISTER_TEST(test_app_agent_restart_button_after_exit);

// History lists the agent's sessions, its own marked; picking another one
// replaces the transcript with that session's.
void test_app_agent_history_reopens_session()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "hello there");
  assert(_TurnEnds(t, view));
  t.Frames(2);
  _ClickElement(t, "agent_history");
  assert(view.open_picker == AgentView::PICKER_SESSIONS);
  assert(t.FramesUntil([&] { return view.client->sessions.size() == 2; }, 3000));
  t.Frames(2);
  assert(view.picker_highlight == 1); // its own session
  t.Key(SDLK_UP);
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return _Said(view, AcpEntryKind::AGENT).find("earlier answer") != std::string::npos; }, 3000));
  assert(view.client->session_id == "older1");
  assert(view.open_picker == AgentView::PICKER_NONE);
  assert(_Said(view, AcpEntryKind::USER).find("hello there") == std::string::npos);
  assert(_TurnEnds(t, view));
  _Prompt(t, view, "continue");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Echo: continue") != std::string::npos);
}
REGISTER_TEST(test_app_agent_history_reopens_session);

// The app quits and starts again on the same project: its new agent process
// has an empty panel, History still lists the sessions, and reopening one
// brings its transcript back and carries on. (The app keeps no sessions of
// its own: they live with the agent.)
void test_app_agent_session_survives_app_restart()
{
  TestApp::UserConfig("agent_enabled = true");
  std::filesystem::path workspace;
  {
    TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
    workspace = t.workspace;
    AgentView &view = _StartFakeAgent(t);
    _Prompt(t, view, "hello there");
    assert(_TurnEnds(t, view));
    SDL_Event close{};
    close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    close.window.windowID = t.WindowID();
    t.Send(close);
    assert(t.Frames(1) == SDL_APP_SUCCESS);
  } // the app, and with it the agent process, is gone

  TestApp t({}, "", {}, workspace);
  assert(TestApp::ReadFile(workspace / "notes.txt") == "alpha\nbeta\n");
  AgentView &view = _StartFakeAgent(t);
  assert(_Said(view, AcpEntryKind::USER).find("hello there") == std::string::npos);

  _ClickElement(t, "agent_history");
  assert(view.open_picker == AgentView::PICKER_SESSIONS);
  assert(t.FramesUntil([&] { return view.client->sessions.size() == 2; }, 3000));
  t.Frames(2);
  t.Key(SDLK_UP);
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return _Said(view, AcpEntryKind::AGENT).find("earlier answer") != std::string::npos; }, 3000));
  assert(view.client->session_id == "older1");
  assert(_Said(view, AcpEntryKind::USER).find("earlier question") != std::string::npos);
  assert(_TurnEnds(t, view));
  _Prompt(t, view, "after restart");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Echo: after restart") != std::string::npos);
}
REGISTER_TEST(test_app_agent_session_survives_app_restart);

// An option picked from its chip is changed and remembered for the next
// session; one the agent refuses goes back, with the reason.
void test_app_agent_option_chip_changes_setting()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  t.Window().layout.sidebar_width = 900;
  t.Frames(3);
  assert(view.chips_shown == 3);
  assert(view.client->config_options[0].value == "default");

  _ClickElement(t, "agent_option_0"); // Mode
  assert(view.open_picker == 0);
  t.Frames(2);
  t.Key(SDLK_DOWN);
  t.Key(SDLK_RETURN);
  assert(view.open_picker == AgentView::PICKER_NONE);
  assert(view.client->config_options[0].value == "acceptEdits");
  assert(t.FramesUntil([&] { return view.client->pending_changes.empty(); }, 3000));
  assert(view.client->config_options[0].value == "acceptEdits");
  assert(t.app->agent_option_prefs["Custom/mode"] == "acceptEdits");

  _ClickElement(t, "agent_option_2"); // Effort, refused
  t.Frames(2);
  t.Key(SDLK_DOWN);
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return view.client->pending_changes.empty(); }, 3000));
  assert(view.client->config_options[2].value == "high");
  assert(_Said(view, AcpEntryKind::NOTICE).find("Couldn't change the setting: Effort is fixed") != std::string::npos);

  assert(t.Command("agent.newSession"));
  AgentView &second = t.Window().ActiveAgentView();
  assert(&second != &view);
  assert(t.FramesUntil([&] {
    return second.client && second.client->state == AcpState::READY && second.client->pending_changes.empty() &&
           !second.client->config_options.empty() && second.client->config_options[0].value == "acceptEdits";
  }, 3000));
}
REGISTER_TEST(test_app_agent_option_chip_changes_setting);

namespace {

const char *TURN_BEFORE = "alpha\nbeta\ngamma\ndelta\n";
const char *TURN_AFTER = "alpha\nbeta, edited\ngamma\ndelta, edited\n";

// Sends `prompt` (an edit the client snapshots first), waits for the turn,
// then clicks Review on the changed-files card's first file; the review tab.
Editor *_ReviewTurnFile(TestApp &t, AgentView &view, const std::string &prompt, size_t hunks)
{
  _Prompt(t, view, prompt);
  assert(_TurnEnds(t, view));
  t.Frames(3);
  _ClickElement(t, "agent_turn_review_0");
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->review; }));
  Editor *review = t.ActiveEditor();
  assert(review->review->tab_name.find(":turn:") != std::string::npos);
  assert(review->Hunks().size() == hunks);
  t.Frames(2);
  return review;
}

} // namespace

// Saving the review of a turn's changes with every hunk kept changes nothing.
void test_app_agent_turn_review_keeps_all()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", TURN_BEFORE}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _ReviewTurnFile(t, view, "change two lines", 2);
  assert(t.Command("review.save"));
  t.Frames(5);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == TURN_AFTER);
  assert(_Said(view, AcpEntryKind::NOTICE).find("what you kept") == std::string::npos);
  assert(view.client->CanRevertFile((t.workspace / "notes.txt").string())); // still there to undo
  assert(view.client->context_notes.empty());
}
REGISTER_TEST(test_app_agent_turn_review_keeps_all);

// One hunk undone: what was kept is saved, the file's tab shows it, and the
// agent hears of it with the next prompt. Revert still goes back to before.
void test_app_agent_turn_review_partly_kept()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", TURN_BEFORE}}, "notes.txt");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *notes = t.ActiveEditor();
  AgentView &view = _StartFakeAgent(t);
  Editor *review = _ReviewTurnFile(t, view, "change two lines", 2);
  assert(review->cursor_a.line == review->Hunks().front().Start()); // at "beta"
  assert(t.Command("merge.acceptCurrent")); // "beta" as before the turn
  assert(t.Command("review.save"));
  const char *kept = "alpha\nbeta\ngamma\ndelta, edited\n";
  assert(t.FramesUntil([&] { return TestApp::ReadFile(t.workspace / "notes.txt") == kept; }));
  assert(_Said(view, AcpEntryKind::NOTICE).find("Saved what you kept of the agent's edits to notes.txt") != std::string::npos);
  assert(t.FramesUntil([&] { return TestApp::Text(*notes) == kept; }));
  assert(!notes->is_dirty);

  view.prompt_input.focused = true;
  _Prompt(t, view, "go on");
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Echo: go on\nNoted: The user reviewed your edits") != std::string::npos);
}
REGISTER_TEST(test_app_agent_turn_review_partly_kept);

// Every hunk undone (or the review discarded) is a Revert: the file is as it
// was before the turn, and there's nothing left to review or revert.
void test_app_agent_turn_review_nothing_kept_reverts()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", TURN_BEFORE}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _ReviewTurnFile(t, view, "change two lines", 2);
  assert(t.Command("merge.acceptAllCurrent"));
  assert(t.Command("review.save"));
  assert(t.FramesUntil([&] { return TestApp::ReadFile(t.workspace / "notes.txt") == TURN_BEFORE; }));
  assert(_Said(view, AcpEntryKind::NOTICE).find("Reverted ") != std::string::npos);
  std::string path = (t.workspace / "notes.txt").string();
  assert(!view.client->CanRevertFile(path));
  t.Frames(3);
  U64 review_button = Fnv64::HashStr(Fnv64::HashInit(), "agent_turn_review_0");
  assert(!t.Window().focus.elements.count(review_button) || t.Window().focus.elements[review_button].rect.w == 0);

  // The same through Discard, on a fresh turn.
  _ReviewTurnFile(t, view, "change two lines", 2);
  assert(t.Command("review.discard"));
  assert(t.FramesUntil([&] { return TestApp::ReadFile(t.workspace / "notes.txt") == TURN_BEFORE; }));
  assert(!view.client->CanRevertFile(path));
}
REGISTER_TEST(test_app_agent_turn_review_nothing_kept_reverts);

// A file the turn created: reviewing it shows all of it as new, and
// discarding the review deletes it, as Revert would.
void test_app_agent_turn_review_new_file()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", TURN_BEFORE}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _ReviewTurnFile(t, view, "make a new file", 1);
  assert(t.Command("review.discard"));
  assert(t.FramesUntil([&] { return !std::filesystem::exists(t.workspace / "new.txt"); }));
}
REGISTER_TEST(test_app_agent_turn_review_new_file);

// A review saved after the file changed on disk writes nothing and says why;
// another prompt closes the review; closing the tab changes nothing either.
void test_app_agent_turn_review_out_of_date_or_closed()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", TURN_BEFORE}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  std::filesystem::path notes = t.workspace / "notes.txt";

  _ReviewTurnFile(t, view, "change two lines", 2);
  assert(t.Command("merge.acceptAllCurrent"));
  std::ofstream(notes, std::ios::binary) << "changed meanwhile\n";
  assert(t.Command("review.save"));
  t.Frames(3);
  assert(TestApp::ReadFile(notes) == "changed meanwhile\n");
  assert(_Said(view, AcpEntryKind::NOTICE).find("changed on disk while you reviewed it") != std::string::npos);

  std::ofstream(notes, std::ios::binary) << TURN_BEFORE;
  _ReviewTurnFile(t, view, "change two lines", 2);
  assert(t.Command("merge.acceptAllCurrent"));
  _Prompt(t, view, "hello again"); // the review can't be saved any more: it closes
  assert(_TurnEnds(t, view));
  assert(t.FramesUntil([&] { return !t.ActiveEditor() || !t.ActiveEditor()->review; }));
  assert(TestApp::ReadFile(notes) == TURN_AFTER);

  std::ofstream(notes, std::ios::binary) << TURN_BEFORE;
  _ReviewTurnFile(t, view, "change two lines", 2);
  assert(t.Command("merge.acceptAllCurrent"));
  assert(t.Command("workbench.action.closeTab"));
  t.Frames(5);
  assert(TestApp::ReadFile(notes) == TURN_AFTER);
  assert(view.client->CanRevertFile(notes.string()));
}
REGISTER_TEST(test_app_agent_turn_review_out_of_date_or_closed);
// An agent that writes a file before saying the edit is under way: the
// client's snapshot of it is put right from the edit's diffs, so Revert takes
// the edit back rather than doing nothing.
void test_app_agent_snapshot_after_write_put_right()
{
  TestApp::UserConfig("agent_enabled = true");
  const char *before = "alpha\nbeta\ngamma\ndelta\n";
  TestApp t({{"notes.txt", before}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  std::filesystem::path notes = t.workspace / "notes.txt";
  _Prompt(t, view, "write first");
  assert(_TurnEnds(t, view));
  assert(TestApp::ReadFile(notes) == "alpha\nbeta, edited\ngamma\ndelta, edited\n");
  assert(view.client->CanRevertFile(notes.string()));
  assert(view.client->RevertFile(notes.string()));
  assert(TestApp::ReadFile(notes) == before);
}
REGISTER_TEST(test_app_agent_snapshot_after_write_put_right);

// The same for a file the edit created: rewinding the prompt deletes it.
void test_app_agent_snapshot_after_create_put_right()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "create first");
  assert(_TurnEnds(t, view));
  assert(std::filesystem::exists(t.workspace / "new.txt"));
  assert(view.client->checkpoints.size() == 1);
  assert(view.client->Rewind(0) == 1);
  assert(!std::filesystem::exists(t.workspace / "new.txt"));
}
REGISTER_TEST(test_app_agent_snapshot_after_create_put_right);

// When the diffs don't say what the file was, its late snapshot is dropped:
// no Revert is offered, rather than one that does nothing.
void test_app_agent_snapshot_after_write_unknown_dropped()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\ngamma\ndelta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  std::filesystem::path notes = t.workspace / "notes.txt";
  _Prompt(t, view, "write first oddly");
  assert(_TurnEnds(t, view));
  assert(!view.client->CanRevertFile(notes.string()));
  assert(TestApp::ReadFile(notes) == "alpha\nbeta, edited\ngamma\ndelta, edited\n");
}
REGISTER_TEST(test_app_agent_snapshot_after_write_unknown_dropped);

// An edit said to be done before it's written: the snapshot, taken in time,
// is kept as it is.
void test_app_agent_snapshot_kept_when_reported_before_write()
{
  TestApp::UserConfig("agent_enabled = true");
  const char *before = "alpha\nbeta\ngamma\n";
  TestApp t({{"notes.txt", before}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  std::filesystem::path notes = t.workspace / "notes.txt";
  _Prompt(t, view, "report first");
  assert(_TurnEnds(t, view));
  assert(TestApp::ReadFile(notes) == "alpha\nbeta, edited\ngamma\n");
  assert(view.client->RevertFile(notes.string()));
  assert(TestApp::ReadFile(notes) == before);
}
REGISTER_TEST(test_app_agent_snapshot_kept_when_reported_before_write);

namespace {

// The open review tab's file name, "" when the active tab isn't a review.
std::string _ReviewingFile(TestApp &t)
{
  Editor *editor = t.ActiveEditor();
  if (!editor || !editor->review || editor->review->finished) return "";
  return std::filesystem::path(editor->review->target_path).filename().string();
}

} // namespace

// A turn whose edits weren't asked about opens their review when it ends,
// one file after another, and says when all are reviewed.
void test_app_agent_turn_review_opens_at_turn_end()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\n"}, {"other.txt", "one\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "change two files");
  assert(_TurnEnds(t, view));
  assert(t.FramesUntil([&] { return _ReviewingFile(t) == "notes.txt"; }));
  assert(t.Command("review.save")); // kept
  assert(t.FramesUntil([&] { return _ReviewingFile(t) == "other.txt"; }));
  assert(t.Command("review.discard")); // taken back
  assert(t.FramesUntil([&] { return TestApp::ReadFile(t.workspace / "other.txt") == "one\n"; }));
  assert(t.FramesUntil([&] { return _Said(view, AcpEntryKind::NOTICE).find("Reviewed all 2 changed files.") != std::string::npos; }));
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "alpha\nadded\n");
  t.Frames(5);
  assert(_ReviewingFile(t).empty());
}
REGISTER_TEST(test_app_agent_turn_review_opens_at_turn_end);

// Closing a review undecided sets the rest aside; Review all starts again
// from the first file. A new prompt closes them.
void test_app_agent_turn_review_closed_then_review_all()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\n"}, {"other.txt", "one\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "change two files");
  assert(_TurnEnds(t, view));
  assert(t.FramesUntil([&] { return _ReviewingFile(t) == "notes.txt"; }));
  assert(t.Command("workbench.action.closeTab"));
  t.Frames(5);
  assert(_ReviewingFile(t).empty());
  assert(view.review_queue.empty() && view.reviews_total == 0);

  _ClickElement(t, "agent_turn_review_all");
  assert(t.FramesUntil([&] { return _ReviewingFile(t) == "notes.txt"; }));
  assert(t.Command("review.save"));
  assert(t.FramesUntil([&] { return _ReviewingFile(t) == "other.txt"; }));

  _Prompt(t, view, "hello");
  assert(_TurnEnds(t, view));
  t.Frames(3);
  assert(_ReviewingFile(t).empty());
  assert(view.reviews_total == 0);
  assert(TestApp::ReadFile(t.workspace / "other.txt") == "one\nadded\n");
}
REGISTER_TEST(test_app_agent_turn_review_closed_then_review_all);

// With agent_review_after_turn off, a turn's end opens no review; Review all
// still does.
void test_app_agent_turn_review_setting_off()
{
  TestApp::UserConfig("agent_enabled = true\nagent_review_after_turn = false");
  TestApp t({{"notes.txt", "alpha\n"}, {"other.txt", "one\n"}}, "notes.txt");
  assert(!t.app->config.agent_review_after_turn);
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "change two files");
  assert(_TurnEnds(t, view));
  t.Frames(10);
  assert(_ReviewingFile(t).empty());
  assert(view.reviews_total == 0);

  _ClickElement(t, "agent_turn_review_all");
  assert(t.FramesUntil([&] { return _ReviewingFile(t) == "notes.txt"; }));
  assert(t.Command("review.save"));
  assert(t.FramesUntil([&] { return _ReviewingFile(t) == "other.txt"; }));
}
REGISTER_TEST(test_app_agent_turn_review_setting_off);

// Edits the user was asked about, in their own review tabs, aren't shown
// again at the end of the turn.
void test_app_agent_turn_review_skips_asked_edits()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\ngamma\ndelta\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _AskToEdit(t, view);
  assert(t.Command("review.save"));
  assert(_TurnEnds(t, view));
  t.Frames(10);
  assert(_ReviewingFile(t).empty());
  assert(view.client->TurnFilesToReview(true).empty());
  assert(view.client->TurnFilesToReview(false).size() == 1); // Review all still offers it
}
REGISTER_TEST(test_app_agent_turn_review_skips_asked_edits);

// Files a turn's commands changed, in a git project: found at the turn's end
// and reviewed and reverted like edited ones. A file already changed when the
// turn started goes back to how it was then, not to its commit.
void test_app_agent_command_changes_found_with_git()
{
  if (TestRun("git --version") != 0) TestSkip("no git");
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\n"}, {"other.txt", "one\n"}, {"untouched.txt", "same\n"}}, "notes.txt");
  TestGit(t.workspace, "init -q -b main");
  TestGit(t.workspace, "config user.email test@example.com");
  TestGit(t.workspace, "config user.name Test");
  TestGit(t.workspace, "config commit.gpgsign false");
  TestGit(t.workspace, "add -A");
  TestGit(t.workspace, "commit -q -m start");
  std::ofstream(t.workspace / "other.txt", std::ios::binary) << "one\nmine\n";   // not committed
  std::ofstream(t.workspace / "untouched.txt", std::ios::binary) << "same\nmine\n"; // nor this, left alone

  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "format with a command");
  assert(_TurnEnds(t, view));
  std::string notes = (t.workspace / "notes.txt").string(), other = (t.workspace / "other.txt").string();
  std::string gen = (t.workspace / "gen.txt").string(), untouched = (t.workspace / "untouched.txt").string();
  assert(view.client->CanRevertFile(notes));
  assert(view.client->CanRevertFile(other));
  assert(view.client->CanRevertFile(gen));
  assert(!view.client->CanRevertFile(untouched));

  // Not asked about: their review opens, the first of three.
  assert(t.FramesUntil([&] { return !_ReviewingFile(t).empty(); }));
  assert(view.reviews_total == 3);
  t.Frames(3);
  U64 row = Fnv64::HashStr(Fnv64::HashInit(), "agent_turn_file_2");
  assert(t.Window().focus.elements.count(row)); // three rows on the card

  assert(view.client->RevertFile(other));
  assert(TestApp::ReadFile(other) == "one\nmine\n");
  assert(view.client->RevertFile(notes));
  assert(TestApp::ReadFile(notes) == "alpha\n");
  assert(view.client->RevertFile(gen));
  assert(!std::filesystem::exists(gen));
  assert(TestApp::ReadFile(untouched) == "same\nmine\n");
}
REGISTER_TEST(test_app_agent_command_changes_found_with_git);

// Without git, what commands change isn't known: only edits are listed.
void test_app_agent_command_changes_need_git()
{
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\n"}, {"other.txt", "one\n"}}, "notes.txt");
  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "format with a command");
  assert(_TurnEnds(t, view));
  assert(!view.client->CanRevertFile((t.workspace / "notes.txt").string()));
  assert(view.client->checkpoints.back().files.empty());
}
REGISTER_TEST(test_app_agent_command_changes_need_git);

// Saves `text` into the open tab `ed` as the user would (Ctrl+S): a user
// save, unlike ReplaceFileText, which is the agent's write.
static void _UserSaves(Editor *ed, const std::string &text)
{
  BufferCurs end = ed->buffer.GetEndCursor();
  ed->ApplyTextEdits({LspTextEdit{0, 0, end.line, end.column, text}});
  assert(ed->Save());
}

// A git repository of `t`'s workspace, its files committed.
static void _CommitWorkspace(TestApp &t)
{
  TestGit(t.workspace, "init -q -b main");
  TestGit(t.workspace, "config user.email test@example.com");
  TestGit(t.workspace, "config user.name Test");
  TestGit(t.workspace, "config commit.gpgsign false");
  TestGit(t.workspace, "add -A");
  TestGit(t.workspace, "commit -q -m start");
}

// What the user saves during a turn is theirs: a file still as they saved it
// isn't the turn's change, and one a command changed after their save is,
// from what they saved.
void test_app_agent_command_changes_leave_user_saves()
{
  if (TestRun("git --version") != 0) TestSkip("no git");
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\n"}, {"other.txt", "one\n"}}, "notes.txt");
  _CommitWorkspace(t);
  std::string notes = (t.workspace / "notes.txt").string(), other = (t.workspace / "other.txt").string();
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *notes_tab = t.ActiveEditor();

  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "format after go");
  assert(t.FramesUntil([&] { return view.client->FindToolCall("x2") != nullptr; }));
  _UserSaves(notes_tab, "alpha\nmine\n");
  OpenFile(t.Window(), other);
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->IsFile(other); }));
  _UserSaves(t.ActiveEditor(), "one\nmine\n");
  t.Frames(2); // the saves reach the agent's turn
  std::ofstream(t.workspace / ".git" / "go") << "";
  assert(_TurnEnds(t, view));

  assert(!view.client->CanRevertFile(other)); // only the user changed it
  assert(view.client->CanRevertFile(notes));
  assert(t.FramesUntil([&] { return _ReviewingFile(t) == "notes.txt"; }));
  assert(view.reviews_total == 1);
  assert(view.client->RevertFile(notes)); // back to the user's save, not the commit
  assert(TestApp::ReadFile(notes) == "alpha\nmine\n");
  assert(TestApp::ReadFile(other) == "one\nmine\n");
}
REGISTER_TEST(test_app_agent_command_changes_leave_user_saves);

// The agent edits a file twice in one turn while its tab has unsaved changes:
// the tab keeps the user's text and says the file changed on disk, the file
// holds the agent's edits, and the turn lists the file. Nothing of either is
// lost; reloading is the user's choice.
void test_app_agent_edits_over_unsaved_changes()
{
  TestApp::UserConfig("agent_enabled = true");
  const char *original = "alpha\nbeta\ngamma\ndelta\n";
  TestApp t({{"notes.txt", original}}, "notes.txt");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *editor = t.ActiveEditor();
  t.Type("MINE ");
  assert(editor->is_dirty);
  const std::string mine = TestApp::Text(*editor);
  assert(mine == std::string("MINE ") + original);

  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "two edits please");
  assert(_TurnEnds(t, view));
  const std::string agents = "alpha\nbeta, edited\nbeta again\ngamma\ndelta, edited\n";
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == agents);

  // What the user sees: their own text, flagged as changed on disk.
  assert(t.FramesUntil([&] { return editor->disk_notice == Editor::DiskNotice::CHANGED; }));
  t.Frames(5);
  assert(TestApp::Text(*editor) == mine);
  assert(editor->is_dirty);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == agents); // not written over
  U64 row = Fnv64::HashStr(Fnv64::HashInit(), "agent_turn_file_0");
  assert(t.Window().focus.elements.count(row)); // the turn lists notes.txt

  // The agent's edits are one click away: reloading takes them.
  editor->ReloadFromFile();
  assert(TestApp::Text(*editor) == agents);
  assert(editor->disk_notice == Editor::DiskNotice::NONE);
}
REGISTER_TEST(test_app_agent_edits_over_unsaved_changes);

// An agent that can't start is reported in the panel, which stays usable:
// text can still be typed, and Restart, with a working agent configured,
// starts it.
void test_app_agent_missing_binary_reported_then_restarted()
{
  if (std::system("python3 --version > /dev/null 2>&1") != 0) TestSkip("no python3 for the fake agent");
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\nbeta\n"}}, "notes.txt");
  t.app->config.agent_cmd = {"/nonexistent/redactor-no-such-agent"};
  RedactorWindow &w = t.Window();
  w.layout.show_sidebar = true;
  w.layout.show_sidebar_panel = true;
  w.sidebar_view = SidebarViewKind::AGENT;
  StartAgent(w, "Custom");
  AgentView &view = w.ActiveAgentView();
  assert(t.FramesUntil([&] { return view.client->state == AcpState::FAILED; }, 3000));
  t.Frames(3);
  assert(view.client->status.find("Couldn't start") != std::string::npos);
  assert(view.client->status.find("redactor-no-such-agent") != std::string::npos);
  assert(w.focus.elements.count(Fnv64::HashStr(Fnv64::HashInit(), "agent_restart"))); // drawn, with Restart

  // Still usable: typing lands in the prompt box and survives Enter (nothing to send it to).
  view.prompt_input.focused = true;
  t.Type("hello");
  assert(view.prompt_input.buf == "hello");
  t.Key(SDLK_RETURN);
  assert(t.Frames(3) == SDL_APP_CONTINUE);
  assert(view.client->state == AcpState::FAILED);
  assert(_Said(view, AcpEntryKind::AGENT).empty());

  // A working agent configured: Restart starts it, and the prompt goes through.
  fs::path script = fs::path(__FILE__).parent_path() / "fake_acp_agent.py";
  t.app->config.agent_cmd = {"python3", "-I", script.string()};
  _ClickElement(t, "agent_restart");
  assert(t.FramesUntil([&] { return view.client->state == AcpState::READY; }, 3000));
  assert(view.prompt_input.buf == "hello"); // what was typed is still there
  view.prompt_input.focused = true;
  t.Key(SDLK_RETURN);
  assert(_TurnEnds(t, view));
  assert(_Said(view, AcpEntryKind::AGENT).find("Echo: hello") != std::string::npos);
}
REGISTER_TEST(test_app_agent_missing_binary_reported_then_restarted);
// A save made in the frame the turn ends, before the agent's tick (a click,
// the command palette), is still the user's: its event is queued until the
// next frame, so the tick takes it from the queue first.
void test_app_agent_user_save_in_turns_last_frame()
{
  if (TestRun("git --version") != 0) TestSkip("no git");
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\n"}, {"other.txt", "one\n"}}, "other.txt");
  _CommitWorkspace(t);
  std::string notes = (t.workspace / "notes.txt").string(), other = (t.workspace / "other.txt").string();
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->IsFile(other); }));
  Editor *other_tab = t.ActiveEditor();

  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "format after go");
  assert(t.FramesUntil([&] { return view.client->FindToolCall("x2") != nullptr; }));
  std::ofstream(t.workspace / ".git" / "go") << "";
  // No frame runs until the turn has ended: each save is followed only by
  // the agent's tick, as in a frame, so RedactorApp::DrainEditorEvents never
  // hands one over, and the save in the tick that ends the turn counts.
  bool ended = false;
  for (int i = 0; i < 500 && !ended; i++) {
    _UserSaves(other_tab, "one\nmine\n");
    AgentTick(t.Window());
    ended = view.client->state == AcpState::READY && !view.client->IsBusy();
    if (!ended) SDL_Delay(10);
  }
  assert(ended);
  assert(TestApp::ReadFile(notes) == "alpha\nformatted\n");
  t.Frames(2);

  assert(!view.client->CanRevertFile(other));
  assert(view.client->CanRevertFile(notes));
  assert(TestApp::ReadFile(other) == "one\nmine\n");
}
REGISTER_TEST(test_app_agent_user_save_in_turns_last_frame);

// The project is a subfolder of a repository: git lists changes in the whole
// repository, so a file the user saves outside the project during a turn is
// still theirs, not the turn's.
void test_app_agent_user_save_outside_subfolder_project()
{
  if (TestRun("git --version") != 0) TestSkip("no git");
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\n"}}, "notes.txt");
  // The repository holds the workspace and shared.txt beside it; the rest of
  // the test's temp directory (its HOME, logs) is ignored.
  fs::path repo = t.workspace.parent_path();
  std::ofstream(repo / ".gitignore") << "/*\n!/.gitignore\n!/shared.txt\n!/" << t.workspace.filename().string() << "/\n";
  std::ofstream(repo / "shared.txt") << "one\n";
  TestGit(repo, "init -q -b main");
  TestGit(repo, "config user.email test@example.com");
  TestGit(repo, "config user.name Test");
  TestGit(repo, "config commit.gpgsign false");
  TestGit(repo, "add -A");
  TestGit(repo, "commit -q -m start");
  std::string notes = (t.workspace / "notes.txt").string(), shared = (repo / "shared.txt").string();
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->IsFile(notes); }));

  AgentView &view = _StartFakeAgent(t);
  assert(view.client->cwd == t.workspace.string());
  _Prompt(t, view, "format after go");
  assert(t.FramesUntil([&] { return view.client->FindToolCall("x2") != nullptr; }));
  OpenFile(t.Window(), shared);
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->IsFile(shared); }));
  _UserSaves(t.ActiveEditor(), "one\nmine\n");
  t.Frames(2); // the save reaches the agent's turn
  std::ofstream(repo / ".git" / "go") << "";
  assert(_TurnEnds(t, view));

  assert(TestApp::ReadFile(notes) == "alpha\nformatted\n");
  assert(view.client->CanRevertFile(notes));
  assert(!view.client->CanRevertFile(shared)); // only the user changed it
  assert(TestApp::ReadFile(shared) == "one\nmine\n");
}
REGISTER_TEST(test_app_agent_user_save_outside_subfolder_project);

// The agent writing an open tab's file (fs/write_text_file) saves the tab,
// but that save is the agent's change, not the user's: found through git,
// it can be reviewed and reverted.
void test_app_agent_write_to_open_tab_is_turns_change()
{
  if (TestRun("git --version") != 0) TestSkip("no git");
  TestApp::UserConfig("agent_enabled = true");
  TestApp t({{"notes.txt", "alpha\n"}}, "notes.txt");
  _CommitWorkspace(t);
  std::string notes = (t.workspace / "notes.txt").string();
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->IsFile(notes); }));

  AgentView &view = _StartFakeAgent(t);
  _Prompt(t, view, "write through the editor");
  assert(_TurnEnds(t, view));
  assert(TestApp::ReadFile(notes) == "alpha\nby the agent\n");
  assert(view.client->CanRevertFile(notes));
  assert(view.client->RevertFile(notes));
  assert(TestApp::ReadFile(notes) == "alpha\n");
}
REGISTER_TEST(test_app_agent_write_to_open_tab_is_turns_change);
