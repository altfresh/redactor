#include "AgentView.hpp"
#include "Acp/AcpClient.hpp"
#include "Acp/UsageHistory.hpp"
#include "Acp/ClaudeCodeConfig.hpp"
#include "Basics/Box.hpp"
#include "Basics/FS.hpp"
#include "Basics/Paths.hpp"
#include "Basics/StringSearch.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Ext/Treesitter.hpp"
#include "TextEngine/Buffer.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "TextEngine/Editor.hpp"
#include "SDL3_ttf/SDL_ttf.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>

// Part of AgentView.cpp: compiled after it through _amalgam.cpp, so it sees its static helpers.

// Why the agent stopped, and Restart. What it's doing otherwise is in the
// footer. True when Restart was clicked and the agent replaced (the caller
// stops drawing it this frame).
bool AgentView::DrawStatus(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width)
{
  if (agent.state != AcpState::FAILED && agent.state != AcpState::EXITED) return false;
  // The text wraps beside the button rather than run under it. The row is
  // straight in the panel, not in a card, so it has the cards' padding too.
  F32 text_w = width + 24 - _AgentButtonWidth(*this, ui, "Restart") - 6;
  ui.InsertGap(0, 6);
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-102, agent.status, text_w), AGENT_ERROR);
    ui.End();
    ui.InsertGap(6, 0);
    if (_AgentButton(ui, "Restart", "agent_restart")) {
      this->resume_session = agent.session_id;
      this->auto_restarts = 0;
      StartAgent(window);
      ui.End();
      return true;
    }
  ui.End();
  return false;
}

// A prompt sent while the agent was busy, waiting to go when the turn ends.
// The x takes it back into the box.
void AgentView::DrawQueuedPrompt(UiBuilder &ui, AcpClient &agent, F32 width)
{
  if (this->prompt_input.buf.empty()) this->queue_note.clear(); // nothing left it's about
  if (agent.queued_prompt.empty()) {
    this->queue_note.clear();
    return;
  }
  ui.InsertGap(0, 6);
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.SetPadding(8, 4);
    ui.SetColor(AGENT_USER_BG);
    std::string text = agent.queued_prompt;
    if (!agent.queued_attachments.empty()) {
      text += TempStringBuf::Fmt("  (+%zu attached)", agent.queued_attachments.size()).data;
    }
    ui.MediaText("font.ui.bold", "Queued: ", AGENT_DIM);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", text, width - 30 -
                   _AgentElementWidth(*this, ui, MD_BOLD, "Queued: ")), AGENT_TEXT);
    ui.End();
    ui.BeginRow();
      ui.SetID("agent_unqueue");
      ui.SetPointerCursor();
      ui.SetPadding(6, 0);
      if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
      bool clicked = ui.IsClicked();
      ui.MediaText("font.ui", "x", AGENT_DIM);
    ui.End();
  ui.End();
  if (!this->queue_note.empty()) {
    ui.InsertGap(0, 2);
    _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-103, this->queue_note, width), AGENT_NOTICE);
  }
  if (clicked) {
    this->UnqueuePrompt(agent);
    this->prompt_input.focused = true;
  }
}

void AgentView::UnqueuePrompt(AcpClient &agent)
{
  if (agent.queued_prompt.empty() && agent.queued_attachments.empty()) return;
  std::string text = agent.queued_prompt;
  if (!this->prompt_input.buf.empty()) text += "\n\n" + this->prompt_input.buf;
  this->prompt_input.SetText(text);
  this->prompt_input.cursor = text.size();
  this->attachments.insert(this->attachments.begin(), std::make_move_iterator(agent.queued_attachments.begin()),
                           std::make_move_iterator(agent.queued_attachments.end()));
  agent.DropQueuedPrompt();
  this->queue_note.clear();
}

