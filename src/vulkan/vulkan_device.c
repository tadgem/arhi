// Vulkan device backend; mirrors vk::VulkanDevice and vk::VulkanCommandEncoder
// from the former C++ implementation line-for-line (same log messages, same
// control flow, same Vulkan call sequences).
//
// Differences forced by the language conversion:
// - std::function capture lambdas become (record function, context) pairs.
// - std::vector/std::string members become dynamic arrays / owned C strings.
// - Descriptor `label` fields are dropped: the C++ code stored them
//   write-only (never read back).

#include "vulkan_device.h"

#include "../common/log.h"
#include "../common/slots.h"
#include "../common/strings.h"

#include <X11/Xlib.h>
#include <vulkan/vulkan_wayland.h>
#include <vulkan/vulkan_xlib.h>

// Xlib defines a None macro that collides with RHI enum values named None.
#undef None

#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Slot structs
//
// Every slot struct begins with `bool alive` as required by the slot-array
// helpers in common/slots.h.
// ---------------------------------------------------------------------------

typedef struct vk_buffer_slot {
    bool alive;
    VkBuffer buffer;
    vk_allocation allocation;
    uint64_t size;
    uint32_t usage;
    bool hostVisible;
    void* mapped;
} vk_buffer_slot;

typedef struct vk_texture_slot {
    bool alive;
    VkImage image;
    vk_allocation allocation;
    VkFormat vkFormat;
    ArhiFormat format;
    uint32_t width;
    uint32_t height;
    uint32_t mipLevels;
    uint32_t arrayLayers;
    uint32_t usage;
    VkImageLayout layout;
    bool owned;
    bool depth;
} vk_texture_slot;

typedef struct vk_texture_view_slot {
    bool alive;
    VkImageView view;
    uint32_t texture;
} vk_texture_view_slot;

typedef struct vk_sampler_slot {
    bool alive;
    VkSampler sampler;
} vk_sampler_slot;

typedef struct vk_shader_module_slot {
    bool alive;
    VkShaderModule module;
    uint32_t stage;
    char* entryPoint; // owned duplicate; used as the pipeline stage pName
} vk_shader_module_slot;

typedef struct vk_pipeline_slot {
    bool alive;
    VkPipeline pipeline;
    VkPipelineLayout layout;
    VkPipelineBindPoint bindPoint;
} vk_pipeline_slot;

typedef struct vk_bind_group_layout_slot {
    bool alive;
    VkDescriptorSetLayout layout;
    ArhiBindGroupLayoutEntry* entries; // owned copy
    uint32_t entryCount;
} vk_bind_group_layout_slot;

typedef struct vk_pipeline_layout_slot {
    bool alive;
    VkPipelineLayout layout;
} vk_pipeline_layout_slot;

typedef struct vk_bind_group_resource {
    uint32_t binding;
    ArhiBindingType type;
    uint32_t buffer;
    uint32_t texture;
    uint64_t offset;
    uint64_t size;
} vk_bind_group_resource;

typedef struct vk_bind_group_slot {
    bool alive;
    VkDescriptorSet set;
    VkDescriptorPool pool;
    vk_bind_group_resource* resources; // owned copy
    uint32_t resourceCount;
} vk_bind_group_slot;

typedef struct vk_acceleration_structure_slot {
    bool alive;
    VkAccelerationStructureKHR handle;
    VkBuffer buffer;
    vk_allocation allocation;
    uint64_t size;
} vk_acceleration_structure_slot;

typedef struct vk_ray_tracing_pipeline_slot {
    bool alive;
    VkPipeline pipeline;
    VkPipelineLayout layout;
    VkBuffer sbtBuffer;
    vk_allocation sbtAllocation;
    VkDeviceAddress sbtAddress;
    VkStridedDeviceAddressRegionKHR raygenRegion;
    VkStridedDeviceAddressRegionKHR missRegion;
    VkStridedDeviceAddressRegionKHR hitRegion;
    VkStridedDeviceAddressRegionKHR callableRegion;
} vk_ray_tracing_pipeline_slot;

// ---------------------------------------------------------------------------
// Device and encoder objects
// ---------------------------------------------------------------------------

typedef struct vk_device {
    // First member: castable to ArhiDevice*.
    ArhiDevice base;

    bool valid;
    bool headless;
    bool enableValidationRequested; // desc.enableValidation, stored before instance creation
    bool validationEnabled;
    char* applicationName; // owned; NULL selects the "arhi" default
    char* deviceName;      // owned copy of deviceProperties.deviceName
    ArhiNativeWindow window;
    uint32_t descWidth;
    uint32_t descHeight;

    // Instance / device state
    VkInstance instance;
    VkDebugUtilsMessengerEXT debugMessenger;
    VkSurfaceKHR surface;
    VkPhysicalDevice physicalDevice;
    VkDevice deviceHandle;
    VkQueue queue;
    uint32_t queueFamily;
    bool hasRayTracing;
    VkPhysicalDeviceProperties deviceProperties;
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rtProperties;
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asProperties;

    // Ray tracing extension entry points, loaded through vkGetDeviceProcAddr.
    PFN_vkCreateAccelerationStructureKHR createAccelerationStructure;
    PFN_vkDestroyAccelerationStructureKHR destroyAccelerationStructure;
    PFN_vkGetAccelerationStructureBuildSizesKHR getAccelerationStructureBuildSizes;
    PFN_vkCmdBuildAccelerationStructuresKHR cmdBuildAccelerationStructures;
    PFN_vkGetAccelerationStructureDeviceAddressKHR getAccelerationStructureDeviceAddress;
    PFN_vkCreateRayTracingPipelinesKHR createRayTracingPipelines;
    PFN_vkGetRayTracingShaderGroupHandlesKHR getRayTracingShaderGroupHandles;
    PFN_vkCmdTraceRaysKHR cmdTraceRays;

    vk_allocator* allocator;

    // Swapchain / frame targets
    VkSwapchainKHR swapchain;
    VkFormat swapchainVkFormat;
    ArhiFormat colorFormat;
    VkExtent2D extent;
    uint32_t* frameTextures;
    uint32_t frameTextureCount;
    uint32_t frameTextureCap;
    uint32_t* frameViews;
    uint32_t frameViewCount;
    uint32_t frameViewCap;
    VkSemaphore* renderFinishedSemaphores;
    uint32_t renderFinishedSemaphoreCount;
    uint32_t renderFinishedSemaphoreCap;
    bool swapchainOutOfDate;

    // Frame loop
    VkCommandPool commandPools[ARHI_MAX_FRAMES_IN_FLIGHT];
    VkCommandBuffer commandBuffers[ARHI_MAX_FRAMES_IN_FLIGHT];
    VkFence inFlightFences[ARHI_MAX_FRAMES_IN_FLIGHT];
    VkSemaphore imageAvailableSemaphores[ARHI_MAX_FRAMES_IN_FLIGHT];
    VkCommandPool tempPool;
    VkFence tempFence;
    struct vk_command_encoder* encoder;
    bool frameActive;
    uint32_t frameCounter;
    uint32_t currentSlot;
    uint32_t currentImageIndex;
    uint32_t currentFrameTexture;
    uint32_t lastFrameTexture;

    // Resource slots
    ArhiSlotArray buffers;
    ArhiSlotArray textures;
    ArhiSlotArray textureViews;
    ArhiSlotArray samplers;
    ArhiSlotArray shaderModules;
    ArhiSlotArray pipelines;
    ArhiSlotArray bindGroupLayouts;
    ArhiSlotArray pipelineLayouts;
    ArhiSlotArray bindGroups;
    ArhiSlotArray accelerationStructures;
    ArhiSlotArray rayTracingPipelines;
} vk_device;

typedef struct vk_command_encoder {
    // First member: castable to ArhiCommandEncoder*.
    ArhiCommandEncoder base;

    vk_device* device;
    VkCommandBuffer commandBuffer;
    VkPipelineBindPoint currentBindPoint;
    VkPipelineLayout currentPipelineLayout;
    vk_pipeline_slot* currentPipelineSlot; // stored for parity with the C++ encoder
    ArhiBindGroup boundBindGroups[4];
    bool renderPassActive;
    bool computePassActive;
    uint32_t renderTargetTexture; // stored for parity with the C++ encoder
} vk_command_encoder;

// Immediate-submit record contexts (replace the C++ capture lambdas).
typedef struct vk_buffer_copy_context {
    vk_device* device;
    VkBuffer staging;
    VkBuffer destination;
    uint64_t offset;
    uint64_t size;
} vk_buffer_copy_context;

typedef struct vk_texture_upload_context {
    vk_device* device;
    vk_texture_slot* texture;
    VkBuffer staging;
    uint32_t width;
    uint32_t height;
    uint32_t mipLevel;
    uint32_t layer;
    VkImageLayout finalLayout;
} vk_texture_upload_context;

typedef struct vk_frame_readback_context {
    vk_device* device;
    VkImage image;
    VkBuffer staging;
    uint32_t width;
    uint32_t height;
} vk_frame_readback_context;

typedef struct vk_as_build_context {
    vk_device* device;
    VkAccelerationStructureBuildGeometryInfoKHR buildInfo;
    const VkAccelerationStructureBuildRangeInfoKHR** pRanges;
} vk_as_build_context;

typedef void (*vk_immediate_record_fn)(VkCommandBuffer commandBuffer, void* context);

// ---------------------------------------------------------------------------
// Forward declarations
// ---------------------------------------------------------------------------

static uint64_t align_up(uint64_t value, uint64_t alignment);
static uint32_t clamp_u32(uint32_t value, uint32_t lo, uint32_t hi);
static uint64_t max_u64(uint64_t a, uint64_t b);
static uint32_t max_u32(uint32_t a, uint32_t b);

static VkFormat to_vk_format(ArhiFormat format);
static ArhiFormat from_vk_format(VkFormat format);
static VkFormat vertex_format_to_vk(ArhiVertexFormat format);
static VkShaderStageFlags to_vk_shader_stage(uint32_t stage);
static VkShaderStageFlags visibility_to_vk(uint32_t visibility);
static VkDescriptorType to_vk_descriptor_type(ArhiBindingType type);
static VkPrimitiveTopology to_vk_topology(ArhiPrimitiveTopology topology);
static VkCullModeFlags to_vk_cull_mode(ArhiCullMode cull);
static VkCompareOp to_vk_compare_op(ArhiCompareOp op);
static bool arhi_is_depth_format(ArhiFormat format);

static bool has_instance_extension(const char* name);
static bool has_instance_layer(const char* name);
static bool device_has_extension(VkPhysicalDevice physicalDevice, const char* name);

static vk_texture_slot* texture_slot(vk_device* device, uint32_t texture);
static vk_texture_view_slot* view_slot(vk_device* device, uint32_t view);
static vk_texture_slot* texture_from_view(vk_device* device, uint32_t view);

static void transition_texture(vk_device* device, VkCommandBuffer commandBuffer, vk_texture_slot* texture,
                               VkImageLayout newLayout);
static VkDeviceAddress buffer_address(vk_device* device, VkBuffer buffer);
static VkDeviceAddress acceleration_structure_address(vk_device* device, uint32_t accelerationStructure);
static void submit_immediate(vk_device* device, vk_immediate_record_fn record, void* context);

static void record_buffer_copy(VkCommandBuffer commandBuffer, void* context);
static void record_texture_upload(VkCommandBuffer commandBuffer, void* context);
static void record_frame_readback(VkCommandBuffer commandBuffer, void* context);
static void record_build_acceleration_structures(VkCommandBuffer commandBuffer, void* context);

static bool create_vk_buffer(vk_device* device, uint64_t size, VkBufferUsageFlags usage,
                             VkMemoryPropertyFlags requiredProperties, VkMemoryPropertyFlags preferredProperties,
                             VkBuffer* outBuffer, vk_allocation* outAllocation, void** outMapped);
static void destroy_vk_buffer(vk_device* device, VkBuffer buffer, vk_allocation allocation);

static vk_command_encoder* vk_command_encoder_create(vk_device* device);
static void vk_encoder_on_begin_frame(vk_command_encoder* encoder, VkCommandBuffer commandBuffer);
static void vk_encoder_on_end_frame(vk_command_encoder* encoder);
static void transition_bind_group_textures(vk_device* device, VkCommandBuffer commandBuffer,
                                           vk_bind_group_slot* group, bool forCompute);
static void transition_bound_group_textures_for_dispatch(vk_command_encoder* encoder);
static void transition_storage_textures_to_sampled(vk_device* device, VkCommandBuffer commandBuffer,
                                                   vk_bind_group_slot* group);

static bool push_handle(uint32_t** array, uint32_t* count, uint32_t* cap, uint32_t value);

static bool vk_device_initialize(vk_device* device, const ArhiDeviceDesc* desc);
static bool create_instance_and_surface(vk_device* device);
static uint32_t find_queue_family(vk_device* device, VkPhysicalDevice physicalDevice);
static bool device_supports_ray_tracing(vk_device* device, VkPhysicalDevice physicalDevice);
static bool pick_physical_device(vk_device* device);
static bool create_logical_device(vk_device* device);
static void create_command_resources(vk_device* device);
static void destroy_command_resources(vk_device* device);
static bool create_swapchain(vk_device* device);
static void destroy_swapchain_resources(vk_device* device);
static bool create_frame_targets(vk_device* device);
static void destroy_frame_targets(vk_device* device);
static bool ensure_headless_targets(vk_device* device);
static bool recreate_swapchain(vk_device* device);
static void vk_resize(vk_device* device, uint32_t width, uint32_t height);
static void vk_wait_idle(vk_device* device);

// Internal (vk_device*) resource implementations; the public vtable wrappers
// below cast ArhiDevice* to vk_device* and forward to these.
static ArhiBuffer vk_create_buffer(vk_device* device, const ArhiBufferDesc* desc);
static void vk_destroy_buffer(vk_device* device, ArhiBuffer buffer);
static void vk_update_buffer(vk_device* device, ArhiBuffer buffer, const void* data, size_t size, uint64_t offset);
static ArhiTexture vk_create_texture(vk_device* device, const ArhiTextureDesc* desc);
static void vk_destroy_texture(vk_device* device, ArhiTexture texture);
static void vk_update_texture(vk_device* device, ArhiTexture texture, const void* data, uint64_t rowPitchBytes);
static void vk_update_texture_layer(vk_device* device, ArhiTexture texture, uint32_t layer,
                                    uint32_t mipLevel, const void* data, uint64_t rowPitchBytes);
static ArhiTextureView vk_create_texture_view(vk_device* device, ArhiTexture texture);
static void vk_destroy_texture_view(vk_device* device, ArhiTextureView view);
static ArhiSampler vk_create_sampler(vk_device* device, const ArhiSamplerDesc* desc);
static void vk_destroy_sampler(vk_device* device, ArhiSampler sampler);
static ArhiShaderModule vk_create_shader_module(vk_device* device, const ArhiShaderModuleDesc* desc);
static void vk_destroy_shader_module(vk_device* device, ArhiShaderModule shader);
static ArhiBindGroupLayout vk_create_bind_group_layout(vk_device* device, const ArhiBindGroupLayoutDesc* desc);
static void vk_destroy_bind_group_layout(vk_device* device, ArhiBindGroupLayout layout);
static ArhiPipelineLayout vk_create_pipeline_layout(vk_device* device, const ArhiPipelineLayoutDesc* desc);
static void vk_destroy_pipeline_layout(vk_device* device, ArhiPipelineLayout layout);
static ArhiPipeline vk_create_render_pipeline(vk_device* device, const ArhiRenderPipelineDesc* desc);
static ArhiPipeline vk_create_compute_pipeline(vk_device* device, const ArhiComputePipelineDesc* desc);
static void vk_destroy_pipeline(vk_device* device, ArhiPipeline pipeline);
static ArhiBindGroup vk_create_bind_group(vk_device* device, const ArhiBindGroupDesc* desc);
static void vk_destroy_bind_group(vk_device* device, ArhiBindGroup bindGroup);
static ArhiAccelerationStructure vk_create_bottom_level_acceleration_structure(
    vk_device* device, const ArhiBottomLevelAccelerationStructureDesc* desc);
static ArhiAccelerationStructure vk_create_top_level_acceleration_structure(
    vk_device* device, const ArhiTopLevelAccelerationStructureDesc* desc);
static void vk_destroy_acceleration_structure(vk_device* device, ArhiAccelerationStructure accelerationStructure);
static ArhiRayTracingPipeline vk_create_ray_tracing_pipeline(vk_device* device,
                                                             const ArhiRayTracingPipelineDesc* desc);
static void vk_destroy_ray_tracing_pipeline(vk_device* device, ArhiRayTracingPipeline pipeline);
static ArhiFrameInfo vk_begin_frame(vk_device* device);
static void vk_end_frame(vk_device* device);
static bool vk_readback_frame(vk_device* device, uint8_t* pixels, size_t capacity);

// Public vtable wrappers (ArhiDevice* signatures).
static ArhiBackend vk_backend(ArhiDevice* device);
static const char* vk_device_name(ArhiDevice* device);
static bool vk_supports_ray_tracing(ArhiDevice* device);
static ArhiFormat vk_color_format(ArhiDevice* device);
static uint32_t vk_width(ArhiDevice* device);
static uint32_t vk_height(ArhiDevice* device);
static bool vk_is_headless(ArhiDevice* device);
static void vk_device_release(ArhiDevice* device);
static void vk_public_resize(ArhiDevice* device, uint32_t width, uint32_t height);
static void vk_public_wait_idle(ArhiDevice* device);
static ArhiAllocator* vk_public_allocator(ArhiDevice* device);
static ArhiBuffer vk_public_create_buffer(ArhiDevice* device, const ArhiBufferDesc* desc);
static void vk_public_destroy_buffer(ArhiDevice* device, ArhiBuffer buffer);
static void vk_public_update_buffer(ArhiDevice* device, ArhiBuffer buffer, const void* data, size_t size,
                                    uint64_t offset);
static ArhiTexture vk_public_create_texture(ArhiDevice* device, const ArhiTextureDesc* desc);
static void vk_public_destroy_texture(ArhiDevice* device, ArhiTexture texture);
static void vk_public_update_texture(ArhiDevice* device, ArhiTexture texture, const void* data,
                                     uint64_t rowPitchBytes);
static void vk_public_update_texture_layer(ArhiDevice* device, ArhiTexture texture, uint32_t layer,
                                           uint32_t mipLevel, const void* data,
                                           uint64_t rowPitchBytes);
static ArhiTextureView vk_public_create_texture_view(ArhiDevice* device, ArhiTexture texture);
static void vk_public_destroy_texture_view(ArhiDevice* device, ArhiTextureView view);
static ArhiSampler vk_public_create_sampler(ArhiDevice* device, const ArhiSamplerDesc* desc);
static void vk_public_destroy_sampler(ArhiDevice* device, ArhiSampler sampler);
static ArhiShaderModule vk_public_create_shader_module(ArhiDevice* device, const ArhiShaderModuleDesc* desc);
static void vk_public_destroy_shader_module(ArhiDevice* device, ArhiShaderModule shader);
static ArhiBindGroupLayout vk_public_create_bind_group_layout(ArhiDevice* device,
                                                              const ArhiBindGroupLayoutDesc* desc);
static void vk_public_destroy_bind_group_layout(ArhiDevice* device, ArhiBindGroupLayout layout);
static ArhiPipelineLayout vk_public_create_pipeline_layout(ArhiDevice* device,
                                                           const ArhiPipelineLayoutDesc* desc);
static void vk_public_destroy_pipeline_layout(ArhiDevice* device, ArhiPipelineLayout layout);
static ArhiPipeline vk_public_create_render_pipeline(ArhiDevice* device, const ArhiRenderPipelineDesc* desc);
static ArhiPipeline vk_public_create_compute_pipeline(ArhiDevice* device, const ArhiComputePipelineDesc* desc);
static void vk_public_destroy_pipeline(ArhiDevice* device, ArhiPipeline pipeline);
static ArhiBindGroup vk_public_create_bind_group(ArhiDevice* device, const ArhiBindGroupDesc* desc);
static void vk_public_destroy_bind_group(ArhiDevice* device, ArhiBindGroup bindGroup);
static ArhiAccelerationStructure vk_public_create_bottom_level_acceleration_structure(
    ArhiDevice* device, const ArhiBottomLevelAccelerationStructureDesc* desc);
static ArhiAccelerationStructure vk_public_create_top_level_acceleration_structure(
    ArhiDevice* device, const ArhiTopLevelAccelerationStructureDesc* desc);
static void vk_public_destroy_acceleration_structure(ArhiDevice* device,
                                                     ArhiAccelerationStructure accelerationStructure);
static ArhiRayTracingPipeline vk_public_create_ray_tracing_pipeline(ArhiDevice* device,
                                                                    const ArhiRayTracingPipelineDesc* desc);
static void vk_public_destroy_ray_tracing_pipeline(ArhiDevice* device, ArhiRayTracingPipeline pipeline);
static ArhiFrameInfo vk_public_begin_frame(ArhiDevice* device);
static void vk_public_end_frame(ArhiDevice* device);
static bool vk_public_readback_frame(ArhiDevice* device, uint8_t* pixels, size_t capacity);

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static uint64_t align_up(uint64_t value, uint64_t alignment)
{
    if (alignment <= 1) {
        return value;
    }
    const uint64_t remainder = value % alignment;
    return remainder == 0 ? value : value + (alignment - remainder);
}

static uint32_t clamp_u32(uint32_t value, uint32_t lo, uint32_t hi)
{
    if (value < lo) {
        return lo;
    }
    if (value > hi) {
        return hi;
    }
    return value;
}

static uint64_t max_u64(uint64_t a, uint64_t b)
{
    return a > b ? a : b;
}

static uint32_t max_u32(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

static VkFormat to_vk_format(ArhiFormat format)
{
    switch (format) {
    case ARHI_FORMAT_R8G8B8A8_UNORM:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case ARHI_FORMAT_R8G8B8A8_SRGB:
        return VK_FORMAT_R8G8B8A8_SRGB;
    case ARHI_FORMAT_B8G8R8A8_UNORM:
        return VK_FORMAT_B8G8R8A8_UNORM;
    case ARHI_FORMAT_B8G8R8A8_SRGB:
        return VK_FORMAT_B8G8R8A8_SRGB;
    case ARHI_FORMAT_R32G32B32A32_FLOAT:
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    case ARHI_FORMAT_R32G32B32_FLOAT:
        return VK_FORMAT_R32G32B32_SFLOAT;
    case ARHI_FORMAT_R32G32_FLOAT:
        return VK_FORMAT_R32G32_SFLOAT;
    case ARHI_FORMAT_R32_FLOAT:
        return VK_FORMAT_R32_SFLOAT;
    case ARHI_FORMAT_D32_FLOAT:
        return VK_FORMAT_D32_SFLOAT;
    case ARHI_FORMAT_UNDEFINED:
    default:
        return VK_FORMAT_UNDEFINED;
    }
}

static bool arhi_is_depth_format(ArhiFormat format)
{
    return format == ARHI_FORMAT_D32_FLOAT;
}

static ArhiFormat from_vk_format(VkFormat format)
{
    switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
        return ARHI_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_R8G8B8A8_SRGB:
        return ARHI_FORMAT_R8G8B8A8_SRGB;
    case VK_FORMAT_B8G8R8A8_UNORM:
        return ARHI_FORMAT_B8G8R8A8_UNORM;
    case VK_FORMAT_B8G8R8A8_SRGB:
        return ARHI_FORMAT_B8G8R8A8_SRGB;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
        return ARHI_FORMAT_R32G32B32A32_FLOAT;
    case VK_FORMAT_R32G32B32_SFLOAT:
        return ARHI_FORMAT_R32G32B32_FLOAT;
    case VK_FORMAT_R32G32_SFLOAT:
        return ARHI_FORMAT_R32G32_FLOAT;
    case VK_FORMAT_R32_SFLOAT:
        return ARHI_FORMAT_R32_FLOAT;
    case VK_FORMAT_D32_SFLOAT:
        return ARHI_FORMAT_D32_FLOAT;
    default:
        return ARHI_FORMAT_UNDEFINED;
    }
}

