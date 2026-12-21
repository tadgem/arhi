#ifndef ARHI_STRINGS_H
#define ARHI_STRINGS_H

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Small string-allocation helpers (kept local so the library builds under
// strict -std=c11 without POSIX feature macros).

// NUL-terminated copy of s; NULL when s is NULL or allocation fails.
static inline char* arhi_dup_string(const char* s)
{
    if (s == NULL) {
        return NULL;
    }
    const size_t len = strlen(s);
    char* copy = malloc(len + 1u);
    if (copy != NULL) {
        memcpy(copy, s, len + 1u);
    }
    return copy;
}

// Copy of the first len bytes of s, NUL-terminated; NULL on allocation failure.
static inline char* arhi_dup_range(const char* s, size_t len)
{
    char* copy = malloc(len + 1u);
    if (copy != NULL) {
        memcpy(copy, s, len);
        copy[len] = '\0';
    }
    return copy;
}

// Heap-allocated printf-style string; NULL on allocation failure or bad format.
static inline char* arhi_format(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    int needed = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (needed < 0) {
        return NULL;
    }
    char* out = malloc((size_t)needed + 1u);
    if (out != NULL) {
        va_start(args, format);
        vsnprintf(out, (size_t)needed + 1u, format, args);
        va_end(args);
    }
    return out;
}

#endif /* ARHI_STRINGS_H */
