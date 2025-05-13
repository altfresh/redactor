#include "Extension.hpp"
#include "FS.hpp"
#include <wasm3.h>
#include <assert.h>
#include <stdio.h>
#include "Doctor/Doctor.hpp"
#define STACK_SIZE 1024 * 1024

void _PrintResult(M3Result result)
{
    fprintf(stderr, "WASM3: %s\n", result);
}

m3ApiRawFunction(Print)
{
    m3ApiGetArgMem(const char *, Str);
    Doctor::LogInfo("Print: %s\n", Str);
    m3ApiSuccess();
}

extension extension::Open(const char *Path)
{
    printf("Reading: %s\n", Path);
    fs_raw_file File = FS_ReadRawFile(Path);
    assert(File.Size > 0);

    extension Result = {};
    Result.Env = m3_NewEnvironment();
    assert(Result.Env != nullptr);
    _PrintResult(m3_ParseModule(Result.Env, &Result.Module, File.Data, File.Size));
    assert(Result.Module != nullptr);
    Result.Runtime = m3_NewRuntime(Result.Env, STACK_SIZE, NULL);
    assert(Result.Runtime != nullptr);
    _PrintResult(m3_LoadModule(Result.Runtime, Result.Module));
    _PrintResult(m3_LinkRawFunction(Result.Module, "env", "Print", "(*)", Print));

    return Result;
}

void extension::Run()
{
    printf("Run!\n");
    IM3Function Function;
    _PrintResult(m3_FindFunction(&Function, Runtime, "Example"));
    _PrintResult(m3_CallV(Function));
}


void extension::Close()
{
    m3_FreeModule(Module);
    m3_FreeRuntime(Runtime);
    m3_FreeEnvironment(Env);
}