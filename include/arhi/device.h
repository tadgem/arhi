#pragma once

#include "arhi/allocator.h"
#include "arhi/math.h"
#include "arhi/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---------------------------------------------------------------------------
// Resource handles
//
// Handles are opaque 32-bit ids; 0 is the invalid handle.
// ---------------------------------------------------------------------------

typedef uint32_t ArhiBuffer;
typedef uint32_t ArhiTexture;
typedef uint32_t ArhiTextureView;
typedef uint32_t ArhiSampler;
typedef uint32_t ArhiShaderModule;
typedef uint32_t ArhiPipeline;
typedef uint32_t ArhiBindGroupLayout;
typedef uint32_t ArhiPipelineLayout;
typedef uint32_t ArhiBindGroup;
typedef uint32_t ArhiAccelerationStructure;
typedef uint32_t ArhiRayTracingPipeline;

#define ARHI_HANDLE_INVALID 0u

static inline bool arhi_handle_valid(uint32_t handle)
{
    return handle != ARHI_HANDLE_INVALID;
}

// ---------------------------------------------------------------------------
// Descriptors
// ---------------------------------------------------------------------------

typedef struct ArhiBufferDesc {
    const char* label; // optional, borrowed; NULL or "" when unused
    uint64_t size;
    uint32_t usage; // ARHI_BUFFER_USAGE_* mask
    bool hostVisible;
} ArhiBufferDesc;

typedef struct ArhiTextureDesc {
    const char* label; // optional, borrowed
    uint32_t width;
    uint32_t height;
    ArhiFormat format;
    uint32_t usage;       // ARHI_TEXTURE_USAGE_* mask
    uint32_t mipLevels;   // 0 or 1 selects a single mip level
    uint32_t arrayLayers; // 0 or 1 selects a single array layer
} ArhiTextureDesc;

typedef struct ArhiSamplerDesc {
    const char* label; // optional, borrowed
    bool linear;
    bool repeat;
} ArhiSamplerDesc;

typedef struct ArhiVertexAttribute {
    uint32_t location;
    ArhiVertexFormat format;
    uint32_t offset;
} ArhiVertexAttribute;

typedef struct ArhiVertexBufferLayout {
    uint32_t stride;
    const ArhiVertexAttribute* attributes;
    uint32_t attributeCount;
    ArhiVertexStepMode stepMode;
} ArhiVertexBufferLayout;

typedef struct ArhiColorTargetState {
    ArhiFormat format;
    bool blend;
} ArhiColorTargetState;

typedef struct ArhiRenderPipelineDesc {
    const char* label; // optional, borrowed
    ArhiShaderModule vertexShader;
    ArhiShaderModule fragmentShader;
    const ArhiVertexBufferLayout* vertexBuffers;
    uint32_t vertexBufferCount;
    ArhiPrimitiveTopology topology;
    ArhiCullMode cullMode;
    ArhiColorTargetState colorTarget;
    ArhiPipelineLayout layout;
    ArhiFormat depthFormat; // ARHI_FORMAT_UNDEFINED disables depth testing
    bool depthTest;
    bool depthWrite;
    ArhiCompareOp depthCompare;
} ArhiRenderPipelineDesc;

typedef struct ArhiComputePipelineDesc {
    const char* label; // optional, borrowed
    ArhiShaderModule shader;
    ArhiPipelineLayout layout;
} ArhiComputePipelineDesc;

typedef struct ArhiShaderModuleDesc {
    const char* label; // optional, borrowed
    uint32_t stage;    // ARHI_SHADER_STAGE_* mask (single stage in practice)
    ArhiShaderFormat format;
    const uint8_t* bytecode;
    size_t bytecodeSize;
    const char* entryPoint; // borrowed; NULL selects "main"
} ArhiShaderModuleDesc;

typedef struct ArhiBindGroupLayoutEntry {
    uint32_t binding;
    uint32_t visibility; // ARHI_SHADER_STAGE_* mask
    ArhiBindingType type;
    // Used for SampledTexture (sample type/view dimension selection) and
    // StorageTexture (texture format/view dimension).
    ArhiFormat format;
    ArhiTextureViewDimension textureViewDimension;
} ArhiBindGroupLayoutEntry;

typedef struct ArhiBindGroupLayoutDesc {
    const char* label; // optional, borrowed
    const ArhiBindGroupLayoutEntry* entries;
    uint32_t entryCount;
} ArhiBindGroupLayoutDesc;

