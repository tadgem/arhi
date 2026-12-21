#ifndef ARHI_LOG_H
#define ARHI_LOG_H

#include <stdarg.h>
#include <stdio.h>

// Mirrors the earlier logger byte-for-byte so stderr output is unchanged:
// "[arhi:<backend>] <LEVEL>: <message>\n" on stderr.

static inline void arhi_log_message(const char* level, const char* backend, const char* format, ...)
{
    fprintf(stderr, "[arhi:%s] %s: ", backend, level);
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fprintf(stderr, "\n");
}

#define ARHI_LOG_ERROR(backend, ...) arhi_log_message("ERROR", backend, __VA_ARGS__)
#define ARHI_LOG_WARN(backend, ...) arhi_log_message("WARN", backend, __VA_ARGS__)
#define ARHI_LOG_INFO(backend, ...) arhi_log_message("INFO", backend, __VA_ARGS__)

#endif /* ARHI_LOG_H */