static VkFormat vertex_format_to_vk(ArhiVertexFormat format)
{
    switch (format) {
    case ARHI_VERTEX_FORMAT_FLOAT:
        return VK_FORMAT_R32_SFLOAT;
    case ARHI_VERTEX_FORMAT_FLOAT2:
        return VK_FORMAT_R32G32_SFLOAT;
    case ARHI_VERTEX_FORMAT_FLOAT3:
        return VK_FORMAT_R32G32B32_SFLOAT;
    case ARHI_VERTEX_FORMAT_FLOAT4:
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    case ARHI_VERTEX_FORMAT_UINT4:
        return VK_FORMAT_R32G32B32A32_UINT;
    case ARHI_VERTEX_FORMAT_UNORM8_4:
        return VK_FORMAT_R8G8B8A8_UNORM;
    default:
        return VK_FORMAT_UNDEFINED;
    }
}

static VkCompareOp to_vk_compare_op(ArhiCompareOp op)
{
    switch (op) {
    case ARHI_COMPARE_OP_LESS:
        return VK_COMPARE_OP_LESS;
    case ARHI_COMPARE_OP_LESS_EQUAL:
        return VK_COMPARE_OP_LESS_OR_EQUAL;
    case ARHI_COMPARE_OP_EQUAL:
        return VK_COMPARE_OP_EQUAL;
    case ARHI_COMPARE_OP_GREATER:
        return VK_COMPARE_OP_GREATER;
    case ARHI_COMPARE_OP_GREATER_EQUAL:
        return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case ARHI_COMPARE_OP_NOT_EQUAL:
        return VK_COMPARE_OP_NOT_EQUAL;
    case ARHI_COMPARE_OP_ALWAYS:
        return VK_COMPARE_OP_ALWAYS;
    case ARHI_COMPARE_OP_NEVER:
    default:
        return VK_COMPARE_OP_NEVER;
    }
}

static VkShaderStageFlags to_vk_shader_stage(uint32_t stage)
{
    switch (stage) {
    case ARHI_SHADER_STAGE_VERTEX:
        return VK_SHADER_STAGE_VERTEX_BIT;
    case ARHI_SHADER_STAGE_FRAGMENT:
        return VK_SHADER_STAGE_FRAGMENT_BIT;
    case ARHI_SHADER_STAGE_COMPUTE:
        return VK_SHADER_STAGE_COMPUTE_BIT;
    case ARHI_SHADER_STAGE_RAY_GENERATION:
        return VK_SHADER_STAGE_RAYGEN_BIT_KHR;
    case ARHI_SHADER_STAGE_MISS:
        return VK_SHADER_STAGE_MISS_BIT_KHR;
    case ARHI_SHADER_STAGE_CLOSEST_HIT:
        return VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
    case ARHI_SHADER_STAGE_ANY_HIT:
        return VK_SHADER_STAGE_ANY_HIT_BIT_KHR;
    case ARHI_SHADER_STAGE_INTERSECTION:
        return VK_SHADER_STAGE_INTERSECTION_BIT_KHR;
    default:
        return VK_SHADER_STAGE_VERTEX_BIT;
    }
}

static VkShaderStageFlags visibility_to_vk(uint32_t visibility)
{
    VkShaderStageFlags flags = 0;
    if (visibility & ARHI_SHADER_STAGE_VERTEX)
        flags |= VK_SHADER_STAGE_VERTEX_BIT;
    if (visibility & ARHI_SHADER_STAGE_FRAGMENT)
        flags |= VK_SHADER_STAGE_FRAGMENT_BIT;
    if (visibility & ARHI_SHADER_STAGE_COMPUTE)
        flags |= VK_SHADER_STAGE_COMPUTE_BIT;
    if (visibility & ARHI_SHADER_STAGE_RAY_GENERATION)
        flags |= VK_SHADER_STAGE_RAYGEN_BIT_KHR;
    if (visibility & ARHI_SHADER_STAGE_MISS)
        flags |= VK_SHADER_STAGE_MISS_BIT_KHR;
    if (visibility & ARHI_SHADER_STAGE_CLOSEST_HIT)
        flags |= VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
    if (visibility & ARHI_SHADER_STAGE_ANY_HIT)
        flags |= VK_SHADER_STAGE_ANY_HIT_BIT_KHR;
    if (visibility & ARHI_SHADER_STAGE_INTERSECTION)
        flags |= VK_SHADER_STAGE_INTERSECTION_BIT_KHR;
    return flags;
}

static VkDescriptorType to_vk_descriptor_type(ArhiBindingType type)
{
    switch (type) {
    case ARHI_BINDING_TYPE_UNIFORM_BUFFER:
        return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    case ARHI_BINDING_TYPE_STORAGE_BUFFER:
    case ARHI_BINDING_TYPE_READONLY_STORAGE_BUFFER:
        return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case ARHI_BINDING_TYPE_SAMPLED_TEXTURE:
        return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    case ARHI_BINDING_TYPE_SAMPLER:
        return VK_DESCRIPTOR_TYPE_SAMPLER;
    case ARHI_BINDING_TYPE_STORAGE_TEXTURE:
        return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    case ARHI_BINDING_TYPE_ACCELERATION_STRUCTURE:
        return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    default:
        return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    }
}

static VkPrimitiveTopology to_vk_topology(ArhiPrimitiveTopology topology)
{
    switch (topology) {
    case ARHI_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:
        return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case ARHI_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP:
        return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case ARHI_PRIMITIVE_TOPOLOGY_LINE_LIST:
        return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    default:
        return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    }
}

static VkCullModeFlags to_vk_cull_mode(ArhiCullMode cull)
{
    switch (cull) {
    case ARHI_CULL_MODE_NONE:
        return VK_CULL_MODE_NONE;
    case ARHI_CULL_MODE_FRONT:
        return VK_CULL_MODE_FRONT_BIT;
    case ARHI_CULL_MODE_BACK:
        return VK_CULL_MODE_BACK_BIT;
    default:
        return VK_CULL_MODE_NONE;
    }
}

static bool has_instance_extension(const char* name)
{
    uint32_t count = 0;
    if (vkEnumerateInstanceExtensionProperties(NULL, &count, NULL) != VK_SUCCESS) {
        return false;
    }
    VkExtensionProperties* props = malloc((size_t)count * sizeof(*props));
    if (props == NULL) {
        return false;
    }
    if (vkEnumerateInstanceExtensionProperties(NULL, &count, props) != VK_SUCCESS) {
        free(props);
        return false;
    }
    bool found = false;
    for (uint32_t i = 0; i < count; ++i) {
        if (strcmp(props[i].extensionName, name) == 0) {
            found = true;
            break;
        }
    }
    free(props);
    return found;
}

static bool has_instance_layer(const char* name)
{
    uint32_t count = 0;
    if (vkEnumerateInstanceLayerProperties(&count, NULL) != VK_SUCCESS) {
        return false;
    }
    VkLayerProperties* props = malloc((size_t)count * sizeof(*props));
    if (props == NULL) {
        return false;
    }
    if (vkEnumerateInstanceLayerProperties(&count, props) != VK_SUCCESS) {
        free(props);
        return false;
    }
    bool found = false;
    for (uint32_t i = 0; i < count; ++i) {
        if (strcmp(props[i].layerName, name) == 0) {
            found = true;
            break;
        }
    }
    free(props);
    return found;
}

static bool device_has_extension(VkPhysicalDevice physicalDevice, const char* name)
{
    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(physicalDevice, NULL, &count, NULL) != VK_SUCCESS) {
        return false;
    }
    VkExtensionProperties* props = malloc((size_t)count * sizeof(*props));
    if (props == NULL) {
        return false;
    }
    if (vkEnumerateDeviceExtensionProperties(physicalDevice, NULL, &count, props) != VK_SUCCESS) {
        free(props);
        return false;
    }
    bool found = false;
    for (uint32_t i = 0; i < count; ++i) {
        if (strcmp(props[i].extensionName, name) == 0) {
            found = true;
            break;
        }
    }
    free(props);
    return found;
}

static VKAPI_ATTR VkBool32 VKAPI_CALL vulkan_debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT messageType,
    const VkDebugUtilsMessengerCallbackDataEXT* callbackData,
    void* userData)
{
    (void)messageType;
    (void)userData;
    if (callbackData == NULL || callbackData->pMessage == NULL) {
        return VK_FALSE;
    }
    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0) {
        ARHI_LOG_ERROR("vulkan", "validation: %s", callbackData->pMessage);
    } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) != 0) {
        ARHI_LOG_WARN("vulkan", "validation: %s", callbackData->pMessage);
    }
    return VK_FALSE;
}

static bool push_handle(uint32_t** array, uint32_t* count, uint32_t* cap, uint32_t value)
{
    if (*count == *cap) {
        const uint32_t newCap = *cap == 0u ? 8u : *cap * 2u;
        uint32_t* grown = realloc(*array, (size_t)newCap * sizeof(uint32_t));
        if (grown == NULL) {
            return false;
        }
        *array = grown;
        *cap = newCap;
    }
    (*array)[*count] = value;
    *count += 1u;
    return true;
}

// ---------------------------------------------------------------------------
// Device slot lookups and image layout transitions
// ---------------------------------------------------------------------------

static vk_texture_slot* texture_slot(vk_device* device, uint32_t texture)
{
    return ARHI_SLOT_GET(device->textures, vk_texture_slot, texture);
}

static vk_texture_view_slot* view_slot(vk_device* device, uint32_t view)
{
    return ARHI_SLOT_GET(device->textureViews, vk_texture_view_slot, view);
}

static vk_texture_slot* texture_from_view(vk_device* device, uint32_t view)
{
    vk_texture_view_slot* slot = view_slot(device, view);
    if (slot == NULL) {
        return NULL;
    }
    return texture_slot(device, slot->texture);
}

static void transition_texture(vk_device* device, VkCommandBuffer commandBuffer, vk_texture_slot* texture,
                               VkImageLayout newLayout)
{
    (void)device;
    if (texture->image == VK_NULL_HANDLE || texture->layout == newLayout) {
        return;
    }
    const VkImageLayout oldLayout = texture->layout;

    VkImageMemoryBarrier barrier;
    memset(&barrier, 0, sizeof(barrier));
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = texture->image;
    barrier.subresourceRange.aspectMask =
        texture->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = texture->mipLevels > 0 ? texture->mipLevels : 1u;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = texture->arrayLayers > 0 ? texture->arrayLayers : 1u;

    VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkPipelineStageFlags dstStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) {
        barrier.srcAccessMask = 0;
        srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    } else {
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
    }
    if (newLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR) {
        barrier.dstAccessMask = 0;
        dstStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    } else if (newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
        barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dstStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    } else if (newLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL) {
        barrier.dstAccessMask =
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dstStage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    } else if (newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        dstStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    } else {
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        dstStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    }

    vkCmdPipelineBarrier(commandBuffer, srcStage, dstStage, 0, 0, NULL, 0, NULL, 1, &barrier);
    texture->layout = newLayout;
}

static VkDeviceAddress buffer_address(vk_device* device, VkBuffer buffer)
{
    VkBufferDeviceAddressInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    info.buffer = buffer;
    return vkGetBufferDeviceAddress(device->deviceHandle, &info);
}

static VkDeviceAddress acceleration_structure_address(vk_device* device, uint32_t accelerationStructure)
{
    const vk_acceleration_structure_slot* slot =
        ARHI_SLOT_GET(device->accelerationStructures, vk_acceleration_structure_slot, accelerationStructure);
    if (slot == NULL) {
        return 0;
    }
    VkAccelerationStructureDeviceAddressInfoKHR info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    info.accelerationStructure = slot->handle;
    return device->getAccelerationStructureDeviceAddress(device->deviceHandle, &info);
}

// ---------------------------------------------------------------------------
// Immediate submissions (replace the C++ std::function capture lambdas)
// ---------------------------------------------------------------------------

static void submit_immediate(vk_device* device, vk_immediate_record_fn record, void* context)
{
    VkCommandBufferAllocateInfo allocateInfo;
    memset(&allocateInfo, 0, sizeof(allocateInfo));
    allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocateInfo.commandPool = device->tempPool;
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = 1;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device->deviceHandle, &allocateInfo, &commandBuffer) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "failed to allocate immediate command buffer");
        return;
    }

    VkCommandBufferBeginInfo beginInfo;
    memset(&beginInfo, 0, sizeof(beginInfo));
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer, &beginInfo);
    record(commandBuffer, context);
    vkEndCommandBuffer(commandBuffer);

    vkResetFences(device->deviceHandle, 1, &device->tempFence);
    VkSubmitInfo submitInfo;
    memset(&submitInfo, 0, sizeof(submitInfo));
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;
    if (vkQueueSubmit(device->queue, 1, &submitInfo, device->tempFence) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkQueueSubmit failed for immediate command");
    } else {
        vkWaitForFences(device->deviceHandle, 1, &device->tempFence, VK_TRUE, UINT64_MAX);
    }
    vkFreeCommandBuffers(device->deviceHandle, device->tempPool, 1, &commandBuffer);
}

static void record_buffer_copy(VkCommandBuffer commandBuffer, void* context)
{
    const vk_buffer_copy_context* ctx = (const vk_buffer_copy_context*)context;

    VkBufferCopy region;
    memset(&region, 0, sizeof(region));
    region.srcOffset = 0;
    region.dstOffset = ctx->offset;
    region.size = ctx->size;
    vkCmdCopyBuffer(commandBuffer, ctx->staging, ctx->destination, 1, &region);

    VkMemoryBarrier barrier;
    memset(&barrier, 0, sizeof(barrier));
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0, 1, &barrier, 0, NULL, 0, NULL);
}

static void record_texture_upload(VkCommandBuffer commandBuffer, void* context)
{
    const vk_texture_upload_context* ctx = (const vk_texture_upload_context*)context;

    transition_texture(ctx->device, commandBuffer, ctx->texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    VkBufferImageCopy region;
    memset(&region, 0, sizeof(region));
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = ctx->mipLevel;
    region.imageSubresource.baseArrayLayer = ctx->layer;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = (VkOffset3D){ 0, 0, 0 };
    region.imageExtent = (VkExtent3D){ ctx->width, ctx->height, 1 };
    vkCmdCopyBufferToImage(commandBuffer, ctx->staging, ctx->texture->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    transition_texture(ctx->device, commandBuffer, ctx->texture, ctx->finalLayout);
}

static void record_frame_readback(VkCommandBuffer commandBuffer, void* context)
{
    const vk_frame_readback_context* ctx = (const vk_frame_readback_context*)context;

    VkBufferImageCopy region;
    memset(&region, 0, sizeof(region));
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = (VkOffset3D){ 0, 0, 0 };
    region.imageExtent = (VkExtent3D){ ctx->width, ctx->height, 1 };
    vkCmdCopyImageToBuffer(commandBuffer, ctx->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           ctx->staging, 1, &region);
}

static void record_build_acceleration_structures(VkCommandBuffer commandBuffer, void* context)
{
    const vk_as_build_context* ctx = (const vk_as_build_context*)context;
    ctx->device->cmdBuildAccelerationStructures(commandBuffer, 1, &ctx->buildInfo, ctx->pRanges);
}

// ---------------------------------------------------------------------------
// Internal buffer helpers
// ---------------------------------------------------------------------------

static bool create_vk_buffer(vk_device* device, uint64_t size, VkBufferUsageFlags usage,
                             VkMemoryPropertyFlags requiredProperties, VkMemoryPropertyFlags preferredProperties,
                             VkBuffer* outBuffer, vk_allocation* outAllocation, void** outMapped)
{
    *outBuffer = VK_NULL_HANDLE;
    memset(outAllocation, 0, sizeof(*outAllocation));
    outAllocation->blockIndex = VK_ALLOCATION_INVALID_BLOCK;
    if (outMapped != NULL) {
        *outMapped = NULL;
    }
    if (size == 0) {
        ARHI_LOG_ERROR("vulkan", "attempted to create a zero-sized buffer");
        return false;
    }

    VkBufferCreateInfo bufferInfo;
    memset(&bufferInfo, 0, sizeof(bufferInfo));
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = usage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult result = vkCreateBuffer(device->deviceHandle, &bufferInfo, NULL, outBuffer);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateBuffer failed (VkResult %d)", (int)result);
        return false;
    }

    VkMemoryRequirements requirements;
    memset(&requirements, 0, sizeof(requirements));
    vkGetBufferMemoryRequirements(device->deviceHandle, *outBuffer, &requirements);
    const bool deviceAddress = (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0;
    *outAllocation = vk_allocator_allocate(device->allocator, &requirements, requiredProperties,
                                           preferredProperties, deviceAddress);
    if (!vk_allocation_valid(outAllocation)) {
        vkDestroyBuffer(device->deviceHandle, *outBuffer, NULL);
        *outBuffer = VK_NULL_HANDLE;
        return false;
    }
    result = vkBindBufferMemory(device->deviceHandle, *outBuffer,
                                vk_allocator_memory(device->allocator, *outAllocation), outAllocation->offset);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkBindBufferMemory failed (VkResult %d)", (int)result);
        vk_allocator_free(device->allocator, *outAllocation);
        vkDestroyBuffer(device->deviceHandle, *outBuffer, NULL);
        *outBuffer = VK_NULL_HANDLE;
        memset(outAllocation, 0, sizeof(*outAllocation));
        outAllocation->blockIndex = VK_ALLOCATION_INVALID_BLOCK;
        return false;
    }
    if (outMapped != NULL && vk_allocator_is_mapped(device->allocator, *outAllocation)) {
        *outMapped = vk_allocator_map(device->allocator, *outAllocation);
    }
    return true;
}

static void destroy_vk_buffer(vk_device* device, VkBuffer buffer, vk_allocation allocation)
{
    if (buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device->deviceHandle, buffer, NULL);
    }
    if (vk_allocation_valid(&allocation)) {
        vk_allocator_free(device->allocator, allocation);
    }
}

// ---------------------------------------------------------------------------
// Command encoder
// ---------------------------------------------------------------------------

static void vk_encoder_begin_render_pass(ArhiCommandEncoder* base, const ArhiRenderPassDesc* desc)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    vk_device* device = encoder->device;
    if (encoder->commandBuffer == VK_NULL_HANDLE) {
        ARHI_LOG_ERROR("vulkan", "beginRenderPass called outside of a frame");
        return;
    }
    if (encoder->renderPassActive) {
        ARHI_LOG_ERROR("vulkan", "beginRenderPass called while a render pass is already active");
        return;
    }
    vk_texture_view_slot* view = view_slot(device, desc->colorTarget);
    if (view == NULL) {
        ARHI_LOG_ERROR("vulkan", "beginRenderPass: invalid color target view");
        return;
    }
    vk_texture_slot* target = texture_from_view(device, desc->colorTarget);
    if (target == NULL) {
        ARHI_LOG_ERROR("vulkan", "beginRenderPass: invalid color target texture");
        return;
    }

    transition_texture(device, encoder->commandBuffer, target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

    VkRenderingAttachmentInfo attachment;
    memset(&attachment, 0, sizeof(attachment));
    attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    attachment.imageView = view->view;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = desc->colorLoadOp == ARHI_LOAD_OP_CLEAR ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                                : VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment.storeOp = desc->colorStoreOp == ARHI_STORE_OP_DISCARD ? VK_ATTACHMENT_STORE_OP_DONT_CARE
                                                                     : VK_ATTACHMENT_STORE_OP_STORE;
    for (int i = 0; i < 4; ++i) {
        attachment.clearValue.color.float32[i] = desc->clearColor[i];
    }

    VkRenderingAttachmentInfo depthAttachment;
    memset(&depthAttachment, 0, sizeof(depthAttachment));
    bool hasDepth = false;
    if (arhi_handle_valid(desc->depthTarget)) {
        vk_texture_view_slot* depthView = view_slot(device, desc->depthTarget);
        vk_texture_slot* depthTarget = texture_from_view(device, desc->depthTarget);
        if (depthView == NULL || depthTarget == NULL) {
            ARHI_LOG_ERROR("vulkan", "beginRenderPass: invalid depth target view");
            return;
        }
        transition_texture(device, encoder->commandBuffer, depthTarget,
                           VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depthAttachment.imageView = depthView->view;
        depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depthAttachment.loadOp = desc->depthLoadOp == ARHI_LOAD_OP_CLEAR ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                                         : VK_ATTACHMENT_LOAD_OP_LOAD;
        depthAttachment.storeOp = desc->depthStoreOp == ARHI_STORE_OP_DISCARD
                                      ? VK_ATTACHMENT_STORE_OP_DONT_CARE
                                      : VK_ATTACHMENT_STORE_OP_STORE;
        depthAttachment.clearValue.depthStencil.depth = desc->depthClearValue;
        depthAttachment.clearValue.depthStencil.stencil = 0;
        hasDepth = true;
    }

    VkRenderingInfo renderingInfo;
    memset(&renderingInfo, 0, sizeof(renderingInfo));
    renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderingInfo.renderArea.offset = (VkOffset2D){ 0, 0 };
    renderingInfo.renderArea.extent = (VkExtent2D){ target->width, target->height };
    renderingInfo.layerCount = 1;
    renderingInfo.colorAttachmentCount = 1;
    renderingInfo.pColorAttachments = &attachment;
    renderingInfo.pDepthAttachment = hasDepth ? &depthAttachment : NULL;

    vkCmdBeginRendering(encoder->commandBuffer, &renderingInfo);
    encoder->renderPassActive = true;
    encoder->renderTargetTexture = view->texture;
    encoder->currentBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    for (int i = 0; i < 4; ++i) {
        encoder->boundBindGroups[i] = ARHI_HANDLE_INVALID;
    }
    encoder->currentPipelineLayout = VK_NULL_HANDLE;
    encoder->currentPipelineSlot = NULL;

    // Negative viewport height gives Vulkan the same Y-up clip space as
    // WebGPU, keeping shaders and projection matrices identical.
    VkViewport viewport;
    memset(&viewport, 0, sizeof(viewport));
    viewport.x = 0.0f;
    viewport.y = (float)target->height;
    viewport.width = (float)target->width;
    viewport.height = -(float)target->height;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(encoder->commandBuffer, 0, 1, &viewport);
    VkRect2D scissor;
    memset(&scissor, 0, sizeof(scissor));
    scissor.offset = (VkOffset2D){ 0, 0 };
    scissor.extent = (VkExtent2D){ target->width, target->height };
    vkCmdSetScissor(encoder->commandBuffer, 0, 1, &scissor);
}

static void vk_encoder_end_render_pass(ArhiCommandEncoder* base)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    if (!encoder->renderPassActive) {
        return;
    }
    vkCmdEndRendering(encoder->commandBuffer);
    encoder->renderPassActive = false;
    for (int i = 0; i < 4; ++i) {
        encoder->boundBindGroups[i] = ARHI_HANDLE_INVALID;
    }
    encoder->currentPipelineLayout = VK_NULL_HANDLE;
    encoder->currentPipelineSlot = NULL;
}

