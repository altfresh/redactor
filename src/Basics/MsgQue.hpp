/* multi-thread message queue */
#ifndef REDACTOR_MSGQUE_HPP
#define REDACTOR_MSGQUE_HPP

#include "Basics/Defines.hpp"
#include "Basics/Vec.hpp"
#include "SDL3/SDL_mutex.h"
#include <string>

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

  static auto New() -> MsgQue*;
  auto PreDel() -> void;
  auto Del() -> void;

  auto Send(MsgQuePacket packet) -> void;
  /* returns true if should continue listening, otherwise, stop the queue */
  auto Wait(MsgQuePacket &packet) -> bool;
  auto IsAlive() -> bool;
  /* returns true if there was a message in the queue */
  auto Peek(MsgQuePacket &packet) -> bool;

  static auto PacketDel(MsgQuePacket &packet) -> void;
  static auto PacketToStr(MsgQuePacket &packet) -> Str;

  static auto PacketFromString(const std::string &packet) -> MsgQuePacket;
  static auto PacketFromStr(Str packet) -> MsgQuePacket;
  static auto PacketFromCStr(const char *packet) -> MsgQuePacket;
};

#endif
