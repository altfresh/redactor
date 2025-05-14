#ifndef DOCTOR_HPP
#define DOCTOR_HPP

#include "Basics/Defines.hpp"

namespace Doctor
{

struct log
{
    enum class type
    {
        Info,
        Error,
        Warning
    };
    type Type;
    str Message;
};

void Init();
void GetLogs(log **Logs, usz *Count);
void LogInfo(const char *Message, ...);
void LogError(const char *Message, ...);
void LogWarning(const char *Message, ...);
void Deinit();

};

#endif