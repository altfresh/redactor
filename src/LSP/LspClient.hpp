#ifndef REDACTOR_LSP_CLIENT_HPP
#define REDACTOR_LSP_CLIENT_HPP

#include "LSP/MsgQue.hpp"
#include <SDL3/SDL_process.h>

struct LspClient
{
  SDL_Thread *thread;
  MsgQue *msg_in;
  MsgQue *msg_out;
};

auto LspClientNew() -> LspClient*;
auto LspClientDrain(LspClient *lsp) -> void;
auto LspClientDel(LspClient *lsp) -> void;

#endif
