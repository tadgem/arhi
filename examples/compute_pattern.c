// Compute pattern example; mirrors examples/compute_pattern.cpp from the
// former C++ implementation (the destroyOutput/createOutput lambdas become
// plain functions over a context struct).

#include "args.h"
#include "blit.h"
#include "runtime_shader.h"
#include "window.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct ComputeUniforms {
    float resolution[2];
    float time;
    float padding;
} ComputeUniforms;

// State shared by the output-texture create/destroy helpers (mirrors the
// variables captured by the C++ lambdas).
typedef struct ComputeContext {
    ArhiDevice* device;
    ArhiBindGroupLayout bindGroupLayout;
    ArhiBuffer uniformBuffers[ARHI_MAX_FRAMES_IN_FLIGHT];
    ArhiTexture outputTexture;
    ArhiTextureView outputView;
    ArhiBindGroup bindGroups[ARHI_MAX_FRAMES_IN_FLIGHT];
    uint32_t outputWidth;
    uint32_t outputHeight;
} ComputeContext;

static void destroy_output(ComputeContext* ctx)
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

static bool create_output(ComputeContext* ctx, uint32_t width, uint32_t height)
{
    destroy_output(ctx);
    ArhiTextureDesc textureDesc;
    memset(&textureDesc, 0, sizeof(textureDesc));
    textureDesc.label = "pattern output";
    textureDesc.width = width;
    textureDesc.height = height;
    textureDesc.format = ARHI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.usage = ARHI_TEXTURE_USAGE_STORAGE | ARHI_TEXTURE_USAGE_SAMPLED;
    ctx->outputTexture = arhi_device_create_texture(ctx->device, &textureDesc);
    ctx->outputView = arhi_device_create_texture_view(ctx->device, ctx->outputTexture);
    if (!arhi_handle_valid(ctx->outputTexture) || !arhi_handle_valid(ctx->outputView)) {
        fprintf(stderr, "[example] ERROR: failed to create output texture\n");
        return false;
    }
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        ArhiBindGroupEntry entries[2];
        memset(entries, 0, sizeof(entries));
        entries[0].binding = 0;
        entries[0].resource.buffer = ctx->uniformBuffers[i];
        entries[1].binding = 1;
        entries[1].resource.textureView = ctx->outputView;

        ArhiBindGroupDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.label = "pattern compute bind group";
        desc.layout = ctx->bindGroupLayout;
        desc.entries = entries;
        desc.entryCount = 2;
        ctx->bindGroups[i] = arhi_device_create_bind_group(ctx->device, &desc);
        if (!arhi_handle_valid(ctx->bindGroups[i])) {
            fprintf(stderr, "[example] ERROR: failed to create compute bind group\n");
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
    deviceDesc.applicationName = "arhi compute pattern";
    deviceDesc.backend = options.backend;
    deviceDesc.enableValidation = true;
    deviceDesc.width = options.width;
    deviceDesc.height = options.height;
    if (!options.headless) {
        window = example_window_create(options.width, options.height, "ARHI - Compute Pattern");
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
    printf("[example] compute_pattern backend=%s device=%s\n",
           arhi_backend_name(arhi_device_backend(device)), arhi_device_device_name(device));

    ExampleRuntimeShaderLibrary* shaderLibrary = example_runtime_shader_library_create(device);
    if (shaderLibrary == NULL) {
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }
    ExampleBlitPipeline* blit = example_blit_pipeline_create(device, shaderLibrary);
    if (!example_blit_pipeline_valid(blit)) {
        fprintf(stderr, "[example] ERROR: failed to create blit pipeline\n");
        example_blit_pipeline_destroy(blit);
        example_runtime_shader_library_destroy(shaderLibrary);
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }

    ArhiShaderModule computeShader = example_runtime_shader_create_module(
        shaderLibrary, "compute_pattern.slang", "csMain", ARHI_SHADER_STAGE_COMPUTE,
        "pattern compute");
    if (!arhi_handle_valid(computeShader)) {
        fprintf(stderr, "[example] ERROR: failed to compile compute shader\n");
        example_blit_pipeline_destroy(blit);
        example_runtime_shader_library_destroy(shaderLibrary);
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }

    ArhiBindGroupLayoutEntry layoutEntries[2];
    memset(layoutEntries, 0, sizeof(layoutEntries));
    layoutEntries[0].binding = 0;
    layoutEntries[0].visibility = ARHI_SHADER_STAGE_COMPUTE;
    layoutEntries[0].type = ARHI_BINDING_TYPE_UNIFORM_BUFFER;
    layoutEntries[1].binding = 1;
    layoutEntries[1].visibility = ARHI_SHADER_STAGE_COMPUTE;
    layoutEntries[1].type = ARHI_BINDING_TYPE_STORAGE_TEXTURE;
    layoutEntries[1].format = ARHI_FORMAT_R8G8B8A8_UNORM;

    ArhiBindGroupLayoutDesc computeLayoutDesc;
    memset(&computeLayoutDesc, 0, sizeof(computeLayoutDesc));
    computeLayoutDesc.label = "compute bind group layout";
    computeLayoutDesc.entries = layoutEntries;
    computeLayoutDesc.entryCount = 2;
    ArhiBindGroupLayout computeBindGroupLayout =
        arhi_device_create_bind_group_layout(device, &computeLayoutDesc);

    ArhiBindGroupLayout pipelineLayouts[1] = {computeBindGroupLayout};
    ArhiPipelineLayoutDesc computePipelineLayoutDesc;
    memset(&computePipelineLayoutDesc, 0, sizeof(computePipelineLayoutDesc));
    computePipelineLayoutDesc.label = "compute pipeline layout";
    computePipelineLayoutDesc.bindGroupLayouts = pipelineLayouts;
    computePipelineLayoutDesc.bindGroupLayoutCount = 1;
    ArhiPipelineLayout computePipelineLayout =
        arhi_device_create_pipeline_layout(device, &computePipelineLayoutDesc);

    ArhiComputePipelineDesc computePipelineDesc;
    memset(&computePipelineDesc, 0, sizeof(computePipelineDesc));
    computePipelineDesc.label = "pattern compute pipeline";
    computePipelineDesc.shader = computeShader;
    computePipelineDesc.layout = computePipelineLayout;
    ArhiPipeline computePipeline = arhi_device_create_compute_pipeline(device, &computePipelineDesc);
    if (!arhi_handle_valid(computePipeline)) {
        fprintf(stderr, "[example] ERROR: failed to create compute pipeline\n");
        example_blit_pipeline_destroy(blit);
        example_runtime_shader_library_destroy(shaderLibrary);
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }

    ComputeContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.device = device;
    ctx.bindGroupLayout = computeBindGroupLayout;
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        ArhiBufferDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.label = "pattern uniform";
        desc.size = sizeof(ComputeUniforms);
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

        ComputeUniforms uniforms;
        memset(&uniforms, 0, sizeof(uniforms));
        uniforms.resolution[0] = (float)frame.width;
        uniforms.resolution[1] = (float)frame.height;
        uniforms.time = options.headless
                            ? (float)frameCounter * 0.6f
                            : (float)(example_window_time_seconds(window) - startTime);
        uniforms.padding = 0.0f;
        arhi_device_update_buffer(device, ctx.uniformBuffers[frame.slot], &uniforms,
                                  sizeof(uniforms), 0);

        const uint32_t groupsX = (frame.width + 7) / 8;
        const uint32_t groupsY = (frame.height + 7) / 8;
        arhi_command_encoder_begin_compute_pass(frame.encoder);
        arhi_command_encoder_set_pipeline(frame.encoder, computePipeline);
        arhi_command_encoder_set_bind_group(frame.encoder, 0, ctx.bindGroups[frame.slot]);
        arhi_command_encoder_dispatch(frame.encoder, groupsX, groupsY, 1);
        arhi_command_encoder_end_compute_pass(frame.encoder);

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
    arhi_device_destroy_pipeline(device, computePipeline);
    arhi_device_destroy_pipeline_layout(device, computePipelineLayout);
    arhi_device_destroy_bind_group_layout(device, computeBindGroupLayout);
    arhi_device_destroy_shader_module(device, computeShader);
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        arhi_device_destroy_buffer(device, ctx.uniformBuffers[i]);
    }

    example_runtime_shader_library_destroy(shaderLibrary);
    arhi_device_destroy(device);
    example_window_destroy(window);
    return 0;
}
