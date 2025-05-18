#ifndef DOCTOR_HPP
#define DOCTOR_HPP

#include "Basics/Defines.hpp"
#include <functional>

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
void Profile(const char *Name, std::function<void()> Function);

};

#endif