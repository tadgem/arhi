// Fullscreen-triangle blit pipeline; mirrors arhi_example::BlitPipeline from
// the former C++ implementation.

#include "blit.h"

#include <stdlib.h>
#include <string.h>

struct ExampleBlitPipeline {
    ArhiDevice* device;
    ArhiShaderModule vertexShader;
    ArhiShaderModule fragmentShader;
    ArhiBindGroupLayout bindGroupLayout;
    ArhiPipelineLayout pipelineLayout;
    ArhiPipeline pipeline;
    ArhiBindGroup bindGroup;
    ArhiTextureView boundSource;
};

ExampleBlitPipeline* example_blit_pipeline_create(ArhiDevice* device, ExampleRuntimeShaderLibrary* shaders)
{
    ExampleBlitPipeline* pipeline = calloc(1, sizeof(*pipeline));
    if (pipeline == NULL) {
        return NULL;
    }
    pipeline->device = device;
    pipeline->vertexShader =
        example_runtime_shader_create_module(shaders, "blit.slang", "vsMain", ARHI_SHADER_STAGE_VERTEX,
                                             "blit vs");
    pipeline->fragmentShader =
        example_runtime_shader_create_module(shaders, "blit.slang", "fsMain", ARHI_SHADER_STAGE_FRAGMENT,
                                             "blit fs");
    if (!arhi_handle_valid(pipeline->vertexShader) || !arhi_handle_valid(pipeline->fragmentShader)) {
        return pipeline;
    }

    ArhiBindGroupLayoutEntry entry;
    memset(&entry, 0, sizeof(entry));
    entry.binding = 0;
    entry.visibility = ARHI_SHADER_STAGE_FRAGMENT;
    entry.type = ARHI_BINDING_TYPE_SAMPLED_TEXTURE;
    entry.format = ARHI_FORMAT_R8G8B8A8_UNORM;

    ArhiBindGroupLayoutDesc layoutDesc;
    memset(&layoutDesc, 0, sizeof(layoutDesc));
    layoutDesc.label = "blit bind group layout";
    layoutDesc.entries = &entry;
    layoutDesc.entryCount = 1;
    pipeline->bindGroupLayout = arhi_device_create_bind_group_layout(device, &layoutDesc);
    if (!arhi_handle_valid(pipeline->bindGroupLayout)) {
        return pipeline;
    }

    ArhiPipelineLayoutDesc pipelineLayoutDesc;
    memset(&pipelineLayoutDesc, 0, sizeof(pipelineLayoutDesc));
    pipelineLayoutDesc.label = "blit pipeline layout";
    pipelineLayoutDesc.bindGroupLayouts = &pipeline->bindGroupLayout;
    pipelineLayoutDesc.bindGroupLayoutCount = 1;
    pipeline->pipelineLayout = arhi_device_create_pipeline_layout(device, &pipelineLayoutDesc);
    if (!arhi_handle_valid(pipeline->pipelineLayout)) {
        return pipeline;
    }

    ArhiRenderPipelineDesc pipelineDesc;
    memset(&pipelineDesc, 0, sizeof(pipelineDesc));
    pipelineDesc.label = "fullscreen blit";
    pipelineDesc.vertexShader = pipeline->vertexShader;
    pipelineDesc.fragmentShader = pipeline->fragmentShader;
    pipelineDesc.topology = ARHI_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    pipelineDesc.cullMode = ARHI_CULL_MODE_NONE;
    pipelineDesc.colorTarget.format = arhi_device_color_format(device);
    pipelineDesc.colorTarget.blend = false;
    pipelineDesc.layout = pipeline->pipelineLayout;
    pipeline->pipeline = arhi_device_create_render_pipeline(device, &pipelineDesc);
    return pipeline;
}

// Tears down the cached bind group, if any.
static void blit_release_bind_group(ExampleBlitPipeline* pipeline)
{
    if (arhi_handle_valid(pipeline->boundSource)) {
        arhi_device_destroy_bind_group(pipeline->device, pipeline->bindGroup);
        pipeline->bindGroup = ARHI_HANDLE_INVALID;
        pipeline->boundSource = ARHI_HANDLE_INVALID;
    }
}

