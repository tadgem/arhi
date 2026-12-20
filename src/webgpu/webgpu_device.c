// WebGPU device backend; mirrors wgpu::WebGpuDevice and
// wgpu::WebGpuCommandEncoder from the former C++ implementation line-for-line
// (same log messages, same control flow, same wgpu call sequences).
//
// Differences forced by the language conversion:
// - Descriptor `label` fields that were stored write-only are dropped.
// - std::string / std::vector members become owned C strings / dynamic arrays.
// - readbackFrame() writes into a caller-provided buffer and returns bool.

#include "webgpu_device.h"

#include "../common/log.h"
#include "../common/slots.h"
#include "../common/strings.h"
#include "webgpu_allocator.h"

#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static uint64_t align_up(uint64_t value, uint64_t alignment)
{
    if (alignment <= 1) {
        return value;
    }
    const uint64_t remainder = value % alignment;
    return remainder == 0 ? value : value + (alignment - remainder);
}

// Heap copy of a WGPUStringView; "" for a null view, NULL only on OOM.
static char* wgpu_to_string(WGPUStringView view)
{
    if (view.data == NULL) {
        return arhi_dup_string("");
    }
    const size_t length = view.length == WGPU_STRLEN ? strlen(view.data) : view.length;
    return arhi_dup_range(view.data, length);
}

static WGPUStringView wgpu_make_string_view(const char* text)
{
    if (text == NULL) {
        return (WGPUStringView) { NULL, 0 };
    }
    return (WGPUStringView) { text, strlen(text) };
}

static WGPUTextureFormat wgpu_to_format(ArhiFormat format)
{
    switch (format) {
    case ARHI_FORMAT_R8G8B8A8_UNORM:
        return WGPUTextureFormat_RGBA8Unorm;
    case ARHI_FORMAT_R8G8B8A8_SRGB:
        return WGPUTextureFormat_RGBA8UnormSrgb;
    case ARHI_FORMAT_B8G8R8A8_UNORM:
        return WGPUTextureFormat_BGRA8Unorm;
    case ARHI_FORMAT_B8G8R8A8_SRGB:
        return WGPUTextureFormat_BGRA8UnormSrgb;
    case ARHI_FORMAT_R32G32B32A32_FLOAT:
        return WGPUTextureFormat_RGBA32Float;
    case ARHI_FORMAT_R32G32_FLOAT:
        return WGPUTextureFormat_RG32Float;
    case ARHI_FORMAT_R32_FLOAT:
        return WGPUTextureFormat_R32Float;
    case ARHI_FORMAT_D32_FLOAT:
        return WGPUTextureFormat_Depth32Float;
    case ARHI_FORMAT_R32G32B32_FLOAT:
    case ARHI_FORMAT_UNDEFINED:
    default:
        return WGPUTextureFormat_Undefined;
    }
}

static bool wgpu_is_depth_format(ArhiFormat format)
{
    return format == ARHI_FORMAT_D32_FLOAT;
}

static ArhiFormat wgpu_from_format(WGPUTextureFormat format)
{
    switch (format) {
    case WGPUTextureFormat_RGBA8Unorm:
        return ARHI_FORMAT_R8G8B8A8_UNORM;
    case WGPUTextureFormat_RGBA8UnormSrgb:
        return ARHI_FORMAT_R8G8B8A8_SRGB;
    case WGPUTextureFormat_BGRA8Unorm:
        return ARHI_FORMAT_B8G8R8A8_UNORM;
    case WGPUTextureFormat_BGRA8UnormSrgb:
        return ARHI_FORMAT_B8G8R8A8_SRGB;
    case WGPUTextureFormat_RGBA32Float:
        return ARHI_FORMAT_R32G32B32A32_FLOAT;
    case WGPUTextureFormat_RG32Float:
        return ARHI_FORMAT_R32G32_FLOAT;
    case WGPUTextureFormat_R32Float:
        return ARHI_FORMAT_R32_FLOAT;
    case WGPUTextureFormat_Depth32Float:
        return ARHI_FORMAT_D32_FLOAT;
    default:
        return ARHI_FORMAT_UNDEFINED;
    }
}

static WGPUVertexFormat wgpu_to_vertex_format(ArhiVertexFormat format)
{
    switch (format) {
    case ARHI_VERTEX_FORMAT_FLOAT:
        return WGPUVertexFormat_Float32;
    case ARHI_VERTEX_FORMAT_FLOAT2:
        return WGPUVertexFormat_Float32x2;
    case ARHI_VERTEX_FORMAT_FLOAT3:
        return WGPUVertexFormat_Float32x3;
    case ARHI_VERTEX_FORMAT_FLOAT4:
        return WGPUVertexFormat_Float32x4;
    case ARHI_VERTEX_FORMAT_UINT4:
        return WGPUVertexFormat_Uint32x4;
    case ARHI_VERTEX_FORMAT_UNORM8_4:
        return WGPUVertexFormat_Unorm8x4;
    default:
        return WGPUVertexFormat_Float32;
    }
}

static WGPUCompareFunction wgpu_to_compare_op(ArhiCompareOp op)
{
    switch (op) {
    case ARHI_COMPARE_OP_LESS:
        return WGPUCompareFunction_Less;
    case ARHI_COMPARE_OP_LESS_EQUAL:
        return WGPUCompareFunction_LessEqual;
    case ARHI_COMPARE_OP_EQUAL:
        return WGPUCompareFunction_Equal;
    case ARHI_COMPARE_OP_GREATER:
        return WGPUCompareFunction_Greater;
    case ARHI_COMPARE_OP_GREATER_EQUAL:
        return WGPUCompareFunction_GreaterEqual;
    case ARHI_COMPARE_OP_NOT_EQUAL:
        return WGPUCompareFunction_NotEqual;
    case ARHI_COMPARE_OP_ALWAYS:
        return WGPUCompareFunction_Always;
    case ARHI_COMPARE_OP_NEVER:
    default:
        return WGPUCompareFunction_Never;
    }
}

static WGPUIndexFormat wgpu_to_index_format(ArhiIndexFormat format)
{
    return format == ARHI_INDEX_FORMAT_U32 ? WGPUIndexFormat_Uint32 : WGPUIndexFormat_Uint16;
}

static WGPUPrimitiveTopology wgpu_to_topology(ArhiPrimitiveTopology topology)
{
    switch (topology) {
    case ARHI_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:
        return WGPUPrimitiveTopology_TriangleList;
    case ARHI_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP:
        return WGPUPrimitiveTopology_TriangleStrip;
    case ARHI_PRIMITIVE_TOPOLOGY_LINE_LIST:
        return WGPUPrimitiveTopology_LineList;
    default:
        return WGPUPrimitiveTopology_TriangleList;
    }
}

static WGPUCullMode wgpu_to_cull_mode(ArhiCullMode mode)
{
    switch (mode) {
    case ARHI_CULL_MODE_NONE:
        return WGPUCullMode_None;
    case ARHI_CULL_MODE_FRONT:
        return WGPUCullMode_Front;
    case ARHI_CULL_MODE_BACK:
        return WGPUCullMode_Back;
    default:
        return WGPUCullMode_None;
    }
}

static WGPUBufferUsage wgpu_to_buffer_usage(uint32_t usage)
{
    WGPUBufferUsage flags = WGPUBufferUsage_CopyDst;
    if (arhi_has_flag(usage, ARHI_BUFFER_USAGE_VERTEX)) {
        flags |= WGPUBufferUsage_Vertex;
    }
    if (arhi_has_flag(usage, ARHI_BUFFER_USAGE_INDEX)) {
        flags |= WGPUBufferUsage_Index;
    }
    if (arhi_has_flag(usage, ARHI_BUFFER_USAGE_UNIFORM)) {
        flags |= WGPUBufferUsage_Uniform;
    }
    if (arhi_has_flag(usage, ARHI_BUFFER_USAGE_STORAGE)) {
        flags |= WGPUBufferUsage_Storage;
    }
    if (arhi_has_flag(usage, ARHI_BUFFER_USAGE_COPY_SRC)) {
        flags |= WGPUBufferUsage_CopySrc;
    }
    if (arhi_has_flag(usage, ARHI_BUFFER_USAGE_COPY_DST)) {
        flags |= WGPUBufferUsage_CopyDst;
    }
    return flags;
}

static WGPUTextureUsage wgpu_to_texture_usage(uint32_t usage)
{
    WGPUTextureUsage flags = WGPUTextureUsage_None;
    if (arhi_has_flag(usage, ARHI_TEXTURE_USAGE_RENDER_TARGET)) {
        flags |= WGPUTextureUsage_RenderAttachment;
    }
    if (arhi_has_flag(usage, ARHI_TEXTURE_USAGE_STORAGE)) {
        flags |= WGPUTextureUsage_StorageBinding;
    }
    if (arhi_has_flag(usage, ARHI_TEXTURE_USAGE_SAMPLED)) {
        flags |= WGPUTextureUsage_TextureBinding;
    }
    if (arhi_has_flag(usage, ARHI_TEXTURE_USAGE_COPY_SRC)) {
        flags |= WGPUTextureUsage_CopySrc;
    }
    if (arhi_has_flag(usage, ARHI_TEXTURE_USAGE_COPY_DST)) {
        flags |= WGPUTextureUsage_CopyDst;
    }
    return flags;
}

static WGPUShaderStage wgpu_to_visibility(uint32_t visibility)
{
    WGPUShaderStage flags = WGPUShaderStage_None;
    if (arhi_has_flag(visibility, ARHI_SHADER_STAGE_VERTEX)) {
        flags |= WGPUShaderStage_Vertex;
    }
    if (arhi_has_flag(visibility, ARHI_SHADER_STAGE_FRAGMENT)) {
        flags |= WGPUShaderStage_Fragment;
    }
    if (arhi_has_flag(visibility, ARHI_SHADER_STAGE_COMPUTE)) {
        flags |= WGPUShaderStage_Compute;
    }
    return flags;
}

static bool wgpu_has_ray_tracing_visibility(uint32_t visibility)
{
    const uint32_t rayStages =
        ARHI_SHADER_STAGE_RAY_GENERATION | ARHI_SHADER_STAGE_MISS | ARHI_SHADER_STAGE_CLOSEST_HIT |
        ARHI_SHADER_STAGE_ANY_HIT | ARHI_SHADER_STAGE_INTERSECTION;
    return (visibility & rayStages) != 0u;
}

static void wgpu_log_callback(WGPULogLevel level, WGPUStringView message, void* userdata)
{
    (void)userdata;
    char* text = wgpu_to_string(message);
    if (level == WGPULogLevel_Error) {
        ARHI_LOG_ERROR("webgpu", "wgpu: %s", text != NULL ? text : "");
    } else if (level == WGPULogLevel_Warn) {
        ARHI_LOG_WARN("webgpu", "wgpu: %s", text != NULL ? text : "");
    }
    free(text);
}

static void on_uncaptured_error(WGPUDevice const* device, WGPUErrorType type, WGPUStringView message,
                                void* userdata1, void* userdata2)
{
    (void)device;
    (void)userdata1;
    (void)userdata2;
    char* text = wgpu_to_string(message);
    ARHI_LOG_ERROR("webgpu", "device error (type %u): %s", (unsigned)type, text != NULL ? text : "");
    free(text);
}

static void on_device_lost(WGPUDevice const* device, WGPUDeviceLostReason reason, WGPUStringView message,
                           void* userdata1, void* userdata2)
{
    (void)device;
    (void)userdata1;
    (void)userdata2;
    char* text = wgpu_to_string(message);
    ARHI_LOG_ERROR("webgpu", "device lost (reason %u): %s", (unsigned)reason, text != NULL ? text : "");
    free(text);
}

typedef struct wgpu_adapter_request_state {
    WGPUAdapter adapter;
    bool done;
    char* error; // owned copy of the failure message
} wgpu_adapter_request_state;

static void on_adapter_requested(WGPURequestAdapterStatus status, WGPUAdapter adapter,
                                 WGPUStringView message, void* userdata1, void* userdata2)
{
    (void)userdata2;
    wgpu_adapter_request_state* state = userdata1;
    state->done = true;
    if (status == WGPURequestAdapterStatus_Success) {
        state->adapter = adapter;
    } else {
        state->error = wgpu_to_string(message);
    }
}

typedef struct wgpu_device_request_state {
    WGPUDevice device;
    bool done;
    char* error; // owned copy of the failure message
} wgpu_device_request_state;

static void on_device_requested(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message,
                                void* userdata1, void* userdata2)
{
    (void)userdata2;
    wgpu_device_request_state* state = userdata1;
    state->done = true;
    if (status == WGPURequestDeviceStatus_Success) {
        state->device = device;
    } else {
        state->error = wgpu_to_string(message);
    }
}

typedef struct wgpu_map_request_state {
    bool done;
    WGPUMapAsyncStatus status; // initialized to Error below (Success is not 0)
    char* error;               // owned copy of the failure message
} wgpu_map_request_state;

static void on_buffer_mapped(WGPUMapAsyncStatus status, WGPUStringView message, void* userdata1,
                             void* userdata2)
{
    (void)userdata2;
    wgpu_map_request_state* state = userdata1;
    state->done = true;
    state->status = status;
    if (status != WGPUMapAsyncStatus_Success) {
        state->error = wgpu_to_string(message);
    }
}

// ---------------------------------------------------------------------------
// Slot structs
//
// Every slot struct begins with `bool alive` as required by the slot-array
// helpers in common/slots.h.
// ---------------------------------------------------------------------------

typedef struct wgpu_buffer_slot {
    bool alive;
    WGPUBuffer buffer;
    uint64_t size;
    uint32_t usage;
    uint64_t accountedSize;
} wgpu_buffer_slot;

typedef struct wgpu_texture_slot {
    bool alive;
    WGPUTexture texture;
    ArhiFormat format;
    uint32_t width;
    uint32_t height;
    uint32_t mipLevels;
    uint32_t arrayLayers;
    uint32_t usage;
    uint64_t accountedSize;
    bool owned;
} wgpu_texture_slot;

typedef struct wgpu_texture_view_slot {
    bool alive;
    WGPUTextureView view;
    ArhiTexture texture; // stored write-only (kept for structural parity)
} wgpu_texture_view_slot;

typedef struct wgpu_sampler_slot {
    bool alive;
    WGPUSampler sampler;
} wgpu_sampler_slot;

typedef struct wgpu_shader_module_slot {
    bool alive;
    WGPUShaderModule module;
    uint32_t stage;
    char* entryPoint; // owned duplicate; used as the pipeline stage entry point
} wgpu_shader_module_slot;

typedef struct wgpu_pipeline_slot {
    bool alive;
    WGPURenderPipeline renderPipeline;
    WGPUComputePipeline computePipeline;
    bool isCompute;
} wgpu_pipeline_slot;

typedef struct wgpu_bind_group_layout_slot {
    bool alive;
    WGPUBindGroupLayout layout;
    ArhiBindGroupLayoutEntry* entries; // owned copy; used by createBindGroup lookups
    uint32_t entryCount;
} wgpu_bind_group_layout_slot;

