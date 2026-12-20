#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---------------------------------------------------------------------------
// Backends
// ---------------------------------------------------------------------------

typedef enum ArhiBackend {
    ARHI_BACKEND_AUTO = 0,
    ARHI_BACKEND_VULKAN = 1,
    ARHI_BACKEND_WEBGPU = 2,
} ArhiBackend;

// Returns "vulkan", "webgpu" or "auto" for the given backend.
const char* arhi_backend_name(ArhiBackend backend);

#define ARHI_MAX_FRAMES_IN_FLIGHT 2u

// ---------------------------------------------------------------------------
// Pixel formats
// ---------------------------------------------------------------------------

typedef enum ArhiFormat {
    ARHI_FORMAT_UNDEFINED = 0,
    ARHI_FORMAT_R8G8B8A8_UNORM,
    ARHI_FORMAT_R8G8B8A8_SRGB,
    ARHI_FORMAT_B8G8R8A8_UNORM,
    ARHI_FORMAT_B8G8R8A8_SRGB,
    ARHI_FORMAT_R32G32B32A32_FLOAT,
    ARHI_FORMAT_R32G32B32_FLOAT,
    ARHI_FORMAT_R32G32_FLOAT,
    ARHI_FORMAT_R32_FLOAT,
    ARHI_FORMAT_D32_FLOAT,
} ArhiFormat;

// Bytes per pixel for the given format (0 for ARHI_FORMAT_UNDEFINED).
uint32_t arhi_format_pixel_size(ArhiFormat format);

// ---------------------------------------------------------------------------
// Index / vertex formats
// ---------------------------------------------------------------------------

typedef enum ArhiIndexFormat {
    ARHI_INDEX_FORMAT_U16 = 0,
    ARHI_INDEX_FORMAT_U32,
} ArhiIndexFormat;

typedef enum ArhiVertexFormat {
    ARHI_VERTEX_FORMAT_FLOAT = 0,
    ARHI_VERTEX_FORMAT_FLOAT2,
    ARHI_VERTEX_FORMAT_FLOAT3,
    ARHI_VERTEX_FORMAT_FLOAT4,
    ARHI_VERTEX_FORMAT_UINT4,
    ARHI_VERTEX_FORMAT_UNORM8_4,
} ArhiVertexFormat;

typedef enum ArhiVertexStepMode {
    ARHI_VERTEX_STEP_MODE_VERTEX = 0,
    ARHI_VERTEX_STEP_MODE_INSTANCE,
} ArhiVertexStepMode;

typedef enum ArhiTextureViewDimension {
    ARHI_TEXTURE_VIEW_DIMENSION_2D = 0,
    ARHI_TEXTURE_VIEW_DIMENSION_2D_ARRAY,
} ArhiTextureViewDimension;

typedef enum ArhiCompareOp {
    ARHI_COMPARE_OP_LESS = 0,
    ARHI_COMPARE_OP_LESS_EQUAL,
    ARHI_COMPARE_OP_EQUAL,
    ARHI_COMPARE_OP_GREATER,
    ARHI_COMPARE_OP_GREATER_EQUAL,
    ARHI_COMPARE_OP_NOT_EQUAL,
    ARHI_COMPARE_OP_ALWAYS,
    ARHI_COMPARE_OP_NEVER,
} ArhiCompareOp;

// Bytes per vertex attribute element (0 for unknown formats).
uint32_t arhi_vertex_format_size(ArhiVertexFormat format);

// ---------------------------------------------------------------------------
// Shader formats
// ---------------------------------------------------------------------------

typedef enum ArhiShaderFormat {
    ARHI_SHADER_FORMAT_SPIRV = 0,
    ARHI_SHADER_FORMAT_WGSL,
} ArhiShaderFormat;

// ---------------------------------------------------------------------------
// Topology / culling / binding / render pass ops
// ---------------------------------------------------------------------------

typedef enum ArhiPrimitiveTopology {
    ARHI_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST = 0,
    ARHI_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
    ARHI_PRIMITIVE_TOPOLOGY_LINE_LIST,
} ArhiPrimitiveTopology;

typedef enum ArhiCullMode {
    ARHI_CULL_MODE_NONE = 0,
    ARHI_CULL_MODE_FRONT,
    ARHI_CULL_MODE_BACK,
} ArhiCullMode;