static void vk_encoder_set_scissor(ArhiCommandEncoder* base, int32_t x, int32_t y,
                                   uint32_t width, uint32_t height)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    if (encoder->commandBuffer == VK_NULL_HANDLE || !encoder->renderPassActive) {
        ARHI_LOG_ERROR("vulkan", "setScissor called outside of a render pass");
        return;
    }
    VkRect2D scissor;
    memset(&scissor, 0, sizeof(scissor));
    scissor.offset = (VkOffset2D){ x, y };
    scissor.extent = (VkExtent2D){ width, height };
    vkCmdSetScissor(encoder->commandBuffer, 0, 1, &scissor);
}

static void vk_encoder_set_pipeline(ArhiCommandEncoder* base, ArhiPipeline pipeline)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    vk_device* device = encoder->device;
    vk_pipeline_slot* slot = ARHI_SLOT_GET(device->pipelines, vk_pipeline_slot, pipeline);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "setPipeline: invalid pipeline");
        return;
    }
    if (encoder->renderPassActive && slot->bindPoint != VK_PIPELINE_BIND_POINT_GRAPHICS) {
        ARHI_LOG_ERROR("vulkan", "setPipeline: non-graphics pipeline bound in render pass");
        return;
    }
    if (encoder->computePassActive && slot->bindPoint != VK_PIPELINE_BIND_POINT_COMPUTE) {
        ARHI_LOG_ERROR("vulkan", "setPipeline: non-compute pipeline bound in compute pass");
        return;
    }
    vkCmdBindPipeline(encoder->commandBuffer, slot->bindPoint, slot->pipeline);
    encoder->currentPipelineLayout = slot->layout;
    encoder->currentPipelineSlot = slot;
    for (int i = 0; i < 4; ++i) {
        encoder->boundBindGroups[i] = ARHI_HANDLE_INVALID;
    }
}

static void vk_encoder_set_bind_group(ArhiCommandEncoder* base, uint32_t group, ArhiBindGroup bindGroup)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    vk_device* device = encoder->device;
    if (group >= 4u) {
        ARHI_LOG_ERROR("vulkan", "setBindGroup: bind group index %u out of range", group);
        return;
    }
    encoder->boundBindGroups[group] = bindGroup;
    if (encoder->currentPipelineLayout == VK_NULL_HANDLE) {
        return;
    }
    vk_bind_group_slot* slot = ARHI_SLOT_GET(device->bindGroups, vk_bind_group_slot, bindGroup);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "setBindGroup: invalid bind group");
        return;
    }
    const VkPipelineBindPoint bindPoint =
        encoder->renderPassActive ? VK_PIPELINE_BIND_POINT_GRAPHICS : VK_PIPELINE_BIND_POINT_COMPUTE;
    vkCmdBindDescriptorSets(encoder->commandBuffer, bindPoint, encoder->currentPipelineLayout, group, 1,
                            &slot->set, 0, NULL);
}

static void vk_encoder_set_vertex_buffer(ArhiCommandEncoder* base, uint32_t slot, ArhiBuffer buffer,
                                         uint64_t offset)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    vk_device* device = encoder->device;
    vk_buffer_slot* bufferSlot = ARHI_SLOT_GET(device->buffers, vk_buffer_slot, buffer);
    if (bufferSlot == NULL) {
        ARHI_LOG_ERROR("vulkan", "setVertexBuffer: invalid buffer");
        return;
    }
    VkBuffer vkBuffer = bufferSlot->buffer;
    VkDeviceSize vkOffset = offset;
    vkCmdBindVertexBuffers(encoder->commandBuffer, slot, 1, &vkBuffer, &vkOffset);
}

static void vk_encoder_set_index_buffer(ArhiCommandEncoder* base, ArhiBuffer buffer,
                                        ArhiIndexFormat format, uint64_t offset)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    vk_device* device = encoder->device;
    vk_buffer_slot* bufferSlot = ARHI_SLOT_GET(device->buffers, vk_buffer_slot, buffer);
    if (bufferSlot == NULL) {
        ARHI_LOG_ERROR("vulkan", "setIndexBuffer: invalid buffer");
        return;
    }
    vkCmdBindIndexBuffer(encoder->commandBuffer, bufferSlot->buffer, offset,
                         format == ARHI_INDEX_FORMAT_U32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
}

static void vk_encoder_draw(ArhiCommandEncoder* base, uint32_t vertexCount, uint32_t instanceCount,
                            uint32_t firstVertex, uint32_t firstInstance)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    vkCmdDraw(encoder->commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
}

static void vk_encoder_draw_indexed(ArhiCommandEncoder* base, uint32_t indexCount, uint32_t instanceCount,
                                    uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    vkCmdDrawIndexed(encoder->commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset,
                     firstInstance);
}

static void vk_encoder_begin_compute_pass(ArhiCommandEncoder* base)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    encoder->computePassActive = true;
    encoder->currentBindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
    for (int i = 0; i < 4; ++i) {
        encoder->boundBindGroups[i] = ARHI_HANDLE_INVALID;
    }
    encoder->currentPipelineLayout = VK_NULL_HANDLE;
    encoder->currentPipelineSlot = NULL;
}

static void vk_encoder_end_compute_pass(ArhiCommandEncoder* base)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    encoder->computePassActive = false;
}

static void transition_storage_textures_to_sampled(vk_device* device, VkCommandBuffer commandBuffer,
                                                   vk_bind_group_slot* group)
{
    for (uint32_t i = 0; i < group->resourceCount; ++i) {
        const vk_bind_group_resource* resource = &group->resources[i];
        if (resource->type != ARHI_BINDING_TYPE_STORAGE_TEXTURE || !arhi_handle_valid(resource->texture)) {
            continue;
        }
        vk_texture_slot* texture = texture_slot(device, resource->texture);
        if (texture != NULL) {
            transition_texture(device, commandBuffer, texture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
    }
}

static void transition_bind_group_textures(vk_device* device, VkCommandBuffer commandBuffer,
                                           vk_bind_group_slot* group, bool forCompute)
{
    for (uint32_t i = 0; i < group->resourceCount; ++i) {
        const vk_bind_group_resource* resource = &group->resources[i];
        if (!arhi_handle_valid(resource->texture)) {
            continue;
        }
        vk_texture_slot* texture = texture_slot(device, resource->texture);
        if (texture == NULL) {
            continue;
        }
        if (resource->type == ARHI_BINDING_TYPE_STORAGE_TEXTURE) {
            transition_texture(device, commandBuffer, texture,
                               forCompute ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        } else if (resource->type == ARHI_BINDING_TYPE_SAMPLED_TEXTURE) {
            transition_texture(device, commandBuffer, texture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
    }
}

static void transition_bound_group_textures_for_dispatch(vk_command_encoder* encoder)
{
    vk_device* device = encoder->device;
    for (int i = 0; i < 4; ++i) {
        const ArhiBindGroup handle = encoder->boundBindGroups[i];
        if (!arhi_handle_valid(handle)) {
            continue;
        }
        vk_bind_group_slot* slot = ARHI_SLOT_GET(device->bindGroups, vk_bind_group_slot, handle);
        if (slot != NULL) {
            transition_bind_group_textures(device, encoder->commandBuffer, slot, true);
        }
    }
}

static void transition_bound_storage_textures_to_sampled(vk_command_encoder* encoder)
{
    vk_device* device = encoder->device;
    for (int i = 0; i < 4; ++i) {
        const ArhiBindGroup handle = encoder->boundBindGroups[i];
        if (!arhi_handle_valid(handle)) {
            continue;
        }
        vk_bind_group_slot* slot = ARHI_SLOT_GET(device->bindGroups, vk_bind_group_slot, handle);
        if (slot == NULL) {
            continue;
        }
        transition_storage_textures_to_sampled(device, encoder->commandBuffer, slot);
    }
}

static void vk_encoder_dispatch(ArhiCommandEncoder* base, uint32_t groupCountX, uint32_t groupCountY,
                                uint32_t groupCountZ)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    if (encoder->commandBuffer == VK_NULL_HANDLE) {
        ARHI_LOG_ERROR("vulkan", "dispatch called outside of a frame");
        return;
    }
    transition_bound_group_textures_for_dispatch(encoder);
    vkCmdDispatch(encoder->commandBuffer, groupCountX, groupCountY, groupCountZ);
    transition_bound_storage_textures_to_sampled(encoder);
}

static void vk_encoder_trace_rays(ArhiCommandEncoder* base, ArhiRayTracingPipeline pipeline,
                                  ArhiBindGroup bindGroup, uint32_t width, uint32_t height, uint32_t depth)
{
    vk_command_encoder* encoder = (vk_command_encoder*)base;
    vk_device* device = encoder->device;
    if (!device->hasRayTracing) {
        ARHI_LOG_ERROR("vulkan", "ray tracing is not supported on this Vulkan device (traceRays)");
        return;
    }
    if (encoder->commandBuffer == VK_NULL_HANDLE) {
        ARHI_LOG_ERROR("vulkan", "traceRays called outside of a frame");
        return;
    }
    vk_ray_tracing_pipeline_slot* rtPipeline =
        ARHI_SLOT_GET(device->rayTracingPipelines, vk_ray_tracing_pipeline_slot, pipeline);
    if (rtPipeline == NULL) {
        ARHI_LOG_ERROR("vulkan", "traceRays: invalid ray tracing pipeline");
        return;
    }
    vk_bind_group_slot* groupSlot = ARHI_SLOT_GET(device->bindGroups, vk_bind_group_slot, bindGroup);
    if (groupSlot == NULL) {
        ARHI_LOG_ERROR("vulkan", "traceRays: invalid bind group");
        return;
    }

    transition_bind_group_textures(device, encoder->commandBuffer, groupSlot, true);

    vkCmdBindPipeline(encoder->commandBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,
                      rtPipeline->pipeline);
    vkCmdBindDescriptorSets(encoder->commandBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,
                            rtPipeline->layout, 0, 1, &groupSlot->set, 0, NULL);
    device->cmdTraceRays(encoder->commandBuffer, &rtPipeline->raygenRegion, &rtPipeline->missRegion,
                         &rtPipeline->hitRegion, &rtPipeline->callableRegion, width, height, depth);

    transition_storage_textures_to_sampled(device, encoder->commandBuffer, groupSlot);
}

static const ArhiCommandEncoderVtable vk_command_encoder_vtable = {
    vk_encoder_begin_render_pass,
    vk_encoder_end_render_pass,
    vk_encoder_set_scissor,
    vk_encoder_set_pipeline,
    vk_encoder_set_bind_group,
    vk_encoder_set_vertex_buffer,
    vk_encoder_set_index_buffer,
    vk_encoder_draw,
    vk_encoder_draw_indexed,
    vk_encoder_begin_compute_pass,
    vk_encoder_end_compute_pass,
    vk_encoder_dispatch,
    vk_encoder_trace_rays,
};

static vk_command_encoder* vk_command_encoder_create(vk_device* device)
{
    vk_command_encoder* encoder = calloc(1, sizeof(*encoder));
    if (encoder == NULL) {
        return NULL;
    }
    encoder->base.vtable = &vk_command_encoder_vtable;
    encoder->device = device;
    encoder->currentBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    return encoder;
}

static void vk_encoder_on_begin_frame(vk_command_encoder* encoder, VkCommandBuffer commandBuffer)
{
    encoder->commandBuffer = commandBuffer;
    encoder->currentBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    encoder->currentPipelineLayout = VK_NULL_HANDLE;
    encoder->currentPipelineSlot = NULL;
    for (int i = 0; i < 4; ++i) {
        encoder->boundBindGroups[i] = ARHI_HANDLE_INVALID;
    }
    encoder->renderPassActive = false;
    encoder->computePassActive = false;
    encoder->renderTargetTexture = ARHI_HANDLE_INVALID;
}

static void vk_encoder_on_end_frame(vk_command_encoder* encoder)
{
    encoder->renderPassActive = false;
    encoder->computePassActive = false;
    for (int i = 0; i < 4; ++i) {
        encoder->boundBindGroups[i] = ARHI_HANDLE_INVALID;
    }
    encoder->currentPipelineLayout = VK_NULL_HANDLE;
    encoder->currentPipelineSlot = NULL;
}

// ---------------------------------------------------------------------------
// Device setup
// ---------------------------------------------------------------------------

static bool create_instance_and_surface(vk_device* device)
{
    VkApplicationInfo appInfo;
    memset(&appInfo, 0, sizeof(appInfo));
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = device->applicationName != NULL ? device->applicationName : "arhi";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "arhi";
    appInfo.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.apiVersion = VK_API_VERSION_1_3;

    const char* extensions[4];
    uint32_t extensionCount = 0;
    const char* layers[1];
    uint32_t layerCount = 0;

    if (!device->headless) {
        const char* surfaceExt = NULL;
        if (device->window.type == ARHI_NATIVE_WINDOW_TYPE_XLIB) {
            surfaceExt = VK_KHR_XLIB_SURFACE_EXTENSION_NAME;
        } else if (device->window.type == ARHI_NATIVE_WINDOW_TYPE_WAYLAND) {
            surfaceExt = VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME;
        } else {
            ARHI_LOG_ERROR("vulkan", "unsupported native window type on this platform");
            return false;
        }
        if (!has_instance_extension(surfaceExt)) {
            ARHI_LOG_ERROR("vulkan", "required instance extension %s is unavailable", surfaceExt);
            return false;
        }
        extensions[extensionCount++] = VK_KHR_SURFACE_EXTENSION_NAME;
        extensions[extensionCount++] = surfaceExt;
    }

    device->validationEnabled = device->enableValidationRequested && has_instance_layer("VK_LAYER_KHRONOS_validation");
    const bool debugUtilsAvailable = has_instance_extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (device->validationEnabled) {
        layers[layerCount++] = "VK_LAYER_KHRONOS_validation";
        if (debugUtilsAvailable) {
            extensions[extensionCount++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
        }
    } else if (device->enableValidationRequested) {
        ARHI_LOG_WARN("vulkan", "validation layer VK_LAYER_KHRONOS_validation not available");
    }

    VkInstanceCreateInfo instanceInfo;
    memset(&instanceInfo, 0, sizeof(instanceInfo));
    instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instanceInfo.pApplicationInfo = &appInfo;
    instanceInfo.enabledLayerCount = layerCount;
    instanceInfo.ppEnabledLayerNames = layerCount == 0 ? NULL : layers;
    instanceInfo.enabledExtensionCount = extensionCount;
    instanceInfo.ppEnabledExtensionNames = extensionCount == 0 ? NULL : extensions;

    VkResult result = vkCreateInstance(&instanceInfo, NULL, &device->instance);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateInstance failed (VkResult %d)", (int)result);
        return false;
    }

    if (device->validationEnabled && debugUtilsAvailable) {
        PFN_vkCreateDebugUtilsMessengerEXT createMessenger =
            (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(device->instance,
                                                                      "vkCreateDebugUtilsMessengerEXT");
        if (createMessenger != NULL) {
            VkDebugUtilsMessengerCreateInfoEXT messengerInfo;
            memset(&messengerInfo, 0, sizeof(messengerInfo));
            messengerInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
            messengerInfo.messageSeverity =
                VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            messengerInfo.messageType =
                VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
            messengerInfo.pfnUserCallback = vulkan_debug_callback;
            createMessenger(device->instance, &messengerInfo, NULL, &device->debugMessenger);
        }
    }

    if (!device->headless) {
        if (device->window.type == ARHI_NATIVE_WINDOW_TYPE_XLIB) {
            VkXlibSurfaceCreateInfoKHR surfaceInfo;
            memset(&surfaceInfo, 0, sizeof(surfaceInfo));
            surfaceInfo.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
            surfaceInfo.dpy = (Display*)device->window.display;
            surfaceInfo.window = (Window)device->window.window;
            result = vkCreateXlibSurfaceKHR(device->instance, &surfaceInfo, NULL, &device->surface);
        } else if (device->window.type == ARHI_NATIVE_WINDOW_TYPE_WAYLAND) {
            VkWaylandSurfaceCreateInfoKHR surfaceInfo;
            memset(&surfaceInfo, 0, sizeof(surfaceInfo));
            surfaceInfo.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
            surfaceInfo.display = (struct wl_display*)device->window.display;
            surfaceInfo.surface = (struct wl_surface*)device->window.surface;
            result = vkCreateWaylandSurfaceKHR(device->instance, &surfaceInfo, NULL, &device->surface);
        } else {
            return false;
        }
        if (result != VK_SUCCESS) {
            ARHI_LOG_ERROR("vulkan", "failed to create window surface (VkResult %d)", (int)result);
            return false;
        }
    }
    return true;
}

static uint32_t find_queue_family(vk_device* device, VkPhysicalDevice physicalDevice)
{
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, NULL);
    VkQueueFamilyProperties* families = malloc((size_t)count * sizeof(*families));
    if (families == NULL) {
        return UINT32_MAX;
    }
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, families);

    uint32_t found = UINT32_MAX;
    for (uint32_t i = 0; i < count; ++i) {
        const VkQueueFlags required = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
        if ((families[i].queueFlags & required) != required) {
            continue;
        }
        if (!device->headless) {
            VkBool32 presentSupport = VK_FALSE;
            if (vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice, i, device->surface, &presentSupport) != VK_SUCCESS ||
                presentSupport != VK_TRUE) {
                continue;
            }
        }
        found = i;
        break;
    }
    free(families);
    return found;
}

static bool device_supports_ray_tracing(vk_device* device, VkPhysicalDevice physicalDevice)
{
    (void)device;
    const bool extensions = device_has_extension(physicalDevice, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
                            device_has_extension(physicalDevice, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME) &&
                            device_has_extension(physicalDevice, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
    if (!extensions) {
        return false;
    }

    VkPhysicalDeviceVulkan12Features features12;
    memset(&features12, 0, sizeof(features12));
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeatures;
    memset(&asFeatures, 0, sizeof(asFeatures));
    asFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtFeatures;
    memset(&rtFeatures, 0, sizeof(rtFeatures));
    rtFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
    VkPhysicalDeviceFeatures2 features2;
    memset(&features2, 0, sizeof(features2));
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features2.pNext = &features12;
    features12.pNext = &asFeatures;
    asFeatures.pNext = &rtFeatures;
    vkGetPhysicalDeviceFeatures2(physicalDevice, &features2);

    return features12.bufferDeviceAddress == VK_TRUE && asFeatures.accelerationStructure == VK_TRUE &&
           rtFeatures.rayTracingPipeline == VK_TRUE;
}

static bool pick_physical_device(vk_device* device)
{
    uint32_t count = 0;
    if (vkEnumeratePhysicalDevices(device->instance, &count, NULL) != VK_SUCCESS || count == 0) {
        ARHI_LOG_ERROR("vulkan", "no Vulkan physical devices found");
        return false;
    }
    VkPhysicalDevice* devices = malloc((size_t)count * sizeof(*devices));
    if (devices == NULL) {
        ARHI_LOG_ERROR("vulkan", "vkEnumeratePhysicalDevices failed");
        return false;
    }
    if (vkEnumeratePhysicalDevices(device->instance, &count, devices) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkEnumeratePhysicalDevices failed");
        free(devices);
        return false;
    }

    VkPhysicalDevice bestDevice = VK_NULL_HANDLE;
    uint32_t bestQueueFamily = UINT32_MAX;
    bool bestRayTracing = false;
    int bestScore = -1;

    for (uint32_t i = 0; i < count; ++i) {
        const VkPhysicalDevice candidate = devices[i];
        const uint32_t queueFamily = find_queue_family(device, candidate);
        if (queueFamily == UINT32_MAX) {
            continue;
        }
        if (!device->headless && !device_has_extension(candidate, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
            continue;
        }

        VkPhysicalDeviceVulkan13Features features13;
        memset(&features13, 0, sizeof(features13));
        features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        VkPhysicalDeviceFeatures2 features2;
        memset(&features2, 0, sizeof(features2));
        features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features2.pNext = &features13;
        vkGetPhysicalDeviceFeatures2(candidate, &features2);
        if (features13.dynamicRendering != VK_TRUE) {
            continue;
        }

        VkPhysicalDeviceProperties props;
        memset(&props, 0, sizeof(props));
        vkGetPhysicalDeviceProperties(candidate, &props);
        if (props.apiVersion < VK_API_VERSION_1_3) {
            continue;
        }

        const bool rayTracing = device_supports_ray_tracing(device, candidate);
        int score = 0;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            score += 1000;
        } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
            score += 100;
        }
        if (rayTracing) {
            score += 500;
        }
        if (props.vendorID == 0x10DE) {
            score += 10;
        }
        if (score > bestScore) {
            bestScore = score;
            bestDevice = candidate;
            bestQueueFamily = queueFamily;
            bestRayTracing = rayTracing;
            device->deviceProperties = props;
        }
    }
    free(devices);

    if (bestDevice == VK_NULL_HANDLE) {
        ARHI_LOG_ERROR("vulkan", "no suitable Vulkan physical device found");
        return false;
    }

    device->physicalDevice = bestDevice;
    device->queueFamily = bestQueueFamily;
    device->hasRayTracing = bestRayTracing;
    free(device->deviceName);
    device->deviceName = arhi_dup_string(device->deviceProperties.deviceName);
    return true;
}

static bool create_logical_device(vk_device* device)
{
    VkPhysicalDeviceVulkan13Features features13;
    memset(&features13, 0, sizeof(features13));
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.dynamicRendering = VK_TRUE;

    VkPhysicalDeviceVulkan11Features features11;
    memset(&features11, 0, sizeof(features11));
    features11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    features11.shaderDrawParameters = VK_TRUE;
    VkPhysicalDeviceVulkan12Features features12;
    memset(&features12, 0, sizeof(features12));
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeatures;
    memset(&asFeatures, 0, sizeof(asFeatures));
    asFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtFeatures;
    memset(&rtFeatures, 0, sizeof(rtFeatures));
    rtFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;

    if (device->hasRayTracing) {
        features12.bufferDeviceAddress = VK_TRUE;
        asFeatures.accelerationStructure = VK_TRUE;
        rtFeatures.rayTracingPipeline = VK_TRUE;
        features13.pNext = &features12;
        features12.pNext = &asFeatures;
        asFeatures.pNext = &rtFeatures;
        rtFeatures.pNext = &features11;
    } else {
        features13.pNext = &features11;
    }

    const char* extensions[4];
    uint32_t extensionCount = 0;
    if (!device->headless) {
        extensions[extensionCount++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    }
    if (device->hasRayTracing) {
        extensions[extensionCount++] = VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME;
        extensions[extensionCount++] = VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME;
        extensions[extensionCount++] = VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME;
        if (device_has_extension(device->physicalDevice, VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME)) {
            extensions[extensionCount++] = VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME;
        }
    }

    const float queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo;
    memset(&queueInfo, 0, sizeof(queueInfo));
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = device->queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &queuePriority;

    VkDeviceCreateInfo deviceInfo;
    memset(&deviceInfo, 0, sizeof(deviceInfo));
    deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceInfo.pNext = &features13;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = extensionCount;
    deviceInfo.ppEnabledExtensionNames = extensionCount == 0 ? NULL : extensions;

    VkResult result = vkCreateDevice(device->physicalDevice, &deviceInfo, NULL, &device->deviceHandle);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateDevice failed (VkResult %d)", (int)result);
        return false;
    }
    vkGetDeviceQueue(device->deviceHandle, device->queueFamily, 0, &device->queue);

    if (device->hasRayTracing) {
        device->createAccelerationStructure =
            (PFN_vkCreateAccelerationStructureKHR)vkGetDeviceProcAddr(device->deviceHandle, "vkCreateAccelerationStructureKHR");
        device->destroyAccelerationStructure =
            (PFN_vkDestroyAccelerationStructureKHR)vkGetDeviceProcAddr(device->deviceHandle, "vkDestroyAccelerationStructureKHR");
        device->getAccelerationStructureBuildSizes =
            (PFN_vkGetAccelerationStructureBuildSizesKHR)vkGetDeviceProcAddr(device->deviceHandle, "vkGetAccelerationStructureBuildSizesKHR");
        device->cmdBuildAccelerationStructures =
            (PFN_vkCmdBuildAccelerationStructuresKHR)vkGetDeviceProcAddr(device->deviceHandle, "vkCmdBuildAccelerationStructuresKHR");
        device->getAccelerationStructureDeviceAddress =
            (PFN_vkGetAccelerationStructureDeviceAddressKHR)vkGetDeviceProcAddr(device->deviceHandle, "vkGetAccelerationStructureDeviceAddressKHR");
        device->createRayTracingPipelines =
            (PFN_vkCreateRayTracingPipelinesKHR)vkGetDeviceProcAddr(device->deviceHandle, "vkCreateRayTracingPipelinesKHR");
        device->getRayTracingShaderGroupHandles =
            (PFN_vkGetRayTracingShaderGroupHandlesKHR)vkGetDeviceProcAddr(device->deviceHandle, "vkGetRayTracingShaderGroupHandlesKHR");
        device->cmdTraceRays = (PFN_vkCmdTraceRaysKHR)vkGetDeviceProcAddr(device->deviceHandle, "vkCmdTraceRaysKHR");
        if (device->createAccelerationStructure == NULL || device->destroyAccelerationStructure == NULL ||
            device->getAccelerationStructureBuildSizes == NULL || device->cmdBuildAccelerationStructures == NULL ||
            device->getAccelerationStructureDeviceAddress == NULL || device->createRayTracingPipelines == NULL ||
            device->getRayTracingShaderGroupHandles == NULL || device->cmdTraceRays == NULL) {
            ARHI_LOG_ERROR("vulkan", "failed to load ray tracing entry points");
            return false;
        }
    }
    return true;
}

static void create_command_resources(vk_device* device)
{
    VkCommandPoolCreateInfo tempPoolInfo;
    memset(&tempPoolInfo, 0, sizeof(tempPoolInfo));
    tempPoolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    tempPoolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    tempPoolInfo.queueFamilyIndex = device->queueFamily;
    if (vkCreateCommandPool(device->deviceHandle, &tempPoolInfo, NULL, &device->tempPool) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "failed to create temporary command pool");
        return;
    }

    VkFenceCreateInfo fenceInfo;
    memset(&fenceInfo, 0, sizeof(fenceInfo));
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(device->deviceHandle, &fenceInfo, NULL, &device->tempFence) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "failed to create temporary fence");
        return;
    }

    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        device->commandPools[i] = VK_NULL_HANDLE;
        device->commandBuffers[i] = VK_NULL_HANDLE;
        device->inFlightFences[i] = VK_NULL_HANDLE;
        device->imageAvailableSemaphores[i] = VK_NULL_HANDLE;

        VkCommandPoolCreateInfo poolInfo;
        memset(&poolInfo, 0, sizeof(poolInfo));
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = device->queueFamily;
        if (vkCreateCommandPool(device->deviceHandle, &poolInfo, NULL, &device->commandPools[i]) != VK_SUCCESS) {
            ARHI_LOG_ERROR("vulkan", "failed to create frame command pool");
            return;
        }
        VkCommandBufferAllocateInfo allocateInfo;
        memset(&allocateInfo, 0, sizeof(allocateInfo));
        allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocateInfo.commandPool = device->commandPools[i];
        allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocateInfo.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device->deviceHandle, &allocateInfo, &device->commandBuffers[i]) != VK_SUCCESS) {
            ARHI_LOG_ERROR("vulkan", "failed to allocate frame command buffer");
            return;
        }
        if (vkCreateFence(device->deviceHandle, &fenceInfo, NULL, &device->inFlightFences[i]) != VK_SUCCESS) {
            ARHI_LOG_ERROR("vulkan", "failed to create frame fence");
            return;
        }
        if (!device->headless) {
            VkSemaphoreCreateInfo semaphoreInfo;
            memset(&semaphoreInfo, 0, sizeof(semaphoreInfo));
            semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            if (vkCreateSemaphore(device->deviceHandle, &semaphoreInfo, NULL, &device->imageAvailableSemaphores[i]) != VK_SUCCESS) {
                ARHI_LOG_ERROR("vulkan", "failed to create image available semaphore");
                return;
            }
        }
    }
}

