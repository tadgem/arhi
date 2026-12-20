// Raster triangle example; mirrors examples/raster_triangle.cpp from the
// former C++ implementation.

#include "args.h"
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
    deviceDesc.applicationName = "arhi raster triangle";
    deviceDesc.backend = options.backend;
    deviceDesc.enableValidation = true;
    deviceDesc.width = options.width;
    deviceDesc.height = options.height;
    if (!options.headless) {
        window = example_window_create(options.width, options.height, "ARHI - Raster Triangle");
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
    printf("[example] raster_triangle backend=%s device=%s\n",
           arhi_backend_name(arhi_device_backend(device)), arhi_device_device_name(device));

    static const ExampleVertex vertices[3] = {
        {{0.0f, 0.65f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.5f, 0.0f}},
        {{-0.6f, -0.55f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}},
        {{0.6f, -0.55f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
    };
    static const uint16_t indices[3] = {0, 1, 2};

    ArhiBufferDesc vertexBufferDesc;
    memset(&vertexBufferDesc, 0, sizeof(vertexBufferDesc));
    vertexBufferDesc.label = "triangle vertices";
    vertexBufferDesc.size = sizeof(vertices);
    vertexBufferDesc.usage = ARHI_BUFFER_USAGE_VERTEX;
    ArhiBuffer vertexBuffer = arhi_device_create_buffer(device, &vertexBufferDesc);
    arhi_device_update_buffer(device, vertexBuffer, vertices, sizeof(vertices), 0);

    ArhiBufferDesc indexBufferDesc;
    memset(&indexBufferDesc, 0, sizeof(indexBufferDesc));
    indexBufferDesc.label = "triangle indices";
    indexBufferDesc.size = sizeof(indices);
    indexBufferDesc.usage = ARHI_BUFFER_USAGE_INDEX;
    ArhiBuffer indexBuffer = arhi_device_create_buffer(device, &indexBufferDesc);
    arhi_device_update_buffer(device, indexBuffer, indices, sizeof(indices), 0);

    ArhiBuffer uniformBuffers[ARHI_MAX_FRAMES_IN_FLIGHT];
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        ArhiBufferDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.label = "triangle MVP uniform";
        desc.size = 16 * sizeof(float);
        desc.usage = ARHI_BUFFER_USAGE_UNIFORM;
        desc.hostVisible = true;
        uniformBuffers[i] = arhi_device_create_buffer(device, &desc);
    }

    ArhiTexture patternTexture = example_create_pattern_texture(device);
    ArhiTextureView patternView = arhi_device_create_texture_view(device, patternTexture);
    ArhiSamplerDesc samplerDesc;
    memset(&samplerDesc, 0, sizeof(samplerDesc));
    samplerDesc.label = "triangle pattern sampler";
    samplerDesc.linear = true;
    samplerDesc.repeat = false;
    ArhiSampler patternSampler = arhi_device_create_sampler(device, &samplerDesc);
    if (!arhi_handle_valid(patternTexture) || !arhi_handle_valid(patternView) ||
        !arhi_handle_valid(patternSampler)) {
        fprintf(stderr, "[example] ERROR: failed to create triangle texture resources\n");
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
    ArhiShaderModule vertexShader =
        example_runtime_shader_create_module(shaderLibrary, "triangle.slang", "vsMain",
                                             ARHI_SHADER_STAGE_VERTEX, "triangle vs");
    ArhiShaderModule fragmentShader =
        example_runtime_shader_create_module(shaderLibrary, "triangle.slang", "fsMain",
                                             ARHI_SHADER_STAGE_FRAGMENT, "triangle fs");
    if (!arhi_handle_valid(vertexShader) || !arhi_handle_valid(fragmentShader)) {
        fprintf(stderr, "[example] ERROR: failed to compile triangle shaders\n");
        example_runtime_shader_library_destroy(shaderLibrary);
        arhi_device_destroy(device);
        example_window_destroy(window);
        return 1;
    }

    ArhiBindGroupLayoutEntry layoutEntries[3];
    memset(layoutEntries, 0, sizeof(layoutEntries));
    layoutEntries[0].binding = 0;
    layoutEntries[0].visibility = ARHI_SHADER_STAGE_VERTEX;
    layoutEntries[0].type = ARHI_BINDING_TYPE_UNIFORM_BUFFER;
    layoutEntries[1].binding = 1;
    layoutEntries[1].visibility = ARHI_SHADER_STAGE_FRAGMENT;
    layoutEntries[1].type = ARHI_BINDING_TYPE_SAMPLED_TEXTURE;
    layoutEntries[1].format = ARHI_FORMAT_R8G8B8A8_UNORM;
    layoutEntries[2].binding = 2;
    layoutEntries[2].visibility = ARHI_SHADER_STAGE_FRAGMENT;
    layoutEntries[2].type = ARHI_BINDING_TYPE_SAMPLER;

    ArhiBindGroupLayoutDesc bindGroupLayoutDesc;
    memset(&bindGroupLayoutDesc, 0, sizeof(bindGroupLayoutDesc));
    bindGroupLayoutDesc.label = "triangle bind group layout";
    bindGroupLayoutDesc.entries = layoutEntries;
    bindGroupLayoutDesc.entryCount = 3;
    ArhiBindGroupLayout bindGroupLayout = arhi_device_create_bind_group_layout(device, &bindGroupLayoutDesc);

    ArhiBindGroupLayout pipelineLayouts[1] = {bindGroupLayout};
    ArhiPipelineLayoutDesc pipelineLayoutDesc;
    memset(&pipelineLayoutDesc, 0, sizeof(pipelineLayoutDesc));
    pipelineLayoutDesc.label = "triangle pipeline layout";
    pipelineLayoutDesc.bindGroupLayouts = pipelineLayouts;
    pipelineLayoutDesc.bindGroupLayoutCount = 1;
    ArhiPipelineLayout pipelineLayout = arhi_device_create_pipeline_layout(device, &pipelineLayoutDesc);

    ArhiBindGroup bindGroups[ARHI_MAX_FRAMES_IN_FLIGHT];
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        ArhiBindGroupEntry entries[3];
        memset(entries, 0, sizeof(entries));
        entries[0].binding = 0;
        entries[0].resource.buffer = uniformBuffers[i];
        entries[1].binding = 1;
        entries[1].resource.textureView = patternView;
        entries[2].binding = 2;
        entries[2].resource.sampler = patternSampler;

        ArhiBindGroupDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.label = "triangle bind group";
        desc.layout = bindGroupLayout;
        desc.entries = entries;
        desc.entryCount = 3;
        bindGroups[i] = arhi_device_create_bind_group(device, &desc);
    }

    ArhiVertexAttribute vertexAttributes[3] = {
        {0, ARHI_VERTEX_FORMAT_FLOAT3, 0},
        {1, ARHI_VERTEX_FORMAT_FLOAT3, 12},
        {2, ARHI_VERTEX_FORMAT_FLOAT2, 24},
    };
    ArhiVertexBufferLayout vertexLayout;
    memset(&vertexLayout, 0, sizeof(vertexLayout));
    vertexLayout.stride = sizeof(ExampleVertex);
    vertexLayout.attributes = vertexAttributes;
    vertexLayout.attributeCount = 3;

    ArhiRenderPipelineDesc pipelineDesc;
    memset(&pipelineDesc, 0, sizeof(pipelineDesc));
    pipelineDesc.label = "raster triangle pipeline";
    pipelineDesc.vertexShader = vertexShader;
    pipelineDesc.fragmentShader = fragmentShader;
    pipelineDesc.vertexBuffers = &vertexLayout;
    pipelineDesc.vertexBufferCount = 1;
    pipelineDesc.topology = ARHI_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    pipelineDesc.cullMode = ARHI_CULL_MODE_NONE;
    pipelineDesc.colorTarget.format = arhi_device_color_format(device);
    pipelineDesc.colorTarget.blend = false;
    pipelineDesc.layout = pipelineLayout;
    ArhiPipeline pipeline = arhi_device_create_render_pipeline(device, &pipelineDesc);

    if (!arhi_handle_valid(pipeline)) {
        fprintf(stderr, "[example] ERROR: failed to create raster pipeline\n");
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

        ArhiFrameInfo frame = arhi_device_begin_frame(device);
        if (frame.encoder == NULL) {
            fprintf(stderr, "[example] ERROR: beginFrame failed\n");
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

        float mvpRows[16];
        example_pack_mat4_rows(&mvp, mvpRows);
        arhi_device_update_buffer(device, uniformBuffers[frame.slot], mvpRows, sizeof(mvpRows), 0);

        ArhiRenderPassDesc pass;
        memset(&pass, 0, sizeof(pass));
        pass.colorTarget = frame.colorTarget;
        pass.colorLoadOp = ARHI_LOAD_OP_CLEAR;
        pass.colorStoreOp = ARHI_STORE_OP_STORE;
        pass.clearColor[0] = 0.02f;
        pass.clearColor[1] = 0.03f;
        pass.clearColor[2] = 0.06f;
        pass.clearColor[3] = 1.0f;

        arhi_command_encoder_begin_render_pass(frame.encoder, &pass);
        arhi_command_encoder_set_pipeline(frame.encoder, pipeline);
        arhi_command_encoder_set_bind_group(frame.encoder, 0, bindGroups[frame.slot]);
        arhi_command_encoder_set_vertex_buffer(frame.encoder, 0, vertexBuffer, 0);
        arhi_command_encoder_set_index_buffer(frame.encoder, indexBuffer, ARHI_INDEX_FORMAT_U16, 0);
        arhi_command_encoder_draw_indexed(frame.encoder, 3, 1, 0, 0, 0);
        arhi_command_encoder_end_render_pass(frame.encoder);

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
            // Mirrors the C++ version: a failed readback leaves an empty
            // pixel buffer, which writePpm rejects with its own message.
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
                example_runtime_shader_library_destroy(shaderLibrary);
                arhi_device_destroy(device);
                example_window_destroy(window);
                return 1;
            }
            free(pixels);
        }
    }

    arhi_device_wait_idle(device);
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        arhi_device_destroy_bind_group(device, bindGroups[i]);
    }
    arhi_device_destroy_pipeline(device, pipeline);
    arhi_device_destroy_pipeline_layout(device, pipelineLayout);
    arhi_device_destroy_bind_group_layout(device, bindGroupLayout);
    arhi_device_destroy_shader_module(device, vertexShader);
    arhi_device_destroy_shader_module(device, fragmentShader);
    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        arhi_device_destroy_buffer(device, uniformBuffers[i]);
    }
    arhi_device_destroy_texture_view(device, patternView);
    arhi_device_destroy_texture(device, patternTexture);
    arhi_device_destroy_sampler(device, patternSampler);
    arhi_device_destroy_buffer(device, indexBuffer);
    arhi_device_destroy_buffer(device, vertexBuffer);

    example_runtime_shader_library_destroy(shaderLibrary);
    arhi_device_destroy(device);
    example_window_destroy(window);
    return 0;
}
