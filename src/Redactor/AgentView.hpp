#pragma once

#include "Basics/Types.hpp"
#include "UI/TextInput.hpp"
#include <string>
#include <unordered_map>
#include <vector>

struct Config;
struct RedactorWindow;
struct AcpClient;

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
  TextInput prompt_input;
  // The open dropdown: an index into the agent's config_options, or one of these.
  static constexpr int PICKER_NONE = -1;
  static constexpr int PICKER_AGENT = -2;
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

  // " +3 -1" for a diff with no old text (a write of the whole file), keyed by
  // path and new text: measured against the file on disk when first shown,
  // since once the agent has written it there's nothing left to compare.
  std::unordered_map<std::string, std::string> whole_file_stats;
  const AcpClient *cache_owner = nullptr;

  void Draw(RedactorWindow &window, UiBuilder &ui);
  // Sends the prompt box's text. Returns false when it couldn't be sent.
  bool Submit(RedactorWindow &window);
};

// Starts (or restarts) an agent in the window's project folder: `choice`
// names an AgentChoice, empty for the current (or last used) one.
void StartAgent(RedactorWindow &window, const std::string &choice = "");
