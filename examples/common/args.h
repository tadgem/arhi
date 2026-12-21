#ifndef ARHI_COMMON_ARGS_H
#define ARHI_COMMON_ARGS_H

#include "arhi/arhi.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct ExampleOptions {
    ArhiBackend backend;
    bool headless;
    uint32_t width;
    uint32_t height;
    uint32_t frames;
    const char* screenshot;
    const char* model;
    bool help;
} ExampleOptions;

void example_print_usage(const char* application);

bool example_parse_options(int argc, char** argv, ExampleOptions* options);

#endif /* ARHI_COMMON_ARGS_H */
