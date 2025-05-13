#ifndef DOCTOR_HPP
#define DOCTOR_HPP

#include "Basics/Defines.hpp"

namespace Doctor
{

void Init();
void GetLogs(str **Logs, usz *Count);
void LogInfo(const char *Message, ...);
void Deinit();

};

#endif