typedef struct ArhiPipelineLayoutDesc {
    const char* label; // optional, borrowed
    const ArhiBindGroupLayout* bindGroupLayouts;
    uint32_t bindGroupLayoutCount;
} ArhiPipelineLayoutDesc;

typedef struct ArhiBindingResource {
    ArhiBuffer buffer;
    uint64_t offset;
    uint64_t size; // 0 means the whole buffer
    ArhiTextureView textureView;
    ArhiSampler sampler;
    ArhiAccelerationStructure accelerationStructure;
} ArhiBindingResource;

typedef struct ArhiBindGroupEntry {
    uint32_t binding;
    ArhiBindingResource resource;
} ArhiBindGroupEntry;

typedef struct ArhiBindGroupDesc {
    const char* label; // optional, borrowed
    ArhiBindGroupLayout layout;
    const ArhiBindGroupEntry* entries;
    uint32_t entryCount;
} ArhiBindGroupDesc;

typedef struct ArhiAccelerationStructureGeometry {
    ArhiBuffer vertexBuffer;
    uint64_t vertexBufferOffset;
    uint32_t vertexCount;
    uint32_t vertexStride; // e.g. 12
    ArhiVertexFormat vertexFormat;
    ArhiBuffer indexBuffer;
    uint64_t indexBufferOffset;
    uint32_t indexCount;
    ArhiIndexFormat indexFormat;
    bool opaque;
} ArhiAccelerationStructureGeometry;

typedef struct ArhiBottomLevelAccelerationStructureDesc {
    const char* label; // optional, borrowed
    const ArhiAccelerationStructureGeometry* geometries;
    uint32_t geometryCount;
} ArhiBottomLevelAccelerationStructureDesc;

typedef struct ArhiTopLevelInstance {
    ArhiAccelerationStructure blas;
    ArhiMat4 transform;
    uint32_t instanceCustomIndex;
    uint32_t mask; // e.g. 0xFF
    uint32_t hitGroupIndex;
} ArhiTopLevelInstance;

typedef struct ArhiTopLevelAccelerationStructureDesc {
    const char* label; // optional, borrowed
    const ArhiTopLevelInstance* instances;
    uint32_t instanceCount;
} ArhiTopLevelAccelerationStructureDesc;

typedef struct ArhiRayTracingPipelineDesc {
    const char* label; // optional, borrowed
    ArhiShaderModule rayGenerationShader;
    ArhiShaderModule missShader;
    ArhiShaderModule closestHitShader;
    ArhiPipelineLayout layout;
    uint32_t maxRecursionDepth; // e.g. 1
} ArhiRayTracingPipelineDesc;

typedef struct ArhiRenderPassDesc {
    ArhiTextureView colorTarget;
    ArhiLoadOp colorLoadOp;
    ArhiStoreOp colorStoreOp;
    float clearColor[4]; // e.g. {0, 0, 0, 1}
    ArhiTextureView depthTarget; // ARHI_HANDLE_INVALID for no depth attachment
    ArhiLoadOp depthLoadOp;
    ArhiStoreOp depthStoreOp;
    float depthClearValue;
} ArhiRenderPassDesc;

// ---------------------------------------------------------------------------
// Command encoder
//
// ArhiCommandEncoder is the base of every backend's encoder object; the
// concrete object starts with this base and dispatches through the vtable.
// ---------------------------------------------------------------------------

typedef struct ArhiCommandEncoder ArhiCommandEncoder;

typedef struct ArhiCommandEncoderVtable {
    void (*begin_render_pass)(ArhiCommandEncoder* encoder, const ArhiRenderPassDesc* desc);
    void (*end_render_pass)(ArhiCommandEncoder* encoder);
    void (*set_scissor)(ArhiCommandEncoder* encoder, int32_t x, int32_t y, uint32_t width,
                        uint32_t height);

    void (*set_pipeline)(ArhiCommandEncoder* encoder, ArhiPipeline pipeline);
    void (*set_bind_group)(ArhiCommandEncoder* encoder, uint32_t group, ArhiBindGroup bindGroup);
    void (*set_vertex_buffer)(ArhiCommandEncoder* encoder, uint32_t slot, ArhiBuffer buffer, uint64_t offset);
    void (*set_index_buffer)(ArhiCommandEncoder* encoder, ArhiBuffer buffer, ArhiIndexFormat format, uint64_t offset);
    void (*draw)(ArhiCommandEncoder* encoder, uint32_t vertexCount, uint32_t instanceCount,
                 uint32_t firstVertex, uint32_t firstInstance);
    void (*draw_indexed)(ArhiCommandEncoder* encoder, uint32_t indexCount, uint32_t instanceCount,
                         uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance);

    void (*begin_compute_pass)(ArhiCommandEncoder* encoder);
    void (*end_compute_pass)(ArhiCommandEncoder* encoder);
    void (*dispatch)(ArhiCommandEncoder* encoder, uint32_t groupCountX, uint32_t groupCountY,
                     uint32_t groupCountZ);

    // Ray tracing gap: the WebGPU backend implements this method and logs an
    // "unsupported" error without recording any work.
    void (*trace_rays)(ArhiCommandEncoder* encoder, ArhiRayTracingPipeline pipeline,
                       ArhiBindGroup bindGroup, uint32_t width, uint32_t height, uint32_t depth);
} ArhiCommandEncoderVtable;

