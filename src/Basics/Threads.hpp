#pragma once

// The web build has no pthreads. Constructing a std::thread there throws
// std::system_error, which aborts the whole page under -fno-exceptions, so
// anything that would start a worker thread must check this first.
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
#define REDACTOR_NO_THREADS 1
#endif
