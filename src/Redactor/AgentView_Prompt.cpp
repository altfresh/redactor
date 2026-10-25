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

// Status: what the agent is doing, or why it stopped. True when Restart was
// clicked and the agent replaced (the caller stops drawing it this frame).
bool AgentView::DrawStatus(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width)
{
  bool can_stop = agent.state == AcpState::PROMPTING || !agent.queued_prompt.empty();
  bool can_restart = !can_stop && (agent.state == AcpState::FAILED || agent.state == AcpState::EXITED);
  // The text wraps beside the button rather than run under it. The row is
  // straight in the panel, not in a card, so it has the cards' padding too.
  F32 text_w = width + 24 - (can_stop ? _AgentButtonWidth(*this, ui, "Stop") + 6
                        : can_restart ? _AgentButtonWidth(*this, ui, "Restart") + 6 : 0);
  // A single word ("Working...") too long for the room is cut, not split.
  auto put_status = [&](const char *text, Rgba color) {
    if (strchr(text, ' ')) _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-104, text, text_w), color);
    else ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", text, text_w), color);
  };
  ui.InsertGap(0, 6);
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      switch (agent.state) {
      case AcpState::STARTING:
      case AcpState::CREATING_SESSION:
        put_status("Starting...", AGENT_DIM);
        break;
      case AcpState::PROMPTING:
        put_status(agent.permissions.empty() ? "Working..." : "Waiting for you", AGENT_RUNNING);
        break;
      case AcpState::LOADING:
        put_status("Opening the session...", AGENT_DIM);
        break;
      case AcpState::READY:
        break;
      case AcpState::FAILED:
      case AcpState::EXITED:
        _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-102, agent.status, text_w), AGENT_ERROR);
        break;
      }
    ui.End();
    if (can_stop || can_restart) ui.InsertGap(6, 0);
    if (can_stop) {
      // What was queued isn't sent after a Stop; it goes back in the box instead.
      if (_AgentButton(ui, "Stop", "agent_stop", AGENT_ERROR)) {
        if (!agent.queued_prompt.empty()) this->prompt_input.focused = true;
        this->UnqueuePrompt(agent);
        agent.Cancel();
      }
    } else if (can_restart) {
      if (_AgentButton(ui, "Restart", "agent_restart")) {
        this->resume_session = agent.session_id;
        this->auto_restarts = 0;
        StartAgent(window);
        ui.End();
        return true;
      }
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
  std::vector<size_t> files = matches.empty() ? this->MentionMatches(window, agent) : std::vector<size_t>();
  if (matches.empty() && files.empty()) this->popup_rows.clear();
  if (!matches.empty()) {
    ui.InsertGap(0, 6);
    _AgentPutCommandPopup(*this, window, ui, agent, matches, width);
  } else if (!files.empty()) {
    ui.InsertGap(0, 6);
    _AgentPutFilePopup(*this, window, ui, agent, files, width);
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
  // What goes with the prompt: attached files and selections, and buttons to add them.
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
  {
    ClaudeSelectionInfo selection = GetClaudeSelectionInfo(window);
    bool has_selection = selection.has_file && !selection.text.empty();
    // Straight in the panel: the room a card's padding would take is theirs.
    int clicked = _AgentButtonRows(*this, ui, {{"Add file", "agent_add_file", selection.has_file ? AGENT_TEXT : AGENT_DIM},
                                               {"Add selection", "agent_add_selection", has_selection ? AGENT_TEXT : AGENT_DIM}},
                                   width + 24);
    if (clicked == 0) this->AddCurrentFile(window);
    if (clicked == 1) this->AddSelection(window);
  }
}

void AgentView::DrawPromptRow(RedactorWindow &window, UiBuilder &ui)
{
  // Prompt.
  ui.InsertGap(0, 6);
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    // The hint gets shorter where the box is too narrow for it (the default
    // width only just fits the first). Its room: the panel less its padding,
    // the Send button and the gap before it, and the box's own padding.
    F32 hint_w = window.layout.sidebar_width - 20 - _AgentButtonWidth(*this, ui, "Send") - 6 - 16;
    std::string placeholder;
    for (const char *hint : {"Ask the agent  (Shift+Enter: new line)", "Ask the agent (Shift+Enter: new line)"}) {
      if (placeholder.empty() && _AgentElementWidth(*this, ui, MD_PLAIN, hint) <= hint_w) placeholder = hint;
    }
    if (placeholder.empty()) placeholder = _AgentTruncate(ui, "font.ui", "Ask the agent", hint_w);
    // Wrap width: the panel, less its padding and the Send button.
    this->prompt_input.Render(ui, "agent_prompt", placeholder.c_str(),
                              window.layout.sidebar_width - 20 - 70, 8, window.scale);
    ui.InsertGap(6, 0);
    if (_AgentButton(ui, "Send", "agent_send")) this->Submit(window);
  ui.End();
}