void AgentView::DrawCompletionPopups(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width)
{
  // Commands matching what's typed after "/", or the chosen one's input hint.
  std::vector<size_t> matches = this->CommandMatches(agent);
  std::vector<size_t> files = matches.empty() ? this->MentionMatches(agent) : std::vector<size_t>();
  if (matches.empty() && files.empty()) this->popup_rows.clear();
  if (!matches.empty()) {
    ui.InsertGap(0, 6);
    _AgentPutCommandPopup(*this, window, ui, agent, matches, width);
  } else if (!files.empty()) {
    ui.InsertGap(0, 6);
    _AgentPutFilePopup(*this, ui, agent, files, width);
  } else if (const AcpSlashCommand *typed = _AgentTypedCommand(*this, agent)) {
    ui.InsertGap(0, 6);
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(4, 0);
      ui.MediaText("font.ui.bold", "/" + typed->name + "  ", AGENT_DIM);
      ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", typed->hint, width - 30 -
                   _AgentElementWidth(*this, ui, MD_BOLD, "/" + typed->name + "  ")), AGENT_DIM);
    ui.End();
  }
}

void AgentView::DrawAttachments(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width)
{
  // What goes with the prompt: attached files and selections ("+" in the footer adds them).
  ui.InsertGap(0, 6);
  if (window.file_drop_in_progress && window.IsOverAgentPanel(window.file_drop_x, window.file_drop_y)) {
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(8, 6);
      ui.SetColor(0x2B4E7EFF);
      ui.SetBorder(0x5B8ECFFF);
      ui.MediaText("font.ui.bold", "Drop file or image here to attach", 0xFFFFFFFF);
    ui.End();
    ui.InsertGap(0, 4);
  }
  // Thumbnails whose image is no longer attached (removed, or sent). Freed
  // here, before this frame draws any: freeing one this frame has drawn
  // already would leave the renderer an image that's gone.
  for (auto it = this->thumbnails.begin(); it != this->thumbnails.end();) {
    bool used = false;
    for (const auto &attachment : this->attachments) {
      if (attachment.id == it->first) used = true;
    }
    if (used) {
      ++it;
    } else {
      if (!it->second.res_id.empty()) window.res.pack.RemoveTexture(it->second.res_id);
      it = this->thumbnails.erase(it);
    }
  }
  int remove = -1;
  static constexpr F32 THUMBNAIL = 48;
  for (size_t i = 0; i < this->attachments.size(); i++) {
    F32 label_w = width - 40;
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(6, 1);
      ui.SetColor(AGENT_CARD_BG);
      if (this->attachments[i].data && !this->attachments[i].data->empty()) {
        U64 key = this->attachments[i].id;
        auto it = this->thumbnails.find(key);
        if (it == this->thumbnails.end()) {
          Thumbnail thumbnail;
          const std::string &bytes = *this->attachments[i].data;
          if (SDL_Texture *texture = LoadTextureFromMemory(window.sdl_renderer, bytes.data(), bytes.size())) {
            thumbnail.res_id = TempStringBuf::Fmt("agent.thumb.%016llx", (unsigned long long)key).data;
            SDL_GetTextureSize(texture, &thumbnail.w, &thumbnail.h);
            window.res.pack.AddTexture(thumbnail.res_id, texture);
          }
          it = this->thumbnails.emplace(key, thumbnail).first;
        }
        if (!it->second.res_id.empty() && it->second.w > 0 && it->second.h > 0) {
          // Fits a THUMBNAIL square, keeping its shape (MediaImage takes the width).
          F32 w = it->second.w >= it->second.h ? THUMBNAIL : THUMBNAIL * it->second.w / it->second.h;
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("agent_attach_thumb_%zu", i).data);
            if (!this->attachments[i].path.empty()) {
              ui.SetPointerCursor();
              if (ui.IsClicked()) TryOpenFile(window, this->attachments[i].path);
            }
            ui.MediaImage(it->second.res_id, w, ExactColor{0xFFFFFFFF}); // in its own colors
          ui.End();
          ui.InsertGap(8, 0);
          label_w -= w + 8;
        }
      }
      const AcpAttachment &attachment = this->attachments[i];
      std::string label = attachment.Label(agent.cwd);
      if (attachment.data && !attachment.data->empty()) {
        std::string type = attachment.mime_type.substr(attachment.mime_type.find('/') + 1);
        for (char &c : type) c = (char)toupper((unsigned char)c);
        label += TempStringBuf::Fmt("  (%s, %zu KB)", type.c_str(), (attachment.data->size() + 1023) / 1024).data;
      } else if (!attachment.text || attachment.text->empty()) {
        label += "  (link)";
      }
      ui.BeginColumn();
        ui.SetID(TempStringBuf::Fmt("agent_attach_label_%zu", i).data);
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        if (!attachment.path.empty()) {
          ui.SetPointerCursor();
          if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
          if (ui.IsClicked()) TryOpenFile(window, attachment.path);
        }
        ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", label, label_w), AGENT_LINK);
      ui.End();
      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("agent_detach_%zu", i).data);
        ui.SetPointerCursor();
        ui.SetPadding(6, 0);
        if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
        if (ui.IsClicked()) remove = (int)i;
        ui.MediaText("font.ui", "x", AGENT_DIM);
      ui.End();
    ui.End();
    ui.InsertGap(0, 2);
  }
  if (remove >= 0) this->attachments.erase(this->attachments.begin() + remove);
}

