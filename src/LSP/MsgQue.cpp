#include "MsgQue.hpp"
#include "Doctor/Doctor.hpp"
#include "SDL3/SDL_mutex.h"
#include <cstring>

auto DequePacket(MsgQue *que, MsgQuePacket &packet) -> void
{
  SDL_LockMutex(que->mux);
  if (que->packets.Count() == 0) {
    Doctor::Fatal("MsgQue: Semaphore says there's a message, but no");
  }
  MsgQuePacket msg = *que->packets.Get(0);
  que->packets.Remove(0);
  packet = msg;
  SDL_UnlockMutex(que->mux);
}

auto MsgQueNew() -> MsgQue*
{
  auto que=new MsgQue;
  que->mux=SDL_CreateMutex();
  que->sema=SDL_CreateSemaphore(0);
  que->packets=vec<MsgQuePacket>::Create();
  que->is_alive=true;
  return que;
}

auto MsgQueDel(MsgQue *que) -> void
{
  if (!que->is_alive) {
    Doctor::Fatal("MsgQue was already destroyed");
  }
  SDL_LockMutex(que->mux);
  que->is_alive=false;
  SDL_SignalSemaphore(que->sema);
  SDL_UnlockMutex(que->mux);
}

auto MsgQueSend(MsgQue *que, MsgQuePacket packet) -> void
{
  if (!que->is_alive) {
    return;
  }
  void *data=malloc(packet.size);
  memcpy(data, packet.data, packet.size);
  packet.data=data;
  SDL_LockMutex(que->mux);
  que->packets.Append(packet);
  SDL_SignalSemaphore(que->sema);
  SDL_UnlockMutex(que->mux);
}

auto MsgQueWait(MsgQue *que, MsgQuePacket &packet) -> bool
{
  if (!que->is_alive) {
    return false;
  }

  SDL_WaitSemaphore(que->sema);
  if (!que->is_alive) {
    // wait for pending operation to finish
    SDL_LockMutex(que->mux);
    SDL_UnlockMutex(que->mux);

    SDL_DestroyMutex(que->mux);
    SDL_DestroySemaphore(que->sema);
    que->packets.Destroy();
    return false;
  }

  SDL_LockMutex(que->mux);
  if (que->packets.Count() == 0) {
    Doctor::Fatal("MsgQue: Semaphore says there's a message, but no");
  }
  MsgQuePacket msg = *que->packets.Get(0);
  que->packets.Remove(0);
  packet = msg;
  SDL_UnlockMutex(que->mux);
  return true;
}

auto MsgQuePeek(MsgQue *que, MsgQuePacket &packet) -> bool
{
  if (!que->is_alive) {
    return false;
  }

  SDL_LockMutex(que->mux);
  if (que->packets.Count() == 0) {
    SDL_UnlockMutex(que->mux); 
    return false;
  }
  MsgQuePacket msg = *que->packets.Get(0);
  que->packets.Remove(0);
  packet = msg;
  SDL_UnlockMutex(que->mux); 
  return true;
}

auto MsgQuePacketDel(MsgQuePacket &packet) -> void
{
  free(packet.data);
  packet.size=0;
  packet.data=nullptr;
}

auto MsgQuePacketToStr(MsgQuePacket &packet) -> str
{
  return str{(u8*)packet.data, packet.size};
}

auto MsgQuePacketFromStr(str packet) -> MsgQuePacket
{
  return MsgQuePacket{packet.Data, packet.Size};
}

auto MsgQuePacketFromCStr(const char *packet) -> MsgQuePacket
{
  return MsgQuePacket{(u8*)packet, strlen(packet)};
}