struct ArhiCommandEncoder {
    const ArhiCommandEncoderVtable* vtable;
};

static inline void arhi_command_encoder_begin_render_pass(ArhiCommandEncoder* encoder,
                                                          const ArhiRenderPassDesc* desc)
{
    encoder->vtable->begin_render_pass(encoder, desc);
}

static inline void arhi_command_encoder_end_render_pass(ArhiCommandEncoder* encoder)
{
    encoder->vtable->end_render_pass(encoder);
}

static inline void arhi_command_encoder_set_scissor(ArhiCommandEncoder* encoder, int32_t x, int32_t y,
                                                    uint32_t width, uint32_t height)
{
    encoder->vtable->set_scissor(encoder, x, y, width, height);
}

static inline void arhi_command_encoder_set_pipeline(ArhiCommandEncoder* encoder, ArhiPipeline pipeline)
{
    encoder->vtable->set_pipeline(encoder, pipeline);
}

static inline void arhi_command_encoder_set_bind_group(ArhiCommandEncoder* encoder, uint32_t group,
                                                       ArhiBindGroup bindGroup)
{
    encoder->vtable->set_bind_group(encoder, group, bindGroup);
}

static inline void arhi_command_encoder_set_vertex_buffer(ArhiCommandEncoder* encoder, uint32_t slot,
                                                          ArhiBuffer buffer, uint64_t offset)
{
    encoder->vtable->set_vertex_buffer(encoder, slot, buffer, offset);
}

static inline void arhi_command_encoder_set_index_buffer(ArhiCommandEncoder* encoder, ArhiBuffer buffer,
                                                         ArhiIndexFormat format, uint64_t offset)
{
    encoder->vtable->set_index_buffer(encoder, buffer, format, offset);
}

static inline void arhi_command_encoder_draw(ArhiCommandEncoder* encoder, uint32_t vertexCount,
                                             uint32_t instanceCount, uint32_t firstVertex,
                                             uint32_t firstInstance)
{
    encoder->vtable->draw(encoder, vertexCount, instanceCount, firstVertex, firstInstance);
}

static inline void arhi_command_encoder_draw_indexed(ArhiCommandEncoder* encoder, uint32_t indexCount,
                                                     uint32_t instanceCount, uint32_t firstIndex,
                                                     int32_t vertexOffset, uint32_t firstInstance)
{
    encoder->vtable->draw_indexed(encoder, indexCount, instanceCount, firstIndex, vertexOffset,
                                  firstInstance);
}

static inline void arhi_command_encoder_begin_compute_pass(ArhiCommandEncoder* encoder)
{
    encoder->vtable->begin_compute_pass(encoder);
}

static inline void arhi_command_encoder_end_compute_pass(ArhiCommandEncoder* encoder)
{
    encoder->vtable->end_compute_pass(encoder);
}

static inline void arhi_command_encoder_dispatch(ArhiCommandEncoder* encoder, uint32_t groupCountX,
                                                 uint32_t groupCountY, uint32_t groupCountZ)
{
    encoder->vtable->dispatch(encoder, groupCountX, groupCountY, groupCountZ);
}

static inline void arhi_command_encoder_trace_rays(ArhiCommandEncoder* encoder,
                                                   ArhiRayTracingPipeline pipeline, ArhiBindGroup bindGroup,
                                                   uint32_t width, uint32_t height, uint32_t depth)
{
    encoder->vtable->trace_rays(encoder, pipeline, bindGroup, width, height, depth);
}

// ---------------------------------------------------------------------------
// Frame info
// ---------------------------------------------------------------------------

