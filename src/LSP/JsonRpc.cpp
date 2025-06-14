#include "JsonRpc.hpp"
#include "Basics/ScratchArena.hpp"
#include "Basics/StrBuilder.hpp"
#include "Basics/MsgQue.hpp"
#include "Doctor/Doctor.hpp"

struct JsonRpcHdr
{
  UZ content_length;
};

static auto NewRpcString(StrBuilder &bld, char *data) -> Str
{
  UZ len = strlen(data);
  char hdr_buf[256];
  snprintf(hdr_buf, sizeof(hdr_buf), "Content-Length: %zu\r\n\r\n", len);

  bld.Append(Str::FromCStr(hdr_buf));
  bld.Append(Str{(U8*)data, len});

  return bld.ToStr();
}

/* converts to array of chars, no length, it should end with a nullptr sentinel */
static auto ConvVecStrToParams(ScratchArena *scratch, Vec<Str> vec) -> char**
{
  char **params = (char**)scratch->Alloc(sizeof(char*) * (vec.Count() + 1));
  for (UZ i = 0; i < vec.Count(); i++) {
    params[i] = scratch->AllocCstr(vec.Get(i));
  }
  params[vec.Count()] = nullptr;
  return params;
}

static auto IoReadUntil(SDL_IOStream *stream, ConstCStr chk, U8 *buf, UZ buf_size) -> UZ
{
  UZ chk_i = 0;
  UZ buf_i = 0;

  if (buf_size == 0) {
    return 0;
  }

  if (chk[chk_i] && SDL_ReadU8(stream, &buf[buf_i])!=0) {
    if (chk[chk_i] == buf[buf_i])
      chk_i++;
    else
      chk_i=0;
    buf_i++;
  } else {
    return 0;
  }

  while (chk[chk_i] && buf_i<buf_size) {
    SDL_Delay(1);
    while (chk[chk_i] && buf_i<buf_size && SDL_ReadU8(stream, &buf[buf_i])!=0) {
      if (chk[chk_i] == buf[buf_i])
        chk_i++;
      else
        chk_i=0;
      buf_i++;
    }
  }

  if (chk[chk_i] || buf_i>=buf_size) {
    Doctor::Fatal("Exhausted stream buffer (probably for header)");
  }

  return buf_i;
}

static auto IoReadN(SDL_IOStream *stream, UZ n) -> U8*
{
  U8 *buf=(U8*)malloc(n);
  UZ buf_i=0;

  while (buf_i!=n) {
    SDL_Delay(1);
    /* TODO: inefficient to read byte-by-byte, but it's ok for now */
    while (buf_i!=n && SDL_ReadU8(stream, &buf[buf_i])) {
      buf_i++;
    }

    if (SDL_GetIOStatus(stream) == SDL_IO_STATUS_EOF) {
      Doctor::Fatal("IO: Unexpected EOF");
    }
  }

  return buf;
}

static auto JsonRpcHdrParse(Str hdr) -> JsonRpcHdr
{
  // TODO: not a good idea to use sscanf, but it'll do the job for now.
  char *buf=hdr.CopyToCStr();
  JsonRpcHdr header = {};

  if (sscanf(buf, "Content-Length: %zu", &header.content_length)!=1) {
    Doctor::Fatal("JsonRpc: Recieved invalid header");
  }
  free(buf);

  return header;
}

static auto JsonRpcThreadHandler(void *data) -> int
{
  JsonRpc *rpc = (JsonRpc*)data;

  SDL_PropertiesID propid=SDL_CreateProperties();
  SDL_SetPointerProperty(propid, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, rpc->args);
  // SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
  SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);

  SDL_Process *proc =SDL_CreateProcessWithProperties(propid);
  if (proc==nullptr)
    Doctor::Fatal("Can't create IO process: %s", SDL_GetError());

  SDL_IOStream *in_stream=SDL_GetProcessInput(proc);
  if (in_stream==nullptr)
    Doctor::Fatal("Can't open IO in-stream: %s", SDL_GetError());

  SDL_IOStream *out_stream=SDL_GetProcessOutput(proc);
  if (out_stream==nullptr)
    Doctor::Fatal("Can't open IO out-stream: %s", SDL_GetError());

  Doctor::LogInfo("JsonRpc: starting");

  while(rpc->msg_in->IsAlive()) {
    MsgQuePacket packet;
    while (rpc->msg_in->Peek(packet)) {
      Doctor::LogInfo("Got: %.*s\n", packet.size, packet.data);
      if (SDL_WriteIO(in_stream, packet.data, packet.size)<packet.size) {
        Doctor::LogError("IO Error: %s", SDL_GetError());
      }

      MsgQue::PacketDel(packet);
    }

    U8 hdr_buf[256];
    UZ hdr_size = IoReadUntil(out_stream, "\r\n\r\n", hdr_buf, sizeof hdr_buf);
    if (hdr_size > 0) {
      JsonRpcHdr hdr = JsonRpcHdrParse({hdr_buf, hdr_size});
      U8 *buf = IoReadN(out_stream, hdr.content_length);
      rpc->msg_out->Send({buf, hdr.content_length});
      free(buf);
    }

    SDL_Delay(1);
  }

  Doctor::LogInfo("JsonRpc: ending");

  rpc->msg_in->Del();
  rpc->msg_out->Del();

  // is this really enough?
  SDL_KillProcess(proc, true);

  return 0;
}

