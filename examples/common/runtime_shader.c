// Example-side runtime Slang shader compilation; mirrors
// arhi_example::RuntimeShaderLibrary and findShaderDirectory() from the
// former C++ implementation (std::filesystem replaced with POSIX calls).

#define _POSIX_C_SOURCE 200809L

#include "runtime_shader.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct ExampleRuntimeShaderLibrary {
    ArhiDevice* device;
    ArhiSlangCompiler* compiler;
    char* directory; // owned
};

static bool is_directory(const char* path)
{
    if (path == NULL || path[0] == '\0') {
        return false;
    }
    struct stat info;
    if (stat(path, &info) != 0) {
        return false;
    }
    return S_ISDIR(info.st_mode);
}

char* example_find_shader_directory(void)
{
    const char* environment = getenv("ARHI_SHADER_DIR");
    if (environment != NULL && environment[0] != '\0') {
        if (is_directory(environment)) {
            return strdup(environment);
        }
        fprintf(stderr, "[example] WARN: ARHI_SHADER_DIR '%s' is not a directory\n", environment);
    }

    char executablePath[PATH_MAX];
    const ssize_t linkLength = readlink("/proc/self/exe", executablePath, sizeof(executablePath) - 1);
    if (linkLength >= 0) {
        executablePath[linkLength] = '\0';
        char* separator = strrchr(executablePath, '/');
        if (separator != NULL) {
            *separator = '\0'; // executable directory
            char candidate[PATH_MAX + 16];
            snprintf(candidate, sizeof(candidate), "%s/shaders", executablePath);
            if (is_directory(candidate)) {
                return strdup(candidate);
            }
        }
    }

    char workingDirectory[PATH_MAX];
    if (getcwd(workingDirectory, sizeof(workingDirectory)) != NULL) {
        char candidate[PATH_MAX + 16];
        snprintf(candidate, sizeof(candidate), "%s/shaders", workingDirectory);
        if (is_directory(candidate)) {
            return strdup(candidate);
        }
    }

#ifdef ARHI_DEFAULT_SHADER_DIR
    return strdup(ARHI_DEFAULT_SHADER_DIR);
#else
    return strdup("shaders");
#endif
}

ExampleRuntimeShaderLibrary* example_runtime_shader_library_create(ArhiDevice* device)
{
    ExampleRuntimeShaderLibrary* library = calloc(1, sizeof(*library));
    if (library == NULL) {
        return NULL;
    }
    library->device = device;
    library->compiler = arhi_slang_compiler_create();
    if (library->compiler == NULL) {
        free(library);
        return NULL;
    }
    library->directory = example_find_shader_directory();
    if (library->directory == NULL) {
        arhi_slang_compiler_destroy(library->compiler);
        free(library);
        return NULL;
    }
    arhi_slang_compiler_add_search_path(library->compiler, library->directory);
    printf("[example] runtime Slang compiler: shaders from %s\n", library->directory);
    return library;
}

void example_runtime_shader_library_destroy(ExampleRuntimeShaderLibrary* library)
{
    if (library == NULL) {
        return;
    }
    if (library->compiler != NULL) {
        arhi_slang_compiler_destroy(library->compiler);
        library->compiler = NULL;
    }
    free(library->directory);
    library->directory = NULL;
    free(library);
}

ArhiShaderModule example_runtime_shader_create_module(ExampleRuntimeShaderLibrary* library,
                                                      const char* fileName,
                                                      const char* entryPoint,
                                                      uint32_t stage,
                                                      const char* label)
{
    const ArhiShaderFormat format =
        arhi_device_backend(library->device) == ARHI_BACKEND_VULKAN ? ARHI_SHADER_FORMAT_SPIRV
                                                                    : ARHI_SHADER_FORMAT_WGSL;
    char filePath[PATH_MAX + 16];
    snprintf(filePath, sizeof(filePath), "%s/%s", library->directory, fileName);

    ArhiShaderCompileResult compiled =
        arhi_slang_compiler_compile_file(library->compiler, filePath, entryPoint, format);
    if (compiled.diagnostics != NULL && compiled.diagnostics[0] != '\0') {
        fprintf(stderr, "[example] Slang diagnostics for %s (entry '%s'):\n%s\n",
                filePath, entryPoint, compiled.diagnostics);
    }
    if (!compiled.success) {
        fprintf(stderr, "[example] ERROR: failed to compile %s entry '%s'\n", filePath, entryPoint);
        arhi_shader_compile_result_free(&compiled);
        return ARHI_HANDLE_INVALID;
    }

    ArhiShaderModuleDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.label = label;
    desc.stage = stage;
    desc.format = format;
    desc.entryPoint = entryPoint;
    desc.bytecode = compiled.bytecode;
    desc.bytecodeSize = compiled.bytecodeSize;
    ArhiShaderModule module = arhi_device_create_shader_module(library->device, &desc);
    if (!arhi_handle_valid(module)) {
        fprintf(stderr, "[example] ERROR: createShaderModule failed for %s entry '%s'\n",
                filePath, entryPoint);
    }
    arhi_shader_compile_result_free(&compiled);
    return module;
}
