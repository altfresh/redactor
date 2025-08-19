#pragma once

#include "Basics/MsgQue.hpp"
#include "LSP/JsonWriter.hpp"
#include "cJSON.h"
#include <atomic>
#include <string>
#include <algorithm>

struct JsonRpcMsg
{
  enum class Kind {
    REQUEST,
    NOTIFICATION,
    RESPONSE
  };

  Kind kind=JsonRpcMsg::Kind::REQUEST;
  std::string method;
  cJSON *json   = nullptr; // The full JSON object
  cJSON *params = nullptr;
  cJSON *error  = nullptr;

  inline
  JsonRpcMsg() {};
  JsonRpcMsg(const JsonRpcMsg &&other) = delete;
  ~JsonRpcMsg();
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

struct JsonRpcShared
{
  std::atomic<bool> is_thread_alive;
  std::atomic<bool> is_command_valid;
  MsgQue msg_in;
  MsgQue msg_out;
  std::vector<std::string> args; // Arguments for the process
};

struct JsonRpc
{
  JsonRpcShared *shared;
  UZ id_last = 0;
  SDL_Thread *thread;
  std::vector<JsonRpcId> ids; // For tracking requests
  std::vector<JsonRpcPendingMsg> pending;
  bool is_locked = false;

  JsonRpc(std::vector<std::string> args);
  ~JsonRpc();

  JsonRpc(const JsonRpc &) = delete;
  JsonRpc &operator=(const JsonRpc &) = delete;

  inline
  JsonRpc &operator=(JsonRpc &&other) noexcept
  {
    if (this == &other) {
      return *this; // Handle self-move
    }

    this->shared = other.shared;
    this->id_last = other.id_last;
    this->thread = other.thread;
    this->ids = std::move(other.ids);
    this->pending = std::move(other.pending);
    this->is_locked = other.is_locked;
    other.thread = nullptr;
    other.shared = nullptr;
    return *this;
  }

  inline
  JsonRpc(JsonRpc &&other) noexcept
    : shared(other.shared),
      id_last(other.id_last),
      thread(other.thread),
      ids(std::move(other.ids)),
      pending(std::move(other.pending)),
      is_locked(other.is_locked)
  {
    if (this == &other) {
      return; // Handle self-move
    }
    other.shared = nullptr;
    other.thread = nullptr;
  }

  auto Lock() -> void;
  auto Unlock() -> void;

  auto Send(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> void;
  auto SendNow(JsonRpcMsg::Kind kind, std::string method, JsonWriter &writer) -> void;
  auto Recv(JsonRpcMsg &req) -> bool;
};