// Stop in Send's place while the agent works; Send comes back beside it
// once there's something to queue.
static bool _AgentShowsStop(const AcpClient &agent)
{
  return agent.state == AcpState::PROMPTING || !agent.queued_prompt.empty();
}

static bool _AgentShowsSend(const AgentView &view, const AcpClient &agent)
{
  return !_AgentShowsStop(agent) || !view.prompt_input.buf.empty() || !view.attachments.empty();
}

void AgentView::DrawPromptRow(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width)
{
  // Prompt and its buttons, the panel's whole width. The hint gets shorter where
  // the box is too narrow for it. Straight in the panel: a card's padding is room too.
  bool send = _AgentShowsSend(*this, agent), stop = _AgentShowsStop(agent);
  F32 box_w = width + 24 - (send ? _AgentButtonWidth(*this, ui, "Send") + 6 : 0) -
              (stop ? _AgentButtonWidth(*this, ui, "Stop") + 6 : 0);
  F32 hint_w = box_w - 16;
  std::string placeholder;
  for (const char *hint : {"Ask the agent  (Shift+Enter: new line)", "Ask the agent (Shift+Enter: new line)"}) {
    if (placeholder.empty() && _AgentElementWidth(*this, ui, MD_PLAIN, hint) <= hint_w) placeholder = hint;
  }
  if (placeholder.empty()) placeholder = _AgentTruncate(ui, "font.ui", "Ask the agent", hint_w);
  ui.InsertGap(0, 6);
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    this->prompt_input.Render(ui, "agent_prompt", placeholder.c_str(), box_w, 8, window.scale);
    if (send) {
      ui.InsertGap(6, 0);
      if (_AgentButton(ui, "Send", "agent_send")) this->Submit(window);
    }
    if (stop) {
      ui.InsertGap(6, 0);
      // What was queued isn't sent after a Stop; it goes back in the box instead.
      if (_AgentButton(ui, "Stop", "agent_stop", AGENT_ERROR)) {
        if (!agent.queued_prompt.empty()) this->prompt_input.focused = true;
        this->UnqueuePrompt(agent);
        agent.Cancel();
      }
    }
  ui.End();
}

// An option chip shows only the value: the picker it opens names the choices.
// Long values are cut, down to CHIP_MIN_W, before a chip moves to "More".
static constexpr F32 CHIP_MAX_W = 140;
static constexpr F32 CHIP_MIN_W = 56;

// `text`, cut with an ellipsis to at most max_w as the layout measures it
// (_AgentTruncate measures with the drawing font, which can run narrower).
static std::string _AgentFitText(AgentView &view, UiBuilder &ui, const std::string &text, F32 max_w)
{
  if (_AgentElementWidth(view, ui, MD_PLAIN, text) <= max_w) return text;
  const char *ellipsis = "\xE2\x80\xA6"; // …
  size_t lo = 0, hi = text.size(); // the longest prefix that fits is in [lo, hi)
  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    while (mid > lo && ((U8)text[mid] & 0xC0) == 0x80) mid--; // not inside a UTF-8 sequence
    if (mid == lo) break;
    if (_AgentElementWidth(view, ui, MD_PLAIN, text.substr(0, mid) + ellipsis) <= max_w) lo = mid;
    else hi = mid;
  }
  return text.substr(0, lo) + ellipsis;
}

static std::string _AgentChipLabel(AgentView &view, UiBuilder &ui, const AcpConfigOption &option, F32 cap)
{
  return _AgentFitText(view, ui, option.ValueName(), cap) + " v";
}

// What a footer link takes: its label, padding, and the gap after it.
static F32 _AgentLinkWidth(AgentView &view, UiBuilder &ui, std::string_view label)
{
  return _AgentElementWidth(view, ui, MD_PLAIN, label) + 10 + 2;
}

