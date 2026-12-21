#ifndef ARHI_COMMON_ARGS_H
#define ARHI_COMMON_ARGS_H

#include "arhi/arhi.h"

#include <stdbool.h>
#include <stdint.h>

// Command-line options shared by the example applications (mirrors
// arhi_example::Options from the earlier implementation, plus the
// gltf_model example's --model option).
typedef struct ExampleOptions {
    ArhiBackend backend;   // ARHI_BACKEND_AUTO
    bool headless;
    uint32_t width;        // 960 by default
    uint32_t height;       // 540 by default
    uint32_t frames;       // 0 = until window close (or 2 frames headless)
    const char* screenshot; // headless PPM output path; borrowed from argv, NULL when unset
    const char* model;     // glTF model path (gltf_model only); borrowed from argv,
                           // NULL when unset (the example falls back to its bundled asset)
    bool help;
} ExampleOptions;

void example_print_usage(const char* application);

// Parses argc/argv into options, applying the defaults above first. Returns
// false after printing an error message for malformed input.
bool example_parse_options(int argc, char** argv, ExampleOptions* options);

#endif /* ARHI_COMMON_ARGS_H */
