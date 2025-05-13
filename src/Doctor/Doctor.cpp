#include "Doctor.hpp"
#include "Basics/StringBuf.hpp"

struct doctor_state
{
    stringbuf StrBuf;
    str Logs[1024];
    usz Count;

};

static doctor_state DoctorState;

void Doctor::Init()
{
    DoctorState.StrBuf = stringbuf::Make(1<<16);
    DoctorState.Count = 0;
}

void Doctor::LogInfo(const char *Message, ...)
{
    va_list Args;
    va_start(Args, Message);
    DoctorState.Logs[DoctorState.Count++] = DoctorState.StrBuf.AddFormatV(Message, Args);
    va_end(Args);
}

void Doctor::GetLogs(str **Logs, usz *Count)
{
    *Logs = DoctorState.Logs;
    *Count = DoctorState.Count;
}

void Doctor::Deinit()
{
    DoctorState.StrBuf.Free();
}