#pragma once

#include <functional>
#include <optional>
#include <string>

struct RedactorWindow;
struct AcpClientDelegates;

// How a review tab ended (the editor's ReviewOutcome, without its header).
enum class AgentReviewOutcome { SAVED, REJECTED, CLOSED };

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
};

AgentHost MakeAgentHost(RedactorWindow &window);

// Points the client's file delegates (fs/read_text_file and friends) at the
// window's open tabs, falling back to the disk. The permission delegates stay
// with the panel.
void WireAgentFileDelegates(const AgentHost &host, AcpClientDelegates &delegates);