// The footer's room for everything but the chips and the status text.
static F32 _AgentFooterFixedWidth(AgentView &view, UiBuilder &ui, const AcpClient &agent)
{
  F32 w = _AgentLinkWidth(view, ui, "+");
  std::string usage = _AgentUsageShort(agent);
  if (!usage.empty()) w += _AgentLinkWidth(view, ui, usage);
  return w + 4;
}

size_t AgentView::FittingChips(UiBuilder &ui, const AcpClient &agent, F32 width)
{
  F32 room = width + 24 - _AgentFooterFixedWidth(*this, ui, agent);
  F32 extra = _AgentLinkWidth(*this, ui, " v"); // a chip's arrow, padding and gap
  this->chip_cap = CHIP_MAX_W;
  // The most chips that fit, the first ones first: the widest values are cut
  // to a common width (the rest keep theirs) when that leaves them CHIP_MIN_W.
  for (size_t count = agent.config_options.size(); count > 0; count--) {
    std::vector<F32> widths;
    for (size_t i = 0; i < count; i++) {
      widths.push_back(Math::Min(_AgentElementWidth(*this, ui, MD_PLAIN, agent.config_options[i].ValueName()), CHIP_MAX_W));
    }
    std::sort(widths.begin(), widths.end());
    F32 left = room - extra * count;
    F32 cap = CHIP_MAX_W;
    for (size_t i = 0; i < count; i++) {
      if (widths[i] * (count - i) > left) {
        cap = left / (count - i);
        break;
      }
      left -= widths[i];
    }
    if (cap >= CHIP_MIN_W) {
      this->chip_cap = cap;
      return count;
    }
  }
  return 0;
}

void AgentView::DrawFooter(UiBuilder &ui, AcpClient &agent, F32 width)
{
  auto toggle_picker = [this](int picker) {
    this->open_picker = this->open_picker == picker ? PICKER_NONE : picker;
    this->picker_below = true;
  };
  std::string status;
  Rgba status_color = AGENT_DIM;
  switch (agent.state) {
  case AcpState::STARTING:
  case AcpState::CREATING_SESSION: status = "Starting..."; break;
  case AcpState::LOADING: status = "Opening..."; break;
  case AcpState::PROMPTING:
    status = agent.permissions.empty() ? "Working..." : "Waiting for you";
    status_color = AGENT_RUNNING;
    break;
  default: break;
  }
  // The status gets what the chips leave, or is left out.
  F32 room = width + 24 - _AgentFooterFixedWidth(*this, ui, agent);
  size_t chips = Math::Min(this->chips_shown, agent.config_options.size());
  for (size_t i = 0; i < chips; i++) room -= _AgentLinkWidth(*this, ui, _AgentChipLabel(*this, ui, agent.config_options[i], this->chip_cap));
  if (!status.empty() && _AgentElementWidth(*this, ui, MD_PLAIN, status) + 6 > room) status.clear();

  ui.InsertGap(0, 4);
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.SetAlign(0, 0.5f);
    if (_AgentLink(ui, "+", "agent_attach", this->open_picker == PICKER_ATTACH ? AGENT_LINK : AGENT_TEXT)) {
      toggle_picker(PICKER_ATTACH);
    }
    ui.InsertGap(2, 0);
    for (size_t i = 0; i < chips; i++) {
      const AcpConfigOption &option = agent.config_options[i];
      if (_AgentLink(ui, _AgentChipLabel(*this, ui, option, this->chip_cap), TempStringBuf::Fmt("agent_option_%zu", i).data,
                     this->open_picker == (int)i ? AGENT_LINK : AGENT_DIM)) {
        toggle_picker((int)i);
      }
      ui.InsertGap(2, 0);
    }
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.End();
    if (!status.empty()) {
      ui.MediaText("font.ui", status, status_color);
      ui.InsertGap(6, 0);
    }
    // Context fill and cost; click for the breakdown.
    std::string usage = _AgentUsageShort(agent);
    if (!usage.empty()) {
      Rgba color = this->open_picker == PICKER_USAGE ? AGENT_LINK : agent.usage.Any() ? _AgentUsageColor(agent.usage) : AGENT_DIM;
      if (_AgentLink(ui, usage, "agent_usage", color)) toggle_picker(PICKER_USAGE);
    }
  ui.End();
}