static void destroy_command_resources(vk_device* device)
{
    if (device->deviceHandle == VK_NULL_HANDLE) {
        return;
    }
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (device->imageAvailableSemaphores[i] != VK_NULL_HANDLE) {
            vkDestroySemaphore(device->deviceHandle, device->imageAvailableSemaphores[i], NULL);
            device->imageAvailableSemaphores[i] = VK_NULL_HANDLE;
        }
    }
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (device->inFlightFences[i] != VK_NULL_HANDLE) {
            vkDestroyFence(device->deviceHandle, device->inFlightFences[i], NULL);
            device->inFlightFences[i] = VK_NULL_HANDLE;
        }
    }
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (device->commandPools[i] != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device->deviceHandle, device->commandPools[i], NULL);
            device->commandPools[i] = VK_NULL_HANDLE;
        }
        device->commandBuffers[i] = VK_NULL_HANDLE;
    }

    if (device->tempFence != VK_NULL_HANDLE) {
        vkDestroyFence(device->deviceHandle, device->tempFence, NULL);
        device->tempFence = VK_NULL_HANDLE;
    }
    if (device->tempPool != VK_NULL_HANDLE) {
        vkDestroyCommandPool(device->deviceHandle, device->tempPool, NULL);
        device->tempPool = VK_NULL_HANDLE;
    }
}

static bool create_swapchain(vk_device* device)
{
    VkSurfaceCapabilitiesKHR caps;
    memset(&caps, 0, sizeof(caps));
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device->physicalDevice, device->surface, &caps) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed");
        return false;
    }

    uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(device->physicalDevice, device->surface, &formatCount, NULL);
    if (formatCount == 0) {
        ARHI_LOG_ERROR("vulkan", "surface has no supported formats");
        return false;
    }
    VkSurfaceFormatKHR* formats = malloc((size_t)formatCount * sizeof(*formats));
    if (formats == NULL) {
        ARHI_LOG_ERROR("vulkan", "surface has no supported formats");
        return false;
    }
    vkGetPhysicalDeviceSurfaceFormatsKHR(device->physicalDevice, device->surface, &formatCount, formats);

    VkSurfaceFormatKHR chosen = formats[0];
    const VkFormat preferredFormats[] = {
        VK_FORMAT_B8G8R8A8_UNORM,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_B8G8R8A8_SRGB,
        VK_FORMAT_R8G8B8A8_SRGB,
    };
    bool foundPreferred = false;
    for (uint32_t p = 0; p < 4; ++p) {
        const VkFormat preferred = preferredFormats[p];
        for (uint32_t f = 0; f < formatCount; ++f) {
            if (formats[f].format == preferred) {
                chosen = formats[f];
                foundPreferred = true;
                break;
            }
        }
        if (foundPreferred) {
            break;
        }
    }
    free(formats);

    VkExtent2D extent;
    memset(&extent, 0, sizeof(extent));
    if (caps.currentExtent.width != UINT32_MAX && caps.currentExtent.height != UINT32_MAX) {
        extent = caps.currentExtent;
        device->descWidth = extent.width;
        device->descHeight = extent.height;
    } else {
        extent.width = clamp_u32(device->descWidth, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = clamp_u32(device->descHeight, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) {
        imageCount = caps.maxImageCount;
    }

    VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) == 0) {
        if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) != 0) {
            compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        } else if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) != 0) {
            compositeAlpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
        } else if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR) != 0) {
            compositeAlpha = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
        }
    }

    VkSwapchainCreateInfoKHR createInfo;
    memset(&createInfo, 0, sizeof(createInfo));
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = device->surface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = chosen.format;
    createInfo.imageColorSpace = chosen.colorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform = caps.currentTransform;
    createInfo.compositeAlpha = compositeAlpha;
    createInfo.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = VK_NULL_HANDLE;

    VkResult result = vkCreateSwapchainKHR(device->deviceHandle, &createInfo, NULL, &device->swapchain);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateSwapchainKHR failed (VkResult %d)", (int)result);
        device->swapchain = VK_NULL_HANDLE;
        return false;
    }

    device->swapchainVkFormat = chosen.format;
    device->colorFormat = from_vk_format(chosen.format);
    if (device->colorFormat == ARHI_FORMAT_UNDEFINED) {
        device->colorFormat = ARHI_FORMAT_B8G8R8A8_UNORM;
    }
    device->extent = extent;
    return true;
}

static void destroy_frame_targets(vk_device* device)
{
    for (uint32_t i = 0; i < device->frameViewCount; ++i) {
        vk_destroy_texture_view(device, device->frameViews[i]);
    }
    device->frameViewCount = 0;
    for (uint32_t i = 0; i < device->frameTextureCount; ++i) {
        vk_destroy_texture(device, device->frameTextures[i]);
    }
    device->frameTextureCount = 0;
}

static void destroy_swapchain_resources(vk_device* device)
{
    if (device->deviceHandle == VK_NULL_HANDLE) {
        return;
    }
    destroy_frame_targets(device);
    for (uint32_t i = 0; i < device->renderFinishedSemaphoreCount; ++i) {
        if (device->renderFinishedSemaphores[i] != VK_NULL_HANDLE) {
            vkDestroySemaphore(device->deviceHandle, device->renderFinishedSemaphores[i], NULL);
        }
    }
    device->renderFinishedSemaphoreCount = 0;
    if (device->swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device->deviceHandle, device->swapchain, NULL);
        device->swapchain = VK_NULL_HANDLE;
    }
}

static bool create_frame_targets(vk_device* device)
{
    if (!device->headless) {
        uint32_t imageCount = 0;
        if (vkGetSwapchainImagesKHR(device->deviceHandle, device->swapchain, &imageCount, NULL) != VK_SUCCESS ||
            imageCount == 0) {
            ARHI_LOG_ERROR("vulkan", "failed to query swapchain images");
            return false;
        }
        VkImage* images = malloc((size_t)imageCount * sizeof(*images));
        if (images == NULL) {
            ARHI_LOG_ERROR("vulkan", "failed to query swapchain images");
            return false;
        }
        if (vkGetSwapchainImagesKHR(device->deviceHandle, device->swapchain, &imageCount, images) != VK_SUCCESS) {
            ARHI_LOG_ERROR("vulkan", "failed to retrieve swapchain images");
            free(images);
            return false;
        }

        for (uint32_t i = 0; i < imageCount; ++i) {
            const uint32_t textureId = arhi_slot_array_acquire(&device->textures, sizeof(vk_texture_slot));
            vk_texture_slot* texture = ARHI_SLOT_GET(device->textures, vk_texture_slot, textureId);
            if (texture == NULL) {
                ARHI_LOG_ERROR("vulkan", "failed to allocate a texture slot");
                free(images);
                return false;
            }
            texture->image = images[i];
            texture->vkFormat = device->swapchainVkFormat;
            texture->format = device->colorFormat;
            texture->width = device->extent.width;
            texture->height = device->extent.height;
            texture->mipLevels = 1;
            texture->arrayLayers = 1;
            texture->usage = ARHI_TEXTURE_USAGE_RENDER_TARGET;
            texture->layout = VK_IMAGE_LAYOUT_UNDEFINED;
            texture->owned = false;
            texture->depth = false;

            VkImageViewCreateInfo viewInfo;
            memset(&viewInfo, 0, sizeof(viewInfo));
            viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            viewInfo.image = images[i];
            viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
            viewInfo.format = device->swapchainVkFormat;
            viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            viewInfo.subresourceRange.baseMipLevel = 0;
            viewInfo.subresourceRange.levelCount = 1;
            viewInfo.subresourceRange.baseArrayLayer = 0;
            viewInfo.subresourceRange.layerCount = 1;
            VkImageView imageView = VK_NULL_HANDLE;
            if (vkCreateImageView(device->deviceHandle, &viewInfo, NULL, &imageView) != VK_SUCCESS) {
                ARHI_LOG_ERROR("vulkan", "failed to create swapchain image view");
                free(images);
                return false;
            }
            const uint32_t viewId = arhi_slot_array_acquire(&device->textureViews, sizeof(vk_texture_view_slot));
            vk_texture_view_slot* slot = ARHI_SLOT_GET(device->textureViews, vk_texture_view_slot, viewId);
            if (slot == NULL) {
                ARHI_LOG_ERROR("vulkan", "failed to allocate a texture view slot");
                free(images);
                return false;
            }
            slot->view = imageView;
            slot->texture = textureId;

            if (!push_handle(&device->frameTextures, &device->frameTextureCount, &device->frameTextureCap, textureId) ||
                !push_handle(&device->frameViews, &device->frameViewCount, &device->frameViewCap, viewId)) {
                ARHI_LOG_ERROR("vulkan", "failed to record frame targets");
                free(images);
                return false;
            }
        }
        free(images);

        if (device->renderFinishedSemaphoreCount < imageCount) {
            VkSemaphore* grown =
                realloc(device->renderFinishedSemaphores, (size_t)imageCount * sizeof(VkSemaphore));
            if (grown == NULL) {
                ARHI_LOG_ERROR("vulkan", "failed to record render finished semaphores");
                return false;
            }
            device->renderFinishedSemaphores = grown;
            device->renderFinishedSemaphoreCap = imageCount;
            for (uint32_t i = device->renderFinishedSemaphoreCount; i < imageCount; ++i) {
                device->renderFinishedSemaphores[i] = VK_NULL_HANDLE;
            }
            device->renderFinishedSemaphoreCount = imageCount;
        }
        for (uint32_t i = 0; i < imageCount; ++i) {
            VkSemaphoreCreateInfo semaphoreInfo;
            memset(&semaphoreInfo, 0, sizeof(semaphoreInfo));
            semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            if (vkCreateSemaphore(device->deviceHandle, &semaphoreInfo, NULL, &device->renderFinishedSemaphores[i]) != VK_SUCCESS) {
                ARHI_LOG_ERROR("vulkan", "failed to create render finished semaphore");
                return false;
            }
        }
        return true;
    }
    return ensure_headless_targets(device);
}

static bool ensure_headless_targets(vk_device* device)
{
    device->frameTextureCount = 0;
    device->frameViewCount = 0;
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        ArhiTextureDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.width = device->extent.width;
        desc.height = device->extent.height;
        desc.format = ARHI_FORMAT_R8G8B8A8_UNORM;
        desc.usage = ARHI_TEXTURE_USAGE_RENDER_TARGET | ARHI_TEXTURE_USAGE_COPY_SRC;
        const ArhiTexture texture = vk_create_texture(device, &desc);
        if (!arhi_handle_valid(texture)) {
            ARHI_LOG_ERROR("vulkan", "failed to create headless frame target texture");
            return false;
        }
        const ArhiTextureView view = vk_create_texture_view(device, texture);
        if (!arhi_handle_valid(view)) {
            ARHI_LOG_ERROR("vulkan", "failed to create headless frame target view");
            return false;
        }
        if (!push_handle(&device->frameTextures, &device->frameTextureCount, &device->frameTextureCap, texture) ||
            !push_handle(&device->frameViews, &device->frameViewCount, &device->frameViewCap, view)) {
            ARHI_LOG_ERROR("vulkan", "failed to record headless frame targets");
            return false;
        }
    }
    device->colorFormat = ARHI_FORMAT_R8G8B8A8_UNORM;
    return true;
}

static bool recreate_swapchain(vk_device* device)
{
    vk_wait_idle(device);
    destroy_swapchain_resources(device);
    if (device->headless) {
        return ensure_headless_targets(device);
    }
    if (!create_swapchain(device)) {
        return false;
    }
    return create_frame_targets(device);
}

static void vk_resize(vk_device* device, uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0 || (width == device->extent.width && height == device->extent.height)) {
        return;
    }
    device->descWidth = width;
    device->descHeight = height;
    vk_wait_idle(device);
    if (!recreate_swapchain(device)) {
        ARHI_LOG_ERROR("vulkan", "failed to handle resize to %ux%u", width, height);
    }
}

static void vk_wait_idle(vk_device* device)
{
    if (device->deviceHandle != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device->deviceHandle);
    }
}

// ---------------------------------------------------------------------------
// Buffers
// ---------------------------------------------------------------------------

static ArhiBuffer vk_create_buffer(vk_device* device, const ArhiBufferDesc* desc)
{
    if (desc->size == 0) {
        ARHI_LOG_ERROR("vulkan", "createBuffer: size must be greater than zero");
        return ARHI_HANDLE_INVALID;
    }

    VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (arhi_has_flag(desc->usage, ARHI_BUFFER_USAGE_VERTEX)) {
        usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    }
    if (arhi_has_flag(desc->usage, ARHI_BUFFER_USAGE_INDEX)) {
        usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    }
    if (arhi_has_flag(desc->usage, ARHI_BUFFER_USAGE_UNIFORM)) {
        usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    }
    if (arhi_has_flag(desc->usage, ARHI_BUFFER_USAGE_STORAGE)) {
        usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    }
    if (arhi_has_flag(desc->usage, ARHI_BUFFER_USAGE_COPY_SRC)) {
        usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    }
    if (arhi_has_flag(desc->usage, ARHI_BUFFER_USAGE_COPY_DST)) {
        usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    }
    if (device->hasRayTracing) {
        usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        if (arhi_has_flag(desc->usage, ARHI_BUFFER_USAGE_VERTEX) ||
            arhi_has_flag(desc->usage, ARHI_BUFFER_USAGE_INDEX)) {
            usage |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
        }
    }

    VkMemoryPropertyFlags required = 0;
    VkMemoryPropertyFlags preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (desc->hostVisible) {
        required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    }

    VkBuffer buffer = VK_NULL_HANDLE;
    vk_allocation allocation;
    void* mapped = NULL;
    if (!create_vk_buffer(device, desc->size, usage, required, preferred, &buffer, &allocation, &mapped)) {
        return ARHI_HANDLE_INVALID;
    }

    const uint32_t id = arhi_slot_array_acquire(&device->buffers, sizeof(vk_buffer_slot));
    vk_buffer_slot* slot = ARHI_SLOT_GET(device->buffers, vk_buffer_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createBuffer: failed to allocate a buffer slot");
        destroy_vk_buffer(device, buffer, allocation);
        return ARHI_HANDLE_INVALID;
    }
    slot->buffer = buffer;
    slot->allocation = allocation;
    slot->size = desc->size;
    slot->usage = desc->usage;
    slot->hostVisible = desc->hostVisible;
    slot->mapped = mapped;
    return id;
}

static void vk_destroy_buffer(vk_device* device, ArhiBuffer buffer)
{
    vk_buffer_slot* slot = ARHI_SLOT_GET(device->buffers, vk_buffer_slot, buffer);
    if (slot == NULL) {
        return;
    }
    if (slot->buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device->deviceHandle, slot->buffer, NULL);
    }
    if (vk_allocation_valid(&slot->allocation)) {
        vk_allocator_free(device->allocator, slot->allocation);
    }
    slot->alive = false;
    slot->buffer = VK_NULL_HANDLE;
    memset(&slot->allocation, 0, sizeof(slot->allocation));
    slot->allocation.blockIndex = VK_ALLOCATION_INVALID_BLOCK;
}

static void vk_update_buffer(vk_device* device, ArhiBuffer buffer, const void* data, size_t size, uint64_t offset)
{
    vk_buffer_slot* slot = ARHI_SLOT_GET(device->buffers, vk_buffer_slot, buffer);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "updateBuffer: invalid buffer");
        return;
    }
    if (size == 0 || data == NULL) {
        return;
    }
    if (offset > slot->size || size > slot->size - offset) {
        ARHI_LOG_ERROR("vulkan", "updateBuffer: write of %zu bytes at offset %llu exceeds buffer size %llu",
                       size, (unsigned long long)offset, (unsigned long long)slot->size);
        return;
    }

    if (slot->hostVisible && slot->mapped != NULL) {
        memcpy((uint8_t*)slot->mapped + offset, data, size);
        return;
    }

    VkBuffer staging = VK_NULL_HANDLE;
    vk_allocation stagingAllocation;
    void* stagingMapped = NULL;
    if (!create_vk_buffer(device, (uint64_t)size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0,
                          &staging, &stagingAllocation, &stagingMapped)) {
        ARHI_LOG_ERROR("vulkan", "updateBuffer: failed to allocate staging buffer");
        return;
    }
    memcpy(stagingMapped, data, size);

    vk_buffer_copy_context ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.device = device;
    ctx.staging = staging;
    ctx.destination = slot->buffer;
    ctx.offset = offset;
    ctx.size = (uint64_t)size;
    submit_immediate(device, record_buffer_copy, &ctx);
    destroy_vk_buffer(device, staging, stagingAllocation);
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------

