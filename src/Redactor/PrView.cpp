#include "PrView.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Button.hpp"
#include "Doctor/Doctor.hpp"
#include "Terminal/TerminalUI.hpp"
#include <algorithm>

// ----------------------------------------------------- the view

// What a pool thread reads and writes; the callbacks hold this and never the window.
struct PrView::ListJob
{
  PrError error;
  PrRepo repo;
  std::vector<PrInfo> prs;
  bool done = false; // set on the main thread
};

PrView::PrView() = default;
PrView::~PrView() = default;

static auto pr_project_root(RedactorWindow &window) -> std::string
{
  if (window.file_tree.has_value() && window.file_tree->GetRoot()) {
    return window.file_tree->GetRoot()->path.string();
  }
  return "";
}

void PrView::Refresh(RedactorWindow &window)
{
  if (load == Load::LOADING) return;
  std::string cwd = pr_project_root(window);
  if (cwd.empty()) {
    load = Load::FAILED;
    error = {PrError::FAILED, "No folder open."};
    return;
  }
  load = Load::LOADING;
  job = RefCnt<ListJob>::Make();
  RefCnt<ListJob> mine = job;
  PrConfig cfg = window.app->config.pr;
  window.app->job_pool.Enqueue([mine, cfg, cwd]() {
    IProcessRunner &runner = RealProcessRunner();
    mine->error = DetectRepo(runner, cfg, cwd, mine->repo);
    if (!mine->error) mine->error = ListPrs(runner, cfg, cwd, mine->repo, mine->prs);
  }, [mine]() { mine->done = true; });
}

void PrView::Tick(RedactorWindow &window)
{
  if (run.shared) {
    run.Tick(PrNowMs());
    bool finished = run.Finished();
    if (finished && !run_seen_finished) {
      // The PRs have changed under us: read them again.
      run_seen_finished = true;
      notice = run.Message();
      Refresh(window);
    }
  }

  if (load == Load::LOADING && job && job->done) {
    RefCnt<ListJob> done = job;
    job = RefCnt<ListJob>();
    error = done->error;
    if (error) {
      load = Load::FAILED;
      merge_after_load = 0;
      return;
    }
    load = Load::READY;
    repo = done->repo;
    prs = std::move(done->prs);
    stacks = BuildStacks(prs, repo.default_branch);
    fetched_ms = PrNowMs();
    plan_shown = PrPlan();
    if (merge_after_load) {
      int upto = merge_after_load;
      merge_after_load = 0;
      StartConfirm(window, upto);
    }
  }
}

void PrView::StartConfirm(RedactorWindow &window, int upto)
{
  for (const PrStack &stack : stacks.stacks) {
    for (const PrInfo &pr : stack.prs) {
      if (pr.number != upto) continue;
      const PrConfig &cfg = window.app->config.pr;
      PrPlan plan = PlanMerge(stack, upto, repo.name, cfg.merge_method, cfg.gh_path);
      if (plan.Empty()) {
        notice = "Can't merge #" + std::to_string(upto) + ": " + plan.blocked;
        return;
      }
      RedactorWindow *win = &window;
      handed_to_terminal = false;
      dialog.on_terminal = [this, win](const PrPlan &p) { OpenInTerminal(*win, p); };
      dialog.Request(plan, "Pull requests sidebar", PrAgeLabel(0),
        [this, win](PrDecision decision, PrConfirmed token) {
          if (decision != PrDecision::CONFIRMED) {
            if (!handed_to_terminal) notice = "Merge cancelled; nothing was run.";
            return;
          }
          PrPlan chosen = dialog.Plan();
          run_seen_finished = false;
          run.Start(std::move(token), std::move(chosen), win->app->config.pr, pr_project_root(*win),
                    RealProcessRunner(), &win->app->job_pool, PrNowMs());
        });
      return;
    }
  }
  notice = "#" + std::to_string(upto) + " is no longer an open PR in a stack.";
}

void PrView::OpenInTerminal(RedactorWindow &window, const PrPlan &plan)
{
  TerminalUI *term = window.CreateTerminal(pr_project_root(window));
  if (!term) return;
  handed_to_terminal = true;
  term->title = "PR merge";
  term->PasteWhenReady(PrTerminalCommand(plan)); // typed, not run
  window.FocusTerminal(term);
  notice = "Commands typed in a terminal; press Enter there to run them.";
}

auto PrView::StatusText() const -> std::string
{
  if (!run.Active()) return "";
  return "PR merge: " + run.Message();
}

