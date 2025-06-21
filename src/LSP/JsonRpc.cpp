#include "JsonRpc.hpp"
#include "Basics/Defines.hpp"
#include "Basics/ScratchArena.hpp"
#include "Basics/MsgQue.hpp"
#include "Doctor/Doctor.hpp"
#include "LSP/ErrCtx.hpp"
#include "LSP/JsonReader.hpp"
#include "LSP/JsonWriter.hpp"
#include "SDL3/SDL_iostream.h"
#include "SDL3/SDL_thread.h"
#include "SDL3/SDL_timer.h"
#include <string>

struct JsonRpcHdr
{
  UZ content_length;
};

static auto _DupString(ScratchArena &arena, const std::string &str) -> char *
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

static auto JsonRpcFmtPayload(const std::string &data) -> std::string
{
  UZ len = data.size();

  char hdr_buf[256];
  snprintf(hdr_buf, sizeof(hdr_buf), "Content-Length: %zu\r\n\r\n", len);

  return std::string(hdr_buf) + data;
}

[[nodiscard]]
static auto IoReadUntil(SDL_IOStream *stream, ConstCStr chk, std::vector<U8> &buf) -> bool
{
  buf.clear();

  UZ chk_i = 0;
  UZ buf_i = 0;

  if (chk[chk_i]) {
    U8 byte;
    if (SDL_ReadU8(stream, &byte)==0) {
      return false;
    }

    buf.push_back(byte);
    if (chk[chk_i] == buf[buf_i])
      chk_i++;
    else
      chk_i=0;
    buf_i++;
  }

  while (chk[chk_i]) {
    SDL_Delay(1);
    U8 byte;
    while (chk[chk_i] && SDL_ReadU8(stream, &byte)!=0) {
      buf.push_back(byte);
      if (chk[chk_i] == buf[buf_i])
        chk_i++;
      else
        chk_i=0;
      buf_i++;
    }

    if (SDL_GetIOStatus(stream) == SDL_IO_STATUS_EOF) {
      return false;
    }
  }

  return true;
}

[[nodiscard]]
static auto IoReadN(SDL_IOStream *stream, std::vector<U8> &buf, UZ n) -> bool
{
  buf.clear();
  
  while (buf.size()!=n) {
    /* TODO: inefficient to read byte-by-byte, but it's ok for now */
    U8 byte;
    while (buf.size()!=n && SDL_ReadU8(stream, &byte))
      buf.push_back(byte);
      
    if (SDL_GetIOStatus(stream) == SDL_IO_STATUS_EOF)
      return false;

    SDL_Delay(1);
  }

  return true;
}

[[nodiscard]]
static auto JsonRpcHdrParse(const std::vector<U8> &hdr, JsonRpcHdr &header) -> bool
{
  header={};
  std::string hdr_str((char*)hdr.data(), hdr.size());

  // TODO: not a good idea to use sscanf, but it'll do the job for now.
  if (sscanf(hdr_str.c_str(), "Content-Length: %zu", &header.content_length)!=1) {
    return false;
  }

  return true;
}

internal_function
auto JsonRpcReadPacket(SDL_IOStream *stream, JsonRpcHdr &header, std::vector<U8> &data) -> bool
{
  data.clear();

  std::vector<U8> header_data;
  if (!IoReadUntil(stream, "\r\n\r\n", header_data)) {
    if (header_data.size() > 0) {
      Doctor::LogError("JsonRpc: IO Error: %d '%.*s' %s",
        (int)header_data.size(),
        (int)header_data.size(),
        header_data.data(),
        SDL_GetError());
    }
    return false;
  }

  if (!JsonRpcHdrParse(header_data, header)) {
    Doctor::LogError("JsonRpc: Header parsing error");
    return false;
  }

  if (!IoReadN(stream, data, header.content_length)) {
    Doctor::LogError("JsonRpc: IO error: %s", SDL_GetError());
    return false;
  }

  return true;
}