typedef struct ArhiFrameInfo {
    ArhiCommandEncoder* encoder;
    ArhiTextureView colorTarget;
    uint32_t width;
    uint32_t height;
    uint32_t frameIndex;
    uint32_t slot;
} ArhiFrameInfo;

// ---------------------------------------------------------------------------
// Device
//
// ArhiDevice is the base of every backend's device object; the concrete
// object starts with this base and dispatches through the vtable. Devices
// are created with arhi_device_create() and released with
// arhi_device_destroy().
// ---------------------------------------------------------------------------

typedef struct ArhiDevice ArhiDevice;

typedef struct ArhiDeviceVtable {
    ArhiBackend (*backend)(ArhiDevice* device);
    const char* (*device_name)(ArhiDevice* device);
    bool (*supports_ray_tracing)(ArhiDevice* device);
    ArhiFormat (*color_format)(ArhiDevice* device);
    uint32_t (*width)(ArhiDevice* device);
    uint32_t (*height)(ArhiDevice* device);
    bool (*is_headless)(ArhiDevice* device);

    // Releases every resource owned by the device and frees the device object.
    void (*destroy)(ArhiDevice* device);

    void (*resize)(ArhiDevice* device, uint32_t width, uint32_t height);
    void (*wait_idle)(ArhiDevice* device);
    ArhiAllocator* (*allocator)(ArhiDevice* device);

    // Buffers and textures
    ArhiBuffer (*create_buffer)(ArhiDevice* device, const ArhiBufferDesc* desc);
    void (*destroy_buffer)(ArhiDevice* device, ArhiBuffer buffer);
    void (*update_buffer)(ArhiDevice* device, ArhiBuffer buffer, const void* data, size_t size,
                          uint64_t offset);

    ArhiTexture (*create_texture)(ArhiDevice* device, const ArhiTextureDesc* desc);
    void (*destroy_texture)(ArhiDevice* device, ArhiTexture texture);
    // Uploads tightly packed (or row-pitch strided) pixels into a texture
    // created with ARHI_TEXTURE_USAGE_COPY_DST. rowPitchBytes == 0 uses the
    // tight width * formatPixelSize(format) stride.
    void (*update_texture)(ArhiDevice* device, ArhiTexture texture, const void* data,
                           uint64_t rowPitchBytes);
    // Uploads the whole pixel data of one array layer / mip level of a texture.
    void (*update_texture_layer)(ArhiDevice* device, ArhiTexture texture, uint32_t layer,
                                 uint32_t mipLevel, const void* data, uint64_t rowPitchBytes);
    ArhiTextureView (*create_texture_view)(ArhiDevice* device, ArhiTexture texture);
    void (*destroy_texture_view)(ArhiDevice* device, ArhiTextureView view);
    ArhiSampler (*create_sampler)(ArhiDevice* device, const ArhiSamplerDesc* desc);
    void (*destroy_sampler)(ArhiDevice* device, ArhiSampler sampler);

    // Shaders and pipelines
    ArhiShaderModule (*create_shader_module)(ArhiDevice* device, const ArhiShaderModuleDesc* desc);
    void (*destroy_shader_module)(ArhiDevice* device, ArhiShaderModule shader);
    ArhiBindGroupLayout (*create_bind_group_layout)(ArhiDevice* device,
                                                    const ArhiBindGroupLayoutDesc* desc);
    void (*destroy_bind_group_layout)(ArhiDevice* device, ArhiBindGroupLayout layout);
    ArhiPipelineLayout (*create_pipeline_layout)(ArhiDevice* device,
                                                 const ArhiPipelineLayoutDesc* desc);
    void (*destroy_pipeline_layout)(ArhiDevice* device, ArhiPipelineLayout layout);
    ArhiPipeline (*create_render_pipeline)(ArhiDevice* device, const ArhiRenderPipelineDesc* desc);
    ArhiPipeline (*create_compute_pipeline)(ArhiDevice* device, const ArhiComputePipelineDesc* desc);
    void (*destroy_pipeline)(ArhiDevice* device, ArhiPipeline pipeline);
    ArhiBindGroup (*create_bind_group)(ArhiDevice* device, const ArhiBindGroupDesc* desc);
    void (*destroy_bind_group)(ArhiDevice* device, ArhiBindGroup bindGroup);

    // Ray tracing. The WebGPU backend implements these methods and logs an
    // "unsupported" error, returning invalid handles / doing nothing.
    ArhiAccelerationStructure (*create_bottom_level_acceleration_structure)(
        ArhiDevice* device, const ArhiBottomLevelAccelerationStructureDesc* desc);
    ArhiAccelerationStructure (*create_top_level_acceleration_structure)(
        ArhiDevice* device, const ArhiTopLevelAccelerationStructureDesc* desc);
    void (*destroy_acceleration_structure)(ArhiDevice* device, ArhiAccelerationStructure accelerationStructure);
    ArhiRayTracingPipeline (*create_ray_tracing_pipeline)(ArhiDevice* device,
                                                          const ArhiRayTracingPipelineDesc* desc);
    void (*destroy_ray_tracing_pipeline)(ArhiDevice* device, ArhiRayTracingPipeline pipeline);

    // Frame loop
    ArhiFrameInfo (*begin_frame)(ArhiDevice* device);
    void (*end_frame)(ArhiDevice* device);

    // Headless readback: writes tightly packed RGBA8 pixels (width * height *
    // 4) into `pixels`; `capacity` must be at least that many bytes. Windowed
    // devices log an error and return false.
    bool (*readback_frame)(ArhiDevice* device, uint8_t* pixels, size_t capacity);
} ArhiDeviceVtable;

