#ifndef REDACTOR_LSP_CLIENT_HPP
#define REDACTOR_LSP_CLIENT_HPP

#include <SDL3/SDL_process.h>

struct lsp_client
{
    SDL_Process *Process;
    SDL_IOStream *InStream;
    SDL_IOStream *OutStream;

    static auto Create() -> lsp_client;
    auto Destroy() -> void;
};

#endif 