static ArhiTexture vk_create_texture(vk_device* device, const ArhiTextureDesc* desc)
{
    if (desc->width == 0 || desc->height == 0) {
        ARHI_LOG_ERROR("vulkan", "createTexture: dimensions must be non-zero");
        return ARHI_HANDLE_INVALID;
    }
    const VkFormat format = to_vk_format(desc->format);
    if (format == VK_FORMAT_UNDEFINED) {
        ARHI_LOG_ERROR("vulkan", "createTexture: unsupported format");
        return ARHI_HANDLE_INVALID;
    }

    const bool isDepth = arhi_is_depth_format(desc->format);
    const uint32_t mipLevels = desc->mipLevels == 0 ? 1u : desc->mipLevels;
    const uint32_t arrayLayers = desc->arrayLayers == 0 ? 1u : desc->arrayLayers;
    VkImageUsageFlags usage = 0;
    if (arhi_has_flag(desc->usage, ARHI_TEXTURE_USAGE_RENDER_TARGET)) {
        usage |= isDepth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    if (arhi_has_flag(desc->usage, ARHI_TEXTURE_USAGE_STORAGE)) {
        usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    }
    if (arhi_has_flag(desc->usage, ARHI_TEXTURE_USAGE_SAMPLED)) {
        usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    if (arhi_has_flag(desc->usage, ARHI_TEXTURE_USAGE_COPY_SRC)) {
        usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    if (arhi_has_flag(desc->usage, ARHI_TEXTURE_USAGE_COPY_DST)) {
        usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    if (usage == 0) {
        usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    }

    VkImageCreateInfo imageInfo;
    memset(&imageInfo, 0, sizeof(imageInfo));
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = format;
    imageInfo.extent = (VkExtent3D){ desc->width, desc->height, 1 };
    imageInfo.mipLevels = mipLevels;
    imageInfo.arrayLayers = arrayLayers;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = usage;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkImage image = VK_NULL_HANDLE;
    VkResult result = vkCreateImage(device->deviceHandle, &imageInfo, NULL, &image);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateImage failed (VkResult %d)", (int)result);
        return ARHI_HANDLE_INVALID;
    }

    VkMemoryRequirements requirements;
    memset(&requirements, 0, sizeof(requirements));
    vkGetImageMemoryRequirements(device->deviceHandle, image, &requirements);
    vk_allocation allocation = vk_allocator_allocate(device->allocator, &requirements, 0,
                                                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
    if (!vk_allocation_valid(&allocation)) {
        vkDestroyImage(device->deviceHandle, image, NULL);
        return ARHI_HANDLE_INVALID;
    }
    result = vkBindImageMemory(device->deviceHandle, image, vk_allocator_memory(device->allocator, allocation),
                               allocation.offset);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkBindImageMemory failed (VkResult %d)", (int)result);
        vk_allocator_free(device->allocator, allocation);
        vkDestroyImage(device->deviceHandle, image, NULL);
        return ARHI_HANDLE_INVALID;
    }

    const uint32_t id = arhi_slot_array_acquire(&device->textures, sizeof(vk_texture_slot));
    vk_texture_slot* slot = ARHI_SLOT_GET(device->textures, vk_texture_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createTexture: failed to allocate a texture slot");
        vk_allocator_free(device->allocator, allocation);
        vkDestroyImage(device->deviceHandle, image, NULL);
        return ARHI_HANDLE_INVALID;
    }
    slot->image = image;
    slot->allocation = allocation;
    slot->vkFormat = format;
    slot->format = desc->format;
    slot->width = desc->width;
    slot->height = desc->height;
    slot->mipLevels = mipLevels;
    slot->arrayLayers = arrayLayers;
    slot->usage = desc->usage;
    slot->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    slot->owned = true;
    slot->depth = isDepth;
    return id;
}

static void vk_destroy_texture(vk_device* device, ArhiTexture texture)
{
    vk_texture_slot* slot = ARHI_SLOT_GET(device->textures, vk_texture_slot, texture);
    if (slot == NULL) {
        return;
    }
    if (slot->owned) {
        if (slot->image != VK_NULL_HANDLE) {
            vkDestroyImage(device->deviceHandle, slot->image, NULL);
        }
        if (vk_allocation_valid(&slot->allocation)) {
            vk_allocator_free(device->allocator, slot->allocation);
        }
    }
    slot->alive = false;
    slot->image = VK_NULL_HANDLE;
    memset(&slot->allocation, 0, sizeof(slot->allocation));
    slot->allocation.blockIndex = VK_ALLOCATION_INVALID_BLOCK;
}

static void vk_update_texture_layer(vk_device* device, ArhiTexture texture, uint32_t layer,
                                    uint32_t mipLevel, const void* data, uint64_t rowPitchBytes)
{
    vk_texture_slot* slot = ARHI_SLOT_GET(device->textures, vk_texture_slot, texture);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "updateTexture: invalid texture");
        return;
    }
    if (data == NULL) {
        ARHI_LOG_ERROR("vulkan", "updateTexture: data is null");
        return;
    }
    const uint32_t pixelSize = arhi_format_pixel_size(slot->format);
    if (pixelSize == 0 || slot->depth) {
        ARHI_LOG_ERROR("vulkan", "updateTexture: unsupported texture format");
        return;
    }
    if (!arhi_has_flag(slot->usage, ARHI_TEXTURE_USAGE_COPY_DST)) {
        ARHI_LOG_ERROR("vulkan", "updateTexture: texture was not created with TextureUsage::CopyDst");
        return;
    }
    if (layer >= slot->arrayLayers || mipLevel >= slot->mipLevels) {
        ARHI_LOG_ERROR("vulkan", "updateTexture: layer %u / mip %u out of range", layer, mipLevel);
        return;
    }
    const uint32_t mipWidth = slot->width >> mipLevel > 0 ? slot->width >> mipLevel : 1u;
    const uint32_t mipHeight = slot->height >> mipLevel > 0 ? slot->height >> mipLevel : 1u;
    const uint64_t tightRowPitch = (uint64_t)mipWidth * pixelSize;
    const uint64_t rowPitch = rowPitchBytes == 0 ? tightRowPitch : rowPitchBytes;
    if (rowPitch < tightRowPitch) {
        ARHI_LOG_ERROR("vulkan", "updateTexture: row pitch %llu is smaller than tight row pitch %llu",
                       (unsigned long long)rowPitch, (unsigned long long)tightRowPitch);
        return;
    }

    const uint64_t stagingSize = tightRowPitch * (uint64_t)mipHeight;
    VkBuffer staging = VK_NULL_HANDLE;
    vk_allocation stagingAllocation;
    void* stagingMapped = NULL;
    if (!create_vk_buffer(device, stagingSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0,
                          &staging, &stagingAllocation, &stagingMapped)) {
        ARHI_LOG_ERROR("vulkan", "updateTexture: failed to allocate staging buffer");
        return;
    }
    const uint8_t* source = (const uint8_t*)data;
    uint8_t* destination = (uint8_t*)stagingMapped;
    for (uint32_t y = 0; y < mipHeight; ++y) {
        memcpy(destination + (size_t)y * tightRowPitch, source + (size_t)y * rowPitch, (size_t)tightRowPitch);
    }

    vk_texture_upload_context ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.device = device;
    ctx.texture = slot;
    ctx.staging = staging;
    ctx.width = mipWidth;
    ctx.height = mipHeight;
    ctx.mipLevel = mipLevel;
    ctx.layer = layer;
    ctx.finalLayout =
        arhi_has_flag(slot->usage, ARHI_TEXTURE_USAGE_SAMPLED) ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                                               : VK_IMAGE_LAYOUT_GENERAL;
    submit_immediate(device, record_texture_upload, &ctx);
    destroy_vk_buffer(device, staging, stagingAllocation);
}

static void vk_update_texture(vk_device* device, ArhiTexture texture, const void* data, uint64_t rowPitchBytes)
{
    vk_update_texture_layer(device, texture, 0, 0, data, rowPitchBytes);
}

static ArhiTextureView vk_create_texture_view(vk_device* device, ArhiTexture texture)
{
    vk_texture_slot* textureSlotPtr = texture_slot(device, texture);
    if (textureSlotPtr == NULL) {
        ARHI_LOG_ERROR("vulkan", "createTextureView: invalid texture");
        return ARHI_HANDLE_INVALID;
    }
    VkImageViewCreateInfo viewInfo;
    memset(&viewInfo, 0, sizeof(viewInfo));
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = textureSlotPtr->image;
    viewInfo.viewType = textureSlotPtr->arrayLayers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                                                        : VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = textureSlotPtr->vkFormat;
    viewInfo.subresourceRange.aspectMask =
        textureSlotPtr->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = textureSlotPtr->mipLevels > 0 ? textureSlotPtr->mipLevels : 1u;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = textureSlotPtr->arrayLayers > 0 ? textureSlotPtr->arrayLayers : 1u;

    VkImageView view = VK_NULL_HANDLE;
    VkResult result = vkCreateImageView(device->deviceHandle, &viewInfo, NULL, &view);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateImageView failed (VkResult %d)", (int)result);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->textureViews, sizeof(vk_texture_view_slot));
    vk_texture_view_slot* slot = ARHI_SLOT_GET(device->textureViews, vk_texture_view_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createTextureView: failed to allocate a texture view slot");
        vkDestroyImageView(device->deviceHandle, view, NULL);
        return ARHI_HANDLE_INVALID;
    }
    slot->view = view;
    slot->texture = texture;
    return id;
}

static void vk_destroy_texture_view(vk_device* device, ArhiTextureView view)
{
    vk_texture_view_slot* slot = ARHI_SLOT_GET(device->textureViews, vk_texture_view_slot, view);
    if (slot == NULL) {
        return;
    }
    if (slot->view != VK_NULL_HANDLE) {
        vkDestroyImageView(device->deviceHandle, slot->view, NULL);
    }
    slot->alive = false;
    slot->view = VK_NULL_HANDLE;
}

// ---------------------------------------------------------------------------
// Samplers
// ---------------------------------------------------------------------------

static ArhiSampler vk_create_sampler(vk_device* device, const ArhiSamplerDesc* desc)
{
    VkSamplerCreateInfo samplerInfo;
    memset(&samplerInfo, 0, sizeof(samplerInfo));
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    const VkFilter filter = desc->linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    samplerInfo.magFilter = filter;
    samplerInfo.minFilter = filter;
    samplerInfo.mipmapMode =
        desc->linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    const VkSamplerAddressMode addressMode =
        desc->repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeU = addressMode;
    samplerInfo.addressModeV = addressMode;
    samplerInfo.addressModeW = addressMode;
    samplerInfo.maxLod = VK_LOD_CLAMP_NONE;

    VkSampler sampler = VK_NULL_HANDLE;
    VkResult result = vkCreateSampler(device->deviceHandle, &samplerInfo, NULL, &sampler);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateSampler failed (VkResult %d)", (int)result);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->samplers, sizeof(vk_sampler_slot));
    vk_sampler_slot* slot = ARHI_SLOT_GET(device->samplers, vk_sampler_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createSampler: failed to allocate a sampler slot");
        vkDestroySampler(device->deviceHandle, sampler, NULL);
        return ARHI_HANDLE_INVALID;
    }
    slot->sampler = sampler;
    return id;
}

static void vk_destroy_sampler(vk_device* device, ArhiSampler sampler)
{
    vk_sampler_slot* slot = ARHI_SLOT_GET(device->samplers, vk_sampler_slot, sampler);
    if (slot == NULL) {
        return;
    }
    if (slot->sampler != VK_NULL_HANDLE) {
        vkDestroySampler(device->deviceHandle, slot->sampler, NULL);
    }
    slot->alive = false;
    slot->sampler = VK_NULL_HANDLE;
}

// ---------------------------------------------------------------------------
// Shaders
// ---------------------------------------------------------------------------

static ArhiShaderModule vk_create_shader_module(vk_device* device, const ArhiShaderModuleDesc* desc)
{
    if (desc->format != ARHI_SHADER_FORMAT_SPIRV) {
        ARHI_LOG_ERROR("vulkan", "createShaderModule: Vulkan requires ShaderFormat::SPIRV bytecode");
        return ARHI_HANDLE_INVALID;
    }
    if (desc->bytecode == NULL || desc->bytecodeSize == 0 || (desc->bytecodeSize % 4) != 0) {
        ARHI_LOG_ERROR("vulkan", "createShaderModule: SPIR-V bytecode size must be non-zero and 4-byte aligned");
        return ARHI_HANDLE_INVALID;
    }
    // Copy into a suitably aligned uint32_t buffer (mirrors the C++ vector copy).
    uint32_t* words = malloc(desc->bytecodeSize);
    if (words == NULL) {
        ARHI_LOG_ERROR("vulkan", "createShaderModule: out of memory");
        return ARHI_HANDLE_INVALID;
    }
    memcpy(words, desc->bytecode, desc->bytecodeSize);

    VkShaderModuleCreateInfo moduleInfo;
    memset(&moduleInfo, 0, sizeof(moduleInfo));
    moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    moduleInfo.codeSize = desc->bytecodeSize;
    moduleInfo.pCode = words;
    VkShaderModule module = VK_NULL_HANDLE;
    VkResult result = vkCreateShaderModule(device->deviceHandle, &moduleInfo, NULL, &module);
    free(words);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateShaderModule failed (VkResult %d)", (int)result);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->shaderModules, sizeof(vk_shader_module_slot));
    vk_shader_module_slot* slot = ARHI_SLOT_GET(device->shaderModules, vk_shader_module_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createShaderModule: failed to allocate a shader module slot");
        vkDestroyShaderModule(device->deviceHandle, module, NULL);
        return ARHI_HANDLE_INVALID;
    }
    slot->module = module;
    slot->stage = desc->stage;
    slot->entryPoint = arhi_dup_string(desc->entryPoint != NULL ? desc->entryPoint : "main");
    if (slot->entryPoint == NULL) {
        ARHI_LOG_ERROR("vulkan", "createShaderModule: out of memory");
        vkDestroyShaderModule(device->deviceHandle, module, NULL);
        slot->alive = false;
        return ARHI_HANDLE_INVALID;
    }
    return id;
}

static void vk_destroy_shader_module(vk_device* device, ArhiShaderModule shader)
{
    vk_shader_module_slot* slot = ARHI_SLOT_GET(device->shaderModules, vk_shader_module_slot, shader);
    if (slot == NULL) {
        return;
    }
    if (slot->module != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device->deviceHandle, slot->module, NULL);
    }
    free(slot->entryPoint);
    slot->alive = false;
    slot->module = VK_NULL_HANDLE;
    slot->entryPoint = NULL;
}

// ---------------------------------------------------------------------------
// Bind group layouts and pipeline layouts
// ---------------------------------------------------------------------------

static ArhiBindGroupLayout vk_create_bind_group_layout(vk_device* device, const ArhiBindGroupLayoutDesc* desc)
{
    VkDescriptorSetLayoutBinding* bindings =
        desc->entryCount == 0 ? NULL : malloc((size_t)desc->entryCount * sizeof(*bindings));
    if (desc->entryCount != 0 && bindings == NULL) {
        ARHI_LOG_ERROR("vulkan", "createBindGroupLayout: out of memory");
        return ARHI_HANDLE_INVALID;
    }
    for (uint32_t i = 0; i < desc->entryCount; ++i) {
        const ArhiBindGroupLayoutEntry* entry = &desc->entries[i];
        if (entry->type == ARHI_BINDING_TYPE_ACCELERATION_STRUCTURE && !device->hasRayTracing) {
            ARHI_LOG_ERROR("vulkan",
                           "createBindGroupLayout: acceleration structures are not supported on this Vulkan device");
            free(bindings);
            return ARHI_HANDLE_INVALID;
        }
        memset(&bindings[i], 0, sizeof(bindings[i]));
        bindings[i].binding = entry->binding;
        bindings[i].descriptorType = to_vk_descriptor_type(entry->type);
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = visibility_to_vk(entry->visibility);
    }

    VkDescriptorSetLayoutCreateInfo layoutInfo;
    memset(&layoutInfo, 0, sizeof(layoutInfo));
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = desc->entryCount;
    layoutInfo.pBindings = bindings;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkResult result = vkCreateDescriptorSetLayout(device->deviceHandle, &layoutInfo, NULL, &layout);
    free(bindings);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateDescriptorSetLayout failed (VkResult %d)", (int)result);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->bindGroupLayouts, sizeof(vk_bind_group_layout_slot));
    vk_bind_group_layout_slot* slot = ARHI_SLOT_GET(device->bindGroupLayouts, vk_bind_group_layout_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createBindGroupLayout: failed to allocate a layout slot");
        vkDestroyDescriptorSetLayout(device->deviceHandle, layout, NULL);
        return ARHI_HANDLE_INVALID;
    }
    slot->layout = layout;
    if (desc->entryCount != 0) {
        slot->entries = malloc((size_t)desc->entryCount * sizeof(*slot->entries));
        if (slot->entries == NULL) {
            ARHI_LOG_ERROR("vulkan", "createBindGroupLayout: out of memory");
            vkDestroyDescriptorSetLayout(device->deviceHandle, layout, NULL);
            slot->alive = false;
            return ARHI_HANDLE_INVALID;
        }
        memcpy(slot->entries, desc->entries, (size_t)desc->entryCount * sizeof(*slot->entries));
        slot->entryCount = desc->entryCount;
    }
    return id;
}

static void vk_destroy_bind_group_layout(vk_device* device, ArhiBindGroupLayout layout)
{
    vk_bind_group_layout_slot* slot = ARHI_SLOT_GET(device->bindGroupLayouts, vk_bind_group_layout_slot, layout);
    if (slot == NULL) {
        return;
    }
    if (slot->layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device->deviceHandle, slot->layout, NULL);
    }
    free(slot->entries);
    slot->alive = false;
    slot->layout = VK_NULL_HANDLE;
    slot->entries = NULL;
    slot->entryCount = 0;
}

static ArhiPipelineLayout vk_create_pipeline_layout(vk_device* device, const ArhiPipelineLayoutDesc* desc)
{
    VkDescriptorSetLayout* setLayouts =
        desc->bindGroupLayoutCount == 0 ? NULL
                                        : malloc((size_t)desc->bindGroupLayoutCount * sizeof(*setLayouts));
    if (desc->bindGroupLayoutCount != 0 && setLayouts == NULL) {
        ARHI_LOG_ERROR("vulkan", "createPipelineLayout: out of memory");
        return ARHI_HANDLE_INVALID;
    }
    bool valid = true;
    for (uint32_t i = 0; i < desc->bindGroupLayoutCount; ++i) {
        vk_bind_group_layout_slot* slot =
            ARHI_SLOT_GET(device->bindGroupLayouts, vk_bind_group_layout_slot, desc->bindGroupLayouts[i]);
        if (slot == NULL) {
            ARHI_LOG_ERROR("vulkan", "createPipelineLayout: invalid bind group layout");
            valid = false;
            break;
        }
        setLayouts[i] = slot->layout;
    }
    if (!valid) {
        free(setLayouts);
        return ARHI_HANDLE_INVALID;
    }

    VkPipelineLayoutCreateInfo layoutInfo;
    memset(&layoutInfo, 0, sizeof(layoutInfo));
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = desc->bindGroupLayoutCount;
    layoutInfo.pSetLayouts = setLayouts;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkResult result = vkCreatePipelineLayout(device->deviceHandle, &layoutInfo, NULL, &layout);
    free(setLayouts);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreatePipelineLayout failed (VkResult %d)", (int)result);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->pipelineLayouts, sizeof(vk_pipeline_layout_slot));
    vk_pipeline_layout_slot* slot = ARHI_SLOT_GET(device->pipelineLayouts, vk_pipeline_layout_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createPipelineLayout: failed to allocate a layout slot");
        vkDestroyPipelineLayout(device->deviceHandle, layout, NULL);
        return ARHI_HANDLE_INVALID;
    }
    slot->layout = layout;
    return id;
}

static void vk_destroy_pipeline_layout(vk_device* device, ArhiPipelineLayout layout)
{
    vk_pipeline_layout_slot* slot = ARHI_SLOT_GET(device->pipelineLayouts, vk_pipeline_layout_slot, layout);
    if (slot == NULL) {
        return;
    }
    if (slot->layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device->deviceHandle, slot->layout, NULL);
    }
    slot->alive = false;
    slot->layout = VK_NULL_HANDLE;
}

// ---------------------------------------------------------------------------
// Pipelines
// ---------------------------------------------------------------------------

