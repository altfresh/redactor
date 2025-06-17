#pragma once

#include "Basics/MsgQue.hpp"
#include "LSP/JsonWriter.hpp"
#include "cJSON.h"
#include <string>

struct JsonRpcMsg
{
  enum class Kind {
    REQUEST,
    NOTIFICATION,
    RESPONSE
  };

  Kind kind;
  std::string method;
  cJSON *json = nullptr; // The full JSON object
  cJSON *params = nullptr;
  cJSON *error = nullptr;
};

struct JsonRpcId
{
  UZ id;
  std::string method;
};

struct JsonRpc
{
  UZ id_last = 0;
  SDL_Thread *thread;
  MsgQue *msg_in;
  MsgQue *msg_out;

  std::vector<std::string> args; // Arguments for the process
  std::vector<JsonRpcId> ids; // For tracking requests

  JsonRpc(std::vector<std::string> args);
  ~JsonRpc();

  JsonRpc(const JsonRpc &) = delete;
  JsonRpc &operator=(const JsonRpc &) = delete;

  auto MsgDel(JsonRpcMsg &msg) -> void;

  auto Send(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> void;
  auto Recv(JsonRpcMsg &req) -> bool;
};
