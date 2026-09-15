#include "UmkaHostApi.hpp"
#include "Doctor/Doctor.hpp"

namespace {

const char *ParamStr(UmkaStackSlot *params, int index)
{
  const char *s = (const char *)umkaGetParam(params, index)->ptrVal;
  return s ? s : "";
}

void Umka_Log(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Doctor::LogInfo("[UmkaPlugin] %s", ParamStr(params, 0));
}

void Umka_NotifyInfo(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Doctor::LogInfo("[UmkaPlugin] %s: %s", ParamStr(params, 0), ParamStr(params, 1));
}

void Umka_NotifyWarning(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Doctor::LogWarning("[UmkaPlugin] %s: %s", ParamStr(params, 0), ParamStr(params, 1));
}

void Umka_NotifyError(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Doctor::LogError("[UmkaPlugin] %s: %s", ParamStr(params, 0), ParamStr(params, 1));
}

} // namespace

namespace UmkaHostApi {

bool RegisterCommandsModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("commands.um",
    "fn logMessage*(message: str)\n"
    "fn notifyInfo*(title: str, message: str)\n"
    "fn notifyWarning*(title: str, message: str)\n"
    "fn notifyError*(title: str, message: str)\n");

  ok = runner.AddFunc("logMessage", &Umka_Log) && ok;
  ok = runner.AddFunc("notifyInfo", &Umka_NotifyInfo) && ok;
  ok = runner.AddFunc("notifyWarning", &Umka_NotifyWarning) && ok;
  ok = runner.AddFunc("notifyError", &Umka_NotifyError) && ok;
  return ok;
}

} // namespace UmkaHostApi