static ArhiPipeline vk_create_render_pipeline(vk_device* device, const ArhiRenderPipelineDesc* desc)
{
    vk_shader_module_slot* vertexShader = ARHI_SLOT_GET(device->shaderModules, vk_shader_module_slot, desc->vertexShader);
    vk_shader_module_slot* fragmentShader =
        ARHI_SLOT_GET(device->shaderModules, vk_shader_module_slot, desc->fragmentShader);
    vk_pipeline_layout_slot* layoutSlot = ARHI_SLOT_GET(device->pipelineLayouts, vk_pipeline_layout_slot, desc->layout);
    if (vertexShader == NULL || fragmentShader == NULL || layoutSlot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createRenderPipeline: invalid shader module or pipeline layout");
        return ARHI_HANDLE_INVALID;
    }

    VkPipelineShaderStageCreateInfo stages[2];
    memset(stages, 0, sizeof(stages));
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = to_vk_shader_stage(vertexShader->stage);
    stages[0].module = vertexShader->module;
    stages[0].pName = vertexShader->entryPoint;
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = to_vk_shader_stage(fragmentShader->stage);
    stages[1].module = fragmentShader->module;
    stages[1].pName = fragmentShader->entryPoint;

    // Count the vertex inputs, then build binding/attribute description arrays.
    uint32_t attributeCount = 0;
    for (uint32_t binding = 0; binding < desc->vertexBufferCount; ++binding) {
        attributeCount += desc->vertexBuffers[binding].attributeCount;
    }
    VkVertexInputBindingDescription* vertexBindings =
        desc->vertexBufferCount == 0 ? NULL : malloc((size_t)desc->vertexBufferCount * sizeof(*vertexBindings));
    VkVertexInputAttributeDescription* vertexAttributes =
        attributeCount == 0 ? NULL : malloc((size_t)attributeCount * sizeof(*vertexAttributes));
    if ((desc->vertexBufferCount != 0 && vertexBindings == NULL) ||
        (attributeCount != 0 && vertexAttributes == NULL)) {
        ARHI_LOG_ERROR("vulkan", "createRenderPipeline: out of memory");
        free(vertexBindings);
        free(vertexAttributes);
        return ARHI_HANDLE_INVALID;
    }
    uint32_t attributeIndex = 0;
    for (uint32_t binding = 0; binding < desc->vertexBufferCount; ++binding) {
        const ArhiVertexBufferLayout* inputLayout = &desc->vertexBuffers[binding];
        memset(&vertexBindings[binding], 0, sizeof(vertexBindings[binding]));
        vertexBindings[binding].binding = binding;
        vertexBindings[binding].stride = inputLayout->stride;
        vertexBindings[binding].inputRate = inputLayout->stepMode == ARHI_VERTEX_STEP_MODE_INSTANCE
                                                ? VK_VERTEX_INPUT_RATE_INSTANCE
                                                : VK_VERTEX_INPUT_RATE_VERTEX;
        for (uint32_t a = 0; a < inputLayout->attributeCount; ++a) {
            const ArhiVertexAttribute* attribute = &inputLayout->attributes[a];
            memset(&vertexAttributes[attributeIndex], 0, sizeof(vertexAttributes[attributeIndex]));
            vertexAttributes[attributeIndex].location = attribute->location;
            vertexAttributes[attributeIndex].binding = binding;
            vertexAttributes[attributeIndex].format = vertex_format_to_vk(attribute->format);
            vertexAttributes[attributeIndex].offset = attribute->offset;
            ++attributeIndex;
        }
    }

    VkPipelineVertexInputStateCreateInfo vertexInput;
    memset(&vertexInput, 0, sizeof(vertexInput));
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = desc->vertexBufferCount;
    vertexInput.pVertexBindingDescriptions = vertexBindings;
    vertexInput.vertexAttributeDescriptionCount = attributeCount;
    vertexInput.pVertexAttributeDescriptions = vertexAttributes;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly;
    memset(&inputAssembly, 0, sizeof(inputAssembly));
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = to_vk_topology(desc->topology);
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    VkPipelineViewportStateCreateInfo viewportState;
    memset(&viewportState, 0, sizeof(viewportState));
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterization;
    memset(&rasterization, 0, sizeof(rasterization));
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.depthClampEnable = VK_FALSE;
    rasterization.rasterizerDiscardEnable = VK_FALSE;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = to_vk_cull_mode(desc->cullMode);
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.depthBiasEnable = VK_FALSE;
    rasterization.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample;
    memset(&multisample, 0, sizeof(multisample));
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState blendAttachment;
    memset(&blendAttachment, 0, sizeof(blendAttachment));
    blendAttachment.blendEnable = desc->colorTarget.blend ? VK_TRUE : VK_FALSE;
    blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
    blendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo colorBlend;
    memset(&colorBlend, 0, sizeof(colorBlend));
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.logicOpEnable = VK_FALSE;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &blendAttachment;

    const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamicState;
    memset(&dynamicState, 0, sizeof(dynamicState));
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkPipelineDepthStencilStateCreateInfo depthStencil;
    memset(&depthStencil, 0, sizeof(depthStencil));
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = desc->depthTest ? VK_TRUE : VK_FALSE;
    depthStencil.depthWriteEnable = desc->depthWrite ? VK_TRUE : VK_FALSE;
    depthStencil.depthCompareOp = to_vk_compare_op(desc->depthCompare);
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;
    depthStencil.front.compareOp = VK_COMPARE_OP_ALWAYS;
    depthStencil.back.compareOp = VK_COMPARE_OP_ALWAYS;

    const VkFormat targetFormat = to_vk_format(desc->colorTarget.format);
    const VkFormat depthFormat = to_vk_format(desc->depthFormat);
    VkPipelineRenderingCreateInfo renderingInfo;
    memset(&renderingInfo, 0, sizeof(renderingInfo));
    renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    renderingInfo.colorAttachmentCount = 1;
    renderingInfo.pColorAttachmentFormats = &targetFormat;
    if (desc->depthFormat != ARHI_FORMAT_UNDEFINED) {
        renderingInfo.depthAttachmentFormat = depthFormat;
    }

    VkGraphicsPipelineCreateInfo pipelineInfo;
    memset(&pipelineInfo, 0, sizeof(pipelineInfo));
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.pNext = &renderingInfo;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterization;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlend;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = layoutSlot->layout;
    pipelineInfo.renderPass = VK_NULL_HANDLE;
    pipelineInfo.subpass = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult result = vkCreateGraphicsPipelines(device->deviceHandle, VK_NULL_HANDLE, 1, &pipelineInfo, NULL, &pipeline);
    free(vertexBindings);
    free(vertexAttributes);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateGraphicsPipelines failed (VkResult %d)", (int)result);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->pipelines, sizeof(vk_pipeline_slot));
    vk_pipeline_slot* slot = ARHI_SLOT_GET(device->pipelines, vk_pipeline_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createRenderPipeline: failed to allocate a pipeline slot");
        vkDestroyPipeline(device->deviceHandle, pipeline, NULL);
        return ARHI_HANDLE_INVALID;
    }
    slot->pipeline = pipeline;
    slot->layout = layoutSlot->layout;
    slot->bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    return id;
}

static ArhiPipeline vk_create_compute_pipeline(vk_device* device, const ArhiComputePipelineDesc* desc)
{
    vk_shader_module_slot* shader = ARHI_SLOT_GET(device->shaderModules, vk_shader_module_slot, desc->shader);
    vk_pipeline_layout_slot* layoutSlot = ARHI_SLOT_GET(device->pipelineLayouts, vk_pipeline_layout_slot, desc->layout);
    if (shader == NULL || layoutSlot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createComputePipeline: invalid shader module or pipeline layout");
        return ARHI_HANDLE_INVALID;
    }
    VkPipelineShaderStageCreateInfo stage;
    memset(&stage, 0, sizeof(stage));
    stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stage.stage = to_vk_shader_stage(shader->stage);
    stage.module = shader->module;
    stage.pName = shader->entryPoint;

    VkComputePipelineCreateInfo pipelineInfo;
    memset(&pipelineInfo, 0, sizeof(pipelineInfo));
    pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipelineInfo.stage = stage;
    pipelineInfo.layout = layoutSlot->layout;

    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult result = vkCreateComputePipelines(device->deviceHandle, VK_NULL_HANDLE, 1, &pipelineInfo, NULL, &pipeline);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateComputePipelines failed (VkResult %d)", (int)result);
        return ARHI_HANDLE_INVALID;
    }
    const uint32_t id = arhi_slot_array_acquire(&device->pipelines, sizeof(vk_pipeline_slot));
    vk_pipeline_slot* slot = ARHI_SLOT_GET(device->pipelines, vk_pipeline_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createComputePipeline: failed to allocate a pipeline slot");
        vkDestroyPipeline(device->deviceHandle, pipeline, NULL);
        return ARHI_HANDLE_INVALID;
    }
    slot->pipeline = pipeline;
    slot->layout = layoutSlot->layout;
    slot->bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
    return id;
}

static void vk_destroy_pipeline(vk_device* device, ArhiPipeline pipeline)
{
    vk_pipeline_slot* slot = ARHI_SLOT_GET(device->pipelines, vk_pipeline_slot, pipeline);
    if (slot == NULL) {
        return;
    }
    if (slot->pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device->deviceHandle, slot->pipeline, NULL);
    }
    slot->alive = false;
    slot->pipeline = VK_NULL_HANDLE;
}

// ---------------------------------------------------------------------------
// Bind groups
// ---------------------------------------------------------------------------

static ArhiBindGroup vk_create_bind_group(vk_device* device, const ArhiBindGroupDesc* desc)
{
    vk_bind_group_layout_slot* layoutSlot =
        ARHI_SLOT_GET(device->bindGroupLayouts, vk_bind_group_layout_slot, desc->layout);
    if (layoutSlot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createBindGroup: invalid bind group layout");
        return ARHI_HANDLE_INVALID;
    }

    uint32_t typeCounts[7];
    memset(typeCounts, 0, sizeof(typeCounts));
    for (uint32_t i = 0; i < layoutSlot->entryCount; ++i) {
        const ArhiBindingType type = layoutSlot->entries[i].type;
        if ((size_t)type < 7) {
            ++typeCounts[type];
        }
    }
    VkDescriptorPoolSize poolSizes[7];
    uint32_t poolSizeCount = 0;
    for (uint32_t i = 0; i < layoutSlot->entryCount; ++i) {
        const VkDescriptorType type = to_vk_descriptor_type(layoutSlot->entries[i].type);
        bool alreadyAdded = false;
        for (uint32_t p = 0; p < poolSizeCount; ++p) {
            if (poolSizes[p].type == type) {
                alreadyAdded = true;
                break;
            }
        }
        if (!alreadyAdded) {
            poolSizes[poolSizeCount].type = type;
            poolSizes[poolSizeCount].descriptorCount = typeCounts[(size_t)layoutSlot->entries[i].type];
            ++poolSizeCount;
        }
    }
    if (poolSizeCount == 0) {
        poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        poolSizes[0].descriptorCount = 1;
        poolSizeCount = 1;
    }

    VkDescriptorPoolCreateInfo poolInfo;
    memset(&poolInfo, 0, sizeof(poolInfo));
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = poolSizeCount;
    poolInfo.pPoolSizes = poolSizes;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(device->deviceHandle, &poolInfo, NULL, &pool) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "createBindGroup: failed to create descriptor pool");
        return ARHI_HANDLE_INVALID;
    }

    VkDescriptorSetAllocateInfo allocateInfo;
    memset(&allocateInfo, 0, sizeof(allocateInfo));
    allocateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocateInfo.descriptorPool = pool;
    allocateInfo.descriptorSetCount = 1;
    allocateInfo.pSetLayouts = &layoutSlot->layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(device->deviceHandle, &allocateInfo, &set) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "createBindGroup: failed to allocate descriptor set");
        vkDestroyDescriptorPool(device->deviceHandle, pool, NULL);
        return ARHI_HANDLE_INVALID;
    }

    const size_t entryCount = desc->entryCount;
    VkDescriptorBufferInfo* bufferInfos =
        entryCount == 0 ? NULL : calloc(entryCount, sizeof(*bufferInfos));
    VkDescriptorImageInfo* imageInfos =
        entryCount == 0 ? NULL : calloc(entryCount, sizeof(*imageInfos));
    VkWriteDescriptorSetAccelerationStructureKHR* accelerationInfos =
        entryCount == 0 ? NULL : calloc(entryCount, sizeof(*accelerationInfos));
    VkWriteDescriptorSet* writes = entryCount == 0 ? NULL : calloc(entryCount, sizeof(*writes));
    vk_bind_group_resource* resources =
        entryCount == 0 ? NULL : malloc((entryCount ? entryCount : 1) * sizeof(*resources));
    if ((entryCount != 0 && (bufferInfos == NULL || imageInfos == NULL || accelerationInfos == NULL ||
                             writes == NULL || resources == NULL))) {
        ARHI_LOG_ERROR("vulkan", "createBindGroup: out of memory");
        free(bufferInfos);
        free(imageInfos);
        free(accelerationInfos);
        free(writes);
        free(resources);
        vkDestroyDescriptorPool(device->deviceHandle, pool, NULL);
        return ARHI_HANDLE_INVALID;
    }
    uint32_t resourceCount = 0;

    bool valid = true;
    for (size_t i = 0; i < entryCount; ++i) {
        const ArhiBindGroupEntry* entry = &desc->entries[i];
        const ArhiBindGroupLayoutEntry* layoutEntry = NULL;
        for (uint32_t c = 0; c < layoutSlot->entryCount; ++c) {
            if (layoutSlot->entries[c].binding == entry->binding) {
                layoutEntry = &layoutSlot->entries[c];
                break;
            }
        }
        if (layoutEntry == NULL) {
            ARHI_LOG_ERROR("vulkan", "createBindGroup: binding %u not present in layout", entry->binding);
            valid = false;
            break;
        }

        vk_bind_group_resource resource;
        memset(&resource, 0, sizeof(resource));
        resource.binding = entry->binding;
        resource.type = layoutEntry->type;

        VkWriteDescriptorSet* write = &writes[i];
        write->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write->dstSet = set;
        write->dstBinding = entry->binding;
        write->dstArrayElement = 0;
        write->descriptorCount = 1;
        write->descriptorType = to_vk_descriptor_type(layoutEntry->type);

        switch (layoutEntry->type) {
        case ARHI_BINDING_TYPE_UNIFORM_BUFFER:
        case ARHI_BINDING_TYPE_STORAGE_BUFFER:
        case ARHI_BINDING_TYPE_READONLY_STORAGE_BUFFER: {
            vk_buffer_slot* bufferSlot = ARHI_SLOT_GET(device->buffers, vk_buffer_slot, entry->resource.buffer);
            if (bufferSlot == NULL) {
                ARHI_LOG_ERROR("vulkan", "createBindGroup: binding %u references an invalid buffer", entry->binding);
                valid = false;
                break;
            }
            const uint64_t offset = entry->resource.offset;
            const uint64_t range = entry->resource.size == 0 ? bufferSlot->size - offset : entry->resource.size;
            if (offset > bufferSlot->size || range == 0 || range > bufferSlot->size - offset) {
                ARHI_LOG_ERROR("vulkan", "createBindGroup: binding %u range is out of bounds", entry->binding);
                valid = false;
                break;
            }
            bufferInfos[i].buffer = bufferSlot->buffer;
            bufferInfos[i].offset = offset;
            bufferInfos[i].range = range;
            write->pBufferInfo = &bufferInfos[i];
            resource.buffer = entry->resource.buffer;
            resource.offset = offset;
            resource.size = range;
            break;
        }
        case ARHI_BINDING_TYPE_SAMPLED_TEXTURE: {
            vk_texture_view_slot* view = view_slot(device, entry->resource.textureView);
            if (view == NULL) {
                ARHI_LOG_ERROR("vulkan", "createBindGroup: binding %u references an invalid texture view",
                               entry->binding);
                valid = false;
                break;
            }
            imageInfos[i].sampler = VK_NULL_HANDLE;
            imageInfos[i].imageView = view->view;
            imageInfos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            write->pImageInfo = &imageInfos[i];
            resource.texture = view->texture;
            break;
        }
        case ARHI_BINDING_TYPE_SAMPLER: {
            vk_sampler_slot* sampler = ARHI_SLOT_GET(device->samplers, vk_sampler_slot, entry->resource.sampler);
            if (sampler == NULL) {
                ARHI_LOG_ERROR("vulkan", "createBindGroup: binding %u references an invalid sampler", entry->binding);
                valid = false;
                break;
            }
            imageInfos[i].sampler = sampler->sampler;
            imageInfos[i].imageView = VK_NULL_HANDLE;
            write->pImageInfo = &imageInfos[i];
            break;
        }
        case ARHI_BINDING_TYPE_STORAGE_TEXTURE: {
            vk_texture_view_slot* view = view_slot(device, entry->resource.textureView);
            if (view == NULL) {
                ARHI_LOG_ERROR("vulkan", "createBindGroup: binding %u references an invalid texture view",
                               entry->binding);
                valid = false;
                break;
            }
            imageInfos[i].sampler = VK_NULL_HANDLE;
            imageInfos[i].imageView = view->view;
            imageInfos[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            write->pImageInfo = &imageInfos[i];
            resource.texture = view->texture;
            break;
        }
        case ARHI_BINDING_TYPE_ACCELERATION_STRUCTURE: {
            vk_acceleration_structure_slot* asSlot =
                ARHI_SLOT_GET(device->accelerationStructures, vk_acceleration_structure_slot,
                              entry->resource.accelerationStructure);
            if (asSlot == NULL) {
                ARHI_LOG_ERROR("vulkan",
                               "createBindGroup: binding %u references an invalid acceleration structure",
                               entry->binding);
                valid = false;
                break;
            }
            accelerationInfos[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
            accelerationInfos[i].accelerationStructureCount = 1;
            accelerationInfos[i].pAccelerationStructures = &asSlot->handle;
            write->pNext = &accelerationInfos[i];
            break;
        }
        default:
            valid = false;
            break;
        }
        if (!valid) {
            break;
        }
        resources[resourceCount++] = resource;
    }

    if (!valid) {
        vkDestroyDescriptorPool(device->deviceHandle, pool, NULL);
        free(bufferInfos);
        free(imageInfos);
        free(accelerationInfos);
        free(writes);
        free(resources);
        return ARHI_HANDLE_INVALID;
    }

    vkUpdateDescriptorSets(device->deviceHandle, (uint32_t)entryCount, writes, 0, NULL);
    free(bufferInfos);
    free(imageInfos);
    free(accelerationInfos);
    free(writes);

    const uint32_t id = arhi_slot_array_acquire(&device->bindGroups, sizeof(vk_bind_group_slot));
    vk_bind_group_slot* slot = ARHI_SLOT_GET(device->bindGroups, vk_bind_group_slot, id);
    if (slot == NULL) {
        // The descriptor set is owned by the pool and dies with it.
        ARHI_LOG_ERROR("vulkan", "createBindGroup: failed to allocate a bind group slot");
        vkDestroyDescriptorPool(device->deviceHandle, pool, NULL);
        free(resources);
        return ARHI_HANDLE_INVALID;
    }
    slot->set = set;
    slot->pool = pool;
    slot->resources = resources;
    slot->resourceCount = resourceCount;
    return id;
}

static void vk_destroy_bind_group(vk_device* device, ArhiBindGroup bindGroup)
{
    vk_bind_group_slot* slot = ARHI_SLOT_GET(device->bindGroups, vk_bind_group_slot, bindGroup);
    if (slot == NULL) {
        return;
    }
    if (slot->pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device->deviceHandle, slot->pool, NULL);
    }
    free(slot->resources);
    slot->alive = false;
    slot->pool = VK_NULL_HANDLE;
    slot->set = VK_NULL_HANDLE;
    slot->resources = NULL;
    slot->resourceCount = 0;
}

// ---------------------------------------------------------------------------
// Acceleration structures
// ---------------------------------------------------------------------------

static ArhiAccelerationStructure vk_create_bottom_level_acceleration_structure(
    vk_device* device, const ArhiBottomLevelAccelerationStructureDesc* desc)
{
    if (!device->hasRayTracing) {
        ARHI_LOG_ERROR("vulkan",
                       "ray tracing is not supported on this Vulkan device (createBottomLevelAccelerationStructure)");
        return ARHI_HANDLE_INVALID;
    }
    if (desc->geometryCount == 0) {
        ARHI_LOG_ERROR("vulkan", "createBottomLevelAccelerationStructure: no geometries provided");
        return ARHI_HANDLE_INVALID;
    }

    VkAccelerationStructureGeometryKHR* geometries =
        malloc((size_t)desc->geometryCount * sizeof(*geometries));
    uint32_t* primitiveCounts = malloc((size_t)desc->geometryCount * sizeof(*primitiveCounts));
    VkAccelerationStructureBuildRangeInfoKHR* ranges =
        malloc((size_t)desc->geometryCount * sizeof(*ranges));
    if (geometries == NULL || primitiveCounts == NULL || ranges == NULL) {
        ARHI_LOG_ERROR("vulkan", "createBottomLevelAccelerationStructure: out of memory");
        free(geometries);
        free(primitiveCounts);
        free(ranges);
        return ARHI_HANDLE_INVALID;
    }

    bool valid = true;
    for (uint32_t g = 0; g < desc->geometryCount; ++g) {
        const ArhiAccelerationStructureGeometry* geometry = &desc->geometries[g];
        vk_buffer_slot* vertexBuffer = ARHI_SLOT_GET(device->buffers, vk_buffer_slot, geometry->vertexBuffer);
        vk_buffer_slot* indexBuffer = ARHI_SLOT_GET(device->buffers, vk_buffer_slot, geometry->indexBuffer);
        if (vertexBuffer == NULL || indexBuffer == NULL) {
            ARHI_LOG_ERROR("vulkan", "createBottomLevelAccelerationStructure: invalid vertex or index buffer");
            valid = false;
            break;
        }
        if (geometry->vertexFormat != ARHI_VERTEX_FORMAT_FLOAT3) {
            ARHI_LOG_ERROR("vulkan", "createBottomLevelAccelerationStructure: only Float3 vertices are supported");
            valid = false;
            break;
        }
        if (geometry->indexCount < 3 || geometry->vertexCount == 0 || geometry->vertexStride < 12) {
            ARHI_LOG_ERROR("vulkan", "createBottomLevelAccelerationStructure: invalid triangle geometry");
            valid = false;
            break;
        }

        VkAccelerationStructureGeometryTrianglesDataKHR triangles;
        memset(&triangles, 0, sizeof(triangles));
        triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        triangles.vertexData.deviceAddress = buffer_address(device, vertexBuffer->buffer) + geometry->vertexBufferOffset;
        triangles.vertexStride = geometry->vertexStride;
        triangles.maxVertex = geometry->vertexCount - 1;
        triangles.indexType = geometry->indexFormat == ARHI_INDEX_FORMAT_U32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
        triangles.indexData.deviceAddress = buffer_address(device, indexBuffer->buffer) + geometry->indexBufferOffset;
        triangles.transformData.deviceAddress = 0;

        VkAccelerationStructureGeometryKHR vkGeometry;
        memset(&vkGeometry, 0, sizeof(vkGeometry));
        vkGeometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        vkGeometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        vkGeometry.flags = geometry->opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
        vkGeometry.geometry.triangles = triangles;
        geometries[g] = vkGeometry;

        const uint32_t primitiveCount = geometry->indexCount / 3;
        primitiveCounts[g] = primitiveCount;
        VkAccelerationStructureBuildRangeInfoKHR range;
        memset(&range, 0, sizeof(range));
        range.primitiveCount = primitiveCount;
        range.primitiveOffset = 0;
        range.firstVertex = 0;
        range.transformOffset = 0;
        ranges[g] = range;
    }
    if (!valid) {
        free(geometries);
        free(primitiveCounts);
        free(ranges);
        return ARHI_HANDLE_INVALID;
    }

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo;
    memset(&buildInfo, 0, sizeof(buildInfo));
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.geometryCount = desc->geometryCount;
    buildInfo.pGeometries = geometries;

    VkAccelerationStructureBuildSizesInfoKHR sizes;
    memset(&sizes, 0, sizeof(sizes));
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    device->getAccelerationStructureBuildSizes(device->deviceHandle, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &buildInfo, primitiveCounts, &sizes);

    VkBuffer asBuffer = VK_NULL_HANDLE;
    vk_allocation asAllocation;
    if (!create_vk_buffer(device, sizes.accelerationStructureSize,
                          VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                              VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                          0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &asBuffer, &asAllocation, NULL)) {
        ARHI_LOG_ERROR("vulkan", "createBottomLevelAccelerationStructure: failed to allocate AS buffer");
        free(geometries);
        free(primitiveCounts);
        free(ranges);
        return ARHI_HANDLE_INVALID;
    }

    VkAccelerationStructureCreateInfoKHR createInfo;
    memset(&createInfo, 0, sizeof(createInfo));
    createInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    createInfo.buffer = asBuffer;
    createInfo.offset = 0;
    createInfo.size = sizes.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    if (device->createAccelerationStructure(device->deviceHandle, &createInfo, NULL, &handle) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "createBottomLevelAccelerationStructure: vkCreateAccelerationStructureKHR failed");
        destroy_vk_buffer(device, asBuffer, asAllocation);
        free(geometries);
        free(primitiveCounts);
        free(ranges);
        return ARHI_HANDLE_INVALID;
    }

    const uint64_t scratchAlignment = max_u64(1, device->asProperties.minAccelerationStructureScratchOffsetAlignment);
    VkBuffer scratchBuffer = VK_NULL_HANDLE;
    vk_allocation scratchAllocation;
    if (!create_vk_buffer(device, sizes.buildScratchSize + scratchAlignment,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                          0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &scratchBuffer, &scratchAllocation, NULL)) {
        ARHI_LOG_ERROR("vulkan", "createBottomLevelAccelerationStructure: failed to allocate scratch buffer");
        device->destroyAccelerationStructure(device->deviceHandle, handle, NULL);
        destroy_vk_buffer(device, asBuffer, asAllocation);
        free(geometries);
        free(primitiveCounts);
        free(ranges);
        return ARHI_HANDLE_INVALID;
    }
    const VkDeviceAddress scratchAddress = align_up(buffer_address(device, scratchBuffer), scratchAlignment);

    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.dstAccelerationStructure = handle;
    buildInfo.scratchData.deviceAddress = scratchAddress;

    const VkAccelerationStructureBuildRangeInfoKHR* rangePointer = ranges;
    vk_as_build_context ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.device = device;
    ctx.buildInfo = buildInfo;
    ctx.pRanges = &rangePointer;
    submit_immediate(device, record_build_acceleration_structures, &ctx);

    destroy_vk_buffer(device, scratchBuffer, scratchAllocation);
    free(geometries);
    free(primitiveCounts);
    free(ranges);

    const uint32_t id = arhi_slot_array_acquire(&device->accelerationStructures,
                                                sizeof(vk_acceleration_structure_slot));
    vk_acceleration_structure_slot* slot =
        ARHI_SLOT_GET(device->accelerationStructures, vk_acceleration_structure_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan",
                       "createBottomLevelAccelerationStructure: failed to allocate an acceleration structure slot");
        device->destroyAccelerationStructure(device->deviceHandle, handle, NULL);
        destroy_vk_buffer(device, asBuffer, asAllocation);
        return ARHI_HANDLE_INVALID;
    }
    slot->handle = handle;
    slot->buffer = asBuffer;
    slot->allocation = asAllocation;
    slot->size = sizes.accelerationStructureSize;
    return id;
}

