#pragma once

#include "Basics/AsyncJobPool.hpp"
#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include "Services/GhCli.hpp"
#include <string>
#include <string_view>
#include <vector>

// Everything about GitHub pull requests that doesn't need a window: running
// `gh`, reading the open PRs, ordering them into stacks, planning a merge and
// carrying it out one `gh` call at a time. Nothing here merges anything by
// itself: PrRun::Start wants the PrConfirmed token that only PrConfirmDialog
// (PrConfirm.hpp) hands out, after the user has seen the exact commands.

// ----------------------------------------------------- view model helpers
// What the sidebar says about the data above; no UI in these.

struct PrBadge
{
  std::string text;
  Rgba color;
};

auto PrBadges(const PrInfo &pr) -> std::vector<PrBadge>;
// Why a PR in a stack can't be merged from the editor; empty when it can.
auto PrBlockReason(const PrInfo &pr, bool stack_linear) -> std::string;
// "just now", "40 s ago", "3 min ago"
auto PrAgeLabel(U64 seconds) -> std::string;
// The commands a terminal gets typed at its prompt: everything but the
// polling, joined with &&.
auto PrTerminalCommand(const PrPlan &plan) -> std::string;
auto PrErrorHint(const PrError &err) -> std::string;

// The same, as the JSON a tool hands to Claude. `age_s`: how long ago the PRs were read.
auto PrStacksJson(const PrRepo &repo, const PrStacks &stacks, U64 age_s) -> std::string;
auto PrPlanJson(const PrPlan &plan) -> std::string;
auto PrErrorJson(const PrError &err) -> std::string;

// ---------------------------------------------------------------- running

struct PrConfirmed;

enum class PrRunState
{
  IDLE,
  RUNNING,   // a gh call is out
  WAITING,   // between polls
  MERGED,    // every PR merged
  QUEUED,    // the last merge went into a merge queue
  FAILED,
  CANCELLED,
  ABORTED,   // the plan didn't match what was confirmed
};

struct PrRunShared;

// Main thread only. Drive it with Tick() once per frame.
struct PrRun
{
  RefCnt<PrRunShared> shared;

  PrRun();
  ~PrRun();
  PrRun(PrRun &&) noexcept;
  PrRun &operator=(PrRun &&) noexcept;

  // `runner` and `pool` must outlive the run. A null pool runs the calls
  // inline (tests); `now_ms` is any monotonic clock.
  void Start(PrConfirmed &&confirmed, PrPlan plan, const PrConfig &cfg, const std::string &cwd,
             IProcessRunner &runner, AsyncJobPool *pool, U64 now_ms);
  void Tick(U64 now_ms);
  void Cancel();

  auto State() const -> PrRunState;
  bool Active() const; // RUNNING or WAITING
  bool Finished() const;
  auto Message() const -> const std::string &;
  auto StepIndex() const -> UZ;
  auto Plan() const -> const PrPlan &;
};