typedef struct wgpu_pipeline_layout_slot {
    bool alive;
    WGPUPipelineLayout layout;
} wgpu_pipeline_layout_slot;

typedef struct wgpu_bind_group_slot {
    bool alive;
    WGPUBindGroup bindGroup;
} wgpu_bind_group_slot;

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------

typedef struct wgpu_command_encoder wgpu_command_encoder;

typedef struct wgpu_device {
    // First member: the object is castable to ArhiDevice*.
    ArhiDevice base;

    bool valid;
    bool headless;
    char* deviceName; // owned
    uint32_t width;
    uint32_t height;
    ArhiFormat colorFormat;
    WGPUTextureFormat surfaceFormat;

    WGPUInstance instance;
    WGPUAdapter adapter;
    WGPUDevice deviceHandle;
    WGPUQueue queue;
    WGPUSurface surface;

    wgpu_allocator* allocator;

    // Headless target
    ArhiTexture headlessTexture;
    ArhiTextureView headlessView;

    // Frame state
    wgpu_command_encoder* encoder;
    bool frameActive;
    uint32_t frameCounter;
    WGPUTexture currentSurfaceTexture;
    ArhiTextureView currentFrameView;
    ArhiTexture currentHeadlessTarget;
    ArhiTexture lastFrameTexture;

    // Slots
    ArhiSlotArray buffers;
    ArhiSlotArray textures;
    ArhiSlotArray textureViews;
    ArhiSlotArray samplers;
    ArhiSlotArray shaderModules;
    ArhiSlotArray pipelines;
    ArhiSlotArray bindGroupLayouts;
    ArhiSlotArray pipelineLayouts;
    ArhiSlotArray bindGroups;
} wgpu_device;

struct wgpu_command_encoder {
    // First member: the object is castable to ArhiCommandEncoder*.
    ArhiCommandEncoder base;

    wgpu_device* device;
    WGPUCommandEncoder encoder;
    WGPURenderPassEncoder renderPass;
    WGPUComputePassEncoder computePass;
};

// ---------------------------------------------------------------------------
// Forward declarations
// ---------------------------------------------------------------------------

static bool wgpu_device_initialize(wgpu_device* device, const ArhiDeviceDesc* desc);
static bool wgpu_create_instance(wgpu_device* device, const ArhiDeviceDesc* desc);
static bool wgpu_create_surface(wgpu_device* device, const ArhiNativeWindow* window);
static bool wgpu_request_adapter(wgpu_device* device);
static bool wgpu_request_device(wgpu_device* device);
static bool wgpu_create_swapchain_configuration(wgpu_device* device);
static bool wgpu_create_headless_target(wgpu_device* device);
static void wgpu_destroy_headless_target(wgpu_device* device);
static void wgpu_release_surface_frame(wgpu_device* device);
static void wgpu_resize(wgpu_device* device, uint32_t width, uint32_t height);
static void wgpu_wait_idle(wgpu_device* device);
static void destroy_all_resources(wgpu_device* device);

static ArhiBuffer wgpu_create_buffer(wgpu_device* device, const ArhiBufferDesc* desc);
static void wgpu_destroy_buffer(wgpu_device* device, ArhiBuffer buffer);
static void wgpu_update_buffer(wgpu_device* device, ArhiBuffer buffer, const void* data, size_t size,
                               uint64_t offset);
static ArhiTexture wgpu_create_texture(wgpu_device* device, const ArhiTextureDesc* desc);
static void wgpu_destroy_texture(wgpu_device* device, ArhiTexture texture);
static void wgpu_update_texture(wgpu_device* device, ArhiTexture texture, const void* data,
                                uint64_t rowPitchBytes);
static void wgpu_update_texture_layer(wgpu_device* device, ArhiTexture texture, uint32_t layer,
                                      uint32_t mipLevel, const void* data, uint64_t rowPitchBytes);
static ArhiTextureView wgpu_create_texture_view(wgpu_device* device, ArhiTexture texture);
static void wgpu_destroy_texture_view(wgpu_device* device, ArhiTextureView view);
static ArhiSampler wgpu_create_sampler(wgpu_device* device, const ArhiSamplerDesc* desc);
static void wgpu_destroy_sampler(wgpu_device* device, ArhiSampler sampler);
static ArhiShaderModule wgpu_create_shader_module(wgpu_device* device, const ArhiShaderModuleDesc* desc);
static void wgpu_destroy_shader_module(wgpu_device* device, ArhiShaderModule shader);
static ArhiBindGroupLayout wgpu_create_bind_group_layout(wgpu_device* device,
                                                         const ArhiBindGroupLayoutDesc* desc);
static void wgpu_destroy_bind_group_layout(wgpu_device* device, ArhiBindGroupLayout layout);
static ArhiPipelineLayout wgpu_create_pipeline_layout(wgpu_device* device,
                                                      const ArhiPipelineLayoutDesc* desc);
static void wgpu_destroy_pipeline_layout(wgpu_device* device, ArhiPipelineLayout layout);
static ArhiPipeline wgpu_create_render_pipeline(wgpu_device* device, const ArhiRenderPipelineDesc* desc);
static ArhiPipeline wgpu_create_compute_pipeline(wgpu_device* device, const ArhiComputePipelineDesc* desc);
static void wgpu_destroy_pipeline(wgpu_device* device, ArhiPipeline pipeline);
static ArhiBindGroup wgpu_create_bind_group(wgpu_device* device, const ArhiBindGroupDesc* desc);
static void wgpu_destroy_bind_group(wgpu_device* device, ArhiBindGroup bindGroup);
static ArhiFrameInfo wgpu_begin_frame(wgpu_device* device);
static void wgpu_end_frame(wgpu_device* device);
static bool wgpu_readback_frame(wgpu_device* device, uint8_t* pixels, size_t capacity);

static wgpu_command_encoder* wgpu_command_encoder_create(wgpu_device* device);
static void wgpu_encoder_on_begin_frame(wgpu_command_encoder* encoder, WGPUCommandEncoder commandEncoder);
static WGPUCommandBuffer wgpu_encoder_finish(wgpu_command_encoder* encoder);

// Public vtable wrappers (ArhiDevice* signatures).
static ArhiBackend wgpu_backend(ArhiDevice* device);
static const char* wgpu_device_name(ArhiDevice* device);
static bool wgpu_supports_ray_tracing(ArhiDevice* device);
static ArhiFormat wgpu_color_format(ArhiDevice* device);
static uint32_t wgpu_width(ArhiDevice* device);
static uint32_t wgpu_height(ArhiDevice* device);
static bool wgpu_is_headless(ArhiDevice* device);
static void wgpu_device_release(ArhiDevice* device);
static void wgpu_public_resize(ArhiDevice* device, uint32_t width, uint32_t height);
static void wgpu_public_wait_idle(ArhiDevice* device);
static ArhiAllocator* wgpu_public_allocator(ArhiDevice* device);
static ArhiBuffer wgpu_public_create_buffer(ArhiDevice* device, const ArhiBufferDesc* desc);
static void wgpu_public_destroy_buffer(ArhiDevice* device, ArhiBuffer buffer);
static void wgpu_public_update_buffer(ArhiDevice* device, ArhiBuffer buffer, const void* data, size_t size,
                                      uint64_t offset);
static ArhiTexture wgpu_public_create_texture(ArhiDevice* device, const ArhiTextureDesc* desc);
static void wgpu_public_destroy_texture(ArhiDevice* device, ArhiTexture texture);
static void wgpu_public_update_texture(ArhiDevice* device, ArhiTexture texture, const void* data,
                                       uint64_t rowPitchBytes);
static void wgpu_public_update_texture_layer(ArhiDevice* device, ArhiTexture texture, uint32_t layer,
                                             uint32_t mipLevel, const void* data,
                                             uint64_t rowPitchBytes);
static ArhiTextureView wgpu_public_create_texture_view(ArhiDevice* device, ArhiTexture texture);
static void wgpu_public_destroy_texture_view(ArhiDevice* device, ArhiTextureView view);
static ArhiSampler wgpu_public_create_sampler(ArhiDevice* device, const ArhiSamplerDesc* desc);
static void wgpu_public_destroy_sampler(ArhiDevice* device, ArhiSampler sampler);
static ArhiShaderModule wgpu_public_create_shader_module(ArhiDevice* device,
                                                         const ArhiShaderModuleDesc* desc);
static void wgpu_public_destroy_shader_module(ArhiDevice* device, ArhiShaderModule shader);
static ArhiBindGroupLayout wgpu_public_create_bind_group_layout(ArhiDevice* device,
                                                                const ArhiBindGroupLayoutDesc* desc);
static void wgpu_public_destroy_bind_group_layout(ArhiDevice* device, ArhiBindGroupLayout layout);
static ArhiPipelineLayout wgpu_public_create_pipeline_layout(ArhiDevice* device,
                                                             const ArhiPipelineLayoutDesc* desc);
static void wgpu_public_destroy_pipeline_layout(ArhiDevice* device, ArhiPipelineLayout layout);
static ArhiPipeline wgpu_public_create_render_pipeline(ArhiDevice* device,
                                                       const ArhiRenderPipelineDesc* desc);
static ArhiPipeline wgpu_public_create_compute_pipeline(ArhiDevice* device,
                                                        const ArhiComputePipelineDesc* desc);
static void wgpu_public_destroy_pipeline(ArhiDevice* device, ArhiPipeline pipeline);
static ArhiBindGroup wgpu_public_create_bind_group(ArhiDevice* device, const ArhiBindGroupDesc* desc);
static void wgpu_public_destroy_bind_group(ArhiDevice* device, ArhiBindGroup bindGroup);
static ArhiAccelerationStructure wgpu_public_create_bottom_level_acceleration_structure(
    ArhiDevice* device, const ArhiBottomLevelAccelerationStructureDesc* desc);
static ArhiAccelerationStructure wgpu_public_create_top_level_acceleration_structure(
    ArhiDevice* device, const ArhiTopLevelAccelerationStructureDesc* desc);
static void wgpu_public_destroy_acceleration_structure(ArhiDevice* device,
                                                       ArhiAccelerationStructure accelerationStructure);
static ArhiRayTracingPipeline wgpu_public_create_ray_tracing_pipeline(
    ArhiDevice* device, const ArhiRayTracingPipelineDesc* desc);
static void wgpu_public_destroy_ray_tracing_pipeline(ArhiDevice* device, ArhiRayTracingPipeline pipeline);
static ArhiFrameInfo wgpu_public_begin_frame(ArhiDevice* device);
static void wgpu_public_end_frame(ArhiDevice* device);
static bool wgpu_public_readback_frame(ArhiDevice* device, uint8_t* pixels, size_t capacity);

// ---------------------------------------------------------------------------
// Command encoder
// ---------------------------------------------------------------------------

static void wgpu_public_begin_render_pass(ArhiCommandEncoder* encoder, const ArhiRenderPassDesc* desc)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    if (self->encoder == NULL) {
        ARHI_LOG_ERROR("webgpu", "beginRenderPass called outside of a frame");
        return;
    }
    if (self->renderPass != NULL) {
        ARHI_LOG_ERROR("webgpu", "beginRenderPass called while a render pass is already active");
        return;
    }
    wgpu_texture_view_slot* view =
        ARHI_SLOT_GET(self->device->textureViews, wgpu_texture_view_slot, desc->colorTarget);
    if (view == NULL) {
        ARHI_LOG_ERROR("webgpu", "beginRenderPass: invalid color target view");
        return;
    }

    WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    attachment.view = view->view;
    attachment.loadOp = desc->colorLoadOp == ARHI_LOAD_OP_CLEAR ? WGPULoadOp_Clear : WGPULoadOp_Load;
    attachment.storeOp = desc->colorStoreOp == ARHI_STORE_OP_DISCARD ? WGPUStoreOp_Discard : WGPUStoreOp_Store;
    attachment.clearValue.r = (double)desc->clearColor[0];
    attachment.clearValue.g = (double)desc->clearColor[1];
    attachment.clearValue.b = (double)desc->clearColor[2];
    attachment.clearValue.a = (double)desc->clearColor[3];

    WGPURenderPassDepthStencilAttachment depthAttachment = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    bool hasDepth = false;
    if (arhi_handle_valid(desc->depthTarget)) {
        wgpu_texture_view_slot* depthView =
            ARHI_SLOT_GET(self->device->textureViews, wgpu_texture_view_slot, desc->depthTarget);
        if (depthView == NULL) {
            ARHI_LOG_ERROR("webgpu", "beginRenderPass: invalid depth target view");
            return;
        }
        depthAttachment.view = depthView->view;
        depthAttachment.depthLoadOp =
            desc->depthLoadOp == ARHI_LOAD_OP_CLEAR ? WGPULoadOp_Clear : WGPULoadOp_Load;
        depthAttachment.depthStoreOp =
            desc->depthStoreOp == ARHI_STORE_OP_DISCARD ? WGPUStoreOp_Discard : WGPUStoreOp_Store;
        depthAttachment.depthClearValue = (double)desc->depthClearValue;
        depthAttachment.depthReadOnly = WGPU_FALSE;
        depthAttachment.stencilLoadOp = WGPULoadOp_Undefined;
        depthAttachment.stencilStoreOp = WGPUStoreOp_Undefined;
        hasDepth = true;
    }

    WGPURenderPassDescriptor renderPassDesc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    renderPassDesc.colorAttachmentCount = 1;
    renderPassDesc.colorAttachments = &attachment;
    renderPassDesc.depthStencilAttachment = hasDepth ? &depthAttachment : NULL;
    self->renderPass = wgpuCommandEncoderBeginRenderPass(self->encoder, &renderPassDesc);
    if (self->renderPass == NULL) {
        ARHI_LOG_ERROR("webgpu", "failed to begin render pass");
    }
}

static void wgpu_public_end_render_pass(ArhiCommandEncoder* encoder)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    if (self->renderPass == NULL) {
        return;
    }
    wgpuRenderPassEncoderEnd(self->renderPass);
    wgpuRenderPassEncoderRelease(self->renderPass);
    self->renderPass = NULL;
}

static void wgpu_public_set_scissor(ArhiCommandEncoder* encoder, int32_t x, int32_t y,
                                    uint32_t width, uint32_t height)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    if (self->renderPass == NULL) {
        ARHI_LOG_ERROR("webgpu", "setScissor called outside of a render pass");
        return;
    }
    if (x < 0) {
        x = 0;
    }
    if (y < 0) {
        y = 0;
    }
    wgpuRenderPassEncoderSetScissorRect(self->renderPass, (uint32_t)x, (uint32_t)y, width, height);
}

