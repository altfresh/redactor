/* multi-thread message queue */
#ifndef REDACTOR_MSGQUE_HPP
#define REDACTOR_MSGQUE_HPP

#include "Basics/Defines.hpp"
#include "Basics/Vec.hpp"
#include "SDL3/SDL_mutex.h"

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
};

/* TODO: Maybe it makes sense to convert this to methods */
auto MsgQueNew() -> MsgQue*;
auto MsgQuePreDel(MsgQue *que) -> void;
auto MsgQueDel(MsgQue *que) -> void;

auto MsgQueSend(MsgQue *que, MsgQuePacket packet) -> void;
/* returns true if should continue listening, otherwise, stop the queue */
auto MsgQueWait(MsgQue *que, MsgQuePacket &packet) -> bool;
auto MsgQueIsAlive(MsgQue *que) -> bool;
/* returns true if there was a message in the queue */
auto MsgQuePeek(MsgQue *que, MsgQuePacket &packet) -> bool;

auto MsgQuePacketDel(MsgQuePacket &packet) -> void;
auto MsgQuePacketToStr(MsgQuePacket &packet) -> Str;
auto MsgQuePacketFromStr(Str packet) -> MsgQuePacket;
auto MsgQuePacketFromCStr(const char *packet) -> MsgQuePacket;

#endif
