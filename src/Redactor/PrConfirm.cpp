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

// A command on as many lines as it takes, each but the last ending in " \\" as
// a shell would take it, so a long one still fits the dialog.
static auto pr_wrap_command(const std::string &line, size_t width) -> std::string
{
  std::string out;
  size_t at = 0;
  while (at < line.size()) {
    size_t end = at + width;
    if (end >= line.size()) {
      end = line.size();
    } else {
      size_t space = line.rfind(' ', end);
      if (space != std::string::npos && space > at) end = space;
    }
    out += (at == 0 ? "  " : "      ") + line.substr(at, end - at);
    if (end < line.size()) out += " \\";
    out += "\n";
    at = end < line.size() && line[end] == ' ' ? end + 1 : end;
  }
  return out;
}

auto PrConfirmDialog::Message() const -> std::string
{
  std::string msg = "Repository: " + plan.repo + "\n";
  msg += "Method: " + plan.method + "\n";
  msg += "Asked by: " + origin + "\n";
  msg += "Pull requests read: " + fetched_at + "\n\n";
  msg += "These commands will run, in this order:\n";
  for (const PrStep &step : plan.steps) {
    msg += pr_wrap_command(DisplayLine(step), 72);
  }
  return msg;
}

void PrConfirmDialog::Display(UiBuilder &ui, ResourcePack &res, IZ &focused, bool confirm, bool cancel)
{
  if (!open) return;
  if (just_opened) {
    focused = on_terminal ? 2 : 1; // Cancel: Enter alone never merges
    just_opened = false;
  }
  std::string merge_label = "Merge " + std::to_string(plan.prs.size()) + (plan.prs.size() == 1 ? " PR" : " PRs");
  std::vector<std::string> options = {merge_label};
  if (on_terminal) options.push_back("Open in terminal");
  options.push_back("Cancel");
  I64 chosen = Popup{
    .icon = PopupIcon::WARNING,
    .title = "Merge pull requests",
    .msg = Message(),
    .options = options,
  }.Display(ui, res, focused, confirm, cancel);
  if (chosen < 0) return;
  if (chosen == 0) {
    Confirm();
  } else if (on_terminal && chosen == 1) {
    on_terminal(plan);
    Decline();
  } else {
    Decline();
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