static void wgpu_public_set_pipeline(ArhiCommandEncoder* encoder, ArhiPipeline pipeline)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    wgpu_pipeline_slot* slot = ARHI_SLOT_GET(self->device->pipelines, wgpu_pipeline_slot, pipeline);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "setPipeline: invalid pipeline");
        return;
    }
    if (self->renderPass != NULL) {
        if (slot->isCompute) {
            ARHI_LOG_ERROR("webgpu", "setPipeline: compute pipeline bound inside render pass");
            return;
        }
        wgpuRenderPassEncoderSetPipeline(self->renderPass, slot->renderPipeline);
    } else if (self->computePass != NULL) {
        if (!slot->isCompute) {
            ARHI_LOG_ERROR("webgpu", "setPipeline: render pipeline bound inside compute pass");
            return;
        }
        wgpuComputePassEncoderSetPipeline(self->computePass, slot->computePipeline);
    } else {
        ARHI_LOG_ERROR("webgpu", "setPipeline called outside of a pass");
    }
}

static void wgpu_public_set_bind_group(ArhiCommandEncoder* encoder, uint32_t group, ArhiBindGroup bindGroup)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    wgpu_bind_group_slot* slot = ARHI_SLOT_GET(self->device->bindGroups, wgpu_bind_group_slot, bindGroup);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "setBindGroup: invalid bind group");
        return;
    }
    if (self->renderPass != NULL) {
        wgpuRenderPassEncoderSetBindGroup(self->renderPass, group, slot->bindGroup, 0, NULL);
    } else if (self->computePass != NULL) {
        wgpuComputePassEncoderSetBindGroup(self->computePass, group, slot->bindGroup, 0, NULL);
    } else {
        ARHI_LOG_ERROR("webgpu", "setBindGroup called outside of a pass");
    }
}

static void wgpu_public_set_vertex_buffer(ArhiCommandEncoder* encoder, uint32_t slot, ArhiBuffer buffer,
                                          uint64_t offset)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    if (self->renderPass == NULL) {
        ARHI_LOG_ERROR("webgpu", "setVertexBuffer called outside of a render pass");
        return;
    }
    wgpu_buffer_slot* bufferSlot = ARHI_SLOT_GET(self->device->buffers, wgpu_buffer_slot, buffer);
    if (bufferSlot == NULL) {
        ARHI_LOG_ERROR("webgpu", "setVertexBuffer: invalid buffer");
        return;
    }
    wgpuRenderPassEncoderSetVertexBuffer(self->renderPass, slot, bufferSlot->buffer, offset, WGPU_WHOLE_SIZE);
}

static void wgpu_public_set_index_buffer(ArhiCommandEncoder* encoder, ArhiBuffer buffer,
                                         ArhiIndexFormat format, uint64_t offset)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    if (self->renderPass == NULL) {
        ARHI_LOG_ERROR("webgpu", "setIndexBuffer called outside of a render pass");
        return;
    }
    wgpu_buffer_slot* bufferSlot = ARHI_SLOT_GET(self->device->buffers, wgpu_buffer_slot, buffer);
    if (bufferSlot == NULL) {
        ARHI_LOG_ERROR("webgpu", "setIndexBuffer: invalid buffer");
        return;
    }
    wgpuRenderPassEncoderSetIndexBuffer(self->renderPass, bufferSlot->buffer,
                                        wgpu_to_index_format(format), offset, WGPU_WHOLE_SIZE);
}

static void wgpu_public_draw(ArhiCommandEncoder* encoder, uint32_t vertexCount, uint32_t instanceCount,
                             uint32_t firstVertex, uint32_t firstInstance)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    if (self->renderPass == NULL) {
        return;
    }
    wgpuRenderPassEncoderDraw(self->renderPass, vertexCount, instanceCount, firstVertex, firstInstance);
}

static void wgpu_public_draw_indexed(ArhiCommandEncoder* encoder, uint32_t indexCount,
                                     uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset,
                                     uint32_t firstInstance)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    if (self->renderPass == NULL) {
        return;
    }
    wgpuRenderPassEncoderDrawIndexed(self->renderPass, indexCount, instanceCount, firstIndex,
                                     vertexOffset, firstInstance);
}

static void wgpu_public_begin_compute_pass(ArhiCommandEncoder* encoder)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    if (self->encoder == NULL) {
        ARHI_LOG_ERROR("webgpu", "beginComputePass called outside of a frame");
        return;
    }
    if (self->computePass != NULL) {
        ARHI_LOG_ERROR("webgpu", "beginComputePass called while a compute pass is already active");
        return;
    }
    WGPUComputePassDescriptor desc = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    self->computePass = wgpuCommandEncoderBeginComputePass(self->encoder, &desc);
    if (self->computePass == NULL) {
        ARHI_LOG_ERROR("webgpu", "failed to begin compute pass");
    }
}

static void wgpu_public_end_compute_pass(ArhiCommandEncoder* encoder)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    if (self->computePass == NULL) {
        return;
    }
    wgpuComputePassEncoderEnd(self->computePass);
    wgpuComputePassEncoderRelease(self->computePass);
    self->computePass = NULL;
}

static void wgpu_public_dispatch(ArhiCommandEncoder* encoder, uint32_t groupCountX, uint32_t groupCountY,
                                 uint32_t groupCountZ)
{
    wgpu_command_encoder* self = (wgpu_command_encoder*)encoder;
    if (self->computePass == NULL) {
        ARHI_LOG_ERROR("webgpu", "dispatch called outside of a compute pass");
        return;
    }
    wgpuComputePassEncoderDispatchWorkgroups(self->computePass, groupCountX, groupCountY, groupCountZ);
}

static void wgpu_public_trace_rays(ArhiCommandEncoder* encoder, ArhiRayTracingPipeline pipeline,
                                   ArhiBindGroup bindGroup, uint32_t width, uint32_t height,
                                   uint32_t depth)
{
    (void)encoder;
    (void)pipeline;
    (void)bindGroup;
    (void)width;
    (void)height;
    (void)depth;
    ARHI_LOG_ERROR("webgpu", "ray tracing is unsupported by the WebGPU backend (traceRays)");
}

static const ArhiCommandEncoderVtable wgpu_command_encoder_vtable = {
    wgpu_public_begin_render_pass,
    wgpu_public_end_render_pass,
    wgpu_public_set_scissor,
    wgpu_public_set_pipeline,
    wgpu_public_set_bind_group,
    wgpu_public_set_vertex_buffer,
    wgpu_public_set_index_buffer,
    wgpu_public_draw,
    wgpu_public_draw_indexed,
    wgpu_public_begin_compute_pass,
    wgpu_public_end_compute_pass,
    wgpu_public_dispatch,
    wgpu_public_trace_rays,
};

static wgpu_command_encoder* wgpu_command_encoder_create(wgpu_device* device)
{
    wgpu_command_encoder* encoder = calloc(1, sizeof(*encoder));
    if (encoder == NULL) {
        return NULL;
    }
    encoder->base.vtable = &wgpu_command_encoder_vtable;
    encoder->device = device;
    return encoder;
}

static void wgpu_encoder_on_begin_frame(wgpu_command_encoder* encoder, WGPUCommandEncoder commandEncoder)
{
    encoder->encoder = commandEncoder;
    encoder->renderPass = NULL;
    encoder->computePass = NULL;
}

static WGPUCommandBuffer wgpu_encoder_finish(wgpu_command_encoder* encoder)
{
    if (encoder->renderPass != NULL) {
        ARHI_LOG_ERROR("webgpu", "frame ended while a render pass was still active");
        wgpuRenderPassEncoderEnd(encoder->renderPass);
        wgpuRenderPassEncoderRelease(encoder->renderPass);
        encoder->renderPass = NULL;
    }
    if (encoder->computePass != NULL) {
        ARHI_LOG_ERROR("webgpu", "frame ended while a compute pass was still active");
        wgpuComputePassEncoderEnd(encoder->computePass);
        wgpuComputePassEncoderRelease(encoder->computePass);
        encoder->computePass = NULL;
    }
    if (encoder->encoder == NULL) {
        return NULL;
    }
    WGPUCommandBuffer commandBuffer = wgpuCommandEncoderFinish(encoder->encoder, NULL);
    wgpuCommandEncoderRelease(encoder->encoder);
    encoder->encoder = NULL;
    return commandBuffer;
}

// ---------------------------------------------------------------------------
// Device setup
// ---------------------------------------------------------------------------

static bool wgpu_device_initialize(wgpu_device* device, const ArhiDeviceDesc* desc)
{
    device->width = desc->width != 0 ? desc->width : 1;
    device->height = desc->height != 0 ? desc->height : 1;
    device->headless = desc->window.type == ARHI_NATIVE_WINDOW_TYPE_NONE;
    device->allocator = wgpu_allocator_create();
    if (device->allocator == NULL) {
        ARHI_LOG_ERROR("webgpu", "failed to create the WebGPU allocator");
        return false;
    }

    if (!wgpu_create_instance(device, desc)) {
        return false;
    }
    if (!device->headless) {
        if (!wgpu_create_surface(device, &desc->window)) {
            return false;
        }
    }
    if (!wgpu_request_adapter(device)) {
        return false;
    }
    if (!wgpu_request_device(device)) {
        return false;
    }
    if (!device->headless) {
        if (!wgpu_create_swapchain_configuration(device)) {
            return false;
        }
    } else {
        device->colorFormat = ARHI_FORMAT_R8G8B8A8_UNORM;
        if (!wgpu_create_headless_target(device)) {
            return false;
        }
    }

    device->encoder = wgpu_command_encoder_create(device);
    if (device->encoder == NULL) {
        ARHI_LOG_ERROR("webgpu", "failed to create the command encoder");
        return false;
    }

    device->valid = true;
    ARHI_LOG_INFO("webgpu", "initialized %s (ray tracing not supported)",
                  device->deviceName != NULL ? device->deviceName : "");
    return true;
}

static bool wgpu_create_instance(wgpu_device* device, const ArhiDeviceDesc* desc)
{
    wgpuSetLogLevel(WGPULogLevel_Warn);
    wgpuSetLogCallback(wgpu_log_callback, NULL);

    WGPUInstanceExtras extras;
    memset(&extras, 0, sizeof(extras));
    extras.chain.sType = (WGPUSType)WGPUSType_InstanceExtras;
    extras.chain.next = NULL;
    extras.backends = WGPUInstanceBackend_Vulkan;
    // wgpu-core validation is always active; enabling the Vulkan validation
    // layer through wgpu-native additionally reports Naga's internal SPIR-V
    // layout decorations as errors, so keep the layer disabled here.
    extras.flags = WGPUInstanceFlag_Empty;
    if (!device->headless) {
        if (desc->window.type == ARHI_NATIVE_WINDOW_TYPE_XLIB) {
            extras.displayHandle.type = WGPUNativeDisplayHandleType_Xlib;
            extras.displayHandle.data.xlib.display = desc->window.display;
            extras.displayHandle.data.xlib.screen = 0;
        } else if (desc->window.type == ARHI_NATIVE_WINDOW_TYPE_WAYLAND) {
            extras.displayHandle.type = WGPUNativeDisplayHandleType_Wayland;
            extras.displayHandle.data.wayland.display = desc->window.display;
        }
    }

    WGPUInstanceDescriptor instanceDesc = WGPU_INSTANCE_DESCRIPTOR_INIT;
    instanceDesc.nextInChain = &extras.chain;
    device->instance = wgpuCreateInstance(&instanceDesc);
    if (device->instance == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuCreateInstance failed");
        return false;
    }
    return true;
}

static bool wgpu_create_surface(wgpu_device* device, const ArhiNativeWindow* window)
{
    WGPUSurfaceDescriptor surfaceDesc = WGPU_SURFACE_DESCRIPTOR_INIT;
    surfaceDesc.label = wgpu_make_string_view("arhi surface");
    if (window->type == ARHI_NATIVE_WINDOW_TYPE_XLIB) {
        WGPUSurfaceSourceXlibWindow xlib = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
        xlib.display = window->display;
        xlib.window = window->window;
        surfaceDesc.nextInChain = &xlib.chain;
        device->surface = wgpuInstanceCreateSurface(device->instance, &surfaceDesc);
    } else if (window->type == ARHI_NATIVE_WINDOW_TYPE_WAYLAND) {
        WGPUSurfaceSourceWaylandSurface wayland = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
        wayland.display = window->display;
        wayland.surface = window->surface;
        surfaceDesc.nextInChain = &wayland.chain;
        device->surface = wgpuInstanceCreateSurface(device->instance, &surfaceDesc);
    } else {
        ARHI_LOG_ERROR("webgpu", "unsupported native window type on this platform");
        return false;
    }
    if (device->surface == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuInstanceCreateSurface failed");
        return false;
    }
    return true;
}

static bool wgpu_request_adapter(wgpu_device* device)
{
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.powerPreference = WGPUPowerPreference_HighPerformance;
    options.backendType = WGPUBackendType_Vulkan;
    options.compatibleSurface = device->surface;

    wgpu_adapter_request_state state;
    memset(&state, 0, sizeof(state));
    WGPURequestAdapterCallbackInfo callbackInfo = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    callbackInfo.mode = WGPUCallbackMode_AllowProcessEvents;
    callbackInfo.callback = on_adapter_requested;
    callbackInfo.userdata1 = &state;
    wgpuInstanceRequestAdapter(device->instance, &options, callbackInfo);
    while (!state.done) {
        wgpuInstanceProcessEvents(device->instance);
    }
    if (state.adapter == NULL) {
        ARHI_LOG_ERROR("webgpu", "failed to request adapter: %s", state.error != NULL ? state.error : "");
        free(state.error);
        return false;
    }
    device->adapter = state.adapter;

    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(device->adapter, &info) == WGPUStatus_Success) {
        char* name = wgpu_to_string(info.device);
        if (name == NULL || name[0] == '\0') {
            free(name);
            name = wgpu_to_string(info.description);
        }
        if (name == NULL || name[0] == '\0') {
            free(name);
            name = wgpu_to_string(info.vendor);
        }
        if (name != NULL) {
            free(device->deviceName);
            device->deviceName = name;
        }
    }
    if (device->deviceName == NULL || device->deviceName[0] == '\0') {
        free(device->deviceName);
        device->deviceName = arhi_dup_string("WebGPU adapter");
    }
    return true;
}

static bool wgpu_request_device(wgpu_device* device)
{
    WGPUDeviceDescriptor deviceDesc = WGPU_DEVICE_DESCRIPTOR_INIT;
    deviceDesc.label = wgpu_make_string_view("arhi webgpu device");
    deviceDesc.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowProcessEvents;
    deviceDesc.deviceLostCallbackInfo.callback = on_device_lost;
    deviceDesc.uncapturedErrorCallbackInfo.callback = on_uncaptured_error;

    wgpu_device_request_state state;
    memset(&state, 0, sizeof(state));
    WGPURequestDeviceCallbackInfo callbackInfo = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    callbackInfo.mode = WGPUCallbackMode_AllowProcessEvents;
    callbackInfo.callback = on_device_requested;
    callbackInfo.userdata1 = &state;
    wgpuAdapterRequestDevice(device->adapter, &deviceDesc, callbackInfo);
    while (!state.done) {
        wgpuInstanceProcessEvents(device->instance);
    }
    if (state.device == NULL) {
        ARHI_LOG_ERROR("webgpu", "failed to create device: %s", state.error != NULL ? state.error : "");
        free(state.error);
        return false;
    }
    device->deviceHandle = state.device;
    device->queue = wgpuDeviceGetQueue(device->deviceHandle);
    if (device->queue == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceGetQueue failed");
        return false;
    }
    return true;
}

