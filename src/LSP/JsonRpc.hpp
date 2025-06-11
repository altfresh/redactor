#ifndef HPP_REDACTOR_LSP_LSP_IPC_HPP
#define HPP_REDACTOR_LSP_LSP_IPC_HPP

#include "Basics/Defines.hpp"
#include "Basics/ScratchArena.hpp"
#include "Basics/StrBuf.hpp"
#include "Basics/Vec.hpp"
#include "LSP/MsgQue.hpp"
#include "cJSON.h"

struct JsonRpcMsg
{
  enum class Kind {
    REQUEST,
    NOTIFICATION,
    RESPONSE
  };

  Kind kind;
  Str method;
  cJSON *json; // The full JSON object
  cJSON *params;
};

struct JsonRpcId
{
  UZ id;
  Str method;
};

struct JsonRpc
{
  UZ id_last;
  ScratchArena *args_arena;
  char **args;

  SDL_Thread *thread;
  MsgQue *msg_in;
  MsgQue *msg_out;

  Vec<JsonRpcId> ids; // For tracking requests

  static auto New(Vec<Str> args) -> JsonRpc*;
  auto Del() -> void;

  auto MsgDel(JsonRpcMsg &msg) -> void;

  auto Send(JsonRpcMsg::Kind kind, Str method, cJSON *params) -> void;
  auto Recv(JsonRpcMsg &req) -> bool;
};

#endif // HPP_REDACTOR_LSP_LSP_IPC_HPP
