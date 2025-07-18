/* multi-thread message queue */
#pragma once

#include "Basics/Types.hpp"
#include "SDL3/SDL_mutex.h"
#include <queue>
#include <span>
#include <vector>

class MsgQue
{
public:
  using PacketView = std::span<U8>;
  using Packet = std::vector<U8>;

  MsgQue(const MsgQue &&other) = delete;

  MsgQue();
  void Del();

  auto Send(PacketView packet) -> void;
  /* returns true if should continue listening, otherwise, stop the queue */
  auto Wait(Packet &packet) -> bool;
  auto IsAlive() -> bool;
  /* returns true if there was a message in the queue */
  auto Peek(Packet &packet) -> bool;
private:
  bool is_alive;
  SDL_Mutex *mux;
  SDL_Semaphore *sema;
  std::queue<Packet> packets;
};