static bool wgpu_create_swapchain_configuration(wgpu_device* device)
{
    WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
    if (wgpuSurfaceGetCapabilities(device->surface, device->adapter, &caps) != WGPUStatus_Success ||
        caps.formatCount == 0) {
        ARHI_LOG_ERROR("webgpu", "wgpuSurfaceGetCapabilities failed or returned no formats");
        return false;
    }

    WGPUTextureFormat chosen = caps.formats[0];
    const WGPUTextureFormat preferred[] = {
        WGPUTextureFormat_RGBA8Unorm,
        WGPUTextureFormat_BGRA8Unorm,
        WGPUTextureFormat_RGBA8UnormSrgb,
        WGPUTextureFormat_BGRA8UnormSrgb,
    };
    bool found = false;
    for (uint32_t p = 0; p < 4; ++p) {
        for (size_t i = 0; i < caps.formatCount; ++i) {
            if (caps.formats[i] == preferred[p]) {
                chosen = preferred[p];
                found = true;
                break;
            }
        }
        if (found) {
            break;
        }
    }
    device->surfaceFormat = chosen;
    device->colorFormat = wgpu_from_format(chosen);
    if (device->colorFormat == ARHI_FORMAT_UNDEFINED) {
        ARHI_LOG_ERROR("webgpu", "unsupported surface format");
        return false;
    }

    WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
    config.device = device->deviceHandle;
    config.format = device->surfaceFormat;
    config.usage = WGPUTextureUsage_RenderAttachment;
    config.width = device->width;
    config.height = device->height;
    config.alphaMode = WGPUCompositeAlphaMode_Auto;
    config.presentMode = WGPUPresentMode_Fifo;
    wgpuSurfaceConfigure(device->surface, &config);
    return true;
}

static bool wgpu_create_headless_target(wgpu_device* device)
{
    wgpu_destroy_headless_target(device);
    ArhiTextureDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.label = "headless-frame";
    desc.width = device->width;
    desc.height = device->height;
    desc.format = ARHI_FORMAT_R8G8B8A8_UNORM;
    desc.usage = ARHI_TEXTURE_USAGE_RENDER_TARGET | ARHI_TEXTURE_USAGE_COPY_SRC;
    device->headlessTexture = wgpu_create_texture(device, &desc);
    if (!arhi_handle_valid(device->headlessTexture)) {
        ARHI_LOG_ERROR("webgpu", "failed to create headless target texture");
        return false;
    }
    device->headlessView = wgpu_create_texture_view(device, device->headlessTexture);
    if (!arhi_handle_valid(device->headlessView)) {
        ARHI_LOG_ERROR("webgpu", "failed to create headless target view");
        wgpu_destroy_texture(device, device->headlessTexture);
        device->headlessTexture = ARHI_HANDLE_INVALID;
        return false;
    }
    device->colorFormat = ARHI_FORMAT_R8G8B8A8_UNORM;
    return true;
}

static void wgpu_destroy_headless_target(wgpu_device* device)
{
    if (arhi_handle_valid(device->headlessView)) {
        wgpu_destroy_texture_view(device, device->headlessView);
        device->headlessView = ARHI_HANDLE_INVALID;
    }
    if (arhi_handle_valid(device->headlessTexture)) {
        wgpu_destroy_texture(device, device->headlessTexture);
        device->headlessTexture = ARHI_HANDLE_INVALID;
    }
}

static void wgpu_release_surface_frame(wgpu_device* device)
{
    if (arhi_handle_valid(device->currentFrameView)) {
        wgpu_destroy_texture_view(device, device->currentFrameView);
        device->currentFrameView = ARHI_HANDLE_INVALID;
    }
    if (device->currentSurfaceTexture != NULL) {
        wgpuTextureRelease(device->currentSurfaceTexture);
        device->currentSurfaceTexture = NULL;
    }
}

static void wgpu_resize(wgpu_device* device, uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0 || (width == device->width && height == device->height)) {
        return;
    }
    device->width = width;
    device->height = height;
    wgpu_wait_idle(device);
    if (device->headless) {
        if (!wgpu_create_headless_target(device)) {
            ARHI_LOG_ERROR("webgpu", "failed to resize headless target to %ux%u", width, height);
        }
    } else {
        if (!wgpu_create_swapchain_configuration(device)) {
            ARHI_LOG_ERROR("webgpu", "failed to resize surface to %ux%u", width, height);
        }
    }
}

static void wgpu_wait_idle(wgpu_device* device)
{
    if (device->deviceHandle != NULL) {
        wgpuDevicePoll(device->deviceHandle, WGPU_TRUE, NULL);
    }
}

// ---------------------------------------------------------------------------
// Resources
// ---------------------------------------------------------------------------

static ArhiBuffer wgpu_create_buffer(wgpu_device* device, const ArhiBufferDesc* desc)
{
    if (desc->size == 0) {
        ARHI_LOG_ERROR("webgpu", "createBuffer: size must be greater than zero");
        return ARHI_HANDLE_INVALID;
    }
    const uint64_t allocatedSize = align_up(desc->size, 4);
    WGPUBufferDescriptor bufferDesc = WGPU_BUFFER_DESCRIPTOR_INIT;
    bufferDesc.label = wgpu_make_string_view(desc->label);
    bufferDesc.usage = wgpu_to_buffer_usage(desc->usage);
    bufferDesc.size = allocatedSize;
    bufferDesc.mappedAtCreation = WGPU_FALSE;
    WGPUBuffer buffer = wgpuDeviceCreateBuffer(device->deviceHandle, &bufferDesc);
    if (buffer == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceCreateBuffer failed for %llu bytes",
                       (unsigned long long)allocatedSize);
        return ARHI_HANDLE_INVALID;
    }
    const uint64_t accounted = wgpu_allocator_record_allocation(device->allocator, allocatedSize, 4);
    const uint32_t id = arhi_slot_array_acquire(&device->buffers, sizeof(wgpu_buffer_slot));
    wgpu_buffer_slot* slot = ARHI_SLOT_GET(device->buffers, wgpu_buffer_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createBuffer: failed to allocate a buffer slot");
        wgpuBufferDestroy(buffer);
        wgpuBufferRelease(buffer);
        wgpu_allocator_free_allocation(device->allocator, accounted);
        return ARHI_HANDLE_INVALID;
    }
    slot->buffer = buffer;
    slot->size = desc->size;
    slot->usage = desc->usage;
    slot->accountedSize = accounted;
    return id;
}

static void wgpu_destroy_buffer(wgpu_device* device, ArhiBuffer buffer)
{
    wgpu_buffer_slot* slot = ARHI_SLOT_GET(device->buffers, wgpu_buffer_slot, buffer);
    if (slot == NULL) {
        return;
    }
    if (slot->buffer != NULL) {
        wgpuBufferDestroy(slot->buffer);
        wgpuBufferRelease(slot->buffer);
    }
    if (slot->accountedSize > 0) {
        wgpu_allocator_free_allocation(device->allocator, slot->accountedSize);
    }
    slot->alive = false;
    slot->buffer = NULL;
    slot->accountedSize = 0;
}

static void wgpu_update_buffer(wgpu_device* device, ArhiBuffer buffer, const void* data, size_t size,
                               uint64_t offset)
{
    wgpu_buffer_slot* slot = ARHI_SLOT_GET(device->buffers, wgpu_buffer_slot, buffer);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "updateBuffer: invalid buffer");
        return;
    }
    if (size == 0 || data == NULL) {
        return;
    }
    if (offset > slot->size || size > slot->size - offset) {
        ARHI_LOG_ERROR("webgpu", "updateBuffer: write of %zu bytes at offset %llu exceeds buffer size %llu",
                       size, (unsigned long long)offset, (unsigned long long)slot->size);
        return;
    }
    if ((offset % 4) != 0) {
        ARHI_LOG_ERROR("webgpu", "updateBuffer: offset must be 4-byte aligned");
        return;
    }
    const size_t copySize = align_up(size, 4);
    uint8_t* padded = calloc(copySize, 1);
    if (padded == NULL) {
        ARHI_LOG_ERROR("webgpu", "updateBuffer: out of memory");
        return;
    }
    memcpy(padded, data, size);
    wgpuQueueWriteBuffer(device->queue, slot->buffer, offset, padded, copySize);
    wgpu_allocator_record_upload(device->allocator, copySize);
    free(padded);
}

static ArhiTexture wgpu_create_texture(wgpu_device* device, const ArhiTextureDesc* desc)
{
    if (desc->width == 0 || desc->height == 0) {
        ARHI_LOG_ERROR("webgpu", "createTexture: dimensions must be non-zero");
        return ARHI_HANDLE_INVALID;
    }
    const WGPUTextureFormat format = wgpu_to_format(desc->format);
    if (format == WGPUTextureFormat_Undefined) {
        ARHI_LOG_ERROR("webgpu", "createTexture: unsupported format");
        return ARHI_HANDLE_INVALID;
    }
    WGPUTextureDescriptor textureDesc = WGPU_TEXTURE_DESCRIPTOR_INIT;
    textureDesc.label = wgpu_make_string_view(desc->label);
    textureDesc.usage = wgpu_to_texture_usage(desc->usage);
    textureDesc.dimension = WGPUTextureDimension_2D;
    const uint32_t mipLevels = desc->mipLevels == 0 ? 1u : desc->mipLevels;
    const uint32_t arrayLayers = desc->arrayLayers == 0 ? 1u : desc->arrayLayers;
    textureDesc.size.width = desc->width;
    textureDesc.size.height = desc->height;
    textureDesc.size.depthOrArrayLayers = arrayLayers;
    textureDesc.format = format;
    textureDesc.mipLevelCount = mipLevels;
    textureDesc.sampleCount = 1;
    WGPUTexture texture = wgpuDeviceCreateTexture(device->deviceHandle, &textureDesc);
    if (texture == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceCreateTexture failed");
        return ARHI_HANDLE_INVALID;
    }
    const uint64_t bytes = (uint64_t)desc->width * desc->height * arhi_format_pixel_size(desc->format) *
                           (uint64_t)mipLevels * (uint64_t)arrayLayers;
    const uint64_t accounted = wgpu_allocator_record_allocation(device->allocator, bytes, 4);
    const uint32_t id = arhi_slot_array_acquire(&device->textures, sizeof(wgpu_texture_slot));
    wgpu_texture_slot* slot = ARHI_SLOT_GET(device->textures, wgpu_texture_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createTexture: failed to allocate a texture slot");
        wgpuTextureDestroy(texture);
        wgpuTextureRelease(texture);
        wgpu_allocator_free_allocation(device->allocator, accounted);
        return ARHI_HANDLE_INVALID;
    }
    slot->texture = texture;
    slot->format = desc->format;
    slot->width = desc->width;
    slot->height = desc->height;
    slot->mipLevels = mipLevels;
    slot->arrayLayers = arrayLayers;
    slot->usage = desc->usage;
    slot->accountedSize = accounted;
    slot->owned = true;
    return id;
}

static void wgpu_destroy_texture(wgpu_device* device, ArhiTexture texture)
{
    wgpu_texture_slot* slot = ARHI_SLOT_GET(device->textures, wgpu_texture_slot, texture);
    if (slot == NULL) {
        return;
    }
    if (slot->owned && slot->texture != NULL) {
        wgpuTextureDestroy(slot->texture);
        wgpuTextureRelease(slot->texture);
    }
    if (slot->accountedSize > 0) {
        wgpu_allocator_free_allocation(device->allocator, slot->accountedSize);
    }
    slot->alive = false;
    slot->texture = NULL;
    slot->accountedSize = 0;
}

static void wgpu_update_texture_layer(wgpu_device* device, ArhiTexture texture, uint32_t layer,
                                      uint32_t mipLevel, const void* data, uint64_t rowPitchBytes)
{
    wgpu_texture_slot* slot = ARHI_SLOT_GET(device->textures, wgpu_texture_slot, texture);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "updateTexture: invalid texture");
        return;
    }
    if (data == NULL) {
        ARHI_LOG_ERROR("webgpu", "updateTexture: data is null");
        return;
    }
    const uint32_t pixelSize = arhi_format_pixel_size(slot->format);
    if (pixelSize == 0 || wgpu_is_depth_format(slot->format)) {
        ARHI_LOG_ERROR("webgpu", "updateTexture: unsupported texture format");
        return;
    }
    if (!arhi_has_flag(slot->usage, ARHI_TEXTURE_USAGE_COPY_DST)) {
        ARHI_LOG_ERROR("webgpu", "updateTexture: texture was not created with TextureUsage::CopyDst");
        return;
    }
    if (layer >= slot->arrayLayers || mipLevel >= slot->mipLevels) {
        ARHI_LOG_ERROR("webgpu", "updateTexture: layer %u / mip %u out of range", layer, mipLevel);
        return;
    }
    const uint32_t mipWidth = slot->width >> mipLevel > 0 ? slot->width >> mipLevel : 1u;
    const uint32_t mipHeight = slot->height >> mipLevel > 0 ? slot->height >> mipLevel : 1u;
    const uint64_t tightRowPitch = (uint64_t)mipWidth * pixelSize;
    const uint64_t rowPitch = rowPitchBytes == 0 ? tightRowPitch : rowPitchBytes;
    if (rowPitch < tightRowPitch) {
        ARHI_LOG_ERROR("webgpu", "updateTexture: row pitch %llu is smaller than tight row pitch %llu",
                       (unsigned long long)rowPitch, (unsigned long long)tightRowPitch);
        return;
    }

    const uint64_t alignedRowPitch = align_up(tightRowPitch, 256);
    const size_t stagingSize = (size_t)alignedRowPitch * mipHeight;
    uint8_t* staging = calloc(stagingSize, 1);
    if (staging == NULL) {
        ARHI_LOG_ERROR("webgpu", "updateTexture: out of memory");
        return;
    }
    const uint8_t* source = (const uint8_t*)data;
    for (uint32_t y = 0; y < mipHeight; ++y) {
        memcpy(staging + (size_t)y * alignedRowPitch, source + (size_t)y * rowPitch, (size_t)tightRowPitch);
    }

    WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    destination.texture = slot->texture;
    destination.mipLevel = mipLevel;
    destination.origin = (WGPUOrigin3D) { 0, 0, layer };
    destination.aspect = WGPUTextureAspect_All;

    WGPUTexelCopyBufferLayout layout;
    memset(&layout, 0, sizeof(layout));
    layout.bytesPerRow = (uint32_t)alignedRowPitch;
    layout.rowsPerImage = mipHeight;

    WGPUExtent3D writeSize = WGPU_EXTENT_3D_INIT;
    writeSize.width = mipWidth;
    writeSize.height = mipHeight;
    writeSize.depthOrArrayLayers = 1;

    wgpuQueueWriteTexture(device->queue, &destination, staging, stagingSize, &layout, &writeSize);
    wgpu_allocator_record_upload(device->allocator, stagingSize);
    free(staging);
}

