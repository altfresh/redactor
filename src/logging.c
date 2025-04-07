#include "logging.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

void log_info(const char *fmt, ...)
{
    fprintf(stderr, "[INFO] ");
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
}

void log_error(const char *fmt, ...)
{
    fprintf(stderr, "[ERROR] ");
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
}

void log_fatal(const char *fmt, ...)
{
    fprintf(stderr, "[FATAL] ");
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
    exit(1);
}