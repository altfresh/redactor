#include "MsgQue.hpp"
#include "SDL3/SDL_mutex.h"
#include <cstring>

MsgQue::MsgQue()
{
  mux = SDL_CreateMutex();
}

MsgQue::~MsgQue()
{
  SDL_DestroyMutex(this->mux);
}

auto MsgQue::Send(PacketView packet) -> void
{
  SDL_LockMutex(this->mux);
  
  Packet p;
  p.resize(packet.size_bytes());
  memcpy(p.data(), packet.data(), packet.size_bytes());
  this->packets.push(p);

  SDL_UnlockMutex(this->mux);
}

auto MsgQue::Peek(Packet &packet) -> bool
{
  SDL_LockMutex(this->mux);
  if (this->packets.empty()) {
    SDL_UnlockMutex(this->mux);
    return false;
  }
  Packet msg = std::move(this->packets.front());
  this->packets.pop();
  packet = std::move(msg);
  SDL_UnlockMutex(this->mux);
  return true;
}
