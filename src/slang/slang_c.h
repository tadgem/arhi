#ifndef ARHI_SLANG_C_H
#define ARHI_SLANG_C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---------------------------------------------------------------------------
// Slang C ABI bridge
//
// The bundled Slang SDK header (slang.h) is a set of COM-style interfaces plus
// typed descriptors. The interfaces are
// explicitly documented as COM-compatible, so this file mirrors the exact ABI
// pieces ARHI's runtime shader compiler uses:
//
//   * the vtable slot indices of the handful of interface methods ARHI calls,
//   * the descriptor struct layouts (pinned with static assertions).
//
// The slot indices below were verified against the bundled Slang release
// (pinned by cmake/BundleSlang.cmake); the static asserts fail the build if a
// future SDK update changes any mirrored layout. Single-inheritance chains
// (ISlangUnknown -> IComponentType -> IModule/IEntryPoint) keep every
// interface object's vtable pointer at offset 0, so interface pointers are
// interconvertible through the same base/derived pointer adjustment.
// ---------------------------------------------------------------------------

typedef int32_t slang_result_t;

#define SLANG_C_SUCCEEDED(result) ((result) >= 0)
#define SLANG_C_FAILED(result) ((result) < 0)

// ---------------------------------------------------------------------------
// Object bases
// ---------------------------------------------------------------------------

// Every Slang COM object starts with a vtable pointer.
typedef struct slang_base {
    void** vtable;
} slang_base;

typedef struct slang_blob { slang_base base; } slang_blob;
typedef struct slang_global_session { slang_base base; } slang_global_session;
typedef struct slang_session { slang_base base; } slang_session;
typedef struct slang_component_type { slang_base base; } slang_component_type;
typedef struct slang_module { slang_base base; } slang_module;
typedef struct slang_entry_point { slang_base base; } slang_entry_point;

// ISlangUnknown vtable: [0] queryInterface, [1] addRef, [2] release.
// Release works on every Slang interface object.
static inline uint32_t slang_release(void* object)
{
    typedef uint32_t (*release_fn)(void*);
    void** vtable = *(void***)object;
    return ((release_fn)vtable[2])(object);
}

// ---------------------------------------------------------------------------
// Descriptor mirrors (layouts verified against slang.h; see static asserts)
// ---------------------------------------------------------------------------

// slang::CompilerOptionValue / slang::CompilerOptionEntry
typedef struct slang_compiler_option_value {
    int32_t kind; // 0 = Int, 1 = String
    int32_t int_value0;
    int32_t int_value1;
    const char* string_value0;
    const char* string_value1;
} slang_compiler_option_value;

typedef struct slang_compiler_option_entry {
    int32_t name; // slang::CompilerOptionName
    slang_compiler_option_value value;
} slang_compiler_option_entry;

#define SLANG_C_COMPILER_OPTION_NAME_VULKAN_USE_ENTRY_POINT_NAME 52
#define SLANG_C_COMPILER_OPTION_VALUE_KIND_INT 0

// slang::TargetDesc
typedef struct slang_target_desc {
    size_t structure_size; // sizeof(slang_target_desc)
    int32_t format;        // slang::SlangCompileTarget
    uint32_t profile;      // slang::SlangProfileID
    uint32_t flags;        // slang::SlangTargetFlags
    uint32_t floating_point_mode;
    uint32_t line_directive_mode;
    bool force_glsl_scalar_buffer_layout;
    const slang_compiler_option_entry* compiler_option_entries;
    uint32_t compiler_option_entry_count;
} slang_target_desc;

#define SLANG_C_TARGET_UNKNOWN 0
#define SLANG_C_TARGET_SPIRV 6
#define SLANG_C_TARGET_WGSL 28
#define SLANG_C_PROFILE_UNKNOWN 0u
// slang::kDefaultTargetFlags == SLANG_TARGET_FLAG_GENERATE_SPIRV_DIRECTLY
#define SLANG_C_TARGET_FLAGS_DEFAULT (1u << 10)

// slang::SessionDesc
typedef struct slang_session_desc {
    size_t structure_size; // sizeof(slang_session_desc)
    const slang_target_desc* targets;
    int64_t target_count;
    uint32_t flags;
    uint32_t default_matrix_layout_mode;
    const char* const* search_paths;
    int64_t search_path_count;
    const void* preprocessor_macros; // unused by ARHI
    int64_t preprocessor_macro_count;
    void* file_system;               // unused by ARHI
    bool enable_effect_annotations;
    bool allow_glsl_syntax;
    const slang_compiler_option_entry* compiler_option_entries;
    uint32_t compiler_option_entry_count;
    bool skip_spirv_validation;
} slang_session_desc;

#define SLANG_C_MATRIX_LAYOUT_ROW_MAJOR 1u
#define SLANG_C_MATRIX_LAYOUT_COLUMN_MAJOR 2u

// SlangGlobalSessionDesc (global scope in slang.h)
typedef struct slang_global_session_desc {
    uint32_t structure_size; // sizeof(slang_global_session_desc)
    uint32_t api_version;    // SLANG_API_VERSION
    uint32_t min_language_version;
    bool enable_glsl;
    uint32_t reserved[16];
} slang_global_session_desc;

