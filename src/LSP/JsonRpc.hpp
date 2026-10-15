#pragma once

#include "Basics/MsgQue.hpp"
#include "LSP/JsonWriter.hpp"
#include "cJSON.h"
#include "Basics/RefCnt.hpp"
#include <functional>
#include <atomic>
#include <string>
#include <algorithm>
#include <deque>
#include <mutex>

struct JsonDocument
{
  cJSON *root = nullptr;
  JsonDocument(cJSON *r = nullptr) : root(r) {}
  ~JsonDocument() {
    if (root) {
      cJSON_Delete(root);
    }
  }
  // Prevent copy
  JsonDocument(const JsonDocument&) = delete;
  JsonDocument& operator=(const JsonDocument&) = delete;
  // Allow move
  JsonDocument(JsonDocument&& other) noexcept : root(other.root) { other.root = nullptr; }
  JsonDocument& operator=(JsonDocument&& other) noexcept {
    if (this != &other) {
      if (root) cJSON_Delete(root);
      root = other.root;
      other.root = nullptr;
    }
    return *this;
  }
};

struct JsonRpcMsg
{
  enum class Kind {
    REQUEST,
    NOTIFICATION,
    RESPONSE
  };

  Kind kind=JsonRpcMsg::Kind::REQUEST;
  std::string method;
  RefCnt<JsonDocument> doc;
  cJSON *json   = nullptr; // The full JSON object (points to doc->root)
  cJSON *params = nullptr;
  cJSON *error  = nullptr;
  cJSON *id     = nullptr; // REQUEST from the other side: what Respond() echoes back
  UZ request_id = 0;       // RESPONSE: the id of our request it answers; 0 if unknown

  inline
  JsonRpcMsg() {};
};

struct JsonRpcId
{
  UZ id;
  std::string method;
};

struct JsonRpcPendingMsg
{
  std::string method; /* mostly for debug purposes */
  std::string message;
};

// How messages are delimited on the pipe: LSP and DAP put a Content-Length
// header before each one, ACP (and MCP over stdio) write one per line.
enum class JsonRpcFraming
{
  CONTENT_LENGTH,
  NEWLINE
};

// Owned jointly by the JsonRpc and its I/O thread (RefCnt): whichever lets go
// last frees it, so neither has to outlive the other.
struct JsonRpcShared
{
  std::atomic<bool> is_thread_alive;
  std::atomic<bool> should_stop{false}; // the JsonRpc is gone: end the thread
  std::atomic<bool> is_command_valid;
  std::atomic<bool> has_exited{false}; // the process ended (crashed, or quit on its own)
  JsonRpcFraming framing = JsonRpcFraming::CONTENT_LENGTH;
  MsgQue msg_in;
  MsgQue msg_out;
  std::vector<std::string> args; // Arguments for the process
  std::string cwd; // empty: inherit ours

  // What the process wrote to stderr, split into lines. Filled by the I/O thread,
  // bounded so a chatty process can't grow it: a line is cut at STDERR_MAX_LINE
  // bytes and only the newest STDERR_MAX_LINES are kept (older ones are counted
  // in stderr_dropped).
  static constexpr UZ STDERR_MAX_LINE = 2000;
  static constexpr UZ STDERR_MAX_LINES = 200;
  std::mutex stderr_mux;
  std::deque<std::string> stderr_lines;
  UZ stderr_dropped = 0;
  std::string stderr_partial; // the unfinished last line
  bool stderr_skipping = false; // past STDERR_MAX_LINE in the current line

  // Takes bytes as they arrive from the pipe; a line is complete at its '\n'.
  auto PushStderr(std::string_view bytes) -> void;
  // Moves the collected lines out (oldest first) and returns how many were dropped
  // before them since the last call.
  auto TakeStderr(std::vector<std::string> &lines) -> UZ;
};

struct JsonRpc
{
  RefCnt<JsonRpcShared> shared;
  UZ id_last = 0;
  SDL_Thread *thread = nullptr;
  std::vector<JsonRpcId> ids; // For tracking requests
  std::vector<JsonRpcPendingMsg> pending;
  bool is_locked = false;
  // Seen by Recv with each received message body before it's parsed; true
  // consumes it (Recv moves on to the next). For relaying answers to
  // requests this JsonRpc didn't make itself, which Recv would reject as
  // an unknown id. Runs on the caller's thread.
  std::function<bool(std::string_view body)> raw_tap;

  // Empty args start no process: messages queue up in shared->msg_in and
  // replies can be fed through shared->msg_out, which is how tests drive it.
  JsonRpc(std::vector<std::string> args, JsonRpcFraming framing = JsonRpcFraming::CONTENT_LENGTH,
          std::string cwd = "");
  ~JsonRpc();

  JsonRpc(const JsonRpc &) = delete;
  JsonRpc &operator=(const JsonRpc &) = delete;

  inline
  JsonRpc &operator=(JsonRpc &&other) noexcept
  {
    if (this == &other) {
      return *this; // Handle self-move
    }

    this->shared = std::move(other.shared);
    this->id_last = other.id_last;
    this->thread = other.thread;
    this->ids = std::move(other.ids);
    this->pending = std::move(other.pending);
    this->is_locked = other.is_locked;
    other.thread = nullptr;
    return *this;
  }

  inline
  JsonRpc(JsonRpc &&other) noexcept
    : shared(std::move(other.shared)),
      id_last(other.id_last),
      thread(other.thread),
      ids(std::move(other.ids)),
      pending(std::move(other.pending)),
      is_locked(other.is_locked)
  {
    if (this == &other) {
      return; // Handle self-move
    }
    other.thread = nullptr;
  }

  auto Lock() -> void;
  auto Unlock() -> void;

  // Returns a REQUEST's id (what its response comes back with), else 0.
  auto Send(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> UZ;
  auto SendNow(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> void;
  auto Recv(JsonRpcMsg &req) -> bool;
  // A message body as is, for protocols that frame like LSP but aren't JSON-RPC
  // (DAP): sent right away, framed; received as the next whole body, if any.
  auto SendRaw(std::string_view json) -> void;
  auto RecvRaw(std::string &json) -> bool;
  // Answers a REQUEST the other side sent (req.id); an empty writer sends {}.
  auto Respond(const cJSON *id, JsonWriter &result) -> void;
  // Answers with `result`, which it takes over; nullptr sends null.
  auto RespondJson(const cJSON *id, cJSON *result) -> void;
  auto RespondError(const cJSON *id, int code, std::string_view message) -> void;
  // The request id the next Send(REQUEST, ...) will use.
  auto NextId() const -> UZ { return id_last + 1; }
  auto HasExited() const -> bool { return shared && shared->has_exited; }
};