void PrView::Draw(RedactorWindow &window, UiBuilder &ui)
{
  if (load == Load::IDLE) Refresh(window);

  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetID("pr_sidebar_scroll");
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetPadding(10, 10);

    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(0, 4);
      ui.MediaText("font.sidebar", repo.name.empty() ? "Pull requests" : repo.name, 0x88CCFFFF);
      ui.Spring(1);
      if (load == Load::LOADING) {
        ui.MediaText("font.sidebar", "Loading...", 0xAAAAAAFF);
      } else if (Button(ui, "Refresh")) {
        Refresh(window);
      }
    ui.End();

    if (fetched_ms) {
      ui.MediaText("font.sidebar.small", "Read " + PrAgeLabel((PrNowMs() - fetched_ms) / 1000), 0x888888FF);
    }

    if (load == Load::FAILED) {
      ui.InsertGap(0, 6);
      ui.MediaText("font.sidebar", error.kind == PrError::GH_MISSING ? "GitHub CLI not found"
                            : error.kind == PrError::NOT_AUTHENTICATED ? "Not signed in to GitHub"
                            : "Could not read pull requests", 0xFF7777FF);
      ui.MediaText("font.sidebar.small", PrErrorHint(error), 0xAAAAAAFF);
    }
    if (!notice.empty()) {
      ui.InsertGap(0, 6);
      ui.MediaText("font.sidebar.small", notice, 0xFFCC66FF);
    }

    // A merge in progress, or how the last one ended
    if (run.State() != PrRunState::IDLE) {
      ui.InsertGap(0, 6);
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(6, 4);
        ui.SetBorder(0x555555FF);
        ui.MediaText("font.sidebar", run.Active() ? "Merging..." : "Merge finished", 0xFFFFFFFF);
        ui.MediaText("font.sidebar.small", run.Message(), 0xCCCCCCFF);
        if (run.Active() && Button(ui, "Cancel merge")) run.Cancel();
      ui.End();
    }

    int stack_no = 0;
    for (const PrStack &stack : stacks.stacks) {
      stack_no++;
      ui.InsertGap(0, 8);
      ui.MediaText("font.sidebar", "Stack " + std::to_string(stack_no) + (stack.linear ? "" : "  (forks: merge by hand)"),
                   stack.linear ? 0xCCCCCCFF : 0xFFAA44FF);
      for (const PrInfo &pr : stack.prs) {
        bool is_selected = selected == pr.number;
        ui.BeginColumn();
          ui.SetID("pr_row_" + std::to_string(pr.number));
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(6, 3);
          ui.SetInteractive(true);
          ui.SetPointerCursor();
          if (is_selected) ui.SetColor(0x334466FF);
          else if (ui.IsHovered()) ui.SetColor(0x3A3A3AFF);
          if (ui.IsClicked()) selected = is_selected ? 0 : pr.number;
          ui.BeginRow();
            ui.MediaText("font.sidebar", "#" + std::to_string(pr.number) + "  " + pr.title, 0xEEEEEEFF);
          ui.End();
          ui.BeginRow();
            ui.MediaText("font.sidebar.small", pr.head + " \xe2\x86\x92 " + pr.base, 0x888888FF);
            for (const PrBadge &badge : PrBadges(pr)) {
              ui.InsertGap(6, 0);
              ui.MediaText("font.sidebar.small", badge.text, badge.color);
            }
          ui.End();
        ui.End();

        if (is_selected) {
          std::string why = PrBlockReason(pr, stack.linear);
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(14, 2);
            if (!why.empty()) {
              ui.MediaText("font.sidebar.small", "Manual: " + why, 0xFF7777FF);
            } else {
              ui.BeginRow();
                if (Button(ui, "Plan")) {
                  const PrConfig &cfg = window.app->config.pr;
                  plan_shown = PlanMerge(stack, pr.number, repo.name, cfg.merge_method, cfg.gh_path);
                }
                ui.InsertGap(6, 0);
                bool busy = run.Active() || dialog.Open() || load == Load::LOADING;
                if (!busy && Button(ui, "Merge...")) {
                  // The popup is shown over a fresh list, not the one on screen.
                  merge_after_load = pr.number;
                  Refresh(window);
                }
              ui.End();
            }
            if (!plan_shown.steps.empty() || !plan_shown.blocked.empty()) {
              if (!plan_shown.blocked.empty()) {
                ui.MediaText("font.sidebar.small", "Blocked: " + plan_shown.blocked, 0xFF7777FF);
              }
              for (const PrStep &step : plan_shown.steps) {
                ui.MediaText("font.sidebar.small", DisplayLine(step), 0xBBBBBBFF);
              }
            }
          ui.End();
        }
      }
    }

    if (!stacks.orphans.empty()) {
      ui.InsertGap(0, 8);
      ui.MediaText("font.sidebar", "Not in a stack (manual)", 0xAAAAAAFF);
      for (const PrInfo &pr : stacks.orphans) {
        ui.BeginRow();
          ui.SetPadding(6, 2);
          ui.MediaText("font.sidebar", "#" + std::to_string(pr.number) + "  " + pr.title, 0xAAAAAAFF);
          ui.InsertGap(6, 0);
          ui.MediaText("font.sidebar.small", "base " + pr.base + " has no open PR", 0xFFAA44FF);
        ui.End();
      }
    }
    if (load == Load::READY && stacks.stacks.empty() && stacks.orphans.empty()) {
      ui.InsertGap(0, 8);
      ui.MediaText("font.sidebar", "No open pull requests.", 0xAAAAAAFF);
    }
  ui.End();
}