static ArhiAccelerationStructure vk_create_top_level_acceleration_structure(
    vk_device* device, const ArhiTopLevelAccelerationStructureDesc* desc)
{
    if (!device->hasRayTracing) {
        ARHI_LOG_ERROR("vulkan",
                       "ray tracing is not supported on this Vulkan device (createTopLevelAccelerationStructure)");
        return ARHI_HANDLE_INVALID;
    }
    if (desc->instanceCount == 0) {
        ARHI_LOG_ERROR("vulkan", "createTopLevelAccelerationStructure: no instances provided");
        return ARHI_HANDLE_INVALID;
    }

    VkAccelerationStructureInstanceKHR* instances =
        malloc((size_t)desc->instanceCount * sizeof(*instances));
    if (instances == NULL) {
        ARHI_LOG_ERROR("vulkan", "createTopLevelAccelerationStructure: out of memory");
        return ARHI_HANDLE_INVALID;
    }

    bool valid = true;
    for (uint32_t i = 0; i < desc->instanceCount; ++i) {
        const ArhiTopLevelInstance* instance = &desc->instances[i];
        vk_acceleration_structure_slot* blasSlot =
            ARHI_SLOT_GET(device->accelerationStructures, vk_acceleration_structure_slot, instance->blas);
        if (blasSlot == NULL) {
            ARHI_LOG_ERROR("vulkan", "createTopLevelAccelerationStructure: invalid bottom-level structure");
            valid = false;
            break;
        }
        VkAccelerationStructureInstanceKHR vkInstance;
        memset(&vkInstance, 0, sizeof(vkInstance));
        for (uint32_t row = 0; row < 3; ++row) {
            for (uint32_t col = 0; col < 4; ++col) {
                vkInstance.transform.matrix[row][col] = ARHI_MAT4_AT(instance->transform, col, row);
            }
        }
        vkInstance.instanceCustomIndex = instance->instanceCustomIndex & 0xFFFFFFu;
        vkInstance.mask = instance->mask & 0xFFu;
        vkInstance.instanceShaderBindingTableRecordOffset = instance->hitGroupIndex & 0xFFFFFFu;
        vkInstance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        vkInstance.accelerationStructureReference = acceleration_structure_address(device, instance->blas);
        instances[i] = vkInstance;
    }
    if (!valid) {
        free(instances);
        return ARHI_HANDLE_INVALID;
    }

    const uint64_t instanceBufferSize = (uint64_t)desc->instanceCount * sizeof(VkAccelerationStructureInstanceKHR);
    VkBuffer instanceBuffer = VK_NULL_HANDLE;
    vk_allocation instanceAllocation;
    void* instanceMapped = NULL;
    if (!create_vk_buffer(device, instanceBufferSize,
                          VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                              VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0,
                          &instanceBuffer, &instanceAllocation, &instanceMapped)) {
        ARHI_LOG_ERROR("vulkan", "createTopLevelAccelerationStructure: failed to allocate instance buffer");
        free(instances);
        return ARHI_HANDLE_INVALID;
    }
    memcpy(instanceMapped, instances, (size_t)instanceBufferSize);
    free(instances);

    VkAccelerationStructureGeometryInstancesDataKHR instancesData;
    memset(&instancesData, 0, sizeof(instancesData));
    instancesData.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    instancesData.arrayOfPointers = VK_FALSE;
    instancesData.data.deviceAddress = buffer_address(device, instanceBuffer);

    VkAccelerationStructureGeometryKHR geometry;
    memset(&geometry, 0, sizeof(geometry));
    geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances = instancesData;

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo;
    memset(&buildInfo, 0, sizeof(buildInfo));
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.geometryCount = 1;
    buildInfo.pGeometries = &geometry;

    const uint32_t primitiveCount = desc->instanceCount;
    VkAccelerationStructureBuildSizesInfoKHR sizes;
    memset(&sizes, 0, sizeof(sizes));
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    device->getAccelerationStructureBuildSizes(device->deviceHandle, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &buildInfo, &primitiveCount, &sizes);

    VkBuffer asBuffer = VK_NULL_HANDLE;
    vk_allocation asAllocation;
    if (!create_vk_buffer(device, sizes.accelerationStructureSize,
                          VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                              VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                          0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &asBuffer, &asAllocation, NULL)) {
        ARHI_LOG_ERROR("vulkan", "createTopLevelAccelerationStructure: failed to allocate AS buffer");
        destroy_vk_buffer(device, instanceBuffer, instanceAllocation);
        return ARHI_HANDLE_INVALID;
    }

    VkAccelerationStructureCreateInfoKHR createInfo;
    memset(&createInfo, 0, sizeof(createInfo));
    createInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    createInfo.buffer = asBuffer;
    createInfo.offset = 0;
    createInfo.size = sizes.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    if (device->createAccelerationStructure(device->deviceHandle, &createInfo, NULL, &handle) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "createTopLevelAccelerationStructure: vkCreateAccelerationStructureKHR failed");
        destroy_vk_buffer(device, asBuffer, asAllocation);
        destroy_vk_buffer(device, instanceBuffer, instanceAllocation);
        return ARHI_HANDLE_INVALID;
    }

    const uint64_t scratchAlignment = max_u64(1, device->asProperties.minAccelerationStructureScratchOffsetAlignment);
    VkBuffer scratchBuffer = VK_NULL_HANDLE;
    vk_allocation scratchAllocation;
    if (!create_vk_buffer(device, sizes.buildScratchSize + scratchAlignment,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                          0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &scratchBuffer, &scratchAllocation, NULL)) {
        ARHI_LOG_ERROR("vulkan", "createTopLevelAccelerationStructure: failed to allocate scratch buffer");
        device->destroyAccelerationStructure(device->deviceHandle, handle, NULL);
        destroy_vk_buffer(device, asBuffer, asAllocation);
        destroy_vk_buffer(device, instanceBuffer, instanceAllocation);
        return ARHI_HANDLE_INVALID;
    }

    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.dstAccelerationStructure = handle;
    buildInfo.scratchData.deviceAddress = align_up(buffer_address(device, scratchBuffer), scratchAlignment);

    VkAccelerationStructureBuildRangeInfoKHR range;
    memset(&range, 0, sizeof(range));
    range.primitiveCount = primitiveCount;
    range.primitiveOffset = 0;
    range.firstVertex = 0;
    range.transformOffset = 0;
    const VkAccelerationStructureBuildRangeInfoKHR* rangePointer = &range;
    vk_as_build_context ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.device = device;
    ctx.buildInfo = buildInfo;
    ctx.pRanges = &rangePointer;
    submit_immediate(device, record_build_acceleration_structures, &ctx);

    destroy_vk_buffer(device, scratchBuffer, scratchAllocation);
    destroy_vk_buffer(device, instanceBuffer, instanceAllocation);

    const uint32_t id = arhi_slot_array_acquire(&device->accelerationStructures,
                                                sizeof(vk_acceleration_structure_slot));
    vk_acceleration_structure_slot* slot =
        ARHI_SLOT_GET(device->accelerationStructures, vk_acceleration_structure_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan",
                       "createTopLevelAccelerationStructure: failed to allocate an acceleration structure slot");
        device->destroyAccelerationStructure(device->deviceHandle, handle, NULL);
        destroy_vk_buffer(device, asBuffer, asAllocation);
        return ARHI_HANDLE_INVALID;
    }
    slot->handle = handle;
    slot->buffer = asBuffer;
    slot->allocation = asAllocation;
    slot->size = sizes.accelerationStructureSize;
    return id;
}

static void vk_destroy_acceleration_structure(vk_device* device, ArhiAccelerationStructure accelerationStructure)
{
    vk_acceleration_structure_slot* slot =
        ARHI_SLOT_GET(device->accelerationStructures, vk_acceleration_structure_slot, accelerationStructure);
    if (slot == NULL) {
        return;
    }
    if (slot->handle != VK_NULL_HANDLE) {
        device->destroyAccelerationStructure(device->deviceHandle, slot->handle, NULL);
    }
    destroy_vk_buffer(device, slot->buffer, slot->allocation);
    slot->alive = false;
    slot->handle = VK_NULL_HANDLE;
    slot->buffer = VK_NULL_HANDLE;
    memset(&slot->allocation, 0, sizeof(slot->allocation));
    slot->allocation.blockIndex = VK_ALLOCATION_INVALID_BLOCK;
    slot->size = 0;
}

// ---------------------------------------------------------------------------
// Ray tracing pipelines
// ---------------------------------------------------------------------------

static ArhiRayTracingPipeline vk_create_ray_tracing_pipeline(vk_device* device,
                                                             const ArhiRayTracingPipelineDesc* desc)
{
    if (!device->hasRayTracing) {
        ARHI_LOG_ERROR("vulkan", "ray tracing is not supported on this Vulkan device (createRayTracingPipeline)");
        return ARHI_HANDLE_INVALID;
    }
    vk_shader_module_slot* rayGen =
        ARHI_SLOT_GET(device->shaderModules, vk_shader_module_slot, desc->rayGenerationShader);
    vk_shader_module_slot* miss = ARHI_SLOT_GET(device->shaderModules, vk_shader_module_slot, desc->missShader);
    vk_shader_module_slot* closestHit =
        ARHI_SLOT_GET(device->shaderModules, vk_shader_module_slot, desc->closestHitShader);
    vk_pipeline_layout_slot* layoutSlot =
        ARHI_SLOT_GET(device->pipelineLayouts, vk_pipeline_layout_slot, desc->layout);
    if (rayGen == NULL || miss == NULL || closestHit == NULL || layoutSlot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createRayTracingPipeline: invalid shader module or pipeline layout");
        return ARHI_HANDLE_INVALID;
    }
    if (rayGen->stage != ARHI_SHADER_STAGE_RAY_GENERATION || miss->stage != ARHI_SHADER_STAGE_MISS ||
        closestHit->stage != ARHI_SHADER_STAGE_CLOSEST_HIT) {
        ARHI_LOG_ERROR("vulkan", "createRayTracingPipeline: shader modules have unexpected stages");
        return ARHI_HANDLE_INVALID;
    }

    VkPipelineShaderStageCreateInfo stages[3];
    memset(stages, 0, sizeof(stages));
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR;
    stages[0].module = rayGen->module;
    stages[0].pName = rayGen->entryPoint;
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_MISS_BIT_KHR;
    stages[1].module = miss->module;
    stages[1].pName = miss->entryPoint;
    stages[2].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[2].stage = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
    stages[2].module = closestHit->module;
    stages[2].pName = closestHit->entryPoint;

    VkRayTracingShaderGroupCreateInfoKHR groups[3];
    memset(groups, 0, sizeof(groups));
    for (uint32_t g = 0; g < 3; ++g) {
        groups[g].sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
        groups[g].generalShader = VK_SHADER_UNUSED_KHR;
        groups[g].closestHitShader = VK_SHADER_UNUSED_KHR;
        groups[g].anyHitShader = VK_SHADER_UNUSED_KHR;
        groups[g].intersectionShader = VK_SHADER_UNUSED_KHR;
        groups[g].pShaderGroupCaptureReplayHandle = NULL;
    }
    groups[0].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
    groups[0].generalShader = 0;
    groups[1].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
    groups[1].generalShader = 1;
    groups[2].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
    groups[2].closestHitShader = 2;

    VkRayTracingPipelineCreateInfoKHR pipelineInfo;
    memset(&pipelineInfo, 0, sizeof(pipelineInfo));
    pipelineInfo.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
    pipelineInfo.stageCount = 3;
    pipelineInfo.pStages = stages;
    pipelineInfo.groupCount = 3;
    pipelineInfo.pGroups = groups;
    pipelineInfo.maxPipelineRayRecursionDepth = max_u32(1, desc->maxRecursionDepth);
    pipelineInfo.layout = layoutSlot->layout;
    pipelineInfo.basePipelineHandle = VK_NULL_HANDLE;
    pipelineInfo.basePipelineIndex = -1;

    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult result = device->createRayTracingPipelines(device->deviceHandle, VK_NULL_HANDLE, VK_NULL_HANDLE, 1,
                                                        &pipelineInfo, NULL, &pipeline);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkCreateRayTracingPipelinesKHR failed (VkResult %d)", (int)result);
        return ARHI_HANDLE_INVALID;
    }

    const uint32_t groupCount = 3;
    const uint32_t handleSize = device->rtProperties.shaderGroupHandleSize;
    const uint32_t handleAlignment = max_u32(1, device->rtProperties.shaderGroupHandleAlignment);
    const uint64_t baseAlignment = max_u64(1, device->rtProperties.shaderGroupBaseAlignment);
    const uint64_t recordSize = align_up(align_up(handleSize, handleAlignment), baseAlignment);
    const uint64_t sbtSize = recordSize * groupCount;

    uint8_t* handles = malloc((size_t)handleSize * groupCount);
    if (handles == NULL) {
        ARHI_LOG_ERROR("vulkan", "createRayTracingPipeline: out of memory");
        vkDestroyPipeline(device->deviceHandle, pipeline, NULL);
        return ARHI_HANDLE_INVALID;
    }
    if (device->getRayTracingShaderGroupHandles(device->deviceHandle, pipeline, 0, groupCount,
                                                (size_t)handleSize * groupCount, handles) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkGetRayTracingShaderGroupHandlesKHR failed");
        vkDestroyPipeline(device->deviceHandle, pipeline, NULL);
        free(handles);
        return ARHI_HANDLE_INVALID;
    }

    VkBuffer sbtBuffer = VK_NULL_HANDLE;
    vk_allocation sbtAllocation;
    void* sbtMapped = NULL;
    if (!create_vk_buffer(device, sbtSize,
                          VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0,
                          &sbtBuffer, &sbtAllocation, &sbtMapped)) {
        ARHI_LOG_ERROR("vulkan", "createRayTracingPipeline: failed to allocate shader binding table");
        vkDestroyPipeline(device->deviceHandle, pipeline, NULL);
        free(handles);
        return ARHI_HANDLE_INVALID;
    }
    memset(sbtMapped, 0, (size_t)sbtSize);
    for (uint32_t i = 0; i < groupCount; ++i) {
        memcpy((uint8_t*)sbtMapped + (size_t)i * recordSize, handles + (size_t)i * handleSize, handleSize);
    }
    const VkDeviceAddress sbtAddress = buffer_address(device, sbtBuffer);
    free(handles);

    const uint32_t id = arhi_slot_array_acquire(&device->rayTracingPipelines,
                                                sizeof(vk_ray_tracing_pipeline_slot));
    vk_ray_tracing_pipeline_slot* slot =
        ARHI_SLOT_GET(device->rayTracingPipelines, vk_ray_tracing_pipeline_slot, id);
    if (slot == NULL) {
        ARHI_LOG_ERROR("vulkan", "createRayTracingPipeline: failed to allocate a ray tracing pipeline slot");
        vkDestroyPipeline(device->deviceHandle, pipeline, NULL);
        destroy_vk_buffer(device, sbtBuffer, sbtAllocation);
        return ARHI_HANDLE_INVALID;
    }
    slot->pipeline = pipeline;
    slot->layout = layoutSlot->layout;
    slot->sbtBuffer = sbtBuffer;
    slot->sbtAllocation = sbtAllocation;
    slot->sbtAddress = sbtAddress;
    slot->raygenRegion = (VkStridedDeviceAddressRegionKHR){ sbtAddress, recordSize, recordSize };
    slot->missRegion = (VkStridedDeviceAddressRegionKHR){ sbtAddress + recordSize, recordSize, recordSize };
    slot->hitRegion = (VkStridedDeviceAddressRegionKHR){ sbtAddress + recordSize * 2, recordSize, recordSize };
    slot->callableRegion = (VkStridedDeviceAddressRegionKHR){ 0, 0, 0 };
    return id;
}

static void vk_destroy_ray_tracing_pipeline(vk_device* device, ArhiRayTracingPipeline pipeline)
{
    vk_ray_tracing_pipeline_slot* slot =
        ARHI_SLOT_GET(device->rayTracingPipelines, vk_ray_tracing_pipeline_slot, pipeline);
    if (slot == NULL) {
        return;
    }
    if (slot->pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device->deviceHandle, slot->pipeline, NULL);
    }
    destroy_vk_buffer(device, slot->sbtBuffer, slot->sbtAllocation);
    slot->alive = false;
    slot->pipeline = VK_NULL_HANDLE;
    slot->sbtBuffer = VK_NULL_HANDLE;
    memset(&slot->sbtAllocation, 0, sizeof(slot->sbtAllocation));
    slot->sbtAllocation.blockIndex = VK_ALLOCATION_INVALID_BLOCK;
    slot->sbtAddress = 0;
}

// ---------------------------------------------------------------------------
// Frame loop and readback
// ---------------------------------------------------------------------------

static ArhiFrameInfo vk_begin_frame(vk_device* device)
{
    ArhiFrameInfo info;
    memset(&info, 0, sizeof(info));
    if (!device->valid) {
        return info;
    }
    if (device->frameActive) {
        ARHI_LOG_ERROR("vulkan", "beginFrame called while a frame is already active");
        return info;
    }
    if (!device->headless && device->swapchainOutOfDate) {
        vk_wait_idle(device);
        if (!recreate_swapchain(device)) {
            ARHI_LOG_ERROR("vulkan", "failed to recreate swapchain");
            return info;
        }
        device->swapchainOutOfDate = false;
    }

    const uint32_t slot = device->frameCounter % ARHI_MAX_FRAMES_IN_FLIGHT;
    vkWaitForFences(device->deviceHandle, 1, &device->inFlightFences[slot], VK_TRUE, UINT64_MAX);

    uint32_t imageIndex = slot;
    if (!device->headless) {
        for (;;) {
            const VkResult acquireResult = vkAcquireNextImageKHR(
                device->deviceHandle, device->swapchain, UINT64_MAX, device->imageAvailableSemaphores[slot],
                VK_NULL_HANDLE, &imageIndex);
            if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR) {
                vk_wait_idle(device);
                if (!recreate_swapchain(device)) {
                    ARHI_LOG_ERROR("vulkan", "failed to recreate out-of-date swapchain");
                    return info;
                }
                device->swapchainOutOfDate = false;
                continue;
            }
            if (acquireResult == VK_SUBOPTIMAL_KHR) {
                device->swapchainOutOfDate = true;
            } else if (acquireResult != VK_SUCCESS) {
                ARHI_LOG_ERROR("vulkan", "vkAcquireNextImageKHR failed (VkResult %d)", (int)acquireResult);
                return info;
            }
            break;
        }
    } else if (device->frameTextureCount != 0) {
        imageIndex = slot % device->frameTextureCount;
    }

    if (imageIndex >= device->frameViewCount) {
        ARHI_LOG_ERROR("vulkan", "acquired image index out of range");
        return info;
    }

    vkResetFences(device->deviceHandle, 1, &device->inFlightFences[slot]);
    vkResetCommandPool(device->deviceHandle, device->commandPools[slot], 0);

    VkCommandBuffer cmd = device->commandBuffers[slot];
    VkCommandBufferBeginInfo beginInfo;
    memset(&beginInfo, 0, sizeof(beginInfo));
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkBeginCommandBuffer failed");
        return info;
    }

    device->currentSlot = slot;
    device->currentImageIndex = imageIndex;
    device->currentFrameTexture = device->frameTextures[imageIndex];
    device->frameActive = true;
    vk_encoder_on_begin_frame(device->encoder, cmd);

    info.encoder = (ArhiCommandEncoder*)device->encoder;
    info.colorTarget = device->frameViews[imageIndex];
    info.width = device->extent.width;
    info.height = device->extent.height;
    info.frameIndex = device->frameCounter;
    info.slot = slot;
    return info;
}

static void vk_end_frame(vk_device* device)
{
    if (!device->frameActive) {
        return;
    }
    VkCommandBuffer cmd = device->commandBuffers[device->currentSlot];

    vk_texture_slot* target = texture_slot(device, device->currentFrameTexture);
    if (target != NULL) {
        transition_texture(device, cmd, target,
                           device->headless ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                                            : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }

    vk_encoder_on_end_frame(device->encoder);
    vkEndCommandBuffer(cmd);

    VkSemaphore waitSemaphore = device->headless ? VK_NULL_HANDLE : device->imageAvailableSemaphores[device->currentSlot];
    VkSemaphore signalSemaphore =
        device->headless ? VK_NULL_HANDLE : device->renderFinishedSemaphores[device->currentImageIndex];

    VkSubmitInfo submitInfo;
    memset(&submitInfo, 0, sizeof(submitInfo));
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    if (!device->headless) {
        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        submitInfo.waitSemaphoreCount = 1;
        submitInfo.pWaitSemaphores = &waitSemaphore;
        submitInfo.pWaitDstStageMask = &waitStage;
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores = &signalSemaphore;
    }
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;

    VkResult result = vkQueueSubmit(device->queue, 1, &submitInfo, device->inFlightFences[device->currentSlot]);
    if (result != VK_SUCCESS) {
        ARHI_LOG_ERROR("vulkan", "vkQueueSubmit failed (VkResult %d)", (int)result);
    }

    if (!device->headless && device->swapchain != VK_NULL_HANDLE) {
        VkPresentInfoKHR presentInfo;
        memset(&presentInfo, 0, sizeof(presentInfo));
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pWaitSemaphores = &signalSemaphore;
        presentInfo.swapchainCount = 1;
        presentInfo.pSwapchains = &device->swapchain;
        presentInfo.pImageIndices = &device->currentImageIndex;
        const VkResult presentResult = vkQueuePresentKHR(device->queue, &presentInfo);
        if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR) {
            device->swapchainOutOfDate = true;
        } else if (presentResult != VK_SUCCESS) {
            ARHI_LOG_ERROR("vulkan", "vkQueuePresentKHR failed (VkResult %d)", (int)presentResult);
        }
    }

    device->lastFrameTexture = device->currentFrameTexture;
    device->frameActive = false;
    ++device->frameCounter;
}

