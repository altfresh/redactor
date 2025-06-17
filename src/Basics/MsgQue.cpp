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
  MsgQuePacket msg = que->packets.Get(0);
  que->packets.Remove(0);
  packet = msg;
  SDL_UnlockMutex(que->mux);
}

auto MsgQue::New() -> MsgQue*
{
  auto que=new MsgQue;
  que->mux=SDL_CreateMutex();
  que->sema=SDL_CreateSemaphore(0);
  que->packets=Vec<MsgQuePacket>::Create();
  que->is_alive=true;
  return que;
}

auto MsgQue::PreDel() -> void
{
  SDL_LockMutex(this->mux);
  this->is_alive=false;
  SDL_UnlockMutex(this->mux);
}

auto MsgQue::Del() -> void
{
  if (this->is_alive) {
    Doctor::Fatal("MsgQue is still alive");
  }

  SDL_LockMutex(this->mux);
  this->is_alive=false;
  SDL_UnlockMutex(this->mux);

  SDL_DestroyMutex(this->mux);
  this->mux = nullptr;
  SDL_DestroySemaphore(this->sema);
  this->sema = nullptr;

  for (UZ i = 0; i < this->packets.Count(); i++) {
    MsgQue::PacketDel(this->packets.Get(i));
  }

  this->packets.Destroy();

  delete this;
}

auto MsgQue::Send(MsgQuePacket packet) -> void
{
  if (!this->is_alive) {
    return;
  }
  SDL_LockMutex(this->mux);
  void *data=malloc(packet.size);
  memcpy(data, packet.data, packet.size);
  packet.data=data;
  this->packets.Append(packet);
  SDL_SignalSemaphore(this->sema);
  SDL_UnlockMutex(this->mux);
}

auto MsgQue::Wait(MsgQuePacket &packet) -> bool
{
  if (!this->is_alive) {
    return false;
  }

  SDL_WaitSemaphore(this->sema);
  SDL_LockMutex(this->mux);
  if (this->packets.Count() == 0) {
    Doctor::Fatal("MsgQue: Semaphore says there's a message, but no");
  }
  MsgQuePacket msg = this->packets.Get(0);
  this->packets.Remove(0);
  packet = msg;
  SDL_UnlockMutex(this->mux);
  return true;
}

auto MsgQue::IsAlive() -> bool
{
  return this->is_alive;
}

auto MsgQue::Peek(MsgQuePacket &packet) -> bool
{
  if (!this->is_alive) {
    return false;
  }

  SDL_LockMutex(this->mux);
  if (this->packets.Count() == 0) {
    SDL_UnlockMutex(this->mux);
    return false;
  }
  MsgQuePacket msg = this->packets.Get(0);
  this->packets.Remove(0);
  packet = msg;
  SDL_UnlockMutex(this->mux);
  return true;
}

auto MsgQue::PacketDel(MsgQuePacket &packet) -> void
{
  free(packet.data);
  packet.size=0;
  packet.data=nullptr;
}

auto MsgQue::PacketToStr(MsgQuePacket &packet) -> Str
{
  return Str{(U8*)packet.data, packet.size};
}

auto MsgQue::PacketFromString(const std::string &packet) -> MsgQuePacket
{
  UZ size = packet.size();
  U8 *data = (U8*)malloc(size);
  memcpy(data, packet.data(), size);
  return MsgQuePacket{data, size};
}

auto MsgQue::PacketFromStr(Str packet) -> MsgQuePacket
{
  return MsgQuePacket{packet.data, packet.size};
}

auto MsgQue::PacketFromCStr(const char *packet) -> MsgQuePacket
{
  return MsgQuePacket{(U8*)packet, strlen(packet)};
}
