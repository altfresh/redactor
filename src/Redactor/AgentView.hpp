#pragma once

#include "Acp/AcpClient.hpp"
#include "Basics/Types.hpp"
#include "UI/Markdown.hpp"
#include "UI/TextArea.hpp"
#include <string>
#include <unordered_map>
#include <vector>

struct Config;
struct RedactorWindow;
struct AcpClient;
struct AcpSlashCommand;

// An agent the panel can start.
struct AgentChoice
{
  std::string name;
  std::vector<std::string> cmd;
};

// The built-in agents, and agent_cmd from the config as "Custom" when set.
std::vector<AgentChoice> AgentChoices(const Config &config);

// The Agent sidebar panel: a chat with a coding agent spoken to over ACP
// (see Acp/AcpClient.hpp). The client lives on RedactorApp (app.agent) and is
// started the first time the panel opens.
struct AgentView
{
  // Enter sends, Shift+Enter starts a new line.
  TextArea prompt_input;
  // Files and selections to send with the next prompt.
  std::vector<AcpAttachment> attachments;
  U64 next_attachment_id = 1;
  // Thumbnails of attached images, by attachment id: a texture in the
  // window's resource pack, made when first drawn and freed once the
  // attachment is gone. An empty res_id: the bytes didn't decode.
  struct Thumbnail { std::string res_id; F32 w = 0, h = 0; };
  std::unordered_map<U64, Thumbnail> thumbnails;
  // The active editor's file / selected lines. False if there's none.
  bool AddCurrentFile(RedactorWindow &window);
  bool AddSelection(RedactorWindow &window);

  // Sent prompts, oldest first. Up on the prompt's first line steps back
  // through them, Down forward again to what was being typed.
  std::vector<std::string> history;
  int history_pos = -1; // -1: not browsing
  std::string history_draft;

  // The "/" command popup, open while the prompt's first word starts with "/"
  // and the cursor is in it. Esc closes it until the text changes.
  size_t command_selected = 0;
  std::string command_query;     // the word it matched last, to start over at the top when it changes
  std::string command_dismissed; // the prompt text Esc was pressed on
  std::vector<U64> popup_rows;  // either popup's rows as drawn last frame (UI hashes)
  // A press on the popup mustn't take focus from the prompt, or the popup
  // (shown only while it has focus) would vanish before the click lands.
  bool KeepsPromptFocus(U64 hovered_hash) const;
  // Indices into agent.commands, best match first; empty: the popup is closed.
  std::vector<size_t> CommandMatches(const AcpClient &agent);
  // Puts "/name " in place of the typed word; `send` sends it right away
  // when the command takes no input.
  void CompleteCommand(RedactorWindow &window, const AcpSlashCommand &command, bool send);

  // The "@" file popup, open while the word at the cursor starts with "@":
  // picking a file attaches it and leaves "@path" in the prompt.
  std::vector<std::string> mention_files; // the project's files, relative to the agent's folder; gathered as the popup opens
  bool mention_open = false;
  size_t mention_selected = 0;
  std::string mention_query;
  std::string mention_dismissed;
  // Indices into mention_files, best match first; empty: the popup is closed.
  std::vector<size_t> MentionMatches(RedactorWindow &window, const AcpClient &agent);
  void CompleteMention(RedactorWindow &window, const AcpClient &agent, const std::string &rel_path);
  // The open dropdown: an index into the agent's config_options, or one of these.
  static constexpr int PICKER_NONE = -1;
  static constexpr int PICKER_AGENT = -2;
  static constexpr int PICKER_SESSIONS = -3; // earlier sessions, to reopen
  // How many of them History shows; "Show more" adds a page (and has the
  // agent send its next page once the ones it sent run out).
  static constexpr size_t SESSIONS_PAGE = 30;
  size_t sessions_shown = SESSIONS_PAGE;
  int open_picker = PICKER_NONE;

  // Set when the user sends a prompt: scroll down to it even if they had
  // scrolled up. Otherwise the transcript follows new output only while it's
  // already scrolled to the bottom.
  bool follow = true;

  // Thoughts and tool output start collapsed; keyed by entry index.
  std::unordered_map<size_t, bool> expanded;

  // Wrapped lines, keyed by entry index and part, rebuilt when the text or
  // the panel's width changes (measuring every line every frame adds up).
  struct WrapCache {
    std::string text;
    F32 width = 0;
    std::vector<std::string> lines;
  };
  std::unordered_map<U64, WrapCache> wrap_cache;

  // The same for markdown (replies, thinking, tool output): parsed and laid
  // out again only when the text (it streams in) or the width changes.
  struct MarkdownCache {
    std::string text;
    F32 width = 0;
    MdDoc doc;
    std::vector<MdLine> lines;
    // Syntax colours of code blocks with a language Redactor knows: per block
    // (MdDoc::blocks index; empty for others), per code line, colored byte runs.
    struct CodeRun { U32 start, end; Rgba color; };
    std::vector<std::vector<std::vector<CodeRun>>> code_colors;
  };
  std::unordered_map<U64, MarkdownCache> md_cache;
  // Text widths by style and text: a streaming reply is laid out again on
  // every chunk, mostly from the same words. Depends on the UI scale.
  std::unordered_map<std::string, F32> measure_cache;
  F32 measure_scale = 0;

  // " +3 -1" for a diff with no old text (a write of the whole file), keyed by
  // path and new text: measured against the file on disk when first shown,
  // since once the agent has written it there's nothing left to compare.
  std::unordered_map<std::string, std::string> whole_file_stats;
  const AcpClient *cache_owner = nullptr;

  void Draw(RedactorWindow &window, UiBuilder &ui);
  // Sends the prompt box's text. Returns false when it couldn't be sent.
  bool Submit(RedactorWindow &window);
  // Keys and text for the prompt while it has focus. True if used.
  bool HandleEvent(RedactorWindow &window, SDL_Event &event);
};

// Starts (or restarts) an agent in the window's project folder: `choice`
// names an AgentChoice, empty for the current (or last used) one.
void StartAgent(RedactorWindow &window, const std::string &choice = "");
