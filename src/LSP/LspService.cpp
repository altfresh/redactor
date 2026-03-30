#include "LspService.hpp"
#include "Basics/EventBus.hpp"
#include "Redactor/Events.hpp"
#include <unordered_map>
#include "Basics/FS.hpp"

auto _LspServiceLaunchOrGet(LspService &service, const LspLaunch &launch) -> LspClient*
{
  auto it = service._clients.find(launch.name);
  if (it != service._clients.end()) {
    return it->second.get(); // Return existing client
  }

  // Create a new client if it doesn't exist
  service._clients.emplace(launch.name, std::make_unique<LspClient>(std::move(LspClient(launch.args))));
  return service._clients.at(launch.name).get();
}

LspService::LspService(std::vector<LspLaunch> launch) : _launch(launch)
{
  EventBus::Instance().Subscribe<FileOpened>([this](const void *e) {
    auto &ev = *static_cast<const FileOpened*>(e);
    if (LspClient *client = GetClient(ev.path)) {
      client->SendOpenFile({ev.path, ev.content});
    }
  });

  EventBus::Instance().Subscribe<FileClosed>([this](const void *e) {
    auto &ev = *static_cast<const FileClosed*>(e);
    if (LspClient *client = GetClient(ev.path)) {
      client->SendCloseFile({ev.path, ""});
    }
  });

  EventBus::Instance().Subscribe<FileSaved>([this](const void *e) {
    auto &ev = *static_cast<const FileSaved*>(e);
    if (LspClient *client = GetClient(ev.path)) {
      client->file_version = 0;
      client->SendOpenFile({ev.path, ""});
    }
  });

  EventBus::Instance().Subscribe<TextChanged>([this](const void *e) {
    auto &ev = *static_cast<const TextChanged*>(e);
    if (LspClient *client = GetClient(ev.path)) {
      client->SendChangeFile({ev.path, ""});
    }
  });

  EventBus::Instance().Subscribe<CursorMoved>([this](const void *e) {
    // Cursor movement can trigger context-sensitive completions
  });

  EventBus::Instance().Subscribe<CompletionRequested>([this](const void *e) {
    auto &ev = *static_cast<const CompletionRequested*>(e);
    if (LspClient *client = GetClient(ev.path)) {
      client->SendReqComplete({
        .text_document_uri = ev.path,
        .cursor_line = ev.line,
        .cursor_column = ev.col
      });
    }
  });
}

LspService::~LspService()
{
  EventBus::Instance().UnsubscribeAll<FileOpened>();
  EventBus::Instance().UnsubscribeAll<FileClosed>();
  EventBus::Instance().UnsubscribeAll<FileSaved>();
  EventBus::Instance().UnsubscribeAll<TextChanged>();
  EventBus::Instance().UnsubscribeAll<CursorMoved>();
  EventBus::Instance().UnsubscribeAll<CompletionRequested>();
}

auto LspService::GetClient(const std::string &path) -> LspClient*
{
  auto ext = FS::GetExtension(path);
  if (ext.empty()) {
    return nullptr; // No extension found
  }

  for (const auto &launch : this->_launch) {
    if (launch.lang_ids.contains(ext)) {
      // If the extension matches, we can return the client
      auto client = _LspServiceLaunchOrGet(*this, launch);
      client->language_id = launch.lang_ids.at(ext);
      return client;
    }
  }

  return nullptr;
}
