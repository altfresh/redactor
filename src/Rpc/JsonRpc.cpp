#include "JsonRpc.hpp"
#include "Basics/ScratchArena.hpp"
#include "Basics/MsgQue.hpp"
#include "Basics/Defer.hpp"
#include "Basics/Owned.hpp"
#include "Doctor/Doctor.hpp"
#include "LSP/JsonReader.hpp"
#include "LSP/JsonWriter.hpp"
#include "SDL3/SDL_iostream.h"
#include "SDL3/SDL_thread.h"
#include "Basics/Box.hpp"
#include "SDL3/SDL_timer.h"
#include "SDL3/SDL_process.h"
#include "cJSON.h"
#include <string>

Doctor::LogContext _RPCAt()
{
  return Doctor::At("_RPC");
}



struct JsonRpcHdr
{
  UZ content_length;
};

// What a server may send. Its numbers are its own to choose, so they are
// held to these: a Content-Length of 10^11 would otherwise be allocated in
// one go and the bad_alloc would end the editor. The largest real messages
// (a huge file's semantic tokens, a workspace's symbols) are tens of MiB.
static constexpr UZ kJsonRpcMaxHeader = 64 * 1024;
static constexpr UZ kJsonRpcMaxMessage = 256 * 1024 * 1024;

// How a read went: a message, nothing yet (or the stream ended), or a server
// that broke the framing, after which its stream can't be followed.
enum class JsonRpcRead { GOT, NONE, BROKEN };

static auto _DupString(ScratchArena &arena, std::string_view str) -> char *
{
  char *copy = (char*)arena.Alloc(str.size() + 1);
  if (copy) {
    memcpy(copy, str.data(), str.size());
    copy[str.size()] = '\0';
  }

  return copy;
}

/* converts to array of chars, no length, it should end with a nullptr sentinel */
static auto _VectorToCStrParams(ScratchArena &arena, const std::vector<std::string> &vec) -> char**
{
  char **params = (char**)arena.Alloc(sizeof(char*) * (vec.size() + 1));
  for (UZ i = 0; i < vec.size(); i++) {
    params[i] = _DupString(arena, vec[i]);
  }
  params[vec.size()] = nullptr;
  return params;
}

static auto JsonRpcFmtPayload(JsonRpcFraming framing, std::string data) -> std::string
{
  if (framing == JsonRpcFraming::NEWLINE) {
    // cJSON escapes newlines inside strings, so the message is one line.
    data += '\n';
    return data;
  }
  std::string header = "Content-Length: " + std::to_string(data.size()) + "\r\n\r\n";
  return data.insert(0, header);
}

// Reads up to and including `chk`, at most `max` bytes. NONE when nothing is
// there yet or the stream ended, BROKEN when `max` came first.
[[nodiscard]]
static auto IoReadUntil(SDL_IOStream *stream, ConstCStr chk, std::vector<U8> &buf, UZ max) -> JsonRpcRead
{
  buf.clear();

  UZ chk_i = 0;
  // Matches one more byte. On a mismatch the byte may still start `chk`
  // ("\r\r\n\r\n"); neither "\r\n\r\n" nor "\n" overlaps itself otherwise.
  auto step = [&](U8 byte) {
    buf.push_back(byte);
    if ((U8)chk[chk_i] == byte) chk_i++;
    else chk_i = ((U8)chk[0] == byte) ? 1 : 0;
  };

  if (chk[chk_i]) {
    U8 byte;
    if (SDL_ReadU8(stream, &byte)==0) {
      return JsonRpcRead::NONE;
    }
    step(byte);
  }

  while (chk[chk_i]) {
    if (buf.size() >= max) return JsonRpcRead::BROKEN;
    SDL_Delay(1);
    U8 byte;
    while (chk[chk_i] && buf.size() < max && SDL_ReadU8(stream, &byte)!=0) {
      step(byte);
    }

    if (chk[chk_i] && SDL_GetIOStatus(stream) == SDL_IO_STATUS_EOF) {
      return JsonRpcRead::NONE;
    }
  }

  return JsonRpcRead::GOT;
}