static void wgpu_update_texture(wgpu_device* device, ArhiTexture texture, const void* data,
                                uint64_t rowPitchBytes)
{
    wgpu_update_texture_layer(device, texture, 0, 0, data, rowPitchBytes);
}

static ArhiTextureView wgpu_create_texture_view(wgpu_device* device, ArhiTexture texture)
{
    wgpu_texture_slot* textureSlot = ARHI_SLOT_GET(device->textures, wgpu_texture_slot, texture);
    if (textureSlot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createTextureView: invalid texture");
        return ARHI_HANDLE_INVALID;
    }
    WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    viewDesc.format = textureSlot->format == ARHI_FORMAT_UNDEFINED
                         ? WGPUTextureFormat_Undefined
                         : wgpu_to_format(textureSlot->format);
    viewDesc.dimension = textureSlot->arrayLayers > 1 ? WGPUTextureViewDimension_2DArray
                                                      : WGPUTextureViewDimension_2D;
    viewDesc.baseMipLevel = 0;
    viewDesc.mipLevelCount = textureSlot->mipLevels;
    viewDesc.baseArrayLayer = 0;
    viewDesc.arrayLayerCount = textureSlot->arrayLayers;
    viewDesc.aspect = WGPUTextureAspect_All;
    WGPUTextureView view = wgpuTextureCreateView(textureSlot->texture, &viewDesc);
    if (view == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuTextureCreateView failed");
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->textureViews, sizeof(wgpu_texture_view_slot));
    wgpu_texture_view_slot* slot = ARHI_SLOT_GET(device->textureViews, wgpu_texture_view_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createTextureView: failed to allocate a texture view slot");
        wgpuTextureViewRelease(view);
        return ARHI_HANDLE_INVALID;
    }
    slot->view = view;
    slot->texture = ARHI_HANDLE_INVALID;
    return id;
}

static void wgpu_destroy_texture_view(wgpu_device* device, ArhiTextureView view)
{
    wgpu_texture_view_slot* slot = ARHI_SLOT_GET(device->textureViews, wgpu_texture_view_slot, view);
    if (slot == NULL) {
        return;
    }
    if (slot->view != NULL) {
        wgpuTextureViewRelease(slot->view);
    }
    slot->alive = false;
    slot->view = NULL;
}

static ArhiSampler wgpu_create_sampler(wgpu_device* device, const ArhiSamplerDesc* desc)
{
    WGPUSamplerDescriptor samplerDesc = WGPU_SAMPLER_DESCRIPTOR_INIT;
    samplerDesc.label = wgpu_make_string_view(desc->label);
    const WGPUAddressMode addressMode =
        desc->repeat ? WGPUAddressMode_Repeat : WGPUAddressMode_ClampToEdge;
    samplerDesc.addressModeU = addressMode;
    samplerDesc.addressModeV = addressMode;
    samplerDesc.addressModeW = addressMode;
    const WGPUFilterMode filter = desc->linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
    samplerDesc.magFilter = filter;
    samplerDesc.minFilter = filter;
    samplerDesc.mipmapFilter =
        desc->linear ? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest;
    samplerDesc.lodMinClamp = 0.0f;
    samplerDesc.lodMaxClamp = 32.0f;
    samplerDesc.compare = WGPUCompareFunction_Undefined;
    samplerDesc.maxAnisotropy = 1;
    WGPUSampler sampler = wgpuDeviceCreateSampler(device->deviceHandle, &samplerDesc);
    if (sampler == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceCreateSampler failed");
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->samplers, sizeof(wgpu_sampler_slot));
    wgpu_sampler_slot* slot = ARHI_SLOT_GET(device->samplers, wgpu_sampler_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createSampler: failed to allocate a sampler slot");
        wgpuSamplerRelease(sampler);
        return ARHI_HANDLE_INVALID;
    }
    slot->sampler = sampler;
    return id;
}

static void wgpu_destroy_sampler(wgpu_device* device, ArhiSampler sampler)
{
    wgpu_sampler_slot* slot = ARHI_SLOT_GET(device->samplers, wgpu_sampler_slot, sampler);
    if (slot == NULL) {
        return;
    }
    if (slot->sampler != NULL) {
        wgpuSamplerRelease(slot->sampler);
    }
    slot->alive = false;
    slot->sampler = NULL;
}

static ArhiShaderModule wgpu_create_shader_module(wgpu_device* device, const ArhiShaderModuleDesc* desc)
{
    if (desc->format != ARHI_SHADER_FORMAT_WGSL) {
        ARHI_LOG_ERROR("webgpu", "createShaderModule: WebGPU requires ShaderFormat::WGSL bytecode");
        return ARHI_HANDLE_INVALID;
    }
    if (desc->bytecode == NULL || desc->bytecodeSize == 0) {
        ARHI_LOG_ERROR("webgpu", "createShaderModule: empty shader bytecode");
        return ARHI_HANDLE_INVALID;
    }

    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code.data = (const char*)desc->bytecode;
    source.code.length = desc->bytecodeSize;

    WGPUShaderModuleDescriptor moduleDesc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    moduleDesc.label = wgpu_make_string_view(desc->label);
    moduleDesc.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(device->deviceHandle, &moduleDesc);
    if (module == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceCreateShaderModule failed");
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->shaderModules, sizeof(wgpu_shader_module_slot));
    wgpu_shader_module_slot* slot = ARHI_SLOT_GET(device->shaderModules, wgpu_shader_module_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createShaderModule: failed to allocate a shader module slot");
        wgpuShaderModuleRelease(module);
        return ARHI_HANDLE_INVALID;
    }
    slot->module = module;
    slot->stage = desc->stage;
    slot->entryPoint = arhi_dup_string(desc->entryPoint != NULL ? desc->entryPoint : "main");
    if (slot->entryPoint == NULL) {
        ARHI_LOG_ERROR("webgpu", "createShaderModule: out of memory");
        wgpuShaderModuleRelease(module);
        slot->alive = false;
        return ARHI_HANDLE_INVALID;
    }
    return id;
}

static void wgpu_destroy_shader_module(wgpu_device* device, ArhiShaderModule shader)
{
    wgpu_shader_module_slot* slot = ARHI_SLOT_GET(device->shaderModules, wgpu_shader_module_slot, shader);
    if (slot == NULL) {
        return;
    }
    if (slot->module != NULL) {
        wgpuShaderModuleRelease(slot->module);
    }
    free(slot->entryPoint);
    slot->alive = false;
    slot->module = NULL;
    slot->entryPoint = NULL;
}

static ArhiBindGroupLayout wgpu_create_bind_group_layout(wgpu_device* device,
                                                         const ArhiBindGroupLayoutDesc* desc)
{
    WGPUBindGroupLayoutEntry* entries =
        desc->entryCount > 0 ? malloc((size_t)desc->entryCount * sizeof(*entries)) : NULL;
    if (desc->entryCount > 0 && entries == NULL) {
        ARHI_LOG_ERROR("webgpu", "createBindGroupLayout: out of memory");
        return ARHI_HANDLE_INVALID;
    }
    for (uint32_t i = 0; i < desc->entryCount; ++i) {
        const ArhiBindGroupLayoutEntry* entry = &desc->entries[i];
        if (entry->type == ARHI_BINDING_TYPE_ACCELERATION_STRUCTURE) {
            ARHI_LOG_ERROR("webgpu",
                           "ray tracing is unsupported by the WebGPU backend "
                           "(createBindGroupLayout: AccelerationStructure)");
            free(entries);
            return ARHI_HANDLE_INVALID;
        }
        if (wgpu_has_ray_tracing_visibility(entry->visibility)) {
            ARHI_LOG_ERROR("webgpu",
                           "ray tracing shader stages are unsupported by the WebGPU backend "
                           "(createBindGroupLayout)");
            free(entries);
            return ARHI_HANDLE_INVALID;
        }
        WGPUBindGroupLayoutEntry wgpuEntry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        wgpuEntry.binding = entry->binding;
        wgpuEntry.visibility = wgpu_to_visibility(entry->visibility);
        switch (entry->type) {
        case ARHI_BINDING_TYPE_UNIFORM_BUFFER:
            wgpuEntry.buffer.type = WGPUBufferBindingType_Uniform;
            wgpuEntry.buffer.hasDynamicOffset = WGPU_FALSE;
            wgpuEntry.buffer.minBindingSize = 0;
            break;
        case ARHI_BINDING_TYPE_STORAGE_BUFFER:
            wgpuEntry.buffer.type = WGPUBufferBindingType_Storage;
            wgpuEntry.buffer.hasDynamicOffset = WGPU_FALSE;
            wgpuEntry.buffer.minBindingSize = 0;
            break;
        case ARHI_BINDING_TYPE_READONLY_STORAGE_BUFFER:
            wgpuEntry.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
            wgpuEntry.buffer.hasDynamicOffset = WGPU_FALSE;
            wgpuEntry.buffer.minBindingSize = 0;
            break;
        case ARHI_BINDING_TYPE_SAMPLED_TEXTURE: {
            const WGPUTextureFormat format = wgpu_to_format(entry->format);
            const bool unfilterable = (format == WGPUTextureFormat_RGBA32Float ||
                                       format == WGPUTextureFormat_RG32Float ||
                                       format == WGPUTextureFormat_R32Float);
            wgpuEntry.texture.sampleType =
                unfilterable ? WGPUTextureSampleType_UnfilterableFloat : WGPUTextureSampleType_Float;
            wgpuEntry.texture.viewDimension =
                entry->textureViewDimension == ARHI_TEXTURE_VIEW_DIMENSION_2D_ARRAY
                    ? WGPUTextureViewDimension_2DArray
                    : WGPUTextureViewDimension_2D;
            wgpuEntry.texture.multisampled = WGPU_FALSE;
            break;
        }
        case ARHI_BINDING_TYPE_SAMPLER:
            wgpuEntry.sampler.type = WGPUSamplerBindingType_Filtering;
            break;
        case ARHI_BINDING_TYPE_STORAGE_TEXTURE: {
            wgpuEntry.storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
            const WGPUTextureFormat format = wgpu_to_format(entry->format);
            wgpuEntry.storageTexture.format =
                format == WGPUTextureFormat_Undefined ? WGPUTextureFormat_RGBA8Unorm : format;
            wgpuEntry.storageTexture.viewDimension =
                entry->textureViewDimension == ARHI_TEXTURE_VIEW_DIMENSION_2D_ARRAY
                    ? WGPUTextureViewDimension_2DArray
                    : WGPUTextureViewDimension_2D;
            break;
        }
        case ARHI_BINDING_TYPE_ACCELERATION_STRUCTURE:
        default:
            break;
        }
        entries[i] = wgpuEntry;
    }

    WGPUBindGroupLayoutDescriptor layoutDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    layoutDesc.label = wgpu_make_string_view(desc->label);
    layoutDesc.entryCount = desc->entryCount;
    layoutDesc.entries = desc->entryCount > 0 ? entries : NULL;
    WGPUBindGroupLayout layout = wgpuDeviceCreateBindGroupLayout(device->deviceHandle, &layoutDesc);
    if (layout == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceCreateBindGroupLayout failed");
        free(entries);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->bindGroupLayouts,
                                                sizeof(wgpu_bind_group_layout_slot));
    wgpu_bind_group_layout_slot* slot =
        ARHI_SLOT_GET(device->bindGroupLayouts, wgpu_bind_group_layout_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createBindGroupLayout: failed to allocate a bind group layout slot");
        wgpuBindGroupLayoutRelease(layout);
        free(entries);
        return ARHI_HANDLE_INVALID;
    }
    slot->layout = layout;
    // Deep-copy the RHI entries; createBindGroup looks binding types up here.
    if (desc->entryCount > 0) {
        slot->entries = malloc((size_t)desc->entryCount * sizeof(*slot->entries));
        if (slot->entries == NULL) {
            ARHI_LOG_ERROR("webgpu", "createBindGroupLayout: out of memory");
            wgpuBindGroupLayoutRelease(layout);
            free(entries);
            slot->alive = false;
            return ARHI_HANDLE_INVALID;
        }
        memcpy(slot->entries, desc->entries, (size_t)desc->entryCount * sizeof(*slot->entries));
        slot->entryCount = desc->entryCount;
    }
    free(entries);
    return id;
}

static void wgpu_destroy_bind_group_layout(wgpu_device* device, ArhiBindGroupLayout layout)
{
    wgpu_bind_group_layout_slot* slot =
        ARHI_SLOT_GET(device->bindGroupLayouts, wgpu_bind_group_layout_slot, layout);
    if (slot == NULL) {
        return;
    }
    if (slot->layout != NULL) {
        wgpuBindGroupLayoutRelease(slot->layout);
    }
    free(slot->entries);
    slot->alive = false;
    slot->layout = NULL;
    slot->entries = NULL;
    slot->entryCount = 0;
}

static ArhiPipelineLayout wgpu_create_pipeline_layout(wgpu_device* device,
                                                      const ArhiPipelineLayoutDesc* desc)
{
    WGPUBindGroupLayout* layouts =
        desc->bindGroupLayoutCount > 0
            ? malloc((size_t)desc->bindGroupLayoutCount * sizeof(*layouts))
            : NULL;
    if (desc->bindGroupLayoutCount > 0 && layouts == NULL) {
        ARHI_LOG_ERROR("webgpu", "createPipelineLayout: out of memory");
        return ARHI_HANDLE_INVALID;
    }
    for (uint32_t i = 0; i < desc->bindGroupLayoutCount; ++i) {
        wgpu_bind_group_layout_slot* slot =
            ARHI_SLOT_GET(device->bindGroupLayouts, wgpu_bind_group_layout_slot, desc->bindGroupLayouts[i]);
        if (slot == NULL) {
            ARHI_LOG_ERROR("webgpu", "createPipelineLayout: invalid bind group layout");
            free(layouts);
            return ARHI_HANDLE_INVALID;
        }
        layouts[i] = slot->layout;
    }
    WGPUPipelineLayoutDescriptor layoutDesc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layoutDesc.label = wgpu_make_string_view(desc->label);
    layoutDesc.bindGroupLayoutCount = desc->bindGroupLayoutCount;
    layoutDesc.bindGroupLayouts = desc->bindGroupLayoutCount > 0 ? layouts : NULL;
    layoutDesc.immediateSize = 0;
    WGPUPipelineLayout layout = wgpuDeviceCreatePipelineLayout(device->deviceHandle, &layoutDesc);
    if (layout == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceCreatePipelineLayout failed");
        free(layouts);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->pipelineLayouts, sizeof(wgpu_pipeline_layout_slot));
    wgpu_pipeline_layout_slot* slot =
        ARHI_SLOT_GET(device->pipelineLayouts, wgpu_pipeline_layout_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createPipelineLayout: failed to allocate a pipeline layout slot");
        wgpuPipelineLayoutRelease(layout);
        free(layouts);
        return ARHI_HANDLE_INVALID;
    }
    slot->layout = layout;
    free(layouts);
    return id;
}

