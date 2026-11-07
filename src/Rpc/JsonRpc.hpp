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
  // A RESPONSE is the reply to one of our requests: its result (params), its
  // error, or timed_out. A request that got no answer before its deadline (see
  // JsonRpc::timeout_for) comes back once as a RESPONSE with timed_out set and
  // an error of code JSONRPC_REQUEST_TIMED_OUT, so it takes the error path.
  bool timed_out = false;

  inline
  JsonRpcMsg() {};
};

// The error code of the reply JsonRpc makes up for a request that timed out
// (in JSON-RPC's range for implementation-defined server errors).
static constexpr int JSONRPC_REQUEST_TIMED_OUT = -32001;

// How long a request may wait for its answer, in milliseconds, by method;
// 0: as long as it takes. Each protocol client sets its own (LspClient and
// AcpClient), since only it knows which of its requests can run long.
using JsonRpcTimeoutPolicy = std::function<U64(std::string_view method)>;

// A request of ours waiting for its answer: the pending-request table.
struct JsonRpcId
{
  UZ id;
  std::string method;
  U64 timeout_ms = 0; // from timeout_for when it was made; 0: none
  // When it times out (JsonRpc::Now() time); 0: no deadline yet. The clock
  // starts when the request is written to the pipe, not while Lock() holds it
  // back, so requests queued behind a slow initialize don't time out.
  U64 deadline = 0;
};

struct JsonRpcPendingMsg
{
  std::string method; /* mostly for debug purposes */
  std::string message;
  UZ request_id = 0; // a REQUEST's id: its deadline starts when it's flushed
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
  std::atomic<bool> thread_done{false}; // the I/O thread has ended its process and is returning
  std::atomic<bool> is_command_valid;
  std::atomic<bool> has_exited{false}; // the process ended (crashed, or quit on its own)
  // How it ended, once has_exited (set before it): its exit code, or minus
  // the signal that killed it (SDL_WaitProcess's convention).
  std::atomic<int> exit_code{0};
  JsonRpcFraming framing = JsonRpcFraming::CONTENT_LENGTH;
  MsgQue msg_in;
  MsgQue msg_out;
  RefCnt<std::vector<std::string>> args; // Arguments for the process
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
  // Request timeouts. Unset: no request times out. Read when a request is made.
  JsonRpcTimeoutPolicy timeout_for;
  // Milliseconds, for deadlines; unset: SDL_GetTicks. Tests set their own.
  std::function<U64()> clock;
  // Requests that timed out, newest last, so a late answer to one is dropped
  // quietly instead of being taken for a stranger's. Bounded.
  static constexpr UZ TIMED_OUT_KEPT = 256;
  std::deque<UZ> timed_out_ids;

  // Empty args start no process: messages queue up in shared->msg_in and
  // replies can be fed through shared->msg_out, which is how tests drive it.
  JsonRpc(RefCnt<std::vector<std::string>> args, JsonRpcFraming framing = JsonRpcFraming::CONTENT_LENGTH,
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

    this->_Shutdown(); // our own I/O thread, before taking over other's
    this->shared = std::move(other.shared);
    this->id_last = other.id_last;
    this->thread = other.thread;
    this->ids = std::move(other.ids);
    this->pending = std::move(other.pending);
    this->is_locked = other.is_locked;
    this->raw_tap = std::move(other.raw_tap);
    this->timeout_for = std::move(other.timeout_for);
    this->clock = std::move(other.clock);
    this->timed_out_ids = std::move(other.timed_out_ids);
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
      is_locked(other.is_locked),
      raw_tap(std::move(other.raw_tap)),
      timeout_for(std::move(other.timeout_for)),
      clock(std::move(other.clock)),
      timed_out_ids(std::move(other.timed_out_ids))
  {
    if (this == &other) {
      return; // Handle self-move
    }
    other.thread = nullptr;
  }

  auto Lock() -> void;
  auto Unlock() -> void;
  // Stops the I/O thread and its process (what the destructor does).
  auto _Shutdown() -> void;

  // Returns a REQUEST's id (what its response comes back with), else 0. Send,
  // SendNow and Respond take the writer's tree as the params/result, leaving
  // the writer empty.
  auto Send(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> UZ;
  auto SendNow(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> void;
  // The next message from the other side. When none is waiting, the next
  // request past its deadline instead: it leaves the table and comes back as
  // a RESPONSE with timed_out set, once (a late answer to it is dropped). So
  // deadlines are checked wherever a client already polls Recv.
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
  // The time deadlines are measured in (clock, else SDL_GetTicks), in ms.
  auto Now() const -> U64;
  auto HasExited() const -> bool { return shared && shared->has_exited; }
  // See JsonRpcShared::exit_code; 0 until HasExited.
  auto ExitCode() const -> int { return shared ? shared->exit_code.load() : 0; }
};