struct ArhiDevice {
    const ArhiDeviceVtable* vtable;
};

// Creates a device for the requested backend. ARHI_BACKEND_AUTO tries Vulkan
// first and falls back to WebGPU. Returns NULL (and logs an error) when no
// device could be created.
ArhiDevice* arhi_device_create(const ArhiDeviceDesc* desc);

// Releases every resource owned by the device and destroys it.
void arhi_device_destroy(ArhiDevice* device);

static inline ArhiBackend arhi_device_backend(ArhiDevice* device)
{
    return device->vtable->backend(device);
}

static inline const char* arhi_device_device_name(ArhiDevice* device)
{
    return device->vtable->device_name(device);
}

static inline bool arhi_device_supports_ray_tracing(ArhiDevice* device)
{
    return device->vtable->supports_ray_tracing(device);
}

static inline ArhiFormat arhi_device_color_format(ArhiDevice* device)
{
    return device->vtable->color_format(device);
}

static inline uint32_t arhi_device_width(ArhiDevice* device)
{
    return device->vtable->width(device);
}

static inline uint32_t arhi_device_height(ArhiDevice* device)
{
    return device->vtable->height(device);
}

static inline bool arhi_device_is_headless(ArhiDevice* device)
{
    return device->vtable->is_headless(device);
}

static inline void arhi_device_resize(ArhiDevice* device, uint32_t width, uint32_t height)
{
    device->vtable->resize(device, width, height);
}

static inline void arhi_device_wait_idle(ArhiDevice* device)
{
    device->vtable->wait_idle(device);
}

static inline ArhiAllocator* arhi_device_allocator(ArhiDevice* device)
{
    return device->vtable->allocator(device);
}

static inline ArhiBuffer arhi_device_create_buffer(ArhiDevice* device, const ArhiBufferDesc* desc)
{
    return device->vtable->create_buffer(device, desc);
}

static inline void arhi_device_destroy_buffer(ArhiDevice* device, ArhiBuffer buffer)
{
    device->vtable->destroy_buffer(device, buffer);
}

static inline void arhi_device_update_buffer(ArhiDevice* device, ArhiBuffer buffer, const void* data,
                                             size_t size, uint64_t offset)
{
    device->vtable->update_buffer(device, buffer, data, size, offset);
}

static inline ArhiTexture arhi_device_create_texture(ArhiDevice* device, const ArhiTextureDesc* desc)
{
    return device->vtable->create_texture(device, desc);
}

static inline void arhi_device_destroy_texture(ArhiDevice* device, ArhiTexture texture)
{
    device->vtable->destroy_texture(device, texture);
}

static inline void arhi_device_update_texture(ArhiDevice* device, ArhiTexture texture, const void* data,
                                              uint64_t rowPitchBytes)
{
    device->vtable->update_texture(device, texture, data, rowPitchBytes);
}

static inline void arhi_device_update_texture_layer(ArhiDevice* device, ArhiTexture texture,
                                                    uint32_t layer, uint32_t mipLevel,
                                                    const void* data, uint64_t rowPitchBytes)
{
    device->vtable->update_texture_layer(device, texture, layer, mipLevel, data, rowPitchBytes);
}

static inline ArhiTextureView arhi_device_create_texture_view(ArhiDevice* device, ArhiTexture texture)
{
    return device->vtable->create_texture_view(device, texture);
}