static void wgpu_destroy_pipeline_layout(wgpu_device* device, ArhiPipelineLayout layout)
{
    wgpu_pipeline_layout_slot* slot =
        ARHI_SLOT_GET(device->pipelineLayouts, wgpu_pipeline_layout_slot, layout);
    if (slot == NULL) {
        return;
    }
    if (slot->layout != NULL) {
        wgpuPipelineLayoutRelease(slot->layout);
    }
    slot->alive = false;
    slot->layout = NULL;
}

static ArhiPipeline wgpu_create_render_pipeline(wgpu_device* device, const ArhiRenderPipelineDesc* desc)
{
    wgpu_shader_module_slot* vertexShader =
        ARHI_SLOT_GET(device->shaderModules, wgpu_shader_module_slot, desc->vertexShader);
    wgpu_shader_module_slot* fragmentShader =
        ARHI_SLOT_GET(device->shaderModules, wgpu_shader_module_slot, desc->fragmentShader);
    wgpu_pipeline_layout_slot* layoutSlot =
        ARHI_SLOT_GET(device->pipelineLayouts, wgpu_pipeline_layout_slot, desc->layout);
    if (vertexShader == NULL || fragmentShader == NULL || layoutSlot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createRenderPipeline: invalid shader module or pipeline layout");
        return ARHI_HANDLE_INVALID;
    }
    if (vertexShader->stage != ARHI_SHADER_STAGE_VERTEX ||
        fragmentShader->stage != ARHI_SHADER_STAGE_FRAGMENT) {
        ARHI_LOG_ERROR("webgpu", "createRenderPipeline: shader modules have unexpected stages");
        return ARHI_HANDLE_INVALID;
    }

    // One flat attribute array shared by all vertex buffer layouts
    // (mirrors the C++ vector-of-vectors).
    uint32_t attributeTotal = 0;
    for (uint32_t i = 0; i < desc->vertexBufferCount; ++i) {
        attributeTotal += desc->vertexBuffers[i].attributeCount;
    }
    WGPUVertexAttribute* attributes =
        attributeTotal > 0 ? malloc((size_t)attributeTotal * sizeof(*attributes)) : NULL;
    WGPUVertexBufferLayout* vertexBufferLayouts =
        desc->vertexBufferCount > 0 ? malloc((size_t)desc->vertexBufferCount * sizeof(*vertexBufferLayouts))
                                    : NULL;
    if ((attributeTotal > 0 && attributes == NULL) ||
        (desc->vertexBufferCount > 0 && vertexBufferLayouts == NULL)) {
        ARHI_LOG_ERROR("webgpu", "createRenderPipeline: out of memory");
        free(attributes);
        free(vertexBufferLayouts);
        return ARHI_HANDLE_INVALID;
    }

    uint32_t attributeOffset = 0;
    for (uint32_t i = 0; i < desc->vertexBufferCount; ++i) {
        const ArhiVertexBufferLayout* input = &desc->vertexBuffers[i];
        for (uint32_t a = 0; a < input->attributeCount; ++a) {
            const ArhiVertexAttribute* attribute = &input->attributes[a];
            WGPUVertexAttribute wgpuAttribute = WGPU_VERTEX_ATTRIBUTE_INIT;
            wgpuAttribute.format = wgpu_to_vertex_format(attribute->format);
            wgpuAttribute.offset = attribute->offset;
            wgpuAttribute.shaderLocation = attribute->location;
            attributes[attributeOffset + a] = wgpuAttribute;
        }
        WGPUVertexBufferLayout layout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        layout.stepMode = input->stepMode == ARHI_VERTEX_STEP_MODE_INSTANCE
                              ? WGPUVertexStepMode_Instance
                              : WGPUVertexStepMode_Vertex;
        layout.arrayStride = input->stride;
        layout.attributeCount = input->attributeCount;
        layout.attributes = input->attributeCount > 0 ? &attributes[attributeOffset] : NULL;
        vertexBufferLayouts[i] = layout;
        attributeOffset += input->attributeCount;
    }

    WGPUVertexState vertexState = WGPU_VERTEX_STATE_INIT;
    vertexState.module = vertexShader->module;
    vertexState.entryPoint = wgpu_make_string_view(vertexShader->entryPoint);
    vertexState.bufferCount = desc->vertexBufferCount;
    vertexState.buffers = desc->vertexBufferCount > 0 ? vertexBufferLayouts : NULL;

    WGPUPrimitiveState primitiveState = WGPU_PRIMITIVE_STATE_INIT;
    primitiveState.topology = wgpu_to_topology(desc->topology);
    primitiveState.stripIndexFormat =
        desc->topology == ARHI_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ? WGPUIndexFormat_Uint32
                                                                  : WGPUIndexFormat_Undefined;
    primitiveState.frontFace = WGPUFrontFace_CCW;
    primitiveState.cullMode = wgpu_to_cull_mode(desc->cullMode);
    primitiveState.unclippedDepth = WGPU_FALSE;

    WGPUMultisampleState multisampleState = WGPU_MULTISAMPLE_STATE_INIT;

    WGPUBlendState blendState = WGPU_BLEND_STATE_INIT;
    if (desc->colorTarget.blend) {
        blendState.color.operation = WGPUBlendOperation_Add;
        blendState.color.srcFactor = WGPUBlendFactor_SrcAlpha;
        blendState.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
        blendState.alpha.operation = WGPUBlendOperation_Add;
        blendState.alpha.srcFactor = WGPUBlendFactor_One;
        blendState.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    }

    WGPUColorTargetState targetState = WGPU_COLOR_TARGET_STATE_INIT;
    targetState.format = wgpu_to_format(desc->colorTarget.format);
    targetState.blend = desc->colorTarget.blend ? &blendState : NULL;
    targetState.writeMask = WGPUColorWriteMask_All;

    WGPUFragmentState fragmentState = WGPU_FRAGMENT_STATE_INIT;
    fragmentState.module = fragmentShader->module;
    fragmentState.entryPoint = wgpu_make_string_view(fragmentShader->entryPoint);
    fragmentState.targetCount = 1;
    fragmentState.targets = &targetState;

    WGPUDepthStencilState depthStencilState = WGPU_DEPTH_STENCIL_STATE_INIT;
    if (desc->depthFormat != ARHI_FORMAT_UNDEFINED) {
        depthStencilState.format = wgpu_to_format(desc->depthFormat);
        depthStencilState.depthWriteEnabled =
            desc->depthWrite ? WGPUOptionalBool_True : WGPUOptionalBool_False;
        depthStencilState.depthCompare =
            wgpu_to_compare_op(desc->depthTest ? desc->depthCompare : ARHI_COMPARE_OP_ALWAYS);
        depthStencilState.stencilFront.compare = WGPUCompareFunction_Always;
        depthStencilState.stencilFront.failOp = WGPUStencilOperation_Keep;
        depthStencilState.stencilFront.depthFailOp = WGPUStencilOperation_Keep;
        depthStencilState.stencilFront.passOp = WGPUStencilOperation_Keep;
        depthStencilState.stencilBack.compare = WGPUCompareFunction_Always;
        depthStencilState.stencilBack.failOp = WGPUStencilOperation_Keep;
        depthStencilState.stencilBack.depthFailOp = WGPUStencilOperation_Keep;
        depthStencilState.stencilBack.passOp = WGPUStencilOperation_Keep;
        depthStencilState.stencilReadMask = 0xFFu;
        depthStencilState.stencilWriteMask = 0xFFu;
    }

    WGPURenderPipelineDescriptor pipelineDesc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pipelineDesc.label = wgpu_make_string_view(desc->label);
    pipelineDesc.layout = layoutSlot->layout;
    pipelineDesc.vertex = vertexState;
    pipelineDesc.primitive = primitiveState;
    pipelineDesc.depthStencil =
        desc->depthFormat != ARHI_FORMAT_UNDEFINED ? &depthStencilState : NULL;
    pipelineDesc.multisample = multisampleState;
    pipelineDesc.fragment = &fragmentState;

    WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device->deviceHandle, &pipelineDesc);
    if (pipeline == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceCreateRenderPipeline failed");
        free(attributes);
        free(vertexBufferLayouts);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->pipelines, sizeof(wgpu_pipeline_slot));
    wgpu_pipeline_slot* slot = ARHI_SLOT_GET(device->pipelines, wgpu_pipeline_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createRenderPipeline: failed to allocate a pipeline slot");
        wgpuRenderPipelineRelease(pipeline);
        free(attributes);
        free(vertexBufferLayouts);
        return ARHI_HANDLE_INVALID;
    }
    slot->renderPipeline = pipeline;
    slot->isCompute = false;
    free(attributes);
    free(vertexBufferLayouts);
    return id;
}

static ArhiPipeline wgpu_create_compute_pipeline(wgpu_device* device, const ArhiComputePipelineDesc* desc)
{
    wgpu_shader_module_slot* shader =
        ARHI_SLOT_GET(device->shaderModules, wgpu_shader_module_slot, desc->shader);
    wgpu_pipeline_layout_slot* layoutSlot =
        ARHI_SLOT_GET(device->pipelineLayouts, wgpu_pipeline_layout_slot, desc->layout);
    if (shader == NULL || layoutSlot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createComputePipeline: invalid shader module or pipeline layout");
        return ARHI_HANDLE_INVALID;
    }
    if (shader->stage != ARHI_SHADER_STAGE_COMPUTE) {
        ARHI_LOG_ERROR("webgpu", "createComputePipeline: shader module is not a compute shader");
        return ARHI_HANDLE_INVALID;
    }

    WGPUComputePipelineDescriptor pipelineDesc = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    pipelineDesc.label = wgpu_make_string_view(desc->label);
    pipelineDesc.layout = layoutSlot->layout;
    pipelineDesc.compute.module = shader->module;
    pipelineDesc.compute.entryPoint = wgpu_make_string_view(shader->entryPoint);

    WGPUComputePipeline pipeline = wgpuDeviceCreateComputePipeline(device->deviceHandle, &pipelineDesc);
    if (pipeline == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceCreateComputePipeline failed");
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->pipelines, sizeof(wgpu_pipeline_slot));
    wgpu_pipeline_slot* slot = ARHI_SLOT_GET(device->pipelines, wgpu_pipeline_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createComputePipeline: failed to allocate a pipeline slot");
        wgpuComputePipelineRelease(pipeline);
        return ARHI_HANDLE_INVALID;
    }
    slot->computePipeline = pipeline;
    slot->isCompute = true;
    return id;
}

static void wgpu_destroy_pipeline(wgpu_device* device, ArhiPipeline pipeline)
{
    wgpu_pipeline_slot* slot = ARHI_SLOT_GET(device->pipelines, wgpu_pipeline_slot, pipeline);
    if (slot == NULL) {
        return;
    }
    if (slot->renderPipeline != NULL) {
        wgpuRenderPipelineRelease(slot->renderPipeline);
    }
    if (slot->computePipeline != NULL) {
        wgpuComputePipelineRelease(slot->computePipeline);
    }
    slot->alive = false;
    slot->renderPipeline = NULL;
    slot->computePipeline = NULL;
}

static ArhiBindGroup wgpu_create_bind_group(wgpu_device* device, const ArhiBindGroupDesc* desc)
{
    wgpu_bind_group_layout_slot* layoutSlot =
        ARHI_SLOT_GET(device->bindGroupLayouts, wgpu_bind_group_layout_slot, desc->layout);
    if (layoutSlot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createBindGroup: invalid bind group layout");
        return ARHI_HANDLE_INVALID;
    }

    WGPUBindGroupEntry* entries =
        desc->entryCount > 0 ? malloc((size_t)desc->entryCount * sizeof(*entries)) : NULL;
    if (desc->entryCount > 0 && entries == NULL) {
        ARHI_LOG_ERROR("webgpu", "createBindGroup: out of memory");
        return ARHI_HANDLE_INVALID;
    }
    bool valid = true;
    for (uint32_t i = 0; i < desc->entryCount && valid; ++i) {
        const ArhiBindGroupEntry* entry = &desc->entries[i];
        const ArhiBindGroupLayoutEntry* layoutEntry = NULL;
        for (uint32_t c = 0; c < layoutSlot->entryCount; ++c) {
            if (layoutSlot->entries[c].binding == entry->binding) {
                layoutEntry = &layoutSlot->entries[c];
                break;
            }
        }
        if (layoutEntry == NULL) {
            ARHI_LOG_ERROR("webgpu", "createBindGroup: binding %u not present in layout", entry->binding);
            valid = false;
            break;
        }

        WGPUBindGroupEntry wgpuEntry = WGPU_BIND_GROUP_ENTRY_INIT;
        wgpuEntry.binding = entry->binding;
        switch (layoutEntry->type) {
        case ARHI_BINDING_TYPE_UNIFORM_BUFFER:
        case ARHI_BINDING_TYPE_STORAGE_BUFFER:
        case ARHI_BINDING_TYPE_READONLY_STORAGE_BUFFER: {
            wgpu_buffer_slot* bufferSlot =
                ARHI_SLOT_GET(device->buffers, wgpu_buffer_slot, entry->resource.buffer);
            if (bufferSlot == NULL) {
                ARHI_LOG_ERROR("webgpu", "createBindGroup: binding %u references an invalid buffer",
                               entry->binding);
                valid = false;
                break;
            }
            const uint64_t offset = entry->resource.offset;
            const uint64_t size = entry->resource.size == 0 ? bufferSlot->size - offset : entry->resource.size;
            if (offset > bufferSlot->size || size == 0 || size > bufferSlot->size - offset) {
                ARHI_LOG_ERROR("webgpu", "createBindGroup: binding %u range is out of bounds", entry->binding);
                valid = false;
                break;
            }
            wgpuEntry.buffer = bufferSlot->buffer;
            wgpuEntry.offset = offset;
            wgpuEntry.size = size;
            break;
        }
        case ARHI_BINDING_TYPE_SAMPLED_TEXTURE:
        case ARHI_BINDING_TYPE_STORAGE_TEXTURE: {
            wgpu_texture_view_slot* view =
                ARHI_SLOT_GET(device->textureViews, wgpu_texture_view_slot, entry->resource.textureView);
            if (view == NULL) {
                ARHI_LOG_ERROR("webgpu", "createBindGroup: binding %u references an invalid texture view",
                               entry->binding);
                valid = false;
                break;
            }
            wgpuEntry.textureView = view->view;
            break;
        }
        case ARHI_BINDING_TYPE_SAMPLER: {
            wgpu_sampler_slot* samplerSlot =
                ARHI_SLOT_GET(device->samplers, wgpu_sampler_slot, entry->resource.sampler);
            if (samplerSlot == NULL) {
                ARHI_LOG_ERROR("webgpu", "createBindGroup: binding %u references an invalid sampler",
                               entry->binding);
                valid = false;
                break;
            }
            wgpuEntry.sampler = samplerSlot->sampler;
            break;
        }
        case ARHI_BINDING_TYPE_ACCELERATION_STRUCTURE:
        default:
            ARHI_LOG_ERROR("webgpu",
                           "ray tracing is unsupported by the WebGPU backend "
                           "(createBindGroup: AccelerationStructure)");
            valid = false;
            break;
        }
        entries[i] = wgpuEntry;
    }
    if (!valid) {
        free(entries);
        return ARHI_HANDLE_INVALID;
    }

    WGPUBindGroupDescriptor bindGroupDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bindGroupDesc.label = wgpu_make_string_view(desc->label);
    bindGroupDesc.layout = layoutSlot->layout;
    bindGroupDesc.entryCount = desc->entryCount;
    bindGroupDesc.entries = desc->entryCount > 0 ? entries : NULL;
    WGPUBindGroup bindGroup = wgpuDeviceCreateBindGroup(device->deviceHandle, &bindGroupDesc);
    if (bindGroup == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceCreateBindGroup failed");
        free(entries);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->bindGroups, sizeof(wgpu_bind_group_slot));
    wgpu_bind_group_slot* slot = ARHI_SLOT_GET(device->bindGroups, wgpu_bind_group_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("webgpu", "createBindGroup: failed to allocate a bind group slot");
        wgpuBindGroupRelease(bindGroup);
        free(entries);
        return ARHI_HANDLE_INVALID;
    }
    slot->bindGroup = bindGroup;
    free(entries);
    return id;
}

