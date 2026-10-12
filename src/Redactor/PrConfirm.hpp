#pragma once

#include "PrService.hpp"
#include "Popup.hpp"
#include <functional>

// The one door to merging. A merge runs only from a PrConfirmed, which only
// PrConfirmDialog::Confirm() makes, and that happens only when the user
// presses the dialog's Merge button after reading the exact commands.

struct PrConfirmed
{
  PrConfirmed(PrConfirmed &&other) noexcept : digest(other.digest), live(other.live) { other.live = false; }
  PrConfirmed &operator=(PrConfirmed &&other) noexcept
  {
    digest = other.digest;
    live = other.live;
    other.live = false;
    return *this;
  }
  PrConfirmed(const PrConfirmed &) = delete;
  PrConfirmed &operator=(const PrConfirmed &) = delete;

  // Spent once a run has started from it (or it was moved from).
  bool Live() const { return live; }
  auto Digest() const -> U64 { return digest; }

private:
  friend struct PrConfirmDialog;
  friend struct PrRun;
  PrConfirmed() = default; // spent: what a declined dialog hands over
  explicit PrConfirmed(U64 plan_digest) : digest(plan_digest), live(true) {}
  void Spend() { live = false; }

  U64 digest = 0;
  bool live = false;
};

enum class PrDecision { DECLINED, CONFIRMED };

struct PrConfirmDialog
{
  // Called once, from the main thread. The token is live only when CONFIRMED.
  using Sink = std::function<void(PrDecision, PrConfirmed)>;

  // Opens the dialog for `plan`. False (and the sink is never called) when
  // one is open already or the plan is empty. `origin` says what asked
  // ("sidebar"); `fetched_at` is when the PR list was read, for the user to
  // judge how stale it is. Main thread only.
  bool Request(PrPlan plan, std::string origin, std::string fetched_at, Sink sink);

  // When set, the dialog offers "Open in terminal" between Merge and Cancel:
  // it calls this with the plan and then declines. The editor never runs the
  // commands itself that way; they are typed at a prompt for the user.
  std::function<void(const PrPlan &)> on_terminal;

  bool Open() const { return open; }
  auto Plan() const -> const PrPlan & { return plan; }

  // The text of the dialog: repo, method, origin, age, and one line per command.
  auto Message() const -> std::string;

  // Draws the dialog and resolves it from the buttons. Call every frame from
  // the window's popup pass; does nothing while it isn't open.
  void Display(UiBuilder &ui, ResourcePack &res, IZ &focused, bool confirm, bool cancel);

  // What the buttons do; Display calls them. Escape and closing decline.
  void Confirm();
  void Decline();

private:
  bool open = false;
  bool just_opened = false;
  PrPlan plan;
  std::string origin;
  std::string fetched_at;
  Sink sink;
};