void example_blit_pipeline_destroy(ExampleBlitPipeline* pipeline)
{
    if (pipeline == NULL) {
        return;
    }
    blit_release_bind_group(pipeline);
    if (arhi_handle_valid(pipeline->pipeline)) {
        arhi_device_destroy_pipeline(pipeline->device, pipeline->pipeline);
        pipeline->pipeline = ARHI_HANDLE_INVALID;
    }
    if (arhi_handle_valid(pipeline->pipelineLayout)) {
        arhi_device_destroy_pipeline_layout(pipeline->device, pipeline->pipelineLayout);
        pipeline->pipelineLayout = ARHI_HANDLE_INVALID;
    }
    if (arhi_handle_valid(pipeline->bindGroupLayout)) {
        arhi_device_destroy_bind_group_layout(pipeline->device, pipeline->bindGroupLayout);
        pipeline->bindGroupLayout = ARHI_HANDLE_INVALID;
    }
    if (arhi_handle_valid(pipeline->vertexShader)) {
        arhi_device_destroy_shader_module(pipeline->device, pipeline->vertexShader);
        pipeline->vertexShader = ARHI_HANDLE_INVALID;
    }
    if (arhi_handle_valid(pipeline->fragmentShader)) {
        arhi_device_destroy_shader_module(pipeline->device, pipeline->fragmentShader);
        pipeline->fragmentShader = ARHI_HANDLE_INVALID;
    }
    free(pipeline);
}

bool example_blit_pipeline_valid(ExampleBlitPipeline* pipeline)
{
    return pipeline != NULL && arhi_handle_valid(pipeline->pipeline);
}

void example_blit_pipeline_draw(ExampleBlitPipeline* pipeline, ArhiCommandEncoder* encoder,
                                ArhiTextureView source, ArhiTextureView target)
{
    if (!arhi_handle_valid(pipeline->pipeline)) {
        return;
    }
    if (!arhi_handle_valid(pipeline->boundSource) || pipeline->boundSource != source) {
        blit_release_bind_group(pipeline);
        ArhiBindGroupEntry entry;
        memset(&entry, 0, sizeof(entry));
        entry.binding = 0;
        entry.resource.textureView = source;

        ArhiBindGroupDesc bindGroupDesc;
        memset(&bindGroupDesc, 0, sizeof(bindGroupDesc));
        bindGroupDesc.label = "blit bind group";
        bindGroupDesc.layout = pipeline->bindGroupLayout;
        bindGroupDesc.entries = &entry;
        bindGroupDesc.entryCount = 1;
        pipeline->bindGroup = arhi_device_create_bind_group(pipeline->device, &bindGroupDesc);
        if (!arhi_handle_valid(pipeline->bindGroup)) {
            return;
        }
        pipeline->boundSource = source;
    }

    ArhiRenderPassDesc pass;
    memset(&pass, 0, sizeof(pass));
    pass.colorTarget = target;
    pass.colorLoadOp = ARHI_LOAD_OP_CLEAR;
    pass.colorStoreOp = ARHI_STORE_OP_STORE;
    pass.clearColor[0] = 0.0f;
    pass.clearColor[1] = 0.0f;
    pass.clearColor[2] = 0.0f;
    pass.clearColor[3] = 1.0f;

    arhi_command_encoder_begin_render_pass(encoder, &pass);
    arhi_command_encoder_set_pipeline(encoder, pipeline->pipeline);
    arhi_command_encoder_set_bind_group(encoder, 0, pipeline->bindGroup);
    arhi_command_encoder_draw(encoder, 3, 1, 0, 0);
    arhi_command_encoder_end_render_pass(encoder);
}

void example_blit_pipeline_reset(ExampleBlitPipeline* pipeline)
{
    if (pipeline == NULL) {
        return;
    }
    blit_release_bind_group(pipeline);
}
