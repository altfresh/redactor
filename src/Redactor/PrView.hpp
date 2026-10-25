#pragma once

#include "PrConfirm.hpp"
#include "PrService.hpp"
#include "UI/Builder.hpp"
#include <string>
#include <vector>

struct RedactorWindow;

// The PULLS sidebar: the open PRs as stacks, a merge plan, and a merge that
// runs only after PrConfirmDialog. One per window, and so one run per window.
struct PrView
{
  enum class Load { IDLE, LOADING, READY, FAILED };

  Load load = Load::IDLE;
  PrError error;
  PrRepo repo;
  std::vector<PrInfo> prs;
  PrStacks stacks;
  U64 fetched_ms = 0;
  int selected = 0;       // PR number whose Plan / Merge buttons show
  PrPlan plan_shown;
  std::string notice;     // the last thing worth telling: blocked, declined...
  int merge_after_load = 0; // PR to merge up to, once the list is fresh

  PrConfirmDialog dialog;
  PrRun run;

  PrView();
  ~PrView();

  // Reads the PRs on a pool thread.
  void Refresh(RedactorWindow &window);
  // Once per frame, main thread.
  void Tick(RedactorWindow &window);
  void Draw(RedactorWindow &window, UiBuilder &ui);
  // The status bar's one-liner while a merge is going; empty otherwise.
  auto StatusText() const -> std::string;

private:
  struct ListJob;
  RefCnt<ListJob> job;
  bool run_seen_finished = true;
  bool handed_to_terminal = false; // the dialog was left by Open in terminal

  void StartConfirm(RedactorWindow &window, int upto);
  void OpenInTerminal(RedactorWindow &window, const PrPlan &plan);
};