static inline void arhi_device_destroy_texture_view(ArhiDevice* device, ArhiTextureView view)
{
    device->vtable->destroy_texture_view(device, view);
}

static inline ArhiSampler arhi_device_create_sampler(ArhiDevice* device, const ArhiSamplerDesc* desc)
{
    return device->vtable->create_sampler(device, desc);
}

static inline void arhi_device_destroy_sampler(ArhiDevice* device, ArhiSampler sampler)
{
    device->vtable->destroy_sampler(device, sampler);
}

static inline ArhiShaderModule arhi_device_create_shader_module(ArhiDevice* device,
                                                                const ArhiShaderModuleDesc* desc)
{
    return device->vtable->create_shader_module(device, desc);
}

static inline void arhi_device_destroy_shader_module(ArhiDevice* device, ArhiShaderModule shader)
{
    device->vtable->destroy_shader_module(device, shader);
}

static inline ArhiBindGroupLayout arhi_device_create_bind_group_layout(ArhiDevice* device,
                                                                       const ArhiBindGroupLayoutDesc* desc)
{
    return device->vtable->create_bind_group_layout(device, desc);
}

static inline void arhi_device_destroy_bind_group_layout(ArhiDevice* device, ArhiBindGroupLayout layout)
{
    device->vtable->destroy_bind_group_layout(device, layout);
}

static inline ArhiPipelineLayout arhi_device_create_pipeline_layout(ArhiDevice* device,
                                                                    const ArhiPipelineLayoutDesc* desc)
{
    return device->vtable->create_pipeline_layout(device, desc);
}

static inline void arhi_device_destroy_pipeline_layout(ArhiDevice* device, ArhiPipelineLayout layout)
{
    device->vtable->destroy_pipeline_layout(device, layout);
}

static inline ArhiPipeline arhi_device_create_render_pipeline(ArhiDevice* device,
                                                              const ArhiRenderPipelineDesc* desc)
{
    return device->vtable->create_render_pipeline(device, desc);
}

static inline ArhiPipeline arhi_device_create_compute_pipeline(ArhiDevice* device,
                                                               const ArhiComputePipelineDesc* desc)
{
    return device->vtable->create_compute_pipeline(device, desc);
}

static inline void arhi_device_destroy_pipeline(ArhiDevice* device, ArhiPipeline pipeline)
{
    device->vtable->destroy_pipeline(device, pipeline);
}

static inline ArhiBindGroup arhi_device_create_bind_group(ArhiDevice* device, const ArhiBindGroupDesc* desc)
{
    return device->vtable->create_bind_group(device, desc);
}

static inline void arhi_device_destroy_bind_group(ArhiDevice* device, ArhiBindGroup bindGroup)
{
    device->vtable->destroy_bind_group(device, bindGroup);
}

static inline ArhiAccelerationStructure arhi_device_create_bottom_level_acceleration_structure(
    ArhiDevice* device, const ArhiBottomLevelAccelerationStructureDesc* desc)
{
    return device->vtable->create_bottom_level_acceleration_structure(device, desc);
}

static inline ArhiAccelerationStructure arhi_device_create_top_level_acceleration_structure(
    ArhiDevice* device, const ArhiTopLevelAccelerationStructureDesc* desc)
{
    return device->vtable->create_top_level_acceleration_structure(device, desc);
}

static inline void arhi_device_destroy_acceleration_structure(ArhiDevice* device,
                                                              ArhiAccelerationStructure accelerationStructure)
{
    device->vtable->destroy_acceleration_structure(device, accelerationStructure);
}

static inline ArhiRayTracingPipeline arhi_device_create_ray_tracing_pipeline(
    ArhiDevice* device, const ArhiRayTracingPipelineDesc* desc)
{
    return device->vtable->create_ray_tracing_pipeline(device, desc);
}

static inline void arhi_device_destroy_ray_tracing_pipeline(ArhiDevice* device,
                                                            ArhiRayTracingPipeline pipeline)
{
    device->vtable->destroy_ray_tracing_pipeline(device, pipeline);
}

static inline ArhiFrameInfo arhi_device_begin_frame(ArhiDevice* device)
{
    return device->vtable->begin_frame(device);
}

static inline void arhi_device_end_frame(ArhiDevice* device)
{
    device->vtable->end_frame(device);
}

static inline bool arhi_device_readback_frame(ArhiDevice* device, uint8_t* pixels, size_t capacity)
{
    return device->vtable->readback_frame(device, pixels, capacity);
}

#ifdef __cplusplus
}
#endif
