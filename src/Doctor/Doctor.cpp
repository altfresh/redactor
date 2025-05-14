#include "Doctor.hpp"
#include "Basics/StringBuf.hpp"

struct doctor_state
{
    stringbuf StrBuf;
    Doctor::log Logs[1024];
    usz Count;

};

static doctor_state DoctorState;

void AddLog(Doctor::log::type Type, str Message)
{
    Doctor::log Log = {};
    Log.Type = Type;
    Log.Message = Message;
    DoctorState.Logs[DoctorState.Count++] = Log;
}

void Doctor::Init()
{
    DoctorState.StrBuf = stringbuf::Make(1<<16);
    DoctorState.Count = 0;
}

void Doctor::LogInfo(const char *Message, ...)
{
    va_list Args;
    va_start(Args, Message);
    AddLog(Doctor::log::type::Info, DoctorState.StrBuf.AddFormatV(Message, Args));
    va_end(Args);
}

void Doctor::LogError(const char *Message, ...)
{
    va_list Args;
    va_start(Args, Message);
    AddLog(Doctor::log::type::Error, DoctorState.StrBuf.AddFormatV(Message, Args));
    va_end(Args);
}

void Doctor::LogWarning(const char *Message, ...)
{
    va_list Args;
    va_start(Args, Message);
    AddLog(Doctor::log::type::Warning, DoctorState.StrBuf.AddFormatV(Message, Args));
    va_end(Args);
}

void Doctor::GetLogs(log **Logs, usz *Count)
{
    *Logs = DoctorState.Logs;
    *Count = DoctorState.Count;
}

void Doctor::Deinit()
{
    DoctorState.StrBuf.Free();
}