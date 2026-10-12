#include "PrConfirm.hpp"

bool PrConfirmDialog::Request(PrPlan new_plan, std::string new_origin, std::string new_fetched_at, Sink new_sink)
{
  if (open || new_plan.Empty() || !new_sink) return false;
  plan = std::move(new_plan);
  origin = std::move(new_origin);
  fetched_at = std::move(new_fetched_at);
  sink = std::move(new_sink);
  open = true;
  just_opened = true;
  return true;
}

auto PrConfirmDialog::Message() const -> std::string
{
  std::string msg = "Repository: " + plan.repo + "\n";
  msg += "Method: " + plan.method + "\n";
  msg += "Asked by: " + origin + "\n";
  msg += "Pull requests read: " + fetched_at + "\n\n";
  msg += "These commands will run, in this order:\n";
  for (const PrStep &step : plan.steps) {
    msg += "  " + DisplayLine(step) + "\n";
  }
  return msg;
}

void PrConfirmDialog::Display(UiBuilder &ui, ResourcePack &res, IZ &focused, bool confirm, bool cancel)
{
  if (!open) return;
  if (just_opened) {
    focused = 1; // Cancel: Enter alone never merges
    just_opened = false;
  }
  std::string merge_label = "Merge " + std::to_string(plan.prs.size()) + (plan.prs.size() == 1 ? " PR" : " PRs");
  switch (Popup{
    .icon = PopupIcon::WARNING,
    .title = "Merge pull requests",
    .msg = Message(),
    .options = {merge_label, "Cancel"},
  }.Display(ui, res, focused, confirm, cancel)) {
  case 0:
    Confirm();
    break;
  case 1:
    Decline();
    break;
  }
}

void PrConfirmDialog::Confirm()
{
  if (!open) return;
  open = false;
  Sink done = std::move(sink);
  sink = nullptr;
  done(PrDecision::CONFIRMED, PrConfirmed(PrDigest(plan)));
}

void PrConfirmDialog::Decline()
{
  if (!open) return;
  open = false;
  Sink done = std::move(sink);
  sink = nullptr;
  done(PrDecision::DECLINED, PrConfirmed());
}
