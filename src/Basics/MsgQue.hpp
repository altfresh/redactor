/* multi-thread message queue */
#pragma once

#include "Basics/Types.hpp"
#include "Basics/Vec.hpp"
#include "SDL3/SDL_mutex.h"
#include <string_view>

struct MsgQuePacket
{
  void *data;
  UZ size;
};

struct MsgQue
{
  bool is_alive;
  SDL_Mutex *mux;
  SDL_Semaphore *sema;
  Vec<MsgQuePacket> packets;

  static auto New() -> MsgQue;
  auto Del() -> void;

  auto Send(MsgQuePacket packet) -> void;
  /* returns true if should continue listening, otherwise, stop the queue */
  auto Wait(MsgQuePacket &packet) -> bool;
  auto IsAlive() -> bool;
  /* returns true if there was a message in the queue */
  auto Peek(MsgQuePacket &packet) -> bool;

  static auto PacketDel(MsgQuePacket &packet) -> void;
  static auto PacketToStr(MsgQuePacket &packet) -> std::string_view;

  static auto PacketFromStrNonCopy(std::string_view packet) -> MsgQuePacket;
  static auto PacketFromStrCopy(std::string_view packet) -> MsgQuePacket;
};
