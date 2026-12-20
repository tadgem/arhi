// Ray traced triangle example; mirrors examples/raytraced_triangle.cpp from
// the former C++ implementation (the destroyOutput/createOutput lambdas
// become plain functions over a context struct).

#include "args.h"
#include "blit.h"
#include "pattern_texture.h"
#include "runtime_shader.h"
#include "shader.h"
#include "window.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct ExampleVertex {
    float position[3];
    float color[3];
    float uv[2];
} ExampleVertex;

// State shared by the output-texture create/destroy helpers (mirrors the
// variables captured by the C++ lambdas).
typedef struct RayTraceContext {
    ArhiDevice* device;
    ArhiBindGroupLayout bindGroupLayout;
    ArhiBuffer uniformBuffers[ARHI_MAX_FRAMES_IN_FLIGHT];
    ArhiTextureView patternView;
    ArhiSampler patternSampler;
    ArhiAccelerationStructure tlas;
    ArhiTexture outputTexture;
    ArhiTextureView outputView;
    ArhiBindGroup bindGroups[ARHI_MAX_FRAMES_IN_FLIGHT];
    uint32_t outputWidth;
    uint32_t outputHeight;
} RayTraceContext;

static void destroy_output(RayTraceContext* ctx)
{
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (arhi_handle_valid(ctx->bindGroups[i])) {
            arhi_device_destroy_bind_group(ctx->device, ctx->bindGroups[i]);
            ctx->bindGroups[i] = ARHI_HANDLE_INVALID;
        }
    }
    if (arhi_handle_valid(ctx->outputView)) {
        arhi_device_destroy_texture_view(ctx->device, ctx->outputView);
        ctx->outputView = ARHI_HANDLE_INVALID;
    }
    if (arhi_handle_valid(ctx->outputTexture)) {
        arhi_device_destroy_texture(ctx->device, ctx->outputTexture);
        ctx->outputTexture = ARHI_HANDLE_INVALID;
    }
}

static bool create_output(RayTraceContext* ctx, uint32_t width, uint32_t height)
{
    destroy_output(ctx);
    ArhiTextureDesc textureDesc;
    memset(&textureDesc, 0, sizeof(textureDesc));
    textureDesc.label = "rt output";
    textureDesc.width = width;
    textureDesc.height = height;
    textureDesc.format = ARHI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.usage = ARHI_TEXTURE_USAGE_STORAGE | ARHI_TEXTURE_USAGE_SAMPLED;
    ctx->outputTexture = arhi_device_create_texture(ctx->device, &textureDesc);
    ctx->outputView = arhi_device_create_texture_view(ctx->device, ctx->outputTexture);
    if (!arhi_handle_valid(ctx->outputTexture) || !arhi_handle_valid(ctx->outputView)) {
        fprintf(stderr, "[example] ERROR: failed to create RT output texture\n");
        return false;
    }
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        ArhiBindGroupEntry entries[5];
        memset(entries, 0, sizeof(entries));
        entries[0].binding = 0;
        entries[0].resource.accelerationStructure = ctx->tlas;
        entries[1].binding = 1;
        entries[1].resource.buffer = ctx->uniformBuffers[i];
        entries[2].binding = 2;
        entries[2].resource.textureView = ctx->outputView;
        entries[3].binding = 3;
        entries[3].resource.textureView = ctx->patternView;
        entries[4].binding = 4;
        entries[4].resource.sampler = ctx->patternSampler;

        ArhiBindGroupDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.label = "rt bind group";
        desc.layout = ctx->bindGroupLayout;
        desc.entries = entries;
        desc.entryCount = 5;
        ctx->bindGroups[i] = arhi_device_create_bind_group(ctx->device, &desc);
        if (!arhi_handle_valid(ctx->bindGroups[i])) {
            fprintf(stderr, "[example] ERROR: failed to create RT bind group\n");
            return false;
        }
    }
    ctx->outputWidth = width;
    ctx->outputHeight = height;
    return true;
}