static void wgpu_destroy_bind_group(wgpu_device* device, ArhiBindGroup bindGroup)
{
    wgpu_bind_group_slot* slot = ARHI_SLOT_GET(device->bindGroups, wgpu_bind_group_slot, bindGroup);
    if (slot == NULL) {
        return;
    }
    if (slot->bindGroup != NULL) {
        wgpuBindGroupRelease(slot->bindGroup);
    }
    slot->alive = false;
    slot->bindGroup = NULL;
}

// ---------------------------------------------------------------------------
// Ray tracing gap stubs (unsupported in WebGPU)
// ---------------------------------------------------------------------------

static ArhiAccelerationStructure wgpu_create_bottom_level_acceleration_structure(
    wgpu_device* device, const ArhiBottomLevelAccelerationStructureDesc* desc)
{
    (void)device;
    (void)desc;
    ARHI_LOG_ERROR("webgpu",
                   "ray tracing is unsupported by the WebGPU backend "
                   "(createBottomLevelAccelerationStructure)");
    return ARHI_HANDLE_INVALID;
}

static ArhiAccelerationStructure wgpu_create_top_level_acceleration_structure(
    wgpu_device* device, const ArhiTopLevelAccelerationStructureDesc* desc)
{
    (void)device;
    (void)desc;
    ARHI_LOG_ERROR("webgpu",
                   "ray tracing is unsupported by the WebGPU backend "
                   "(createTopLevelAccelerationStructure)");
    return ARHI_HANDLE_INVALID;
}

static void wgpu_destroy_acceleration_structure(wgpu_device* device, ArhiAccelerationStructure accelerationStructure)
{
    (void)device;
    (void)accelerationStructure;
    ARHI_LOG_ERROR("webgpu",
                   "ray tracing is unsupported by the WebGPU backend (destroyAccelerationStructure)");
}

static ArhiRayTracingPipeline wgpu_create_ray_tracing_pipeline(wgpu_device* device,
                                                               const ArhiRayTracingPipelineDesc* desc)
{
    (void)device;
    (void)desc;
    ARHI_LOG_ERROR("webgpu",
                   "ray tracing is unsupported by the WebGPU backend (createRayTracingPipeline)");
    return ARHI_HANDLE_INVALID;
}

static void wgpu_destroy_ray_tracing_pipeline(wgpu_device* device, ArhiRayTracingPipeline pipeline)
{
    (void)device;
    (void)pipeline;
    ARHI_LOG_ERROR("webgpu",
                   "ray tracing is unsupported by the WebGPU backend (destroyRayTracingPipeline)");
}

// ---------------------------------------------------------------------------
// Frame loop and readback
// ---------------------------------------------------------------------------

static ArhiFrameInfo wgpu_begin_frame(wgpu_device* device)
{
    ArhiFrameInfo info;
    memset(&info, 0, sizeof(info));
    if (!device->valid) {
        return info;
    }
    if (device->frameActive) {
        ARHI_LOG_ERROR("webgpu", "beginFrame called while a frame is already active");
        return info;
    }
    if (device->encoder == NULL) {
        return info;
    }

    WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
    WGPUCommandEncoder rawEncoder = wgpuDeviceCreateCommandEncoder(device->deviceHandle, &encoderDesc);
    if (rawEncoder == NULL) {
        ARHI_LOG_ERROR("webgpu", "wgpuDeviceCreateCommandEncoder failed");
        return info;
    }

    info.width = device->width;
    info.height = device->height;
    info.frameIndex = device->frameCounter;
    info.slot = device->frameCounter % ARHI_MAX_FRAMES_IN_FLIGHT;

    if (device->headless) {
        if (!arhi_handle_valid(device->headlessView)) {
            if (!wgpu_create_headless_target(device)) {
                wgpuCommandEncoderRelease(rawEncoder);
                return info;
            }
        }
        info.colorTarget = device->headlessView;
        device->currentHeadlessTarget = device->headlessTexture;
    } else {
        WGPUSurfaceTexture surfaceTexture = WGPU_SURFACE_TEXTURE_INIT;
        bool acquired = false;
        for (int attempt = 0; attempt < 3; ++attempt) {
            wgpuSurfaceGetCurrentTexture(device->surface, &surfaceTexture);
            if (surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
                acquired = true;
                break;
            }
            if (surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_Outdated ||
                surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_Lost ||
                surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_Timeout) {
                if (!wgpu_create_swapchain_configuration(device)) {
                    break;
                }
                surfaceTexture = WGPU_SURFACE_TEXTURE_INIT;
                continue;
            }
            break;
        }
        if (!acquired || surfaceTexture.texture == NULL) {
            ARHI_LOG_ERROR("webgpu", "wgpuSurfaceGetCurrentTexture failed (status %u)",
                           (unsigned)surfaceTexture.status);
            wgpuCommandEncoderRelease(rawEncoder);
            return info;
        }
        WGPUTextureView surfaceView = wgpuTextureCreateView(surfaceTexture.texture, NULL);
        if (surfaceView == NULL) {
            ARHI_LOG_ERROR("webgpu", "failed to create surface texture view");
            wgpuTextureRelease(surfaceTexture.texture);
            wgpuCommandEncoderRelease(rawEncoder);
            return info;
        }
        const uint32_t viewId = arhi_slot_array_acquire(&device->textureViews,
                                                        sizeof(wgpu_texture_view_slot));
        wgpu_texture_view_slot* viewSlotEntry =
            ARHI_SLOT_GET(device->textureViews, wgpu_texture_view_slot, viewId);
        if (viewSlotEntry == NULL) {
            ARHI_LOG_ERROR("webgpu", "beginFrame: failed to allocate a texture view slot");
            wgpuTextureViewRelease(surfaceView);
            wgpuTextureRelease(surfaceTexture.texture);
            wgpuCommandEncoderRelease(rawEncoder);
            return info;
        }
        viewSlotEntry->view = surfaceView;
        viewSlotEntry->texture = ARHI_HANDLE_INVALID;
        device->currentFrameView = viewId;
        device->currentSurfaceTexture = surfaceTexture.texture;
        info.colorTarget = device->currentFrameView;
    }

    wgpu_encoder_on_begin_frame(device->encoder, rawEncoder);
    info.encoder = (ArhiCommandEncoder*)device->encoder;
    device->frameActive = true;
    return info;
}

static void wgpu_end_frame(wgpu_device* device)
{
    if (!device->frameActive || device->encoder == NULL) {
        return;
    }
    WGPUCommandBuffer commandBuffer = wgpu_encoder_finish(device->encoder);
    if (commandBuffer != NULL) {
        wgpuQueueSubmit(device->queue, 1, &commandBuffer);
        wgpuCommandBufferRelease(commandBuffer);
    }
    if (device->headless) {
        device->lastFrameTexture = device->currentHeadlessTarget;
    } else {
        const WGPUStatus presentStatus = wgpuSurfacePresent(device->surface);
        if (presentStatus != WGPUStatus_Success) {
            ARHI_LOG_ERROR("webgpu", "wgpuSurfacePresent failed (status %u)", (unsigned)presentStatus);
        }
        wgpu_release_surface_frame(device);
    }
    device->frameActive = false;
    ++device->frameCounter;
}

static bool wgpu_readback_frame(wgpu_device* device, uint8_t* pixels, size_t capacity)
{
    if (!device->headless) {
        ARHI_LOG_ERROR("webgpu", "readbackFrame is only supported for headless devices");
        return false;
    }
    if (!arhi_handle_valid(device->headlessTexture)) {
        ARHI_LOG_ERROR("webgpu", "readbackFrame: no frame has been rendered");
        return false;
    }
    wgpu_wait_idle(device);

    wgpu_texture_slot* texture = ARHI_SLOT_GET(device->textures, wgpu_texture_slot, device->headlessTexture);
    if (texture == NULL || texture->texture == NULL || texture->format != ARHI_FORMAT_R8G8B8A8_UNORM) {
        ARHI_LOG_ERROR("webgpu", "readbackFrame: invalid headless target");
        return false;
    }

    const uint32_t width = texture->width;
    const uint32_t height = texture->height;
    const uint64_t pixelBytes = (uint64_t)width * height * 4ull;
    if (pixels == NULL || capacity < (size_t)pixelBytes) {
        ARHI_LOG_ERROR("webgpu", "readbackFrame: output buffer is too small for %llu bytes",
                       (unsigned long long)pixelBytes);
        return false;
    }

    const uint64_t bytesPerRow = align_up((uint64_t)width * 4, 256);
    const uint64_t bufferSize = bytesPerRow * height;

    WGPUBufferDescriptor bufferDesc = WGPU_BUFFER_DESCRIPTOR_INIT;
    bufferDesc.label = wgpu_make_string_view("arhi readback");
    bufferDesc.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
    bufferDesc.size = bufferSize;
    WGPUBuffer readbackBuffer = wgpuDeviceCreateBuffer(device->deviceHandle, &bufferDesc);
    if (readbackBuffer == NULL) {
        ARHI_LOG_ERROR("webgpu", "readbackFrame: failed to create readback buffer");
        return false;
    }

    WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device->deviceHandle, NULL);
    if (encoder == NULL) {
        ARHI_LOG_ERROR("webgpu", "readbackFrame: failed to create encoder");
        wgpuBufferRelease(readbackBuffer);
        return false;
    }

    WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    source.texture = texture->texture;
    source.mipLevel = 0;
    source.origin = (WGPUOrigin3D) { 0, 0, 0 };
    source.aspect = WGPUTextureAspect_All;

    WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    destination.layout.offset = 0;
    destination.layout.bytesPerRow = (uint32_t)bytesPerRow;
    destination.layout.rowsPerImage = height;
    destination.buffer = readbackBuffer;

    WGPUExtent3D copySize = WGPU_EXTENT_3D_INIT;
    copySize.width = width;
    copySize.height = height;
    copySize.depthOrArrayLayers = 1;
    wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &destination, &copySize);

    WGPUCommandBuffer commandBuffer = wgpuCommandEncoderFinish(encoder, NULL);
    wgpuCommandEncoderRelease(encoder);
    if (commandBuffer == NULL) {
        ARHI_LOG_ERROR("webgpu", "readbackFrame: failed to finish copy command buffer");
        wgpuBufferRelease(readbackBuffer);
        return false;
    }
    wgpuQueueSubmit(device->queue, 1, &commandBuffer);
    wgpuCommandBufferRelease(commandBuffer);

    wgpu_map_request_state mapState;
    memset(&mapState, 0, sizeof(mapState));
    mapState.status = WGPUMapAsyncStatus_Error; // Success is not 0
    WGPUBufferMapCallbackInfo mapCallback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    mapCallback.mode = WGPUCallbackMode_AllowProcessEvents;
    mapCallback.callback = on_buffer_mapped;
    mapCallback.userdata1 = &mapState;
    wgpuBufferMapAsync(readbackBuffer, WGPUMapMode_Read, 0, bufferSize, mapCallback);
    while (!mapState.done) {
        wgpuInstanceProcessEvents(device->instance);
        wgpuDevicePoll(device->deviceHandle, WGPU_TRUE, NULL);
    }
    if (mapState.status != WGPUMapAsyncStatus_Success) {
        ARHI_LOG_ERROR("webgpu", "readbackFrame: buffer map failed: %s",
                       mapState.error != NULL ? mapState.error : "");
        free(mapState.error);
        wgpuBufferRelease(readbackBuffer);
        return false;
    }

    const void* mapped = wgpuBufferGetMappedRange(readbackBuffer, 0, bufferSize);
    if (mapped == NULL) {
        ARHI_LOG_ERROR("webgpu", "readbackFrame: wgpuBufferGetMappedRange returned null");
        wgpuBufferUnmap(readbackBuffer);
        wgpuBufferRelease(readbackBuffer);
        return false;
    }
    const uint8_t* sourceBytes = (const uint8_t*)mapped;
    for (uint32_t y = 0; y < height; ++y) {
        memcpy(pixels + (size_t)y * width * 4, sourceBytes + (size_t)y * bytesPerRow, (size_t)width * 4);
    }
    wgpuBufferUnmap(readbackBuffer);
    wgpuBufferRelease(readbackBuffer);
    return true;
}

// ---------------------------------------------------------------------------
// Teardown
// ---------------------------------------------------------------------------

