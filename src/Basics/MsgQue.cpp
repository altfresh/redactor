#include "MsgQue.hpp"
#include "Doctor/Doctor.hpp"
#include "SDL3/SDL_mutex.h"
#include <cstring>

MsgQue::MsgQue()
{
  mux = SDL_CreateMutex();
  sema = SDL_CreateSemaphore(0);
  is_alive = true;
}

void MsgQue::Del()
{
  if (!this->is_alive) {
    return;
  }
  SDL_LockMutex(this->mux);
  this->is_alive=false;
  SDL_UnlockMutex(this->mux);

  SDL_DestroyMutex(this->mux);
  this->mux = nullptr;
  SDL_DestroySemaphore(this->sema);
  this->sema = nullptr;
}

auto MsgQue::Send(PacketView packet) -> void
{
  if (!this->is_alive) {
    return;
  }
  SDL_LockMutex(this->mux);
  
  Packet p;
  p.resize(packet.size_bytes());
  memcpy(p.data(), packet.data(), packet.size_bytes());
  this->packets.push(p);

  SDL_SignalSemaphore(this->sema);
  SDL_UnlockMutex(this->mux);
}

auto MsgQue::Wait(Packet &packet) -> bool
{
  if (!this->is_alive) {
    return false;
  }

  SDL_WaitSemaphore(this->sema);
  SDL_LockMutex(this->mux);
  if (this->packets.empty()) {
    Doctor::Fatal("MsgQue: Semaphore says there's a message, but no");
  }
  packet = std::move(this->packets.front());
  this->packets.pop();
  SDL_UnlockMutex(this->mux);
  return true;
}

auto MsgQue::IsAlive() -> bool
{
  return this->is_alive;
}

auto MsgQue::Peek(Packet &packet) -> bool
{
  if (!this->is_alive) {
    return false;
  }

  SDL_LockMutex(this->mux);
  if (this->packets.empty()) {
    SDL_UnlockMutex(this->mux);
    return false;
  }
  Packet msg = std::move(this->packets.front());
  this->packets.pop();
  packet = std::move(msg);
  SDL_TryWaitSemaphore(this->sema);
  SDL_UnlockMutex(this->mux);
  return true;
}