#define SLANG_C_API_VERSION 0u
#define SLANG_C_LANGUAGE_VERSION_2025 2025u

_Static_assert(sizeof(slang_compiler_option_value) == 32, "slang::CompilerOptionValue layout changed");
_Static_assert(sizeof(slang_compiler_option_entry) == 40, "slang::CompilerOptionEntry layout changed");
_Static_assert(sizeof(slang_target_desc) == 48, "slang::TargetDesc layout changed");
_Static_assert(offsetof(slang_target_desc, compiler_option_entries) == 32,
               "slang::TargetDesc layout changed");
_Static_assert(sizeof(slang_session_desc) == 96, "slang::SessionDesc layout changed");
_Static_assert(offsetof(slang_session_desc, search_paths) == 32, "slang::SessionDesc layout changed");
_Static_assert(offsetof(slang_session_desc, compiler_option_entries) == 80,
               "slang::SessionDesc layout changed");
_Static_assert(sizeof(slang_global_session_desc) == 80, "SlangGlobalSessionDesc layout changed");

// ---------------------------------------------------------------------------
// Interface calls (vtable slots verified against slang.h)
// ---------------------------------------------------------------------------

// ISlangBlob: [3] getBufferPointer, [4] getBufferSize.
static inline const void* slang_blob_get_buffer_pointer(slang_blob* blob)
{
    typedef const void* (*get_buffer_pointer_fn)(void*);
    return ((get_buffer_pointer_fn)blob->base.vtable[3])(blob);
}

static inline size_t slang_blob_get_buffer_size(slang_blob* blob)
{
    typedef size_t (*get_buffer_size_fn)(void*);
    return ((get_buffer_size_fn)blob->base.vtable[4])(blob);
}

// slang::IGlobalSession: [3] createSession, [4] findProfile.
static inline slang_result_t slang_global_session_create_session(slang_global_session* globalSession,
                                                                 const slang_session_desc* desc,
                                                                 slang_session** outSession)
{
    typedef slang_result_t (*create_session_fn)(void*, const slang_session_desc*, void*);
    return ((create_session_fn)globalSession->base.vtable[3])(globalSession, desc, outSession);
}

static inline uint32_t slang_global_session_find_profile(slang_global_session* globalSession,
                                                         const char* name)
{
    typedef uint32_t (*find_profile_fn)(void*, const char*);
    return ((find_profile_fn)globalSession->base.vtable[4])(globalSession, name);
}

// slang::ISession: [20] loadModuleFromSourceString.
static inline slang_module* slang_session_load_module_from_source_string(
    slang_session* session, const char* moduleName, const char* path, const char* source,
    slang_blob** outDiagnostics)
{
    typedef void* (*load_module_fn)(void*, const char*, const char*, const char*, void*);
    return ((load_module_fn)session->base.vtable[20])(session, moduleName, path, source, outDiagnostics);
}

// slang::ISession: [6] createCompositeComponentType.
static inline slang_result_t slang_session_create_composite_component_type(
    slang_session* session, slang_component_type* const* componentTypes, int64_t componentTypeCount,
    slang_component_type** outCompositeComponentType, slang_blob** outDiagnostics)
{
    typedef slang_result_t (*create_composite_fn)(void*, slang_component_type* const*, int64_t, void*, void*);
    return ((create_composite_fn)session->base.vtable[6])(session, componentTypes, componentTypeCount,
                                                          outCompositeComponentType, outDiagnostics);
}

// slang::IComponentType: [6] getEntryPointCode, [10] link.
static inline slang_result_t slang_component_type_get_entry_point_code(
    slang_component_type* componentType, int64_t entryPointIndex, int64_t targetIndex,
    slang_blob** outCode, slang_blob** outDiagnostics)
{
    typedef slang_result_t (*get_entry_point_code_fn)(void*, int64_t, int64_t, void*, void*);
    return ((get_entry_point_code_fn)componentType->base.vtable[6])(componentType, entryPointIndex,
                                                                    targetIndex, outCode, outDiagnostics);
}

static inline slang_result_t slang_component_type_link(slang_component_type* componentType,
                                                       slang_component_type** outLinkedComponentType,
                                                       slang_blob** outDiagnostics)
{
    typedef slang_result_t (*link_fn)(void*, void*, void*);
    return ((link_fn)componentType->base.vtable[10])(componentType, outLinkedComponentType, outDiagnostics);
}

// slang::IModule: [17] findEntryPointByName.
static inline slang_result_t slang_module_find_entry_point_by_name(slang_module* module,
                                                                   const char* name,
                                                                   slang_entry_point** outEntryPoint)
{
    typedef slang_result_t (*find_entry_point_fn)(void*, const char*, void*);
    return ((find_entry_point_fn)module->base.vtable[17])(module, name, outEntryPoint);
}

// ---------------------------------------------------------------------------
// Exported C-linkage SDK entry points (declared in slang.h behind language-linkage guards)
// ---------------------------------------------------------------------------

slang_result_t slang_createGlobalSession2(const slang_global_session_desc* desc,
                                          slang_global_session** outGlobalSession);

#endif /* ARHI_SLANG_C_H */