typedef enum ArhiBindingType {
    ARHI_BINDING_TYPE_UNIFORM_BUFFER = 0,
    ARHI_BINDING_TYPE_STORAGE_BUFFER,
    ARHI_BINDING_TYPE_SAMPLED_TEXTURE,
    ARHI_BINDING_TYPE_SAMPLER,
    ARHI_BINDING_TYPE_STORAGE_TEXTURE,
    ARHI_BINDING_TYPE_ACCELERATION_STRUCTURE,
    ARHI_BINDING_TYPE_READONLY_STORAGE_BUFFER,
} ArhiBindingType;

typedef enum ArhiLoadOp {
    ARHI_LOAD_OP_CLEAR = 0,
    ARHI_LOAD_OP_LOAD,
} ArhiLoadOp;

typedef enum ArhiStoreOp {
    ARHI_STORE_OP_STORE = 0,
    ARHI_STORE_OP_DISCARD,
} ArhiStoreOp;

// ---------------------------------------------------------------------------
// Usage flags (bit masks)
// ---------------------------------------------------------------------------

#define ARHI_BUFFER_USAGE_NONE     0u
#define ARHI_BUFFER_USAGE_VERTEX   (1u << 0)
#define ARHI_BUFFER_USAGE_INDEX    (1u << 1)
#define ARHI_BUFFER_USAGE_UNIFORM  (1u << 2)
#define ARHI_BUFFER_USAGE_STORAGE  (1u << 3)
#define ARHI_BUFFER_USAGE_COPY_SRC (1u << 4)
#define ARHI_BUFFER_USAGE_COPY_DST (1u << 5)

#define ARHI_TEXTURE_USAGE_NONE          0u
#define ARHI_TEXTURE_USAGE_RENDER_TARGET (1u << 0)
#define ARHI_TEXTURE_USAGE_STORAGE       (1u << 1)
#define ARHI_TEXTURE_USAGE_SAMPLED       (1u << 2)
#define ARHI_TEXTURE_USAGE_COPY_SRC      (1u << 3)
#define ARHI_TEXTURE_USAGE_COPY_DST      (1u << 4)

#define ARHI_SHADER_STAGE_NONE        0u
#define ARHI_SHADER_STAGE_VERTEX      (1u << 0)
#define ARHI_SHADER_STAGE_FRAGMENT    (1u << 1)
#define ARHI_SHADER_STAGE_COMPUTE     (1u << 2)
#define ARHI_SHADER_STAGE_RAY_GENERATION (1u << 3)
#define ARHI_SHADER_STAGE_MISS        (1u << 4)
#define ARHI_SHADER_STAGE_CLOSEST_HIT (1u << 5)
#define ARHI_SHADER_STAGE_ANY_HIT     (1u << 6)
#define ARHI_SHADER_STAGE_INTERSECTION (1u << 7)

// True when every bit in `flag` is set in `value`.
static inline bool arhi_has_flag(uint32_t value, uint32_t flag)
{
    return (value & flag) != 0u;
}

// ---------------------------------------------------------------------------
// Native windows
// ---------------------------------------------------------------------------

typedef enum ArhiNativeWindowType {
    ARHI_NATIVE_WINDOW_TYPE_NONE = 0,
    ARHI_NATIVE_WINDOW_TYPE_XLIB,
    ARHI_NATIVE_WINDOW_TYPE_WAYLAND,
    ARHI_NATIVE_WINDOW_TYPE_WIN32,
    ARHI_NATIVE_WINDOW_TYPE_COCOA,
} ArhiNativeWindowType;

typedef struct ArhiNativeWindow {
    ArhiNativeWindowType type;
    void* display;  // Xlib Display* or Wayland wl_display*
    void* surface;  // Wayland wl_surface*
    uint64_t window; // Xlib Window / Win32 HWND / Cocoa NSWindow
    uint32_t width;
    uint32_t height;
} ArhiNativeWindow;

// ---------------------------------------------------------------------------
// Device descriptor
// ---------------------------------------------------------------------------

typedef struct ArhiDeviceDesc {
    ArhiBackend backend;          // ARHI_BACKEND_AUTO
    const char* applicationName;  // borrowed; NULL selects "arhi"
    bool enableValidation;
    ArhiNativeWindow window;      // type NONE selects headless offscreen rendering
    uint32_t width;               // e.g. 1280
    uint32_t height;              // e.g. 720
} ArhiDeviceDesc;

// ---------------------------------------------------------------------------
// Allocation statistics
// ---------------------------------------------------------------------------

typedef struct ArhiAllocationStats {
    uint64_t allocatedBytes;
    uint64_t peakAllocatedBytes;
    uint64_t reservedBytes;
    uint64_t allocationCount;
    uint64_t blockCount;
} ArhiAllocationStats;

#ifdef __cplusplus
}
#endif