[[nodiscard]]
static auto IoReadN(SDL_IOStream *stream, std::vector<U8> &buf, UZ n) -> bool
{
  // Grown as bytes arrive, not to `n` up front: what a message takes in
  // memory follows what the server really sent.
  static constexpr UZ kChunk = 1 << 20;
  buf.clear();
  UZ total_read = 0;

  while (total_read < n) {
    if (buf.size() == total_read) buf.resize(std::min(n, total_read + kChunk));
    size_t read_bytes = SDL_ReadIO(stream, buf.data() + total_read, buf.size() - total_read);
    if (read_bytes > 0) {
      total_read += read_bytes;
    } else {
      SDL_IOStatus status = SDL_GetIOStatus(stream);
      if (status == SDL_IO_STATUS_EOF || status == SDL_IO_STATUS_ERROR) {
        return false;
      }
      SDL_Delay(1);
    }
  }

  return true;
}

[[nodiscard]]
static auto JsonRpcHdrParse(const std::vector<U8> &hdr, JsonRpcHdr &header) -> bool
{
  header = {};
  std::string_view hdr_view((const char*)hdr.data(), hdr.size());

  size_t pos = 0;
  while (pos < hdr_view.size()) {
    size_t line_end = hdr_view.find("\r\n", pos);
    size_t next_pos = (line_end == std::string_view::npos) ? hdr_view.size() : line_end + 2;
    if (line_end == std::string_view::npos) {
      line_end = hdr_view.find('\n', pos);
      next_pos = (line_end == std::string_view::npos) ? hdr_view.size() : line_end + 1;
    }
    if (line_end == std::string_view::npos) {
      line_end = hdr_view.size();
    }

    std::string_view line = hdr_view.substr(pos, line_end - pos);
    pos = next_pos;

    size_t colon = line.find(':');
    if (colon != std::string_view::npos) {
      std::string_view key = line.substr(0, colon);
      std::string_view val = line.substr(colon + 1);

      while (!key.empty() && (key.front() == ' ' || key.front() == '\t')) key.remove_prefix(1);
      while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.remove_suffix(1);

      // Case-insensitive check for "content-length"
      if (key.size() == 14) {
        auto to_lower = [](char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; };
        bool match = true;
        const char *target = "content-length";
        for (size_t i = 0; i < 14; i++) {
          if (to_lower(key[i]) != target[i]) {
            match = false;
            break;
          }
        }
        if (match) {
          while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.remove_prefix(1);
          while (!val.empty() && (val.back() == ' ' || val.back() == '\t')) val.remove_suffix(1);

          // Digits only: strtoull would take "-1" as 2^64-1.
          if (val.empty() || val.size() > 10) return false;
          U64 len = 0;
          for (char c : val) {
            if (c < '0' || c > '9') return false;
            len = len * 10 + (U64)(c - '0');
          }
          if (len > kJsonRpcMaxMessage) return false;
          header.content_length = (UZ)len;
          return true;
        }
      }
    }
  }

  return false;
}

static inline
auto JsonRpcReadPacket(SDL_IOStream *stream, JsonRpcHdr &header, std::vector<U8> &data) -> JsonRpcRead
{
  data.clear();

  std::vector<U8> header_data;
  JsonRpcRead got = IoReadUntil(stream, "\r\n\r\n", header_data, kJsonRpcMaxHeader);
  if (got == JsonRpcRead::BROKEN) {
    _RPCAt().Error("JsonRpc: header longer than %d bytes", (int)kJsonRpcMaxHeader);
    return got;
  }
  if (got == JsonRpcRead::NONE) {
    if (header_data.size() > 0) {
      _RPCAt().Error("JsonRpc: IO Error: %d '%.*s' %s",
        (int)header_data.size(),
        (int)std::min<UZ>(header_data.size(), 200),
        header_data.data(),
        SDL_GetError());
    }
    return got;
  }

  if (!JsonRpcHdrParse(header_data, header)) {
    _RPCAt().Error("JsonRpc: no usable Content-Length (at most %d bytes)", (int)kJsonRpcMaxMessage);
    return JsonRpcRead::BROKEN;
  }

  if (!IoReadN(stream, data, header.content_length)) {
    _RPCAt().Error("JsonRpc: IO error: %s", SDL_GetError());
    return JsonRpcRead::NONE;
  }

  return JsonRpcRead::GOT;
}