int main(int argc, char** argv)
{
    ExampleOptions options;
    if (!example_parse_options(argc, argv, &options)) {
        example_print_usage(argv[0]);
        return 1;
    }
    if (options.help) {
        example_print_usage(argv[0]);
        return 0;
    }

    ExampleWindow* window = NULL;
    ArhiDeviceDesc deviceDesc;
    memset(&deviceDesc, 0, sizeof(deviceDesc));
    deviceDesc.applicationName = "arhi ray traced triangle";
    deviceDesc.backend = options.backend;
    deviceDesc.enableValidation = true;
    deviceDesc.width = options.width;
    deviceDesc.height = options.height;
    if (!options.headless) {
        window = example_window_create(options.width, options.height, "ARHI - Ray Traced Triangle");
        if (window == NULL) {
            return 1;
        }
        deviceDesc.window = example_window_native_window(window);
    }

    ArhiDevice* device = arhi_device_create(&deviceDesc);
    if (device == NULL) {
        example_window_destroy(window);
        return 1;
    }
    printf("[example] raytraced_triangle backend=%s device=%s raytracing=%s\n",
           arhi_backend_name(arhi_device_backend(device)), arhi_device_device_name(device),
           arhi_device_supports_ray_tracing(device) ? "yes" : "no");

    if (!arhi_device_supports_ray_tracing(device)) {
        // Exercise the backend's ray tracing entry point so the WebGPU gap stub
        // logs its "not supported" error, then exit gracefully.
        const ArhiBottomLevelAccelerationStructureDesc emptyDesc = {0};
        ArhiAccelerationStructure unused =
            arhi_device_create_bottom_level_acceleration_structure(device, &emptyDesc);
        (void)unused;
        fprintf(stderr,
                "[example] raytraced_triangle requires Vulkan ray tracing; backend '%s' is not "
                "supported\n",
                arhi_backend_name(arhi_device_backend(device)));
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 0;
    }

    static const ExampleVertex vertices[3] = {
        {{0.0f, 0.65f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.5f, 0.0f}},
        {{-0.6f, -0.55f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}},
        {{0.6f, -0.55f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
    };
    static const uint16_t indices[3] = {0, 1, 2};

    ArhiBufferDesc vertexBufferDesc;
    memset(&vertexBufferDesc, 0, sizeof(vertexBufferDesc));
    vertexBufferDesc.label = "rt triangle vertices";
    vertexBufferDesc.size = sizeof(vertices);
    vertexBufferDesc.usage = ARHI_BUFFER_USAGE_VERTEX;
    ArhiBuffer vertexBuffer = arhi_device_create_buffer(device, &vertexBufferDesc);
    arhi_device_update_buffer(device, vertexBuffer, vertices, sizeof(vertices), 0);

    ArhiBufferDesc indexBufferDesc;
    memset(&indexBufferDesc, 0, sizeof(indexBufferDesc));
    indexBufferDesc.label = "rt triangle indices";
    indexBufferDesc.size = sizeof(indices);
    indexBufferDesc.usage = ARHI_BUFFER_USAGE_INDEX;
    ArhiBuffer indexBuffer = arhi_device_create_buffer(device, &indexBufferDesc);
    arhi_device_update_buffer(device, indexBuffer, indices, sizeof(indices), 0);

    ArhiAccelerationStructureGeometry geometry;
    memset(&geometry, 0, sizeof(geometry));
    geometry.vertexBuffer = vertexBuffer;
    geometry.vertexCount = 3;
    geometry.vertexStride = sizeof(ExampleVertex);
    geometry.vertexFormat = ARHI_VERTEX_FORMAT_FLOAT3;
    geometry.indexBuffer = indexBuffer;
    geometry.indexCount = 3;
    geometry.indexFormat = ARHI_INDEX_FORMAT_U16;
    geometry.opaque = true;

    ArhiBottomLevelAccelerationStructureDesc blasDesc;
    memset(&blasDesc, 0, sizeof(blasDesc));
    blasDesc.label = "triangle BLAS";
    blasDesc.geometries = &geometry;
    blasDesc.geometryCount = 1;
    ArhiAccelerationStructure blas =
        arhi_device_create_bottom_level_acceleration_structure(device, &blasDesc);

    ArhiTopLevelInstance instance;
    memset(&instance, 0, sizeof(instance));
    instance.blas = blas;
    instance.transform = arhi_mat4_identity();
    instance.mask = 0xFF;
    instance.hitGroupIndex = 0;

    ArhiTopLevelAccelerationStructureDesc tlasDesc;
    memset(&tlasDesc, 0, sizeof(tlasDesc));
    tlasDesc.label = "triangle TLAS";
    tlasDesc.instances = &instance;
    tlasDesc.instanceCount = 1;
    ArhiAccelerationStructure tlas =
        arhi_device_create_top_level_acceleration_structure(device, &tlasDesc);
    if (!arhi_handle_valid(blas) || !arhi_handle_valid(tlas)) {
        fprintf(stderr, "[example] ERROR: failed to create acceleration structures\n");
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }

    ExampleRuntimeShaderLibrary* shaderLibrary = example_runtime_shader_library_create(device);
    if (shaderLibrary == NULL) {
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }
    ArhiShaderModule rayGenShader = example_runtime_shader_create_module(
        shaderLibrary, "raytrace.slang", "rayGenMain", ARHI_SHADER_STAGE_RAY_GENERATION, "raygen");
    ArhiShaderModule missShader = example_runtime_shader_create_module(
        shaderLibrary, "raytrace.slang", "missMain", ARHI_SHADER_STAGE_MISS, "miss");
    ArhiShaderModule closestHitShader = example_runtime_shader_create_module(
        shaderLibrary, "raytrace.slang", "closestHitMain", ARHI_SHADER_STAGE_CLOSEST_HIT,
        "closesthit");
    if (!arhi_handle_valid(rayGenShader) || !arhi_handle_valid(missShader) ||
        !arhi_handle_valid(closestHitShader)) {
        fprintf(stderr, "[example] ERROR: failed to compile ray tracing shaders\n");
        example_runtime_shader_library_destroy(shaderLibrary);
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }

    ArhiTexture patternTexture = example_create_pattern_texture(device);
    ArhiTextureView patternView = arhi_device_create_texture_view(device, patternTexture);
    ArhiSamplerDesc samplerDesc;
    memset(&samplerDesc, 0, sizeof(samplerDesc));
    samplerDesc.label = "rt pattern sampler";
    samplerDesc.linear = true;
    samplerDesc.repeat = false;
    ArhiSampler patternSampler = arhi_device_create_sampler(device, &samplerDesc);
    if (!arhi_handle_valid(patternTexture) || !arhi_handle_valid(patternView) ||
        !arhi_handle_valid(patternSampler)) {
        fprintf(stderr, "[example] ERROR: failed to create RT texture resources\n");
        example_runtime_shader_library_destroy(shaderLibrary);
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }

    ArhiBindGroupLayoutEntry layoutEntries[5];
    memset(layoutEntries, 0, sizeof(layoutEntries));
    layoutEntries[0].binding = 0;
    layoutEntries[0].visibility = ARHI_SHADER_STAGE_RAY_GENERATION;
    layoutEntries[0].type = ARHI_BINDING_TYPE_ACCELERATION_STRUCTURE;
    layoutEntries[1].binding = 1;
    layoutEntries[1].visibility = ARHI_SHADER_STAGE_RAY_GENERATION;
    layoutEntries[1].type = ARHI_BINDING_TYPE_UNIFORM_BUFFER;
    layoutEntries[2].binding = 2;
    layoutEntries[2].visibility = ARHI_SHADER_STAGE_RAY_GENERATION;
    layoutEntries[2].type = ARHI_BINDING_TYPE_STORAGE_TEXTURE;
    layoutEntries[2].format = ARHI_FORMAT_R8G8B8A8_UNORM;
    layoutEntries[3].binding = 3;
    layoutEntries[3].visibility = ARHI_SHADER_STAGE_CLOSEST_HIT;
    layoutEntries[3].type = ARHI_BINDING_TYPE_SAMPLED_TEXTURE;
    layoutEntries[3].format = ARHI_FORMAT_R8G8B8A8_UNORM;
    layoutEntries[4].binding = 4;
    layoutEntries[4].visibility = ARHI_SHADER_STAGE_CLOSEST_HIT;
    layoutEntries[4].type = ARHI_BINDING_TYPE_SAMPLER;

    ArhiBindGroupLayoutDesc bindGroupLayoutDesc;
    memset(&bindGroupLayoutDesc, 0, sizeof(bindGroupLayoutDesc));
    bindGroupLayoutDesc.label = "rt bind group layout";
    bindGroupLayoutDesc.entries = layoutEntries;
    bindGroupLayoutDesc.entryCount = 5;
    ArhiBindGroupLayout bindGroupLayout =
        arhi_device_create_bind_group_layout(device, &bindGroupLayoutDesc);

    ArhiBindGroupLayout pipelineLayouts[1] = {bindGroupLayout};
    ArhiPipelineLayoutDesc pipelineLayoutDesc;
    memset(&pipelineLayoutDesc, 0, sizeof(pipelineLayoutDesc));
    pipelineLayoutDesc.label = "rt pipeline layout";
    pipelineLayoutDesc.bindGroupLayouts = pipelineLayouts;
    pipelineLayoutDesc.bindGroupLayoutCount = 1;
    ArhiPipelineLayout pipelineLayout = arhi_device_create_pipeline_layout(device, &pipelineLayoutDesc);

    ArhiRayTracingPipelineDesc rtPipelineDesc;
    memset(&rtPipelineDesc, 0, sizeof(rtPipelineDesc));
    rtPipelineDesc.label = "triangle ray tracing pipeline";
    rtPipelineDesc.rayGenerationShader = rayGenShader;
    rtPipelineDesc.missShader = missShader;
    rtPipelineDesc.closestHitShader = closestHitShader;
    rtPipelineDesc.layout = pipelineLayout;
    rtPipelineDesc.maxRecursionDepth = 1;
    ArhiRayTracingPipeline rtPipeline = arhi_device_create_ray_tracing_pipeline(device, &rtPipelineDesc);
    if (!arhi_handle_valid(rtPipeline)) {
        fprintf(stderr, "[example] ERROR: failed to create ray tracing pipeline\n");
        example_runtime_shader_library_destroy(shaderLibrary);
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }

    ExampleBlitPipeline* blit = example_blit_pipeline_create(device, shaderLibrary);
    if (!example_blit_pipeline_valid(blit)) {
        fprintf(stderr, "[example] ERROR: failed to create blit pipeline\n");
        example_runtime_shader_library_destroy(shaderLibrary);
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }

    RayTraceContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.device = device;
    ctx.bindGroupLayout = bindGroupLayout;
    ctx.patternView = patternView;
    ctx.patternSampler = patternSampler;
    ctx.tlas = tlas;
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        ArhiBufferDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.label = "rt MVP uniform";
        desc.size = 32 * sizeof(float); // mvp rows + inverse-mvp rows
        desc.usage = ARHI_BUFFER_USAGE_UNIFORM;
        desc.hostVisible = true;
        ctx.uniformBuffers[i] = arhi_device_create_buffer(device, &desc);
    }

    if (!create_output(&ctx, arhi_device_width(device), arhi_device_height(device))) {
        example_blit_pipeline_destroy(blit);
        example_runtime_shader_library_destroy(shaderLibrary);
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }

    uint32_t frameCounter = 0;
    const uint32_t targetFrames = options.frames > 0 ? options.frames : (options.headless ? 2 : 0);
    const double startTime = window != NULL ? example_window_time_seconds(window) : 0.0;
    uint32_t lastWidth = arhi_device_width(device);
    uint32_t lastHeight = arhi_device_height(device);

    while (1) {
        if (window != NULL) {
            example_window_poll_events(window);
            if (example_window_should_close(window)) {
                break;
            }
            uint32_t framebufferWidth = 0;
            uint32_t framebufferHeight = 0;
            example_window_get_framebuffer_size(window, &framebufferWidth, &framebufferHeight);
            if (framebufferWidth == 0 || framebufferHeight == 0) {
                example_window_wait_events(window);
                continue;
            }
            arhi_device_resize(device, framebufferWidth, framebufferHeight);
        }

        if (arhi_device_width(device) != ctx.outputWidth ||
            arhi_device_height(device) != ctx.outputHeight) {
            // A previously submitted frame may still reference the old output
            // texture, so let the GPU finish before destroying it. The blit
            // pipeline's cached bind group must go as well: the recreated
            // output view can reuse the same handle.
            arhi_device_wait_idle(device);
            example_blit_pipeline_reset(blit);
            if (!create_output(&ctx, arhi_device_width(device), arhi_device_height(device))) {
                example_blit_pipeline_destroy(blit);
                example_runtime_shader_library_destroy(shaderLibrary);
                arhi_device_destroy(device);
                example_window_destroy(window);
                return 1;
            }
        }

        ArhiFrameInfo frame = arhi_device_begin_frame(device);
        if (frame.encoder == NULL) {
            fprintf(stderr, "[example] ERROR: beginFrame failed\n");
            example_blit_pipeline_destroy(blit);
            example_runtime_shader_library_destroy(shaderLibrary);
            arhi_device_destroy(device);
            example_window_destroy(window);
            return 1;
        }

        const float aspect = (float)frame.width / (float)frame.height;
        const float angle = options.headless
                                ? (float)frameCounter * 0.35f * 1.1f
                                : (float)(example_window_time_seconds(window) - startTime) * 1.1f;
        const ArhiMat4 model =
            arhi_mat4_mul(arhi_mat4_rotation_y(angle), arhi_mat4_rotation_x(0.3f));
        const ArhiMat4 view = arhi_mat4_look_at(arhi_vec3(0.0f, 0.0f, 2.6f),
                                                arhi_vec3(0.0f, 0.0f, 0.0f),
                                                arhi_vec3(0.0f, 1.0f, 0.0f));
        const ArhiMat4 projection = arhi_mat4_perspective(ARHI_PI / 3.0f, aspect, 0.1f, 100.0f);
        const ArhiMat4 mvp = arhi_mat4_mul(arhi_mat4_mul(projection, view), model);
        const ArhiMat4 invMvp = arhi_mat4_inverse(mvp);

        float uniformRows[32];
        example_pack_mat4_rows(&mvp, uniformRows);
        example_pack_mat4_rows(&invMvp, uniformRows + 16);
        arhi_device_update_buffer(device, ctx.uniformBuffers[frame.slot], uniformRows,
                                  sizeof(uniformRows), 0);

        arhi_command_encoder_trace_rays(frame.encoder, rtPipeline, ctx.bindGroups[frame.slot],
                                        frame.width, frame.height, 1);
        example_blit_pipeline_draw(blit, frame.encoder, ctx.outputView, frame.colorTarget);

        lastWidth = frame.width;
        lastHeight = frame.height;
        arhi_device_end_frame(device);
        ++frameCounter;

        if (targetFrames > 0 && frameCounter >= targetFrames) {
            break;
        }
    }

    const ArhiAllocationStats stats = arhi_allocator_stats(arhi_device_allocator(device));
    printf("[example] rendered %u frames; allocator=%s live=%llu peak=%llu reserved=%llu "
           "allocations=%llu blocks=%llu\n",
           frameCounter, arhi_allocator_name(arhi_device_allocator(device)),
           (unsigned long long)stats.allocatedBytes,
           (unsigned long long)stats.peakAllocatedBytes,
           (unsigned long long)stats.reservedBytes,
           (unsigned long long)stats.allocationCount,
           (unsigned long long)stats.blockCount);

    if (options.screenshot != NULL && options.screenshot[0] != '\0') {
        if (!arhi_device_is_headless(device)) {
            fprintf(stderr, "[example] ERROR: --screenshot requires --headless\n");
        } else {
            const size_t pixelBytes = (size_t)lastWidth * lastHeight * 4;
            uint8_t* pixels = malloc(pixelBytes);
            bool readbackOk = false;
            if (pixels != NULL) {
                readbackOk = arhi_device_readback_frame(device, pixels, pixelBytes);
            }
            if (!readbackOk ||
                !example_write_ppm(options.screenshot, lastWidth, lastHeight, pixels,
                                   readbackOk ? pixelBytes : 0)) {
                free(pixels);
                example_blit_pipeline_destroy(blit);
                example_runtime_shader_library_destroy(shaderLibrary);
                arhi_device_destroy(device);
                example_window_destroy(window);
                return 1;
            }
            free(pixels);
        }
    }

    arhi_device_wait_idle(device);
    example_blit_pipeline_destroy(blit);
    destroy_output(&ctx);
    arhi_device_destroy_ray_tracing_pipeline(device, rtPipeline);
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        arhi_device_destroy_buffer(device, ctx.uniformBuffers[i]);
    }
    arhi_device_destroy_texture_view(device, patternView);
    arhi_device_destroy_texture(device, patternTexture);
    arhi_device_destroy_sampler(device, patternSampler);
    arhi_device_destroy_pipeline_layout(device, pipelineLayout);
    arhi_device_destroy_bind_group_layout(device, bindGroupLayout);
    arhi_device_destroy_shader_module(device, rayGenShader);
    arhi_device_destroy_shader_module(device, missShader);
    arhi_device_destroy_shader_module(device, closestHitShader);
    arhi_device_destroy_acceleration_structure(device, tlas);
    arhi_device_destroy_acceleration_structure(device, blas);
    arhi_device_destroy_buffer(device, indexBuffer);
    arhi_device_destroy_buffer(device, vertexBuffer);

    example_runtime_shader_library_destroy(shaderLibrary);
    arhi_device_destroy(device);
    example_window_destroy(window);
    return 0;
}
