#include "logging.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <time.h>

#ifdef _WIN32
#define localtime_r(time, tm) localtime_s(tm, time)
#endif

void get_timestamp(char *timestamp, size_t size)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(timestamp, size, "%Y-%m-%d %H:%M:%S", &tm);
}

void log_info(const char *fmt, ...)
{
    char timestamp[100];
    get_timestamp(timestamp, sizeof(timestamp));

    fprintf(stderr, "[INFO] %s ", timestamp);
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
}

void log_error(const char *fmt, ...)
{
    char timestamp[100];
    get_timestamp(timestamp, sizeof(timestamp));

    fprintf(stderr, "[ERROR] %s ", timestamp);
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
}

void log_fatal(const char *fmt, ...)
{
    char timestamp[100];
    get_timestamp(timestamp, sizeof(timestamp));

    fprintf(stderr, "[FATAL] %s ", timestamp);
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
    exit(1);
}