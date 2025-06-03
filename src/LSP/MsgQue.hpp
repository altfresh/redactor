/* multi-thread message queue */
#ifndef REDACTOR_MSGQUE_HPP
#define REDACTOR_MSGQUE_HPP

#include "Basics/Defines.hpp"
#include "Basics/Vec.hpp"
#include "SDL3/SDL_mutex.h"
#include <functional>

struct MsgQuePacket
{
  void *data;
  usz size;
};

struct MsgQue
{
  bool is_alive;
  SDL_Mutex *mux;
  SDL_Semaphore *sema;
  vec<MsgQuePacket> packets;
};

auto MsgQueNew() -> MsgQue*;
auto MsgQueDel(MsgQue *que) -> void;

/* returns true if should continue listening, otherwise, stop the queue */
auto MsgQueSend(MsgQue *que, MsgQuePacket packet) -> void;
auto MsgQueWait(MsgQue *que, MsgQuePacket &packet) -> bool;
auto MsgQuePeek(MsgQue *que, MsgQuePacket &packet) -> bool;

auto MsgQuePacketDel(MsgQuePacket &packet) -> void;
auto MsgQuePacketToStr(MsgQuePacket &packet) -> str;
auto MsgQuePacketFromStr(str packet) -> MsgQuePacket;
auto MsgQuePacketFromCStr(const char *packet) -> MsgQuePacket;

#endif
