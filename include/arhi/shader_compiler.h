#ifndef ARHI_SHADER_COMPILER_H
#define ARHI_SHADER_COMPILER_H

#include "arhi/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---------------------------------------------------------------------------
// Shader compile results
//
// Fields are owned by the result; release with
// arhi_shader_compile_result_free() (which also resets the struct).
// ---------------------------------------------------------------------------

typedef struct ArhiShaderCompileResult {
    bool success;
    uint8_t* bytecode;   // compiled SPIR-V / WGSL bytes; NULL when none
    size_t bytecodeSize;
    char* diagnostics;   // NUL-terminated diagnostics text; NULL when empty
} ArhiShaderCompileResult;

void arhi_shader_compile_result_free(ArhiShaderCompileResult* result);

// ---------------------------------------------------------------------------
// Slang compiler
//
// In-process Slang compiler for runtime shader compilation. A single instance
// owns a Slang global session (which caches the core module); each compile call
// creates a session for the requested output format, loads the shader source,
// links the entry point, and emits SPIR-V or WGSL bytecode/source.
//
// The bundled Slang SDK does not expose a directly usable C header, so this
// translation unit drives the SDK's COM-style interfaces through the ABI
// mirror in src/slang/slang_c.h (vtable slots and descriptor layouts are pinned there
// with static assertions against the bundled Slang version).
// ---------------------------------------------------------------------------

typedef struct ArhiSlangCompiler ArhiSlangCompiler;

ArhiSlangCompiler* arhi_slang_compiler_create(void);
void arhi_slang_compiler_destroy(ArhiSlangCompiler* compiler);

// Adds a directory to the compiler's include search path. Empty paths are ignored.
void arhi_slang_compiler_add_search_path(ArhiSlangCompiler* compiler, const char* path);

// Compiles one entry point from source text. moduleName and virtualPath are
// used for diagnostics/import resolution.
ArhiShaderCompileResult arhi_slang_compiler_compile_source(ArhiSlangCompiler* compiler,
                                                           const char* source,
                                                           const char* moduleName,
                                                           const char* virtualPath,
                                                           const char* entryPoint,
                                                           ArhiShaderFormat format);

// Reads a .slang file from disk and compiles one entry point.
ArhiShaderCompileResult arhi_slang_compiler_compile_file(ArhiSlangCompiler* compiler,
                                                         const char* path,
                                                         const char* entryPoint,
                                                         ArhiShaderFormat format);

#endif /* ARHI_SHADER_COMPILER_H */