// One message per line; blank lines between messages are skipped.
static inline
auto JsonRpcReadLine(SDL_IOStream *stream, std::vector<U8> &data) -> JsonRpcRead
{
  for (;;) {
    JsonRpcRead got = IoReadUntil(stream, "\n", data, kJsonRpcMaxMessage);
    if (got == JsonRpcRead::BROKEN) {
      _RPCAt().Error("JsonRpc: line longer than %d bytes", (int)kJsonRpcMaxMessage);
    }
    if (got != JsonRpcRead::GOT) return got;
    while (!data.empty() && (data.back() == '\n' || data.back() == '\r')) {
      data.pop_back();
    }
    if (!data.empty()) {
      return JsonRpcRead::GOT;
    }
  }
}

static inline
auto JsonRpcReadMessage(SDL_IOStream *stream, JsonRpcFraming framing, std::vector<U8> &data) -> JsonRpcRead
{
  if (framing == JsonRpcFraming::NEWLINE) {
    return JsonRpcReadLine(stream, data);
  }
  JsonRpcHdr hdr;
  return JsonRpcReadPacket(stream, hdr, data);
}

auto JsonRpcShared::PushStderr(std::string_view bytes) -> void
{
  std::lock_guard<std::mutex> lock(this->stderr_mux);
  auto finish_line = [this]() {
    while (!this->stderr_partial.empty() && this->stderr_partial.back() == '\r') {
      this->stderr_partial.pop_back();
    }
    if (this->stderr_skipping) {
      this->stderr_partial += "...";
    }
    if (!this->stderr_partial.empty()) {
      if (this->stderr_lines.size() >= STDERR_MAX_LINES) {
        this->stderr_lines.pop_front();
        this->stderr_dropped++;
      }
      this->stderr_lines.push_back(std::move(this->stderr_partial));
    }
    this->stderr_partial.clear();
    this->stderr_skipping = false;
  };
  for (char c : bytes) {
    if (c == '\n') {
      finish_line();
    } else if (this->stderr_partial.size() < STDERR_MAX_LINE) {
      this->stderr_partial += c;
    } else {
      this->stderr_skipping = true;
    }
  }
}

auto JsonRpcShared::TakeStderr(std::vector<std::string> &lines) -> UZ
{
  std::lock_guard<std::mutex> lock(this->stderr_mux);
  for (std::string &line : this->stderr_lines) {
    lines.push_back(std::move(line));
  }
  this->stderr_lines.clear();
  UZ dropped = this->stderr_dropped;
  this->stderr_dropped = 0;
  return dropped;
}

#ifndef REDACTOR_WEB
// Kills the process if it's still running and waits for it to exit (SDL_DestroyProcess
// doesn't), so it isn't left a zombie until we quit, then frees it.
static void JsonRpcEndProcess(SDL_Process *proc)
{
  SDL_KillProcess(proc, true);
  SDL_WaitProcess(proc, true, nullptr);
  SDL_DestroyProcess(proc);
}

