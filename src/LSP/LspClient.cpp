#include "LspClient.hpp"
#include "SDL3/SDL_process.h"
#include <cassert>

auto lsp_client::Create() -> lsp_client
{
    lsp_client Result = {};
    const char *Args[] = {"clangd", NULL};
    Result.Process = SDL_CreateProcess(Args, true);
    assert(Result.Process);
    Result.InStream = SDL_GetProcessInput(Result.Process);
    assert(Result.InStream);
    Result.OutStream = SDL_GetProcessOutput(Result.Process);
    assert(Result.OutStream);
    return Result;
}

auto lsp_client::Destroy() -> void
{
    SDL_DestroyProcess(Process);
}