static auto JsonRpcThreadHandler(void *data) -> int
{
  JsonRpcShared *rpc = (JsonRpcShared*)data;
  ScratchArena arena(1<<16);
  SDL_PropertiesID propid=SDL_CreateProperties();

  {
    char **args = _VectorToCStrParams(arena, rpc->args);
    SDL_SetPointerProperty(propid, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
    // SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
  }

  SDL_Process *proc = SDL_CreateProcessWithProperties(propid);
  if (proc==nullptr) {
    rpc->is_thread_alive = false;
    rpc->is_command_valid = false;
    Doctor::LogError("Can't create IO process: %s", SDL_GetError());
    return 1;
  }

  SDL_IOStream *in_stream=SDL_GetProcessInput(proc);
  if (in_stream==nullptr) {
    SDL_KillProcess(proc, true);
    SDL_DestroyProcess(proc);
    rpc->is_thread_alive = false;
    Doctor::LogError("Can't open IO in-stream: %s", SDL_GetError());
    return 1;
  }

  SDL_IOStream *out_stream=SDL_GetProcessOutput(proc);
  if (out_stream==nullptr) {
    SDL_KillProcess(proc, true);
    SDL_DestroyProcess(proc);
    rpc->is_thread_alive = false;
    Doctor::LogError("Can't open IO out-stream: %s", SDL_GetError());
    return 1;
  }

  Doctor::LogInfo("JsonRpc: starting");

  while(rpc->msg_in.IsAlive()) {
    MsgQuePacket packet;
    while (rpc->msg_in.Peek(packet)) {
      UZ bytes_written = 0;

      while (bytes_written<packet.size) {
        bytes_written += SDL_WriteIO(in_stream, (U8*)packet.data+bytes_written, packet.size-bytes_written);
        auto io_status = SDL_GetIOStatus(in_stream);
        if (io_status != SDL_IO_STATUS_READY && io_status != SDL_IO_STATUS_NOT_READY) {
          Doctor::LogError("IO Error: (%d) %s", io_status, SDL_GetError());
          break;
        }
        SDL_Delay(1);
      }

      MsgQue::PacketDel(packet);
    }

    std::vector<U8> data;
    JsonRpcHdr hdr;
    while (JsonRpcReadPacket(out_stream, hdr, data)) {
      rpc->msg_out.Send({data.data(), hdr.content_length});
    }

    SDL_Delay(1);
  }

  Doctor::LogInfo("JsonRpc: ending");

  // is this really enough?
  SDL_KillProcess(proc, true);
  SDL_DestroyProcess(proc);
  delete rpc;

  return 0;
}

static void JsonRpcRestartThread(JsonRpc &json_rpc)
{
  if (!json_rpc.shared->is_command_valid) {
    return;
  }
  if (json_rpc.shared->is_thread_alive) {
    return;
  }

  SDL_DetachThread(json_rpc.thread);
  Doctor::LogInfo("JsonRpc: restarting thread");
  json_rpc.shared->is_thread_alive = true;
  json_rpc.thread = SDL_CreateThread(JsonRpcThreadHandler, "JsonRpcThread", json_rpc.shared);
}

internal_function
void JsonRpcFlush(JsonRpc &json_rpc)
{
  if (json_rpc.is_locked) {
    return; // don't flush if locked
  }

  JsonRpcRestartThread(json_rpc);
  for (auto &payload : json_rpc.pending) {
    MsgQuePacket packet = MsgQue::PacketFromString(payload.message);
    Doctor::LogInfo("Sending: %s", payload.method.c_str());
    json_rpc.shared->msg_in.Send(packet);
  }
  json_rpc.pending.clear();
}

internal_function
auto JsonRpcMakePacket(JsonRpc &json_rpc, JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> std::string
{
  JsonWriter rpc_info_writer;
  rpc_info_writer.BeginObject();
  rpc_info_writer.Key("jsonrpc").String("2.0");
  rpc_info_writer.Key("method").String(method.c_str());
  if (kind == JsonRpcMsg::Kind::REQUEST) {
    json_rpc.id_last++;
    json_rpc.ids.push_back({json_rpc.id_last, method});
    rpc_info_writer.Key("id").Number((double)json_rpc.id_last);
  }
  if (!writer.IsEmpty()) {
    rpc_info_writer.Key("params").AnotherWriter(writer);
  }
  rpc_info_writer.EndObject();

  std::string payload = JsonRpcFmtPayload(rpc_info_writer.ToString());
  Doctor::LogInfo("Packet payload: %s\n", payload.c_str());
  return payload;
}

JsonRpc::JsonRpc(std::vector<std::string> args)
{
  this->id_last = 0;
  this->shared = new JsonRpcShared;
  this->shared->is_command_valid = true;
  this->shared->is_thread_alive = false;
  this->shared->args = std::move(args);
  this->shared->msg_in = MsgQue::New();
  this->shared->msg_out = MsgQue::New();
  JsonRpcRestartThread(*this);
}

JsonRpc::~JsonRpc()
{
  if (this->shared) {
    this->shared->msg_in.Del();
    this->shared->msg_out.Del();
  }
  if (this->thread) {
    SDL_DetachThread(this->thread);
  }
}

auto JsonRpc::MsgDel(JsonRpcMsg &msg) -> void
{
  cJSON_Delete(msg.json);
}

auto JsonRpc::Send(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> void
{
  this->pending.push_back({method, JsonRpcMakePacket(*this, kind, method, writer)});
  JsonRpcFlush(*this);
}

auto JsonRpc::SendNow(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> void
{
  JsonRpcRestartThread(*this);
  std::string payload = JsonRpcMakePacket(*this, kind, method, writer);
  MsgQuePacket packet = MsgQue::PacketFromString(payload);
  this->shared->msg_in.Send(packet);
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

auto JsonRpc::Recv(JsonRpcMsg &req) -> bool
{
  JsonRpcRestartThread(*this);

  cJSON *json;
  req = {};
 
  {
    MsgQuePacket packet;
    if (!this->shared->msg_out.Peek(packet)) {
      return false;
    }
    
    json = cJSON_ParseWithLength((const char*)packet.data, packet.size);
    MsgQue::PacketDel(packet);
    if (!json) {
      return false;
    }
  }


  req.json = json;

  JsonReader::Errors errors;
  JsonReader reader(json, errors);

  reader.GetObject([&](JsonReader obj){
    std::string rpc_ver;

    obj.Key("jsonrpc").GetString(rpc_ver);
    if (rpc_ver != "2.0") {
      errors.push_back("Invalid RPC version");
    } 

    if (obj.HasKey("error")) {
      obj.Key("error").GetObject([&](JsonReader obj){
        req.error = obj.root;
      });
    } else if (obj.HasKey("method")) {
      req.kind = JsonRpcMsg::Kind::NOTIFICATION;
      obj.Key("method").GetString(req.method);
      obj.Key("params").GetObject([&](JsonReader obj){
        req.params = obj.root;
      });
    } else {
      req.kind = JsonRpcMsg::Kind::RESPONSE;
      UZ id;
      obj.Key("id").GetUZ(id);
      if (obj.HasKey("result")) {
        obj.Key("result").GetObject([&](JsonReader obj){
          req.params = obj.root;
        });
      }



      auto removed = std::find_if(this->ids.begin(), this->ids.end(),
        [id](const JsonRpcId &rpc_id) { return rpc_id.id == id; });
      
      req.method = removed->method;
 
      if (removed == this->ids.end()) {
        errors.push_back("Unknown RPC ID: " + std::to_string(id));
        return;
      }
      
      this->ids.erase(removed);
    }
  });

  if (reader.DumpErrors()) {
    return false;
  }

  return true;
}