auto JsonRpc::New(Vec<Str> args) -> JsonRpc*
{
  auto *self = new JsonRpc();
  self->args_arena = ScratchArena::New(1 << 16);
  self->id_last = 0;
  self->args = ConvVecStrToParams(self->args_arena, args);
  self->msg_in = MsgQue::New();
  self->msg_out = MsgQue::New();
  self->ids = Vec<JsonRpcId>::Create();

  // Connect to the JSON-RPC server
  self->thread = SDL_CreateThread(JsonRpcThreadHandler, "JsonRpcThread", self);

  return self;
}

auto JsonRpc::Del() -> void
{
  this->msg_in->PreDel();
  this->msg_out->PreDel();
  SDL_WaitThread(this->thread, nullptr);
  this->args_arena->Del();
  delete this;
}

auto JsonRpc::MsgDel(JsonRpcMsg &msg) -> void
{
  cJSON_Delete(msg.json);
  free(msg.method.data);
}

auto StrCopyMalloc(Str str) -> Str
{
  size_t size = str.size;
  char *copy = (char*)malloc(size);
  if (copy) {
    memcpy(copy, str.data, size);
  }
  return {(U8*)copy, size};
}

auto JsonRpc::Send(JsonRpcMsg::Kind kind, Str method, cJSON *params) -> void
{
  char *method_cstr = method.CopyToCStr();

  cJSON *json = cJSON_CreateObject();
  cJSON_AddStringToObject(json, "jsonrpc", "2.0");
  cJSON_AddStringToObject(json, "method", method_cstr);
  if (kind == JsonRpcMsg::Kind::REQUEST) {
    this->id_last++;
    cJSON_AddNumberToObject(json, "id", this->id_last);
  }
  if (params != nullptr) {
    cJSON_AddItemToObject(json, "params", params);
  }
  free(method_cstr);

  char *json_str = cJSON_PrintUnformatted(json);
  if (json_str == nullptr) {
    Doctor::Fatal("JsonRpc: Failed to serialize JSON object");
  }

  StrBuilder bld = StrBuilder::Create();
  Str rpc_str = NewRpcString(bld, json_str);
  Doctor::LogInfo("JsonRpc: Sending %.*s", rpc_str.size, rpc_str.data);
  free(json_str);
  this->msg_in->Send(MsgQue::PacketFromStr(rpc_str));
  this->ids.Append({this->id_last, StrCopyMalloc(method)});
  bld.Destroy();

  cJSON_Delete(json);
}

auto JsonRpc::Recv(JsonRpcMsg &req) -> bool
{
  MsgQuePacket packet;
  if (!this->msg_out->Peek(packet)) {
    return false;
  }

  cJSON *json = cJSON_ParseWithLength((const char*)packet.data, packet.size);
  req.json = json;
  if (json == nullptr || !cJSON_IsObject(json)) {
    Doctor::Fatal("JsonRpc: Invalid JSON response");
  }

  cJSON *rpc_ver = cJSON_GetObjectItem(json, "jsonrpc");
  if (rpc_ver == nullptr || !cJSON_IsString(rpc_ver) ||
      strcmp(cJSON_GetStringValue(rpc_ver), "2.0") != 0) {
    Doctor::Fatal("JsonRpc: Invalid JSON RPC version");
  }

  cJSON *method = cJSON_GetObjectItem(json, "method");
  if (method != nullptr && cJSON_IsString(method)) {
    req.kind = JsonRpcMsg::Kind::NOTIFICATION;
    req.method = StrCopyMalloc(Str::FromCStr(cJSON_GetStringValue(method)));
    req.params = cJSON_GetObjectItem(json, "params");
  } else {
    cJSON *id_item = cJSON_GetObjectItem(json, "id");
    if (id_item != nullptr && cJSON_IsNumber(id_item)) {
      UZ id = (UZ)cJSON_GetNumberValue(id_item);
      req.kind = JsonRpcMsg::Kind::RESPONSE;
      for (UZ i = 0; i < this->ids.Count(); i++) {
        if (this->ids.Get(i).id == id) {
          req.method = this->ids.Get(i).method;
          this->ids.Remove(i);
          break;
        }
      }
      req.params = cJSON_GetObjectItem(json, "result");
    } else {
      Doctor::Fatal("JsonRpc: Invalid JSON response (missing method or id)");
    }
  }

  MsgQue::PacketDel(packet);
  return true;
}
