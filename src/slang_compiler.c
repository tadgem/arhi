// In-process Slang shader compiler (plain C).
//
// Mirrors the former C++ implementation exactly: the Slang SDK's COM-style
// interfaces are driven through the ABI mirror in slang/slang_c.h, and every
// diagnostic/error string, release order and bytecode post-processing step
// matches the C++ behavior byte-for-byte.

#include "arhi/shader_compiler.h"

#include "common/log.h"
#include "common/strings.h"
#include "slang/slang_c.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ArhiSlangCompiler {
    slang_global_session* globalSession;
    char** searchPaths;
    uint32_t searchPathCount;
    uint32_t searchPathCap;
};

void arhi_shader_compile_result_free(ArhiShaderCompileResult* result)
{
    if (result == NULL) {
        return;
    }
    free(result->bytecode);
    free(result->diagnostics);
    memset(result, 0, sizeof(*result));
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

// Appends a Slang diagnostics blob to the owned result string, mirroring the
// C++ appendDiagnostics: when the output is non-empty the blob is separated
// by a newline, and the blob is always released afterwards.
static void append_diagnostics(char** output, slang_blob** diagnostics)
{
    slang_blob* blob = *diagnostics;
    if (blob != NULL) {
        const size_t size = slang_blob_get_buffer_size(blob);
        if (size > 0) {
            const char* text = (const char*)slang_blob_get_buffer_pointer(blob);
            const size_t outLen = *output != NULL ? strlen(*output) : 0;
            const size_t separator = outLen > 0 ? 1 : 0;
            char* merged = malloc(outLen + separator + size + 1);
            if (merged != NULL) {
                if (separator > 0) {
                    merged[0] = '\n';
                }
                memcpy(merged + separator, text, size);
                merged[outLen + separator + size] = '\0';
                free(*output);
                *output = merged;
            }
        }
        slang_release(blob);
        *diagnostics = NULL;
    }
}

// Joins two owned diagnostic fragments the way std::string += does in C++:
// a newline is inserted between them when the first fragment is non-empty.
static char* concat_diagnostics(const char* existing, const char* extra)
{
    const size_t existingLen = existing != NULL ? strlen(existing) : 0;
    const size_t extraLen = strlen(extra);
    const size_t separator = existingLen > 0 ? 1 : 0;
    char* merged = malloc(existingLen + separator + extraLen + 1);
    if (merged == NULL) {
        return NULL;
    }
    size_t pos = 0;
    if (existingLen > 0) {
        memcpy(merged, existing, existingLen);
        pos = existingLen;
        merged[pos++] = '\n';
    }
    memcpy(merged + pos, extra, extraLen);
    merged[pos + extraLen] = '\0';
    return merged;
}

// ---------------------------------------------------------------------------
// Compile core
// ---------------------------------------------------------------------------

static ArhiShaderCompileResult compile_source_impl(ArhiSlangCompiler* compiler,
                                                   const char* source,
                                                   const char* moduleName,
                                                   const char* virtualPath,
                                                   const char* entryPoint,
                                                   ArhiShaderFormat format,
                                                   const char* extraSearchPath)
{
    ArhiShaderCompileResult result = { false, NULL, 0, NULL };
    if (compiler->globalSession == NULL) {
        result.diagnostics = arhi_dup_string("Slang global session is not initialized");
        return result;
    }

    slang_target_desc target;
    memset(&target, 0, sizeof(target));
    // Same values the C++ TargetDesc{} default member initializers produce.
    target.structure_size = sizeof(target);
    target.flags = SLANG_C_TARGET_FLAGS_DEFAULT;
    if (format == ARHI_SHADER_FORMAT_SPIRV) {
        target.format = SLANG_C_TARGET_SPIRV;
        target.profile = slang_global_session_find_profile(compiler->globalSession, "spirv_1_5");
    } else {
        target.format = SLANG_C_TARGET_WGSL;
        target.profile = 0; // SLANG_PROFILE_UNKNOWN
    }

    slang_compiler_option_entry compilerOptions[1];
    memset(compilerOptions, 0, sizeof(compilerOptions));
    uint32_t compilerOptionCount = 0;
    if (format == ARHI_SHADER_FORMAT_SPIRV) {
        compilerOptions[0].name = SLANG_C_COMPILER_OPTION_NAME_VULKAN_USE_ENTRY_POINT_NAME;
        compilerOptions[0].value.kind = SLANG_C_COMPILER_OPTION_VALUE_KIND_INT;
        compilerOptions[0].value.int_value0 = 1;
        compilerOptionCount = 1;
    }

    const bool hasExtraPath = extraSearchPath != NULL && extraSearchPath[0] != '\0';
    const uint32_t searchPathCount = compiler->searchPathCount + (hasExtraPath ? 1u : 0u);
    const char** searchPaths = NULL;
    if (searchPathCount > 0) {
        searchPaths = calloc(searchPathCount, sizeof(*searchPaths));
        if (searchPaths == NULL) {
            result.diagnostics = arhi_dup_string("Out of memory building Slang search paths");
            return result;
        }
        for (uint32_t i = 0; i < compiler->searchPathCount; ++i) {
            searchPaths[i] = compiler->searchPaths[i];
        }
        if (hasExtraPath) {
            searchPaths[compiler->searchPathCount] = extraSearchPath;
        }
    }

    slang_session_desc sessionDesc;
    memset(&sessionDesc, 0, sizeof(sessionDesc));
    // Same values the C++ SessionDesc{} default member initializers produce.
    sessionDesc.structure_size = sizeof(sessionDesc);
    sessionDesc.targets = &target;
    sessionDesc.target_count = 1;
    sessionDesc.default_matrix_layout_mode = SLANG_C_MATRIX_LAYOUT_COLUMN_MAJOR;
    sessionDesc.search_paths = searchPathCount > 0 ? searchPaths : NULL;
    sessionDesc.search_path_count = (int64_t)searchPathCount;
    sessionDesc.compiler_option_entries = compilerOptionCount > 0 ? compilerOptions : NULL;
    sessionDesc.compiler_option_entry_count = compilerOptionCount;

    slang_session* session = NULL;
    slang_module* module = NULL;
    slang_entry_point* entryPointObject = NULL;
    slang_component_type* composite = NULL;
    slang_component_type* linked = NULL;
    slang_blob* code = NULL;
    slang_blob* diagnostics = NULL;
    slang_result_t slangResult;

    slangResult = slang_global_session_create_session(compiler->globalSession, &sessionDesc, &session);
    if (SLANG_C_FAILED(slangResult) || session == NULL) {
        result.diagnostics = arhi_dup_string("Slang createSession failed");
        goto cleanup;
    }

    module = slang_session_load_module_from_source_string(session, moduleName, virtualPath, source, &diagnostics);
    append_diagnostics(&result.diagnostics, &diagnostics);
    if (module == NULL) {
        if (result.diagnostics == NULL || result.diagnostics[0] == '\0') {
            result.diagnostics = arhi_format("Slang failed to load module '%s'", moduleName);
        }
        goto cleanup;
    }

    slangResult = slang_module_find_entry_point_by_name(module, entryPoint, &entryPointObject);
    if (SLANG_C_FAILED(slangResult) || entryPointObject == NULL) {
        char* message = arhi_format("Slang entry point '%s' was not found in '%s'", entryPoint, moduleName);
        if (message != NULL) {
            char* merged = concat_diagnostics(result.diagnostics, message);
            if (merged != NULL) {
                free(result.diagnostics);
                free(message);
                result.diagnostics = merged;
            } else {
                result.diagnostics = message;
            }
        }
        goto cleanup;
    }

    // IModule/IEntryPoint upcast to IComponentType: single inheritance with the
    // vtable pointer at offset 0, so the pointers are interchangeable.
    slang_component_type* components[2];
    components[0] = (slang_component_type*)module;
    components[1] = (slang_component_type*)entryPointObject;

    slangResult = slang_session_create_composite_component_type(session, components, 2, &composite, &diagnostics);
    append_diagnostics(&result.diagnostics, &diagnostics);
    if (SLANG_C_FAILED(slangResult) || composite == NULL) {
        if (result.diagnostics == NULL || result.diagnostics[0] == '\0') {
            result.diagnostics = arhi_dup_string("Slang failed to create composite component type");
        }
        goto cleanup;
    }

    slangResult = slang_component_type_link(composite, &linked, &diagnostics);
    append_diagnostics(&result.diagnostics, &diagnostics);
    if (SLANG_C_FAILED(slangResult) || linked == NULL) {
        if (result.diagnostics == NULL || result.diagnostics[0] == '\0') {
            result.diagnostics = arhi_dup_string("Slang failed to link shader program");
        }
        goto cleanup;
    }

    slangResult = slang_component_type_get_entry_point_code(linked, 0, 0, &code, &diagnostics);
    append_diagnostics(&result.diagnostics, &diagnostics);
    if (SLANG_C_FAILED(slangResult) || code == NULL) {
        if (result.diagnostics == NULL || result.diagnostics[0] == '\0') {
            result.diagnostics = arhi_format("Slang failed to generate shader code for entry point '%s'", entryPoint);
        }
        goto cleanup;
    }

    const uint8_t* bytes = (const uint8_t*)slang_blob_get_buffer_pointer(code);
    size_t size = slang_blob_get_buffer_size(code);
    if (format == ARHI_SHADER_FORMAT_WGSL) {
        // Generated WGSL is text; drop any trailing NUL terminator Slang
        // may include so the WebGPU string view is exact.
        while (size > 0 && bytes[size - 1] == 0) {
            --size;
        }
    }
    if (size > 0) {
        result.bytecode = malloc(size);
        if (result.bytecode != NULL) {
            memcpy(result.bytecode, bytes, size);
            result.bytecodeSize = size;
            result.success = true;
        } else {
            result.diagnostics = arhi_dup_string("Out of memory copying compiled shader code");
        }
    }

cleanup:
    // Release order mirrors the C++ implementation exactly.
    if (code != NULL) {
        slang_release(code);
    }
    if (linked != NULL && linked != composite) {
        slang_release(linked);
    }
    if (composite != NULL) {
        slang_release(composite);
    }
    if (entryPointObject != NULL) {
        slang_release(entryPointObject);
    }
    if (module != NULL) {
        slang_release(module);
    }
    if (session != NULL) {
        slang_release(session);
    }
    free(searchPaths);
    return result;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

ArhiSlangCompiler* arhi_slang_compiler_create(void)
{
    ArhiSlangCompiler* compiler = calloc(1, sizeof(*compiler));
    if (compiler == NULL) {
        return NULL;
    }

    // Mirrors the C++ slang::createGlobalSession() default descriptor:
    // structureSize/apiVersion/minLanguageVersion come from the NSDMI values.
    slang_global_session_desc desc;
    memset(&desc, 0, sizeof(desc));
    desc.structure_size = sizeof(desc);
    desc.api_version = SLANG_C_API_VERSION;
    desc.min_language_version = SLANG_C_LANGUAGE_VERSION_2025;
    desc.enable_glsl = false;

    slang_result_t result = slang_createGlobalSession2(&desc, &compiler->globalSession);
    if (SLANG_C_FAILED(result) || compiler->globalSession == NULL) {
        ARHI_LOG_ERROR("slang", "failed to create Slang global session (result 0x%x)", (unsigned)result);
        compiler->globalSession = NULL;
    }
    return compiler;
}

void arhi_slang_compiler_destroy(ArhiSlangCompiler* compiler)
{
    if (compiler == NULL) {
        return;
    }
    for (uint32_t i = 0; i < compiler->searchPathCount; ++i) {
        free(compiler->searchPaths[i]);
    }
    free(compiler->searchPaths);
    if (compiler->globalSession != NULL) {
        slang_release(compiler->globalSession);
    }
    free(compiler);
}

void arhi_slang_compiler_add_search_path(ArhiSlangCompiler* compiler, const char* path)
{
    if (compiler == NULL || path == NULL || path[0] == '\0') {
        return;
    }
    if (compiler->searchPathCount == compiler->searchPathCap) {
        const uint32_t newCap = compiler->searchPathCap == 0 ? 8u : compiler->searchPathCap * 2u;
        char** grown = realloc(compiler->searchPaths, (size_t)newCap * sizeof(*grown));
        if (grown == NULL) {
            return;
        }
        compiler->searchPaths = grown;
        compiler->searchPathCap = newCap;
    }
    char* copy = arhi_dup_string(path);
    if (copy != NULL) {
        compiler->searchPaths[compiler->searchPathCount++] = copy;
    }
}

ArhiShaderCompileResult arhi_slang_compiler_compile_source(ArhiSlangCompiler* compiler,
                                                           const char* source,
                                                           const char* moduleName,
                                                           const char* virtualPath,
                                                           const char* entryPoint,
                                                           ArhiShaderFormat format)
{
    ArhiShaderCompileResult result = { false, NULL, 0, NULL };
    if (compiler == NULL || source == NULL || moduleName == NULL || virtualPath == NULL || entryPoint == NULL) {
        return result;
    }
    return compile_source_impl(compiler, source, moduleName, virtualPath, entryPoint, format, NULL);
}

ArhiShaderCompileResult arhi_slang_compiler_compile_file(ArhiSlangCompiler* compiler,
                                                         const char* path,
                                                         const char* entryPoint,
                                                         ArhiShaderFormat format)
{
    ArhiShaderCompileResult result = { false, NULL, 0, NULL };
    if (compiler == NULL || path == NULL || entryPoint == NULL) {
        return result;
    }

    FILE* file = fopen(path, "rb");
    if (file == NULL) {
        result.diagnostics = arhi_format("Failed to open shader source '%s'", path);
        return result;
    }

    char* source = NULL;
    size_t len = 0;
    size_t cap = 0;
    bool readError = false;
    for (;;) {
        const int c = fgetc(file);
        if (c == EOF) {
            break;
        }
        if (len + 1 >= cap) {
            const size_t newCap = cap == 0 ? 256 : cap * 2;
            char* grown = realloc(source, newCap);
            if (grown == NULL) {
                readError = true;
                break;
            }
            source = grown;
            cap = newCap;
        }
        source[len++] = (char)c;
    }
    if (ferror(file)) {
        readError = true;
    }
    fclose(file);

    if (readError) {
        free(source);
        result.diagnostics = arhi_format("Failed to open shader source '%s'", path);
        return result;
    }
    if (len == 0) {
        free(source);
        result.diagnostics = arhi_format("Shader source '%s' is empty", path);
        return result;
    }
    source[len] = '\0';

    // Derive moduleName / parentPath exactly like the C++ std::string version.
    char* moduleName = arhi_dup_string(path);
    char* parentPath = NULL;
    const char* lastSlash = NULL;
    for (const char* p = path; *p != '\0'; ++p) {
        if (*p == '/' || *p == '\\') {
            lastSlash = p;
        }
    }
    if (lastSlash != NULL) {
        parentPath = arhi_dup_range(path, (size_t)(lastSlash - path));
        char* tail = arhi_dup_string(lastSlash + 1);
        if (tail != NULL) {
            free(moduleName);
            moduleName = tail;
        }
    }
    const char* lastDot = NULL;
    for (const char* p = moduleName; *p != '\0'; ++p) {
        if (*p == '.') {
            lastDot = p;
        }
    }
    if (lastDot != NULL) {
        char* stem = arhi_dup_range(moduleName, (size_t)(lastDot - moduleName));
        if (stem != NULL) {
            free(moduleName);
            moduleName = stem;
        }
    }

    result = compile_source_impl(compiler, source, moduleName, path, entryPoint, format, parentPath);
    free(moduleName);
    free(parentPath);
    free(source);
    return result;
}