static bool vk_readback_frame(vk_device* device, uint8_t* pixels, size_t capacity)
{
    if (!device->headless) {
        ARHI_LOG_ERROR("vulkan", "readbackFrame is only supported for headless devices");
        return false;
    }
    vk_wait_idle(device);

    vk_texture_slot* texture = texture_slot(device, device->lastFrameTexture);
    if (texture == NULL || texture->image == VK_NULL_HANDLE) {
        ARHI_LOG_ERROR("vulkan", "readbackFrame: no frame has been rendered");
        return false;
    }
    if (texture->format != ARHI_FORMAT_R8G8B8A8_UNORM) {
        ARHI_LOG_ERROR("vulkan", "readbackFrame: unsupported frame format");
        return false;
    }

    const uint64_t byteSize = (uint64_t)texture->width * (uint64_t)texture->height * 4ull;
    if (pixels == NULL || capacity < (size_t)byteSize) {
        ARHI_LOG_ERROR("vulkan", "readbackFrame: output buffer is too small for %llu bytes",
                       (unsigned long long)byteSize);
        return false;
    }

    VkBuffer staging = VK_NULL_HANDLE;
    vk_allocation stagingAllocation;
    void* stagingMapped = NULL;
    if (!create_vk_buffer(device, byteSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0,
                          &staging, &stagingAllocation, &stagingMapped)) {
        ARHI_LOG_ERROR("vulkan", "readbackFrame: failed to allocate readback buffer");
        return false;
    }

    vk_frame_readback_context ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.device = device;
    ctx.image = texture->image;
    ctx.staging = staging;
    ctx.width = texture->width;
    ctx.height = texture->height;
    submit_immediate(device, record_frame_readback, &ctx);

    memcpy(pixels, stagingMapped, (size_t)byteSize);
    destroy_vk_buffer(device, staging, stagingAllocation);
    return true;
}

// ---------------------------------------------------------------------------
// Teardown
// ---------------------------------------------------------------------------

static void destroy_all_resources(vk_device* device)
{
    if (device->deviceHandle == VK_NULL_HANDLE) {
        return;
    }

    // Bind groups
    for (uint32_t i = 0; i < device->bindGroups.count; ++i) {
        vk_bind_group_slot* slot = &((vk_bind_group_slot*)device->bindGroups.items)[i];
        if (slot->alive) {
            if (slot->pool != VK_NULL_HANDLE) {
                vkDestroyDescriptorPool(device->deviceHandle, slot->pool, NULL);
            }
            free(slot->resources);
            slot->alive = false;
            slot->resources = NULL;
            slot->resourceCount = 0;
            slot->set = VK_NULL_HANDLE;
            slot->pool = VK_NULL_HANDLE;
        }
    }
    device->bindGroups.count = 0;

    // Ray tracing pipelines
    for (uint32_t i = 0; i < device->rayTracingPipelines.count; ++i) {
        vk_ray_tracing_pipeline_slot* slot = &((vk_ray_tracing_pipeline_slot*)device->rayTracingPipelines.items)[i];
        if (slot->alive) {
            if (slot->pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(device->deviceHandle, slot->pipeline, NULL);
            }
            if (slot->sbtBuffer != VK_NULL_HANDLE) {
                destroy_vk_buffer(device, slot->sbtBuffer, slot->sbtAllocation);
            }
            slot->alive = false;
            slot->pipeline = VK_NULL_HANDLE;
            slot->sbtBuffer = VK_NULL_HANDLE;
        }
    }
    device->rayTracingPipelines.count = 0;

    // Pipelines
    for (uint32_t i = 0; i < device->pipelines.count; ++i) {
        vk_pipeline_slot* slot = &((vk_pipeline_slot*)device->pipelines.items)[i];
        if (slot->alive) {
            if (slot->pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(device->deviceHandle, slot->pipeline, NULL);
            }
            slot->alive = false;
            slot->pipeline = VK_NULL_HANDLE;
        }
    }
    device->pipelines.count = 0;

    // Acceleration structures
    for (uint32_t i = 0; i < device->accelerationStructures.count; ++i) {
        vk_acceleration_structure_slot* slot =
            &((vk_acceleration_structure_slot*)device->accelerationStructures.items)[i];
        if (slot->alive) {
            if (slot->handle != VK_NULL_HANDLE) {
                device->destroyAccelerationStructure(device->deviceHandle, slot->handle, NULL);
            }
            if (slot->buffer != VK_NULL_HANDLE) {
                destroy_vk_buffer(device, slot->buffer, slot->allocation);
            }
            slot->alive = false;
            slot->handle = VK_NULL_HANDLE;
            slot->buffer = VK_NULL_HANDLE;
        }
    }
    device->accelerationStructures.count = 0;

    // Pipeline layouts
    for (uint32_t i = 0; i < device->pipelineLayouts.count; ++i) {
        vk_pipeline_layout_slot* slot = &((vk_pipeline_layout_slot*)device->pipelineLayouts.items)[i];
        if (slot->alive && slot->layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device->deviceHandle, slot->layout, NULL);
        }
        slot->alive = false;
    }
    device->pipelineLayouts.count = 0;

    // Bind group layouts
    for (uint32_t i = 0; i < device->bindGroupLayouts.count; ++i) {
        vk_bind_group_layout_slot* slot = &((vk_bind_group_layout_slot*)device->bindGroupLayouts.items)[i];
        if (slot->alive && slot->layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device->deviceHandle, slot->layout, NULL);
        }
        free(slot->entries);
        slot->alive = false;
        slot->layout = VK_NULL_HANDLE;
        slot->entries = NULL;
        slot->entryCount = 0;
    }
    device->bindGroupLayouts.count = 0;

    // Shader modules
    for (uint32_t i = 0; i < device->shaderModules.count; ++i) {
        vk_shader_module_slot* slot = &((vk_shader_module_slot*)device->shaderModules.items)[i];
        if (slot->alive && slot->module != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device->deviceHandle, slot->module, NULL);
        }
        free(slot->entryPoint);
        slot->alive = false;
        slot->module = VK_NULL_HANDLE;
        slot->entryPoint = NULL;
    }
    device->shaderModules.count = 0;

    // Samplers
    for (uint32_t i = 0; i < device->samplers.count; ++i) {
        vk_sampler_slot* slot = &((vk_sampler_slot*)device->samplers.items)[i];
        if (slot->alive && slot->sampler != VK_NULL_HANDLE) {
            vkDestroySampler(device->deviceHandle, slot->sampler, NULL);
        }
        slot->alive = false;
        slot->sampler = VK_NULL_HANDLE;
    }
    device->samplers.count = 0;

    // Texture views
    for (uint32_t i = 0; i < device->textureViews.count; ++i) {
        vk_texture_view_slot* slot = &((vk_texture_view_slot*)device->textureViews.items)[i];
        if (slot->alive && slot->view != VK_NULL_HANDLE) {
            vkDestroyImageView(device->deviceHandle, slot->view, NULL);
        }
        slot->alive = false;
        slot->view = VK_NULL_HANDLE;
    }
    device->textureViews.count = 0;

    // Textures
    for (uint32_t i = 0; i < device->textures.count; ++i) {
        vk_texture_slot* slot = &((vk_texture_slot*)device->textures.items)[i];
        if (slot->alive) {
            if (slot->owned) {
                if (slot->image != VK_NULL_HANDLE) {
                    vkDestroyImage(device->deviceHandle, slot->image, NULL);
                }
                if (vk_allocation_valid(&slot->allocation) && device->allocator != NULL) {
                    vk_allocator_free(device->allocator, slot->allocation);
                }
            }
            slot->alive = false;
            slot->image = VK_NULL_HANDLE;
        }
    }
    device->textures.count = 0;

    // Buffers
    for (uint32_t i = 0; i < device->buffers.count; ++i) {
        vk_buffer_slot* slot = &((vk_buffer_slot*)device->buffers.items)[i];
        if (slot->alive) {
            if (slot->buffer != VK_NULL_HANDLE) {
                vkDestroyBuffer(device->deviceHandle, slot->buffer, NULL);
            }
            if (vk_allocation_valid(&slot->allocation) && device->allocator != NULL) {
                vk_allocator_free(device->allocator, slot->allocation);
            }
            slot->alive = false;
            slot->buffer = VK_NULL_HANDLE;
        }
    }
    device->buffers.count = 0;
}

// ---------------------------------------------------------------------------
// Initialization
// ---------------------------------------------------------------------------

static bool vk_device_initialize(vk_device* device, const ArhiDeviceDesc* desc)
{
    device->enableValidationRequested = desc->enableValidation;
    device->window = desc->window;
    device->descWidth = desc->width != 0 ? desc->width : 1;
    device->descHeight = desc->height != 0 ? desc->height : 1;
    device->headless = desc->window.type == ARHI_NATIVE_WINDOW_TYPE_NONE;
    device->applicationName = arhi_dup_string(desc->applicationName);

    if (!create_instance_and_surface(device)) {
        return false;
    }
    if (!pick_physical_device(device)) {
        return false;
    }
    if (!create_logical_device(device)) {
        return false;
    }

    device->allocator = vk_allocator_create(device->deviceHandle, device->physicalDevice);
    if (device->allocator == NULL) {
        return false; // vk_allocator_create already logged the reason
    }

    if (device->hasRayTracing) {
        device->rtProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
        device->asProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
        device->rtProperties.pNext = &device->asProperties;
        VkPhysicalDeviceProperties2 props2;
        memset(&props2, 0, sizeof(props2));
        props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        props2.pNext = &device->rtProperties;
        vkGetPhysicalDeviceProperties2(device->physicalDevice, &props2);
    }

    create_command_resources(device);
    if (device->tempPool == VK_NULL_HANDLE || device->tempFence == VK_NULL_HANDLE) {
        ARHI_LOG_ERROR("vulkan", "failed to create command resources");
        return false;
    }

    device->encoder = vk_command_encoder_create(device);
    if (device->encoder == NULL) {
        ARHI_LOG_ERROR("vulkan", "failed to create the command encoder");
        return false;
    }

    if (device->headless) {
        device->extent = (VkExtent2D){ device->descWidth, device->descHeight };
        device->colorFormat = ARHI_FORMAT_R8G8B8A8_UNORM;
        if (!ensure_headless_targets(device)) {
            return false;
        }
    } else {
        if (!create_swapchain(device) || !create_frame_targets(device)) {
            return false;
        }
    }

    device->valid = true;
    ARHI_LOG_INFO("vulkan", "initialized %s (ray tracing %s)",
                  device->deviceName != NULL ? device->deviceName : "",
                  device->hasRayTracing ? "enabled" : "unavailable");
    return true;
}

// ---------------------------------------------------------------------------
// Public vtable wrappers
// ---------------------------------------------------------------------------

static ArhiBackend vk_backend(ArhiDevice* device)
{
    (void)device;
    return ARHI_BACKEND_VULKAN;
}

static const char* vk_device_name(ArhiDevice* device)
{
    vk_device* dev = (vk_device*)device;
    return dev->deviceName != NULL ? dev->deviceName : "";
}

static bool vk_supports_ray_tracing(ArhiDevice* device)
{
    return ((vk_device*)device)->hasRayTracing;
}

static ArhiFormat vk_color_format(ArhiDevice* device)
{
    return ((vk_device*)device)->colorFormat;
}

static uint32_t vk_width(ArhiDevice* device)
{
    return ((vk_device*)device)->extent.width;
}

static uint32_t vk_height(ArhiDevice* device)
{
    return ((vk_device*)device)->extent.height;
}

static bool vk_is_headless(ArhiDevice* device)
{
    return ((vk_device*)device)->headless;
}

// Mirrors the C++ destructor: wait, tear down swapchain/command/resources,
// destroy the Vulkan objects, then free owned C storage.
static void vk_device_release(ArhiDevice* device)
{
    vk_device* dev = (vk_device*)device;
    if (dev->deviceHandle != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(dev->deviceHandle);
    }
    dev->frameActive = false;
    destroy_swapchain_resources(dev);
    destroy_command_resources(dev);
    destroy_all_resources(dev);
    free(dev->encoder);
    dev->encoder = NULL;
    if (dev->allocator != NULL) {
        vk_allocator_destroy(dev->allocator);
        dev->allocator = NULL;
    }

    if (dev->deviceHandle != VK_NULL_HANDLE) {
        vkDestroyDevice(dev->deviceHandle, NULL);
        dev->deviceHandle = VK_NULL_HANDLE;
    }
    if (dev->surface != VK_NULL_HANDLE && dev->instance != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(dev->instance, dev->surface, NULL);
        dev->surface = VK_NULL_HANDLE;
    }
    if (dev->debugMessenger != VK_NULL_HANDLE && dev->instance != VK_NULL_HANDLE) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroyFn =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(dev->instance,
                                                                       "vkDestroyDebugUtilsMessengerEXT");
        if (destroyFn != NULL) {
            destroyFn(dev->instance, dev->debugMessenger, NULL);
        }
        dev->debugMessenger = VK_NULL_HANDLE;
    }
    if (dev->instance != VK_NULL_HANDLE) {
        vkDestroyInstance(dev->instance, NULL);
        dev->instance = VK_NULL_HANDLE;
    }

    free(dev->applicationName);
    free(dev->deviceName);
    free(dev->frameTextures);
    free(dev->frameViews);
    free(dev->renderFinishedSemaphores);
    free(dev->buffers.items);
    free(dev->textures.items);
    free(dev->textureViews.items);
    free(dev->samplers.items);
    free(dev->shaderModules.items);
    free(dev->pipelines.items);
    free(dev->bindGroupLayouts.items);
    free(dev->pipelineLayouts.items);
    free(dev->bindGroups.items);
    free(dev->accelerationStructures.items);
    free(dev->rayTracingPipelines.items);
    dev->valid = false;
    free(dev);
}

static void vk_public_resize(ArhiDevice* device, uint32_t width, uint32_t height)
{
    vk_resize((vk_device*)device, width, height);
}

static void vk_public_wait_idle(ArhiDevice* device)
{
    vk_wait_idle((vk_device*)device);
}

static ArhiAllocator* vk_public_allocator(ArhiDevice* device)
{
    return (ArhiAllocator*)((vk_device*)device)->allocator;
}

static ArhiBuffer vk_public_create_buffer(ArhiDevice* device, const ArhiBufferDesc* desc)
{
    return vk_create_buffer((vk_device*)device, desc);
}

static void vk_public_destroy_buffer(ArhiDevice* device, ArhiBuffer buffer)
{
    vk_destroy_buffer((vk_device*)device, buffer);
}

static void vk_public_update_buffer(ArhiDevice* device, ArhiBuffer buffer, const void* data, size_t size,
                                    uint64_t offset)
{
    vk_update_buffer((vk_device*)device, buffer, data, size, offset);
}

static ArhiTexture vk_public_create_texture(ArhiDevice* device, const ArhiTextureDesc* desc)
{
    return vk_create_texture((vk_device*)device, desc);
}

static void vk_public_destroy_texture(ArhiDevice* device, ArhiTexture texture)
{
    vk_destroy_texture((vk_device*)device, texture);
}

static void vk_public_update_texture(ArhiDevice* device, ArhiTexture texture, const void* data,
                                     uint64_t rowPitchBytes)
{
    vk_update_texture((vk_device*)device, texture, data, rowPitchBytes);
}

static void vk_public_update_texture_layer(ArhiDevice* device, ArhiTexture texture, uint32_t layer,
                                           uint32_t mipLevel, const void* data,
                                           uint64_t rowPitchBytes)
{
    vk_update_texture_layer((vk_device*)device, texture, layer, mipLevel, data, rowPitchBytes);
}

static ArhiTextureView vk_public_create_texture_view(ArhiDevice* device, ArhiTexture texture)
{
    return vk_create_texture_view((vk_device*)device, texture);
}

static void vk_public_destroy_texture_view(ArhiDevice* device, ArhiTextureView view)
{
    vk_destroy_texture_view((vk_device*)device, view);
}

static ArhiSampler vk_public_create_sampler(ArhiDevice* device, const ArhiSamplerDesc* desc)
{
    return vk_create_sampler((vk_device*)device, desc);
}

static void vk_public_destroy_sampler(ArhiDevice* device, ArhiSampler sampler)
{
    vk_destroy_sampler((vk_device*)device, sampler);
}

static ArhiShaderModule vk_public_create_shader_module(ArhiDevice* device, const ArhiShaderModuleDesc* desc)
{
    return vk_create_shader_module((vk_device*)device, desc);
}

static void vk_public_destroy_shader_module(ArhiDevice* device, ArhiShaderModule shader)
{
    vk_destroy_shader_module((vk_device*)device, shader);
}

static ArhiBindGroupLayout vk_public_create_bind_group_layout(ArhiDevice* device,
                                                              const ArhiBindGroupLayoutDesc* desc)
{
    return vk_create_bind_group_layout((vk_device*)device, desc);
}

static void vk_public_destroy_bind_group_layout(ArhiDevice* device, ArhiBindGroupLayout layout)
{
    vk_destroy_bind_group_layout((vk_device*)device, layout);
}

static ArhiPipelineLayout vk_public_create_pipeline_layout(ArhiDevice* device,
                                                           const ArhiPipelineLayoutDesc* desc)
{
    return vk_create_pipeline_layout((vk_device*)device, desc);
}

static void vk_public_destroy_pipeline_layout(ArhiDevice* device, ArhiPipelineLayout layout)
{
    vk_destroy_pipeline_layout((vk_device*)device, layout);
}

static ArhiPipeline vk_public_create_render_pipeline(ArhiDevice* device, const ArhiRenderPipelineDesc* desc)
{
    return vk_create_render_pipeline((vk_device*)device, desc);
}

static ArhiPipeline vk_public_create_compute_pipeline(ArhiDevice* device, const ArhiComputePipelineDesc* desc)
{
    return vk_create_compute_pipeline((vk_device*)device, desc);
}

static void vk_public_destroy_pipeline(ArhiDevice* device, ArhiPipeline pipeline)
{
    vk_destroy_pipeline((vk_device*)device, pipeline);
}

static ArhiBindGroup vk_public_create_bind_group(ArhiDevice* device, const ArhiBindGroupDesc* desc)
{
    return vk_create_bind_group((vk_device*)device, desc);
}

static void vk_public_destroy_bind_group(ArhiDevice* device, ArhiBindGroup bindGroup)
{
    vk_destroy_bind_group((vk_device*)device, bindGroup);
}

static ArhiAccelerationStructure vk_public_create_bottom_level_acceleration_structure(
    ArhiDevice* device, const ArhiBottomLevelAccelerationStructureDesc* desc)
{
    return vk_create_bottom_level_acceleration_structure((vk_device*)device, desc);
}

static ArhiAccelerationStructure vk_public_create_top_level_acceleration_structure(
    ArhiDevice* device, const ArhiTopLevelAccelerationStructureDesc* desc)
{
    return vk_create_top_level_acceleration_structure((vk_device*)device, desc);
}

static void vk_public_destroy_acceleration_structure(ArhiDevice* device,
                                                     ArhiAccelerationStructure accelerationStructure)
{
    vk_destroy_acceleration_structure((vk_device*)device, accelerationStructure);
}

static ArhiRayTracingPipeline vk_public_create_ray_tracing_pipeline(ArhiDevice* device,
                                                                    const ArhiRayTracingPipelineDesc* desc)
{
    return vk_create_ray_tracing_pipeline((vk_device*)device, desc);
}

static void vk_public_destroy_ray_tracing_pipeline(ArhiDevice* device, ArhiRayTracingPipeline pipeline)
{
    vk_destroy_ray_tracing_pipeline((vk_device*)device, pipeline);
}

static ArhiFrameInfo vk_public_begin_frame(ArhiDevice* device)
{
    return vk_begin_frame((vk_device*)device);
}

static void vk_public_end_frame(ArhiDevice* device)
{
    vk_end_frame((vk_device*)device);
}

static bool vk_public_readback_frame(ArhiDevice* device, uint8_t* pixels, size_t capacity)
{
    return vk_readback_frame((vk_device*)device, pixels, capacity);
}

static const ArhiDeviceVtable vk_device_vtable = {
    vk_backend,
    vk_device_name,
    vk_supports_ray_tracing,
    vk_color_format,
    vk_width,
    vk_height,
    vk_is_headless,
    vk_device_release,
    vk_public_resize,
    vk_public_wait_idle,
    vk_public_allocator,
    vk_public_create_buffer,
    vk_public_destroy_buffer,
    vk_public_update_buffer,
    vk_public_create_texture,
    vk_public_destroy_texture,
    vk_public_update_texture,
    vk_public_update_texture_layer,
    vk_public_create_texture_view,
    vk_public_destroy_texture_view,
    vk_public_create_sampler,
    vk_public_destroy_sampler,
    vk_public_create_shader_module,
    vk_public_destroy_shader_module,
    vk_public_create_bind_group_layout,
    vk_public_destroy_bind_group_layout,
    vk_public_create_pipeline_layout,
    vk_public_destroy_pipeline_layout,
    vk_public_create_render_pipeline,
    vk_public_create_compute_pipeline,
    vk_public_destroy_pipeline,
    vk_public_create_bind_group,
    vk_public_destroy_bind_group,
    vk_public_create_bottom_level_acceleration_structure,
    vk_public_create_top_level_acceleration_structure,
    vk_public_destroy_acceleration_structure,
    vk_public_create_ray_tracing_pipeline,
    vk_public_destroy_ray_tracing_pipeline,
    vk_public_begin_frame,
    vk_public_end_frame,
    vk_public_readback_frame,
};

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------

ArhiDevice* vk_device_create(const ArhiDeviceDesc* desc)
{
    vk_device* device = calloc(1, sizeof(*device));
    if (device == NULL) {
        return NULL;
    }
    device->base.vtable = &vk_device_vtable;
    if (!vk_device_initialize(device, desc)) {
        // Mirrors the C++ object's destructor running on a partially
        // initialized object: release whatever was created, then report
        // failure (the caller logs the backend-level message).
        vk_device_release((ArhiDevice*)device);
        return NULL;
    }
    return &device->base;
}