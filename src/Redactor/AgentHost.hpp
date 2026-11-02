#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

struct RedactorWindow;
struct AcpClientDelegates;

// How a review tab ended (the editor's ReviewOutcome, without its header).
enum class AgentReviewOutcome { SAVED, REJECTED, CLOSED };

// An agent the panel can start.
struct AgentChoice
{
  std::string name;
  std::vector<std::string> cmd;
  int min_node_major = 0; // a Node.js agent: the oldest Node it runs on (0: not one, or any)
};

// The active tab's selection, as the panel attaches it (ClaudeSelectionInfo's shape).
struct AgentSelection
{
  bool has_file = false;
  std::string file;
  int start_line = 0, start_col = 0, end_line = 0, end_col = 0;
  std::string text;
};

// What the agent panel may ask of its window: the open file tabs, and the
// review tabs of its edits. The panel never reaches the editor controller
// itself; MakeAgentHost (AgentHostAdapter.cpp) fills these from a window.
struct AgentHost
{
  // The text of the file tab showing `path`, unsaved changes included. Nullopt
  // when no file tab shows it (review tabs don't count).
  std::function<std::optional<std::string>(const std::string &path)> openFileText;
  // Replaces the text of the file tab for `path` and saves it. False when no
  // tab shows it; `error` is set when the save failed.
  std::function<bool(const std::string &path, const std::string &content, std::string &error)> writeOpenFile;
  // Like writeOpenFile, but keeps the tab's unsaved changes: `unsaved_kept` says
  // whether there were any. False when no tab shows `path`.
  std::function<bool(const std::string &path, const std::string &content, bool &unsaved_kept, std::string &error)>
    replaceOpenFile;
  // Tells the file tab for `path`, if any, that the file changed on disk.
  std::function<void(const std::string &path)> checkOpenFile;

  // Opens a review tab of an edit of `path` from `original` to `proposed`.
  // `on_finish` runs once the user saves, rejects or closes it. False when no
  // review can be opened (no language server service).
  std::function<bool(const std::string &path, const std::string &tab_name, const std::string &original,
                     const std::string &proposed,
                     std::function<void(AgentReviewOutcome, const std::string &written)> on_finish)>
    openReview;
  // True while an unfinished review tab named `tab_name` is open.
  std::function<bool(const std::string &tab_name)> hasOpenReview;
  // Closes the unfinished review tab named `tab_name`, if any.
  std::function<void(const std::string &tab_name)> closeReview;
  // Closes every unfinished review tab whose name starts with `prefix`.
  std::function<void(const std::string &prefix)> closeReviews;

  // Settings. Getters, not copies: Settings can change them while a view lives.
  std::function<bool()> agentOnly;
  std::function<std::string()> agentDir;
  std::function<const std::vector<std::string> &()> fileExclude;
  std::function<std::vector<AgentChoice>()> agentChoices;
  std::function<const std::vector<std::string> &()> templates;
  // Appends a saved prompt and saves the config.
  std::function<void(const std::string &text)> addTemplate;
  std::function<const std::map<std::string, std::string> &()> optionPrefs; // "agent/option id" -> value
  std::function<void(const std::string &key, const std::string &value)> setOptionPref;

  // Session state: the last agent picked (shared by the windows) and the
  // crash-recovery store.
  std::function<std::string()> lastAgentChoice;
  std::function<void(const std::string &choice)> setLastAgentChoice;
  std::function<std::optional<std::string>(const std::string &key)> sessionState;
  std::function<void(const std::string &key, const std::string &value)> setSessionState;

  // The project and the active tab.
  std::function<std::optional<std::string>()> treeRoot;       // the file tree's folder, when one is shown
  std::function<std::vector<std::string>()> treeFiles;        // absolute paths of its files (not folders, not ignored)
  std::function<std::optional<std::string>()> activeFilePath; // the active tab's file, when it shows one
  std::function<AgentSelection()> selection;                  // the active tab's selection, for attaching
};

AgentHost MakeAgentHost(RedactorWindow &window);

// Points the client's file delegates (fs/read_text_file and friends) at the
// window's open tabs, falling back to the disk. The permission delegates stay
// with the panel.
void WireAgentFileDelegates(const AgentHost &host, AcpClientDelegates &delegates);
