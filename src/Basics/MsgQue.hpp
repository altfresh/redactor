/* multi-thread message queue */
#pragma once

#include "Basics/Owned.hpp"
#include "Basics/Types.hpp"
#include "SDL3/SDL_mutex.h"
#include <queue>
#include <span>
#include <vector>

// Its owner keeps it alive for as long as any thread uses it (JsonRpcShared is
// reference counted; DapClient joins its I/O thread first).
class MsgQue
{
public:
  using PacketView = std::span<U8>;
  using Packet = std::vector<U8>;

  MsgQue();

  MsgQue(const MsgQue &) = delete;
  MsgQue &operator=(const MsgQue &) = delete;

  auto Send(PacketView packet) -> void;
  /* returns true if there was a message in the queue */
  auto Peek(Packet &packet) -> bool;
  auto IsEmpty() -> bool;
private:
  Owned<SDL_Mutex *, SDL_DestroyMutex> mux;
  std::queue<Packet> packets;
};