static auto JsonRpcThreadHandler(void *data) -> int
{
  // This thread's reference to the shared state, dropped on every way out.
  Box<RefCnt<JsonRpcShared>> owner((RefCnt<JsonRpcShared> *)data);
  JsonRpcShared *rpc = owner->get();
  // Last thing before letting go of `shared`: after the process is gone (see ~JsonRpc).
  Defer mark_done([&] { rpc->thread_done = true; });
#ifdef __EMSCRIPTEN__
  rpc->is_thread_alive = false;
  rpc->is_command_valid = false;
  _RPCAt().Info("JsonRpc: Disabled in WebAssembly environment");
  return 0;
#else
  ScratchArena arena(1<<16);
  Owned<SDL_PropertiesID, SDL_DestroyProperties, 0> propid(SDL_CreateProperties());

  {
    static const std::vector<std::string> empty_args;
    const std::vector<std::string> &v = rpc->args ? *rpc->args : empty_args;
    char **args = _VectorToCStrParams(arena, v);
    SDL_SetPointerProperty(propid, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
    if (!rpc->cwd.empty()) {
      SDL_SetStringProperty(propid, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, rpc->cwd.c_str());
    }
    SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
  }

  SDL_Process *proc = SDL_CreateProcessWithProperties(propid);
  if (proc == nullptr) {
    rpc->is_thread_alive = false;
    rpc->is_command_valid = false;
    rpc->has_exited = true; // never started: as good as ended, for whoever waits on it
    _RPCAt().Error("Can't create IO process: %s", SDL_GetError());
    return 1;
  }
  Defer end_proc([&] { JsonRpcEndProcess(proc); });

  SDL_IOStream *in_stream = SDL_GetProcessInput(proc);
  if (in_stream == nullptr) {
    rpc->is_thread_alive = false;
    rpc->has_exited = true;
    _RPCAt().Error("Can't open IO in-stream: %s", SDL_GetError());
    return 1;
  }

  SDL_IOStream *out_stream = SDL_GetProcessOutput(proc);
  if (out_stream == nullptr) {
    rpc->is_thread_alive = false;
    rpc->has_exited = true;
    _RPCAt().Error("Can't open IO out-stream: %s", SDL_GetError());
    return 1;
  }

  // Not fatal if missing: the process just runs without anyone reading its stderr.
  SDL_IOStream *err_stream = (SDL_IOStream *)SDL_GetPointerProperty(
    SDL_GetProcessProperties(proc), SDL_PROP_PROCESS_STDERR_POINTER, nullptr);
  // Reads what's there on stderr, without waiting for more.
  auto drain_stderr = [&]() {
    if (!err_stream) return;
    char chunk[4096];
    for (;;) {
      UZ n = SDL_ReadIO(err_stream, chunk, sizeof(chunk));
      if (n == 0) break;
      rpc->PushStderr({chunk, n});
    }
  };

  _RPCAt().Info("JsonRpc: starting");

  while(!rpc->should_stop) {
    MsgQue::Packet packet;
    while (!rpc->should_stop && rpc->msg_in.Peek(packet)) {
      UZ bytes_written = 0;

      // A server that stops reading fills the pipe (NOT_READY): keep trying, but
      // not after the JsonRpc is gone.
      while (bytes_written < packet.size() && !rpc->should_stop) {
        bytes_written += SDL_WriteIO(in_stream, packet.data()+bytes_written, packet.size()-bytes_written);
        auto io_status = SDL_GetIOStatus(in_stream);
        if (io_status != SDL_IO_STATUS_READY && io_status != SDL_IO_STATUS_NOT_READY) {
          _RPCAt().Error("IO Error: (%d) %s", io_status, SDL_GetError());
          break;
        }
        SDL_Delay(1);
      }
    }

    drain_stderr();

    std::vector<U8> packet_data;
    JsonRpcRead got;
    while ((got = JsonRpcReadMessage(out_stream, rpc->framing, packet_data)) == JsonRpcRead::GOT) {
      rpc->msg_out.Send({packet_data.data(), packet_data.size()});
    }
    if (got == JsonRpcRead::BROKEN) {
      // Its stream can't be followed past this: stopped, and told as a crash.
      _RPCAt().Error("JsonRpc: the server broke the message framing; stopping it");
      drain_stderr();
      rpc->exit_code = -1;
      rpc->has_exited = true;
      break;
    }

    int exit_code = 0;
    if (!rpc->has_exited && SDL_WaitProcess(proc, false, &exit_code)) {
      // Its last words, before anyone is told it's gone: what it wrote
      // between the read above and its exit would be lost otherwise.
      while (JsonRpcReadMessage(out_stream, rpc->framing, packet_data) == JsonRpcRead::GOT) {
        rpc->msg_out.Send({packet_data.data(), packet_data.size()});
      }
      drain_stderr();
      rpc->exit_code = exit_code;
      rpc->has_exited = true;
      _RPCAt().Info("JsonRpc: process exited with code %d", exit_code);
    }

    SDL_Delay(1);
  }

  _RPCAt().Info("JsonRpc: ending");

  return 0;
#endif
}
#endif // !REDACTOR_WEB

static void JsonRpcRestartThread(JsonRpc &json_rpc)
{
#ifdef REDACTOR_WEB
  (void)json_rpc;
  return;
#else
  if (!json_rpc.shared->is_command_valid) {
    return;
  }
  if (json_rpc.shared->is_thread_alive) {
    return;
  }

  SDL_DetachThread(json_rpc.thread);
  _RPCAt().Info("JsonRpc: restarting thread");
  json_rpc.shared->is_thread_alive = true;
  json_rpc.shared->thread_done = false;
  RefCnt<JsonRpcShared> *thread_ref = Box<RefCnt<JsonRpcShared>>::Make(json_rpc.shared).Release();
  json_rpc.thread = SDL_CreateThread(JsonRpcThreadHandler, "JsonRpcThread", thread_ref);
  if (!json_rpc.thread) {
    Box<RefCnt<JsonRpcShared>> unused(thread_ref); // never reached the thread
  }
#endif
}

// A request is on its way: its timeout, if it has one, starts counting.
static void JsonRpcStartDeadline(JsonRpc &json_rpc, UZ request_id)
{
  if (request_id == 0) return;
  auto it = std::find_if(json_rpc.ids.begin(), json_rpc.ids.end(),
    [request_id](const JsonRpcId &rpc_id) { return rpc_id.id == request_id; });
  if (it != json_rpc.ids.end() && it->timeout_ms > 0) {
    it->deadline = json_rpc.Now() + it->timeout_ms;
  }
}

static inline
void JsonRpcFlush(JsonRpc &json_rpc)
{
  if (json_rpc.is_locked) {
    return; // don't flush if locked
  }

  JsonRpcRestartThread(json_rpc);
  for (auto &payload : json_rpc.pending) {
    MsgQue::PacketView packet = {(U8*)payload.message.data(), payload.message.size()};
    _RPCAt().Info("Sending: %s", payload.method.c_str());
    json_rpc.shared->msg_in.Send(packet);
    JsonRpcStartDeadline(json_rpc, payload.request_id);
  }
  json_rpc.pending.clear();
}

static auto JsonRpcFmtDuration(U64 ms) -> std::string
{
  if (ms >= 60'000 && ms % 60'000 == 0) return std::to_string(ms / 60'000) + " min";
  if (ms % 1000 == 0) return std::to_string(ms / 1000) + " s";
  return std::to_string(ms) + " ms";
}

// The next request past its deadline, oldest first, out of the table and into
// `req` as its reply (timed_out, with an error); false if none is due.
static auto JsonRpcTakeTimedOut(JsonRpc &json_rpc, JsonRpcMsg &req) -> bool
{
  U64 now = json_rpc.Now();
  auto due = std::find_if(json_rpc.ids.begin(), json_rpc.ids.end(),
    [now](const JsonRpcId &rpc_id) { return rpc_id.deadline != 0 && now >= rpc_id.deadline; });
  if (due == json_rpc.ids.end()) {
    return false;
  }

  std::string message = "No answer to " + due->method + " within " + JsonRpcFmtDuration(due->timeout_ms);
  _RPCAt().Error("JsonRpc: %s (request %zu); giving up on it", message.c_str(), due->id);

  cJSON *json = cJSON_CreateObject();
  cJSON_AddStringToObject(json, "jsonrpc", "2.0");
  cJSON_AddNumberToObject(json, "id", (double)due->id);
  cJSON *error = cJSON_AddObjectToObject(json, "error");
  cJSON_AddNumberToObject(error, "code", JSONRPC_REQUEST_TIMED_OUT);
  cJSON_AddStringToObject(error, "message", message.c_str());

  req.doc = RefCnt<JsonDocument>::Make(json);
  req.json = json;
  req.kind = JsonRpcMsg::Kind::RESPONSE;
  req.method = due->method;
  req.params = nullptr;
  req.error = error;
  req.id = nullptr;
  req.request_id = due->id;
  req.timed_out = true;

  json_rpc.timed_out_ids.push_back(due->id);
  while (json_rpc.timed_out_ids.size() > JsonRpc::TIMED_OUT_KEPT) {
    json_rpc.timed_out_ids.pop_front();
  }
  json_rpc.ids.erase(due);
  return true;
}

// An answer to a request that already timed out: forgets the id (one answer
// per request) and says so.
static auto JsonRpcIsLateAnswer(JsonRpc &json_rpc, UZ id) -> bool
{
  auto it = std::find(json_rpc.timed_out_ids.begin(), json_rpc.timed_out_ids.end(), id);
  if (it == json_rpc.timed_out_ids.end()) {
    return false;
  }
  json_rpc.timed_out_ids.erase(it);
  return true;
}

static inline
auto JsonRpcMakePacket(JsonRpc &json_rpc, JsonRpcMsg::Kind kind, std::string_view method, JsonWriter &writer) -> std::string
{
  JsonWriter rpc_info_writer;
  rpc_info_writer.BeginObject();
  rpc_info_writer.Key("jsonrpc").String("2.0");
  rpc_info_writer.Key("method").String(method);
  if (kind == JsonRpcMsg::Kind::REQUEST) {
    json_rpc.id_last++;
    U64 timeout_ms = json_rpc.timeout_for ? json_rpc.timeout_for(method) : 0;
    json_rpc.ids.push_back({json_rpc.id_last, std::string(method), timeout_ms, 0});
    rpc_info_writer.Key("id").Number((double)json_rpc.id_last);
  }
  if (!writer.IsEmpty()) {
    rpc_info_writer.Key("params").AnotherWriter(std::move(writer));
  }
  rpc_info_writer.EndObject();

  std::string payload = JsonRpcFmtPayload(json_rpc.shared->framing, rpc_info_writer.ToString());
  _RPCAt().Info("Packet payload: %s\n", payload.c_str());
  return payload;
}

JsonRpc::JsonRpc(RefCnt<std::vector<std::string>> args, JsonRpcFraming framing, std::string cwd)
{
  this->id_last = 0;
  this->shared = RefCnt<JsonRpcShared>::Make();
  this->shared->framing = framing;
  this->shared->cwd = std::move(cwd);
  this->shared->is_command_valid = args && !args->empty();
  this->shared->is_thread_alive = false;
  this->shared->args = std::move(args);
  JsonRpcRestartThread(*this);
}

JsonRpc::~JsonRpc()
{
  this->_Shutdown();
}

auto JsonRpc::_Shutdown() -> void
{
  // The I/O thread holds its own reference to `shared` and drops it when it
  // ends, so it's freed by whichever of us lets go last.
  if (this->shared) {
    this->shared->should_stop = true;
  }
  if (!this->thread) return;
  // The thread notices within a pass of its loop (a millisecond or two), kills
  // and reaps the process, and returns: wait for that, so the process is gone
  // when we are, even if the app quits next. A thread stuck mid-read on a
  // server that stalled is left to end on its own rather than hang the UI.
  Uint64 deadline = SDL_GetTicks() + 500;
  while (!this->shared->thread_done && SDL_GetTicks() < deadline) SDL_Delay(1);
  if (this->shared->thread_done) {
    SDL_WaitThread(this->thread, nullptr);
  } else {
    SDL_DetachThread(this->thread);
  }
  this->thread = nullptr;
}

auto JsonRpc::Send(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> UZ
{
  std::string packet = JsonRpcMakePacket(*this, kind, method, writer);
  UZ request_id = kind == JsonRpcMsg::Kind::REQUEST ? this->id_last : 0;
  this->pending.push_back({std::move(method), std::move(packet), request_id});
  JsonRpcFlush(*this);
  return request_id;
}

auto JsonRpc::SendNow(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> void
{
  JsonRpcRestartThread(*this);
  std::string payload = JsonRpcMakePacket(*this, kind, method, writer);
  MsgQue::PacketView packet = {(U8*)payload.data(), payload.size()};
  this->shared->msg_in.Send(packet);
  if (kind == JsonRpcMsg::Kind::REQUEST) {
    JsonRpcStartDeadline(*this, this->id_last);
  }
}

auto JsonRpc::Now() const -> U64
{
  return this->clock ? this->clock() : (U64)SDL_GetTicks();
}

auto JsonRpc::Lock() -> void
{
  this->is_locked = true;
}

auto JsonRpc::Unlock() -> void
{
  this->is_locked = false;
  JsonRpcFlush(*this);
}

auto JsonRpc::SendRaw(std::string_view json) -> void
{
  JsonRpcRestartThread(*this);
  std::string payload = JsonRpcFmtPayload(this->shared->framing, std::string(json));
  this->shared->msg_in.Send({(U8 *)payload.data(), payload.size()});
}

auto JsonRpc::RecvRaw(std::string &json) -> bool
{
  JsonRpcRestartThread(*this);
  MsgQue::Packet packet;
  if (!this->shared->msg_out.Peek(packet)) {
    return false;
  }
  json.assign((const char *)packet.data(), packet.size());
  return true;
}

auto JsonRpc::Recv(JsonRpcMsg &req) -> bool
{
  JsonRpcRestartThread(*this);

  for (;;) {
    cJSON *json;

    for (;;) {
      MsgQue::Packet packet;
      if (!this->shared->msg_out.Peek(packet)) {
        // Answers that came in win over their deadlines.
        return JsonRpcTakeTimedOut(*this, req);
      }
      if (this->raw_tap && this->raw_tap(std::string_view((const char*)packet.data(), packet.size()))) {
        continue;
      }

      json = cJSON_ParseWithLength((const char*)packet.data(), packet.size());
      if (!json) {
        return false;
      }
      break;
    }

    req.doc = RefCnt<JsonDocument>::Make(json);
    req.json = json;
    req.params = nullptr;
    req.error = nullptr;
    req.id = nullptr;
    req.request_id = 0;
    req.method = "";
    req.kind = JsonRpcMsg::Kind::REQUEST;
    req.timed_out = false;
    UZ late_id = 0; // the answer to a request that timed out: dropped

    JsonReader::Errors errors;
    JsonReader reader(json, errors);

    reader.GetObject([&](JsonReader obj){
      std::string rpc_ver;

      obj.Key("jsonrpc").GetString(rpc_ver);
      if (rpc_ver != "2.0") {
        errors.push_back("Invalid RPC version");
      } 

      if (obj.HasKey("error")) {
        req.kind = JsonRpcMsg::Kind::RESPONSE; // even when its id is unknown, it's never a request
        req.error = cJSON_GetObjectItemCaseSensitive(obj.root, "error");
        // An error answers a request too: resolve its id like a result so the
        // caller knows which request failed (and the id doesn't stay pending
        // forever). id can be null, e.g. for a parse error.
        cJSON *id_item = cJSON_GetObjectItemCaseSensitive(obj.root, "id");
        if (id_item && cJSON_IsNumber(id_item)) {
          UZ id = (UZ)id_item->valuedouble;
          auto removed = std::find_if(this->ids.begin(), this->ids.end(),
            [id](const JsonRpcId &rpc_id) { return rpc_id.id == id; });
          if (removed != this->ids.end()) {
            req.kind = JsonRpcMsg::Kind::RESPONSE;
            req.method = removed->method;
            req.request_id = id;
            this->ids.erase(removed);
          } else if (JsonRpcIsLateAnswer(*this, id)) {
            late_id = id;
          }
        }
      } else if (obj.HasKey("method")) {
        // With an id it's a request the other side waits on (e.g. ACP's
        // fs/read_text_file); answer it with Respond().
        req.id = cJSON_GetObjectItemCaseSensitive(obj.root, "id");
        req.kind = req.id ? JsonRpcMsg::Kind::REQUEST : JsonRpcMsg::Kind::NOTIFICATION;
        obj.Key("method").GetString(req.method);
        req.params = cJSON_GetObjectItemCaseSensitive(obj.root, "params");
      } else {
        req.kind = JsonRpcMsg::Kind::RESPONSE;
        cJSON *id_item = cJSON_GetObjectItemCaseSensitive(obj.root, "id");
        if (!cJSON_IsNumber(id_item)) {
          errors.push_back("Response without a numeric id");
          return;
        }
        UZ id = (UZ)id_item->valuedouble;
        if (obj.HasKey("result")) {
          req.params = cJSON_GetObjectItemCaseSensitive(obj.root, "result");
        }

        auto removed = std::find_if(this->ids.begin(), this->ids.end(),
          [id](const JsonRpcId &rpc_id) { return rpc_id.id == id; });
        
        if (removed == this->ids.end()) {
          if (JsonRpcIsLateAnswer(*this, id)) {
            late_id = id;
            return;
          }
          errors.push_back("Unknown RPC ID: " + std::to_string(id));
          return;
        }
        
        req.method = removed->method;
        req.request_id = id;

        this->ids.erase(removed);
      }
    });

    if (reader.DumpErrors()) {
      return false;
    }
    if (late_id != 0) {
      _RPCAt().Info("JsonRpc: Dropping the late answer to request %zu, which timed out", late_id);
      continue;
    }

    return true;
  }
}

static void JsonRpcSendReply(JsonRpc &json_rpc, const cJSON *id, const char *key, cJSON *value)
{
  cJSON *reply = cJSON_CreateObject();
  cJSON_AddStringToObject(reply, "jsonrpc", "2.0");
  cJSON_AddItemToObject(reply, "id", id ? cJSON_Duplicate(id, cJSON_True) : cJSON_CreateNull());
  cJSON_AddItemToObject(reply, key, value);
  std::string json = JsonPrint(reply).value_or("{}");
  cJSON_Delete(reply);

  JsonRpcPendingMsg msg;
  msg.method = "(reply)";
  msg.message = JsonRpcFmtPayload(json_rpc.shared->framing, std::move(json));
  json_rpc.pending.push_back(std::move(msg));
  JsonRpcFlush(json_rpc);
}

auto JsonRpc::Respond(const cJSON *id, JsonWriter &result) -> void
{
  JsonRpcSendReply(*this, id, "result", result.IsEmpty() ? cJSON_CreateObject() : result.TakeCJson());
}

auto JsonRpc::RespondJson(const cJSON *id, cJSON *result) -> void
{
  JsonRpcSendReply(*this, id, "result", result ? result : cJSON_CreateNull());
}

auto JsonRpc::RespondError(const cJSON *id, int code, std::string_view message) -> void
{
  cJSON *error = cJSON_CreateObject();
  cJSON_AddNumberToObject(error, "code", code);
  cJSON_AddStringToObject(error, "message", std::string(message).c_str());
  JsonRpcSendReply(*this, id, "error", error);
}