static void destroy_all_resources(wgpu_device* device)
{
    if (device->deviceHandle == NULL) {
        return;
    }

    // Bind groups
    for (uint32_t i = 0; i < device->bindGroups.count; ++i) {
        wgpu_bind_group_slot* slot = &((wgpu_bind_group_slot*)device->bindGroups.items)[i];
        if (slot->alive && slot->bindGroup != NULL) {
            wgpuBindGroupRelease(slot->bindGroup);
        }
        slot->alive = false;
        slot->bindGroup = NULL;
    }
    device->bindGroups.count = 0;

    // Pipelines
    for (uint32_t i = 0; i < device->pipelines.count; ++i) {
        wgpu_pipeline_slot* slot = &((wgpu_pipeline_slot*)device->pipelines.items)[i];
        if (slot->alive) {
            if (slot->renderPipeline != NULL) {
                wgpuRenderPipelineRelease(slot->renderPipeline);
            }
            if (slot->computePipeline != NULL) {
                wgpuComputePipelineRelease(slot->computePipeline);
            }
            slot->alive = false;
            slot->renderPipeline = NULL;
            slot->computePipeline = NULL;
        }
    }
    device->pipelines.count = 0;

    // Pipeline layouts
    for (uint32_t i = 0; i < device->pipelineLayouts.count; ++i) {
        wgpu_pipeline_layout_slot* slot = &((wgpu_pipeline_layout_slot*)device->pipelineLayouts.items)[i];
        if (slot->alive && slot->layout != NULL) {
            wgpuPipelineLayoutRelease(slot->layout);
        }
        slot->alive = false;
        slot->layout = NULL;
    }
    device->pipelineLayouts.count = 0;

    // Bind group layouts
    for (uint32_t i = 0; i < device->bindGroupLayouts.count; ++i) {
        wgpu_bind_group_layout_slot* slot = &((wgpu_bind_group_layout_slot*)device->bindGroupLayouts.items)[i];
        if (slot->alive && slot->layout != NULL) {
            wgpuBindGroupLayoutRelease(slot->layout);
        }
        free(slot->entries);
        slot->alive = false;
        slot->layout = NULL;
        slot->entries = NULL;
        slot->entryCount = 0;
    }
    device->bindGroupLayouts.count = 0;

    // Shader modules
    for (uint32_t i = 0; i < device->shaderModules.count; ++i) {
        wgpu_shader_module_slot* slot = &((wgpu_shader_module_slot*)device->shaderModules.items)[i];
        if (slot->alive && slot->module != NULL) {
            wgpuShaderModuleRelease(slot->module);
        }
        free(slot->entryPoint);
        slot->alive = false;
        slot->module = NULL;
        slot->entryPoint = NULL;
    }
    device->shaderModules.count = 0;

    // Samplers
    for (uint32_t i = 0; i < device->samplers.count; ++i) {
        wgpu_sampler_slot* slot = &((wgpu_sampler_slot*)device->samplers.items)[i];
        if (slot->alive && slot->sampler != NULL) {
            wgpuSamplerRelease(slot->sampler);
        }
        slot->alive = false;
        slot->sampler = NULL;
    }
    device->samplers.count = 0;

    // Texture views
    for (uint32_t i = 0; i < device->textureViews.count; ++i) {
        wgpu_texture_view_slot* slot = &((wgpu_texture_view_slot*)device->textureViews.items)[i];
        if (slot->alive && slot->view != NULL) {
            wgpuTextureViewRelease(slot->view);
        }
        slot->alive = false;
        slot->view = NULL;
    }
    device->textureViews.count = 0;

    // Textures
    for (uint32_t i = 0; i < device->textures.count; ++i) {
        wgpu_texture_slot* slot = &((wgpu_texture_slot*)device->textures.items)[i];
        if (slot->alive) {
            if (slot->owned && slot->texture != NULL) {
                wgpuTextureDestroy(slot->texture);
                wgpuTextureRelease(slot->texture);
            }
            if (slot->accountedSize > 0 && device->allocator != NULL) {
                wgpu_allocator_free_allocation(device->allocator, slot->accountedSize);
            }
            slot->alive = false;
            slot->texture = NULL;
            slot->accountedSize = 0;
        }
    }
    device->textures.count = 0;

    // Buffers
    for (uint32_t i = 0; i < device->buffers.count; ++i) {
        wgpu_buffer_slot* slot = &((wgpu_buffer_slot*)device->buffers.items)[i];
        if (slot->alive && slot->buffer != NULL) {
            wgpuBufferDestroy(slot->buffer);
            wgpuBufferRelease(slot->buffer);
            if (slot->accountedSize > 0 && device->allocator != NULL) {
                wgpu_allocator_free_allocation(device->allocator, slot->accountedSize);
            }
            slot->alive = false;
            slot->buffer = NULL;
            slot->accountedSize = 0;
        }
    }
    device->buffers.count = 0;
}

// ---------------------------------------------------------------------------
// Public vtable wrappers
// ---------------------------------------------------------------------------

static ArhiBackend wgpu_backend(ArhiDevice* device)
{
    (void)device;
    return ARHI_BACKEND_WEBGPU;
}

static const char* wgpu_device_name(ArhiDevice* device)
{
    wgpu_device* dev = (wgpu_device*)device;
    return dev->deviceName != NULL ? dev->deviceName : "";
}

static bool wgpu_supports_ray_tracing(ArhiDevice* device)
{
    (void)device;
    return false;
}

static ArhiFormat wgpu_color_format(ArhiDevice* device)
{
    return ((wgpu_device*)device)->colorFormat;
}

static uint32_t wgpu_width(ArhiDevice* device)
{
    return ((wgpu_device*)device)->width;
}

static uint32_t wgpu_height(ArhiDevice* device)
{
    return ((wgpu_device*)device)->height;
}

static bool wgpu_is_headless(ArhiDevice* device)
{
    return ((wgpu_device*)device)->headless;
}

// Mirrors the C++ destructor: wait, release any in-flight surface frame, tear
// down the headless target and all resources, release the wgpu objects, then
// free owned C storage.
static void wgpu_device_release(ArhiDevice* device)
{
    wgpu_device* dev = (wgpu_device*)device;
    if (dev->deviceHandle != NULL) {
        wgpu_wait_idle(dev);
    }
    if (!dev->headless && dev->frameActive) {
        wgpu_release_surface_frame(dev);
    }
    dev->frameActive = false;
    wgpu_destroy_headless_target(dev);
    destroy_all_resources(dev);
    free(dev->encoder);
    dev->encoder = NULL;
    if (dev->allocator != NULL) {
        wgpu_allocator_destroy(dev->allocator);
        dev->allocator = NULL;
    }

    if (dev->queue != NULL) {
        wgpuQueueRelease(dev->queue);
        dev->queue = NULL;
    }
    if (dev->deviceHandle != NULL) {
        wgpuDeviceRelease(dev->deviceHandle);
        dev->deviceHandle = NULL;
    }
    if (dev->surface != NULL) {
        wgpuSurfaceRelease(dev->surface);
        dev->surface = NULL;
    }
    if (dev->adapter != NULL) {
        wgpuAdapterRelease(dev->adapter);
        dev->adapter = NULL;
    }
    if (dev->instance != NULL) {
        wgpuInstanceRelease(dev->instance);
        dev->instance = NULL;
    }

    free(dev->deviceName);
    free(dev->buffers.items);
    free(dev->textures.items);
    free(dev->textureViews.items);
    free(dev->samplers.items);
    free(dev->shaderModules.items);
    free(dev->pipelines.items);
    free(dev->bindGroupLayouts.items);
    free(dev->pipelineLayouts.items);
    free(dev->bindGroups.items);
    dev->valid = false;
    free(dev);
}

static void wgpu_public_resize(ArhiDevice* device, uint32_t width, uint32_t height)
{
    wgpu_resize((wgpu_device*)device, width, height);
}

static void wgpu_public_wait_idle(ArhiDevice* device)
{
    wgpu_wait_idle((wgpu_device*)device);
}

static ArhiAllocator* wgpu_public_allocator(ArhiDevice* device)
{
    return (ArhiAllocator*)((wgpu_device*)device)->allocator;
}

static ArhiBuffer wgpu_public_create_buffer(ArhiDevice* device, const ArhiBufferDesc* desc)
{
    return wgpu_create_buffer((wgpu_device*)device, desc);
}

static void wgpu_public_destroy_buffer(ArhiDevice* device, ArhiBuffer buffer)
{
    wgpu_destroy_buffer((wgpu_device*)device, buffer);
}

static void wgpu_public_update_buffer(ArhiDevice* device, ArhiBuffer buffer, const void* data, size_t size,
                                      uint64_t offset)
{
    wgpu_update_buffer((wgpu_device*)device, buffer, data, size, offset);
}

static ArhiTexture wgpu_public_create_texture(ArhiDevice* device, const ArhiTextureDesc* desc)
{
    return wgpu_create_texture((wgpu_device*)device, desc);
}

static void wgpu_public_destroy_texture(ArhiDevice* device, ArhiTexture texture)
{
    wgpu_destroy_texture((wgpu_device*)device, texture);
}

static void wgpu_public_update_texture(ArhiDevice* device, ArhiTexture texture, const void* data,
                                       uint64_t rowPitchBytes)
{
    wgpu_update_texture((wgpu_device*)device, texture, data, rowPitchBytes);
}

static void wgpu_public_update_texture_layer(ArhiDevice* device, ArhiTexture texture, uint32_t layer,
                                             uint32_t mipLevel, const void* data,
                                             uint64_t rowPitchBytes)
{
    wgpu_update_texture_layer((wgpu_device*)device, texture, layer, mipLevel, data, rowPitchBytes);
}

static ArhiTextureView wgpu_public_create_texture_view(ArhiDevice* device, ArhiTexture texture)
{
    return wgpu_create_texture_view((wgpu_device*)device, texture);
}

static void wgpu_public_destroy_texture_view(ArhiDevice* device, ArhiTextureView view)
{
    wgpu_destroy_texture_view((wgpu_device*)device, view);
}

static ArhiSampler wgpu_public_create_sampler(ArhiDevice* device, const ArhiSamplerDesc* desc)
{
    return wgpu_create_sampler((wgpu_device*)device, desc);
}

static void wgpu_public_destroy_sampler(ArhiDevice* device, ArhiSampler sampler)
{
    wgpu_destroy_sampler((wgpu_device*)device, sampler);
}

static ArhiShaderModule wgpu_public_create_shader_module(ArhiDevice* device,
                                                         const ArhiShaderModuleDesc* desc)
{
    return wgpu_create_shader_module((wgpu_device*)device, desc);
}

static void wgpu_public_destroy_shader_module(ArhiDevice* device, ArhiShaderModule shader)
{
    wgpu_destroy_shader_module((wgpu_device*)device, shader);
}

static ArhiBindGroupLayout wgpu_public_create_bind_group_layout(ArhiDevice* device,
                                                                const ArhiBindGroupLayoutDesc* desc)
{
    return wgpu_create_bind_group_layout((wgpu_device*)device, desc);
}

static void wgpu_public_destroy_bind_group_layout(ArhiDevice* device, ArhiBindGroupLayout layout)
{
    wgpu_destroy_bind_group_layout((wgpu_device*)device, layout);
}

static ArhiPipelineLayout wgpu_public_create_pipeline_layout(ArhiDevice* device,
                                                             const ArhiPipelineLayoutDesc* desc)
{
    return wgpu_create_pipeline_layout((wgpu_device*)device, desc);
}

static void wgpu_public_destroy_pipeline_layout(ArhiDevice* device, ArhiPipelineLayout layout)
{
    wgpu_destroy_pipeline_layout((wgpu_device*)device, layout);
}

static ArhiPipeline wgpu_public_create_render_pipeline(ArhiDevice* device,
                                                       const ArhiRenderPipelineDesc* desc)
{
    return wgpu_create_render_pipeline((wgpu_device*)device, desc);
}

static ArhiPipeline wgpu_public_create_compute_pipeline(ArhiDevice* device,
                                                        const ArhiComputePipelineDesc* desc)
{
    return wgpu_create_compute_pipeline((wgpu_device*)device, desc);
}

static void wgpu_public_destroy_pipeline(ArhiDevice* device, ArhiPipeline pipeline)
{
    wgpu_destroy_pipeline((wgpu_device*)device, pipeline);
}

static ArhiBindGroup wgpu_public_create_bind_group(ArhiDevice* device, const ArhiBindGroupDesc* desc)
{
    return wgpu_create_bind_group((wgpu_device*)device, desc);
}

static void wgpu_public_destroy_bind_group(ArhiDevice* device, ArhiBindGroup bindGroup)
{
    wgpu_destroy_bind_group((wgpu_device*)device, bindGroup);
}

static ArhiAccelerationStructure wgpu_public_create_bottom_level_acceleration_structure(
    ArhiDevice* device, const ArhiBottomLevelAccelerationStructureDesc* desc)
{
    return wgpu_create_bottom_level_acceleration_structure((wgpu_device*)device, desc);
}

static ArhiAccelerationStructure wgpu_public_create_top_level_acceleration_structure(
    ArhiDevice* device, const ArhiTopLevelAccelerationStructureDesc* desc)
{
    return wgpu_create_top_level_acceleration_structure((wgpu_device*)device, desc);
}

static void wgpu_public_destroy_acceleration_structure(ArhiDevice* device,
                                                       ArhiAccelerationStructure accelerationStructure)
{
    wgpu_destroy_acceleration_structure((wgpu_device*)device, accelerationStructure);
}

static ArhiRayTracingPipeline wgpu_public_create_ray_tracing_pipeline(
    ArhiDevice* device, const ArhiRayTracingPipelineDesc* desc)
{
    return wgpu_create_ray_tracing_pipeline((wgpu_device*)device, desc);
}

static void wgpu_public_destroy_ray_tracing_pipeline(ArhiDevice* device, ArhiRayTracingPipeline pipeline)
{
    wgpu_destroy_ray_tracing_pipeline((wgpu_device*)device, pipeline);
}

static ArhiFrameInfo wgpu_public_begin_frame(ArhiDevice* device)
{
    return wgpu_begin_frame((wgpu_device*)device);
}

static void wgpu_public_end_frame(ArhiDevice* device)
{
    wgpu_end_frame((wgpu_device*)device);
}

static bool wgpu_public_readback_frame(ArhiDevice* device, uint8_t* pixels, size_t capacity)
{
    return wgpu_readback_frame((wgpu_device*)device, pixels, capacity);
}

static const ArhiDeviceVtable wgpu_device_vtable = {
    wgpu_backend,
    wgpu_device_name,
    wgpu_supports_ray_tracing,
    wgpu_color_format,
    wgpu_width,
    wgpu_height,
    wgpu_is_headless,
    wgpu_device_release,
    wgpu_public_resize,
    wgpu_public_wait_idle,
    wgpu_public_allocator,
    wgpu_public_create_buffer,
    wgpu_public_destroy_buffer,
    wgpu_public_update_buffer,
    wgpu_public_create_texture,
    wgpu_public_destroy_texture,
    wgpu_public_update_texture,
    wgpu_public_update_texture_layer,
    wgpu_public_create_texture_view,
    wgpu_public_destroy_texture_view,
    wgpu_public_create_sampler,
    wgpu_public_destroy_sampler,
    wgpu_public_create_shader_module,
    wgpu_public_destroy_shader_module,
    wgpu_public_create_bind_group_layout,
    wgpu_public_destroy_bind_group_layout,
    wgpu_public_create_pipeline_layout,
    wgpu_public_destroy_pipeline_layout,
    wgpu_public_create_render_pipeline,
    wgpu_public_create_compute_pipeline,
    wgpu_public_destroy_pipeline,
    wgpu_public_create_bind_group,
    wgpu_public_destroy_bind_group,
    wgpu_public_create_bottom_level_acceleration_structure,
    wgpu_public_create_top_level_acceleration_structure,
    wgpu_public_destroy_acceleration_structure,
    wgpu_public_create_ray_tracing_pipeline,
    wgpu_public_destroy_ray_tracing_pipeline,
    wgpu_public_begin_frame,
    wgpu_public_end_frame,
    wgpu_public_readback_frame,
};

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------

ArhiDevice* wgpu_device_create(const ArhiDeviceDesc* desc)
{
    wgpu_device* device = calloc(1, sizeof(*device));
    if (device == NULL) {
        return NULL;
    }
    device->base.vtable = &wgpu_device_vtable;
    if (!wgpu_device_initialize(device, desc)) {
        // Mirrors the C++ object's destructor running on a partially
        // initialized object: release whatever was created, then report
        // failure (the caller logs the backend-level message).
        wgpu_device_release((ArhiDevice*)device);
        return NULL;
    }
    return &device->base;
}