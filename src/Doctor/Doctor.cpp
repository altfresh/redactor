#include "Doctor.hpp"
#include "Basics/StrBuf.hpp"
#include <chrono>
#include "Basics/Vec.hpp"

struct doctor_state
{
    strbuf StrBuf;
    vec<Doctor::log> Logs;

};

static doctor_state DoctorState;

void AddLog(Doctor::log::type Type, str Message)
{
    Doctor::log Log = {};
    Log.Type = Type;
    Log.Message = Message;
    DoctorState.Logs.Append(Log);
}

void Doctor::Init()
{
    DoctorState.Logs = vec<Doctor::log>::Create();
    DoctorState.StrBuf = strbuf::Create(1<<16);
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
    *Logs = DoctorState.Logs.Get(0);
    *Count = DoctorState.Logs.Count();
}

void Doctor::Deinit()
{
    DoctorState.StrBuf.Destroy();
}

void Doctor::Profile(const char *Name, std::function<void()> Function)
{
    auto Start = std::chrono::high_resolution_clock::now();
    Function();
    auto End = std::chrono::high_resolution_clock::now();
    auto Duration = std::chrono::duration_cast<std::chrono::microseconds>(End - Start);
    LogInfo("Profile: %s took %lld microseconds", Name, Duration.count());
}
