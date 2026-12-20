// Command-line parsing for the example applications; mirrors
// arhi_example::parseOptions from the former C++ implementation, including
// the exact messages.

#include "args.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void example_print_usage(const char* application)
{
    printf(
        "Usage: %s [options]\n"
        "  --backend <auto|vulkan|webgpu>  Select RHI backend (default: auto)\n"
        "  --headless                      Render offscreen without a window\n"
        "  --width <pixels>                Framebuffer width (default: 960)\n"
        "  --height <pixels>               Framebuffer height (default: 540)\n"
        "  --frames <count>                Stop after count frames\n"
        "  --screenshot <path.ppm>         Save the final headless frame as PPM\n"
        "  --model <path>                  glTF model to load (gltf_model example)\n"
        "  --help                          Show this message\n",
        application);
}

// Advances *index past the option and returns its value, or NULL when the
// value is missing (mirrors the requireValue lambda).
static const char* require_value(int argc, char** argv, int* index)
{
    if (*index + 1 >= argc) {
        return NULL;
    }
    return argv[++(*index)];
}

bool example_parse_options(int argc, char** argv, ExampleOptions* options)
{
    options->backend = ARHI_BACKEND_AUTO;
    options->headless = false;
    options->width = 960;
    options->height = 540;
    options->frames = 0;
    options->screenshot = NULL;
    options->model = NULL;
    options->help = false;

    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            options->help = true;
            return true;
        }
        if (strcmp(arg, "--headless") == 0) {
            options->headless = true;
            continue;
        }
        if (strcmp(arg, "--backend") == 0) {
            const char* value = require_value(argc, argv, &i);
            if (value == NULL) {
                fprintf(stderr, "Missing value for --backend\n");
                return false;
            }
            if (strcmp(value, "vulkan") == 0) {
                options->backend = ARHI_BACKEND_VULKAN;
            } else if (strcmp(value, "webgpu") == 0) {
                options->backend = ARHI_BACKEND_WEBGPU;
            } else if (strcmp(value, "auto") == 0) {
                options->backend = ARHI_BACKEND_AUTO;
            } else {
                fprintf(stderr, "Unknown backend '%s'\n", value);
                return false;
            }
            continue;
        }
        if (strcmp(arg, "--width") == 0) {
            const char* value = require_value(argc, argv, &i);
            if (value == NULL) {
                fprintf(stderr, "Missing value for --width\n");
                return false;
            }
            const long parsed = strtol(value, NULL, 10);
            if (parsed <= 0) {
                fprintf(stderr, "Invalid width '%s'\n", value);
                return false;
            }
            options->width = (uint32_t)parsed;
            continue;
        }
        if (strcmp(arg, "--height") == 0) {
            const char* value = require_value(argc, argv, &i);
            if (value == NULL) {
                fprintf(stderr, "Missing value for --height\n");
                return false;
            }
            const long parsed = strtol(value, NULL, 10);
            if (parsed <= 0) {
                fprintf(stderr, "Invalid height '%s'\n", value);
                return false;
            }
            options->height = (uint32_t)parsed;
            continue;
        }
        if (strcmp(arg, "--frames") == 0) {
            const char* value = require_value(argc, argv, &i);
            if (value == NULL) {
                fprintf(stderr, "Missing value for --frames\n");
                return false;
            }
            const long parsed = strtol(value, NULL, 10);
            if (parsed < 0) {
                fprintf(stderr, "Invalid frame count '%s'\n", value);
                return false;
            }
            options->frames = (uint32_t)parsed;
            continue;
        }
        if (strcmp(arg, "--screenshot") == 0) {
            const char* value = require_value(argc, argv, &i);
            if (value == NULL) {
                fprintf(stderr, "Missing value for --screenshot\n");
                return false;
            }
            options->screenshot = value;
            continue;
        }
        if (strcmp(arg, "--model") == 0) {
            const char* value = require_value(argc, argv, &i);
            if (value == NULL) {
                fprintf(stderr, "Missing value for --model\n");
                return false;
            }
            options->model = value;
            continue;
        }
        fprintf(stderr, "Unknown option '%s'\n", arg);
        return false;
    }
    return true;
}
