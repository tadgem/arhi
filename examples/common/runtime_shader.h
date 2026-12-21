#ifndef ARHI_COMMON_RUNTIME_SHADER_H
#define ARHI_COMMON_RUNTIME_SHADER_H

#include "arhi/arhi.h"

// Example-side helper that locates the shaders directory, compiles Slang
// shaders at runtime for the active backend's language, and uploads them to
// the RHI as shader modules (mirrors arhi_example::RuntimeShaderLibrary from
// the earlier implementation).

// Locates the shaders directory: the ARHI_SHADER_DIR environment variable,
// then <executable dir>/shaders, then <cwd>/shaders, then the build-time
// default (ARHI_DEFAULT_SHADER_DIR) or "shaders". Returns an owned string
// (free with free()) or NULL on allocation failure.
char* example_find_shader_directory(void);

typedef struct ExampleRuntimeShaderLibrary ExampleRuntimeShaderLibrary;

// Creates the library for `device` (returns NULL when the Slang compiler or
// the directory lookup fails).
ExampleRuntimeShaderLibrary* example_runtime_shader_library_create(ArhiDevice* device);
void example_runtime_shader_library_destroy(ExampleRuntimeShaderLibrary* library);

// Compiles fileName/entryPoint for the device's backend language and uploads
// it; returns the module handle or ARHI_HANDLE_INVALID on failure.
ArhiShaderModule example_runtime_shader_create_module(ExampleRuntimeShaderLibrary* library,
                                                      const char* fileName,
                                                      const char* entryPoint,
                                                      uint32_t stage,
                                                      const char* label);

#endif /* ARHI_COMMON_RUNTIME_SHADER_H */
