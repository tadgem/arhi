#ifndef ARHI_COMMON_RUNTIME_SHADER_H
#define ARHI_COMMON_RUNTIME_SHADER_H

#include "arhi/arhi.h"

// Locates the shaders directory: the ARHI_SHADER_DIR environment variable,
// then <executable dir>/shaders, then <cwd>/shaders, then the build-time
// default (ARHI_DEFAULT_SHADER_DIR) or "shaders". Returns an owned string
// (free with free()) or NULL on allocation failure.
char* example_find_shader_directory(void);

typedef struct ExampleRuntimeShaderLibrary ExampleRuntimeShaderLibrary;

ExampleRuntimeShaderLibrary* example_runtime_shader_library_create(ArhiDevice* device);
void example_runtime_shader_library_destroy(ExampleRuntimeShaderLibrary* library);

ArhiShaderModule example_runtime_shader_create_module(ExampleRuntimeShaderLibrary* library,
                                                      const char* fileName,
                                                      const char* entryPoint,
                                                      uint32_t stage,
                                                      const char* label);

#endif /* ARHI_COMMON_RUNTIME_SHADER_H */
