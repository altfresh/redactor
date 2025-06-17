#include "JsonRpc.hpp"
#include "Basics/ScratchArena.hpp"
#include "Basics/MsgQue.hpp"
#include "Doctor/Doctor.hpp"
#include "LSP/JsonReader.hpp"
#include "LSP/JsonWriter.hpp"

struct JsonRpcHdr
{
  UZ content_length;
};

static auto DupString(ScratchArena &arena, const std::string &str) -> char *
{
  char *copy = (char*)arena.Alloc(str.size() + 1);
  if (copy) {
    memcpy(copy, str.data(), str.size());
    copy[str.size()] = '\0';
  }

  return copy;
}

static auto FormatRpcPayload(const std::string &data) -> std::string
{
  UZ len = data.size();

  char hdr_buf[256];
  snprintf(hdr_buf, sizeof(hdr_buf), "Content-Length: %zu\r\n\r\n", len);

  return std::string(hdr_buf) + data;
}

/* converts to array of chars, no length, it should end with a nullptr sentinel */
static auto VectorToCStrParams(ScratchArena &arena, std::vector<std::string> vec) -> char**
{
  char **params = (char**)arena.Alloc(sizeof(char*) * (vec.size() + 1));
  for (UZ i = 0; i < vec.size(); i++) {
    params[i] = DupString(arena, vec[i]);
  }
  params[vec.size()] = nullptr;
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
  ScratchArena *arena = ScratchArena::New(1<<16);
  char **args = VectorToCStrParams(*arena, rpc->args);

  SDL_PropertiesID propid=SDL_CreateProperties();
  SDL_SetPointerProperty(propid, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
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
  arena->Del();

  // is this really enough?
  SDL_KillProcess(proc, true);

  return 0;
}

JsonRpc::JsonRpc(std::vector<std::string> args)
{
  this->id_last = 0;
  this->args = std::move(args);
  this->msg_in = MsgQue::New();
  this->msg_out = MsgQue::New();
  this->thread = SDL_CreateThread(JsonRpcThreadHandler, "JsonRpcThread", this);
}

JsonRpc::~JsonRpc()
{
  this->msg_in->PreDel();
  this->msg_out->PreDel();
  SDL_WaitThread(this->thread, nullptr);
}

auto JsonRpc::MsgDel(JsonRpcMsg &msg) -> void
{
  cJSON_Delete(msg.json);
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

auto JsonRpc::Send(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> void
{
  JsonWriter rpc_info_writer;
  rpc_info_writer.BeginObject();
  rpc_info_writer.Key("jsonrpc").String("2.0");
  rpc_info_writer.Key("method").String(method.c_str());
  if (kind == JsonRpcMsg::Kind::REQUEST) {
    this->id_last++;
    rpc_info_writer.Key("id").Number((double)this->id_last);
  }
  if (!writer.IsEmpty()) {
    rpc_info_writer.Key("params").AnotherWriter(writer);
  }
  rpc_info_writer.EndObject();

  std::string packet = FormatRpcPayload(rpc_info_writer.ToString());

  Doctor::LogInfo("JsonRpc: Sending %s", packet.c_str());
  this->msg_in->Send(MsgQue::PacketFromString(packet.c_str()));
}

auto JsonRpc::Recv(JsonRpcMsg &req) -> bool
{
  cJSON *json;
  req = {};
 
  {
    MsgQuePacket packet;
    if (!this->msg_out->Peek(packet)) {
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
      Doctor::Fatal("Invalid RPC version");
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
      this->ids.erase(removed, this->ids.end());
    }
  });

  if (reader.DumpErrors()) {
    Doctor::Fatal("Exiting due to above parsing errors");
  }

  return true;
}
