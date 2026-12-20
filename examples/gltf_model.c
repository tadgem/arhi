// glTF model example: loads a glTF 2.0 model (GLB, or glTF + external
// buffers) with cgltf -- vendored under examples/third_party/cgltf as an
// example-only dependency, never linked into the arhi library -- merges every
// triangle primitive into a single vertex/index pair, and spins the result
// around the Y axis exactly like the triangle examples: the same time-based
// rotation, camera, and pattern-texture shading (shaders/triangle.slang).

#define _POSIX_C_SOURCE 200809L

#include "args.h"
#include "pattern_texture.h"
#include "runtime_shader.h"
#include "shader.h"
#include "window.h"

#include "cgltf.h"

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// Same interleaved layout as the triangle examples: position, color, uv.
typedef struct ExampleVertex {
    float position[3];
    float color[3];
    float uv[2];
} ExampleVertex;

// Merged mesh built from the glTF primitives.
typedef struct ExampleMesh {
    ExampleVertex* vertices; // owned
    uint32_t vertexCount;
    uint32_t* indices; // owned
    uint32_t indexCount;
} ExampleMesh;

// Everything the render loop owns, so error paths can tear down in one call
// (mirrors the RayTraceContext pattern of the ray traced triangle example).
typedef struct GltfContext {
    ArhiDevice* device;
    ExampleWindow* window;
    ArhiBuffer vertexBuffer;
    ArhiBuffer indexBuffer;
    ArhiBuffer uniformBuffers[ARHI_MAX_FRAMES_IN_FLIGHT];
    ArhiTexture patternTexture;
    ArhiTextureView patternView;
    ArhiSampler patternSampler;
    ExampleRuntimeShaderLibrary* shaderLibrary;
    ArhiShaderModule vertexShader;
    ArhiShaderModule fragmentShader;
    ArhiBindGroupLayout bindGroupLayout;
    ArhiPipelineLayout pipelineLayout;
    ArhiBindGroup bindGroups[ARHI_MAX_FRAMES_IN_FLIGHT];
    ArhiPipeline pipeline;
} GltfContext;

static void free_mesh(ExampleMesh* mesh)
{
    free(mesh->vertices);
    mesh->vertices = NULL;
    free(mesh->indices);
    mesh->indices = NULL;
    mesh->vertexCount = 0;
    mesh->indexCount = 0;
}

// Column-major transform (same layout as ArhiMat4): applies M * point.
static void transform_point(const float matrix[16], float point[3])
{
    const float x = point[0];
    const float y = point[1];
    const float z = point[2];
    point[0] = matrix[0] * x + matrix[4] * y + matrix[8] * z + matrix[12];
    point[1] = matrix[1] * x + matrix[5] * y + matrix[9] * z + matrix[13];
    point[2] = matrix[2] * x + matrix[6] * y + matrix[10] * z + matrix[14];
}

static const char* cgltf_result_name(cgltf_result result)
{
    switch (result) {
    case cgltf_result_success:
        return "success";
    case cgltf_result_data_too_short:
        return "data too short";
    case cgltf_result_unknown_format:
        return "unknown format";
    case cgltf_result_invalid_json:
        return "invalid JSON";
    case cgltf_result_invalid_gltf:
        return "invalid glTF";
    case cgltf_result_invalid_options:
        return "invalid options";
    case cgltf_result_file_not_found:
        return "file not found";
    case cgltf_result_io_error:
        return "I/O error";
    case cgltf_result_out_of_memory:
        return "out of memory";
    case cgltf_result_legacy_gltf:
        return "legacy glTF 1.0 (not supported)";
    case cgltf_result_max_enum:
        break;
    }
    return "unknown error";
}

static bool is_regular_file(const char* path)
{
    struct stat info;
    if (stat(path, &info) != 0) {
        return false;
    }
    return S_ISREG(info.st_mode);
}

// Mirrors example_find_shader_directory(): an explicit --model path wins;
// otherwise the bundled cube is looked up next to the executable, in the
// current working directory, and finally at the build-time default assets
// directory (ARHI_DEFAULT_ASSET_DIR, defined by CMake for this example).
static char* resolve_model_path(const char* requested)
{
    if (requested != NULL && requested[0] != '\0') {
        return strdup(requested);
    }

    char executablePath[PATH_MAX];
    const ssize_t linkLength = readlink("/proc/self/exe", executablePath, sizeof(executablePath) - 1);
    if (linkLength >= 0) {
        executablePath[linkLength] = '\0';
        char* separator = strrchr(executablePath, '/');
        if (separator != NULL) {
            *separator = '\0'; // executable directory
            char candidate[PATH_MAX + 32];
            snprintf(candidate, sizeof(candidate), "%s/assets/gltf_cube.glb", executablePath);
            if (is_regular_file(candidate)) {
                return strdup(candidate);
            }
        }
    }

    char workingDirectory[PATH_MAX];
    if (getcwd(workingDirectory, sizeof(workingDirectory)) != NULL) {
        char candidate[PATH_MAX + 32];
        snprintf(candidate, sizeof(candidate), "%s/assets/gltf_cube.glb", workingDirectory);
        if (is_regular_file(candidate)) {
            return strdup(candidate);
        }
    }

#ifdef ARHI_DEFAULT_ASSET_DIR
    char candidate[PATH_MAX + 32];
    snprintf(candidate, sizeof(candidate), ARHI_DEFAULT_ASSET_DIR "/gltf_cube.glb");
    return strdup(candidate);
#else
    return strdup("assets/gltf_cube.glb");
#endif
}

// First node referencing the mesh; meshes not attached to a node (rare) are
// rendered with an identity transform.
static const cgltf_node* find_mesh_node(const cgltf_data* model, const cgltf_mesh* mesh)
{
    for (cgltf_size i = 0; i < model->nodes_count; ++i) {
        if (model->nodes[i].mesh == mesh) {
            return &model->nodes[i];
        }
    }
    return NULL;
}

// Reads one triangle primitive into the merged mesh. Returns false only on
// allocation failure; primitives with missing/invalid data are skipped with
// a warning (the rest of the model still renders).
static bool append_primitive(const cgltf_primitive* prim, const cgltf_node* node,
                             ExampleMesh* mesh)
{
    const size_t baseVertex = mesh->vertexCount;
    const size_t baseIndex = mesh->indexCount;

    float* positions = NULL;
    float* colors = NULL;
    float* uvs = NULL;
    uint32_t* indices = NULL;
    size_t colorComponents = 0;
    size_t texcoordComponents = 0;
    bool result = false;

    const cgltf_accessor* positionAccessor =
        cgltf_find_accessor(prim, cgltf_attribute_type_position, 0);
    if (positionAccessor == NULL || positionAccessor->type != cgltf_type_vec3 ||
        positionAccessor->component_type != cgltf_component_type_r_32f ||
        positionAccessor->count == 0) {
        fprintf(stderr, "[example] WARN: skipping a primitive without a FLOAT VEC3 POSITION\n");
        result = true;
        goto cleanup;
    }

    const size_t vertexCount = positionAccessor->count;
    positions = malloc(vertexCount * 3 * sizeof(float));
    if (positions == NULL) {
        fprintf(stderr, "[example] ERROR: out of memory reading POSITION data\n");
        goto cleanup;
    }
    if (cgltf_accessor_unpack_floats(positionAccessor, positions, vertexCount * 3) !=
        vertexCount * 3) {
        fprintf(stderr, "[example] WARN: skipping a primitive with unreadable POSITION data\n");
        result = true;
        goto cleanup;
    }

    // COLOR_0 (optional): VEC3/VEC4 matching the vertex count; white otherwise.
    const cgltf_accessor* colorAccessor = cgltf_find_accessor(prim, cgltf_attribute_type_color, 0);
    if (colorAccessor != NULL) {
        if ((colorAccessor->type == cgltf_type_vec3 || colorAccessor->type == cgltf_type_vec4) &&
            colorAccessor->count == vertexCount) {
            colorComponents = cgltf_num_components(colorAccessor->type);
            colors = malloc(vertexCount * colorComponents * sizeof(float));
            if (colors == NULL) {
                fprintf(stderr, "[example] ERROR: out of memory reading COLOR_0 data\n");
                goto cleanup;
            }
            if (cgltf_accessor_unpack_floats(colorAccessor, colors, vertexCount * colorComponents) !=
                vertexCount * colorComponents) {
                fprintf(stderr, "[example] WARN: COLOR_0 data is unreadable; using white\n");
                free(colors);
                colors = NULL;
                colorComponents = 0;
            }
        } else {
            fprintf(stderr, "[example] WARN: COLOR_0 has an unexpected layout; using white\n");
        }
    }

    // TEXCOORD_0 (optional): VEC2/VEC3 matching the vertex count; (0, 0) otherwise.
    const cgltf_accessor* texcoordAccessor =
        cgltf_find_accessor(prim, cgltf_attribute_type_texcoord, 0);
    if (texcoordAccessor != NULL) {
        if ((texcoordAccessor->type == cgltf_type_vec2 || texcoordAccessor->type == cgltf_type_vec3) &&
            texcoordAccessor->count == vertexCount) {
            texcoordComponents = cgltf_num_components(texcoordAccessor->type);
            uvs = malloc(vertexCount * texcoordComponents * sizeof(float));
            if (uvs == NULL) {
                fprintf(stderr, "[example] ERROR: out of memory reading TEXCOORD_0 data\n");
                goto cleanup;
            }
            if (cgltf_accessor_unpack_floats(texcoordAccessor, uvs, vertexCount * texcoordComponents) !=
                vertexCount * texcoordComponents) {
                fprintf(stderr, "[example] WARN: TEXCOORD_0 data is unreadable; using (0, 0)\n");
                free(uvs);
                uvs = NULL;
                texcoordComponents = 0;
            }
        } else {
            fprintf(stderr, "[example] WARN: TEXCOORD_0 has an unexpected layout; using (0, 0)\n");
        }
    }

    // Bake the node's world transform into the positions.
    float world[16];
    memset(world, 0, sizeof(world));
    world[0] = world[5] = world[10] = world[15] = 1.0f;
    if (node != NULL) {
        cgltf_node_transform_world(node, world);
    }

    // Indices are read as u32 and validated against the vertex count.
    // Primitives without an index buffer use sequential indices (vertex order
    // is already triangle order).
    const cgltf_accessor* indexAccessor = prim->indices;
    const size_t indexCount = indexAccessor != NULL ? indexAccessor->count : vertexCount;
    if (indexCount == 0) {
        fprintf(stderr, "[example] WARN: skipping an empty primitive\n");
        result = true;
        goto cleanup;
    }
    indices = malloc(indexCount * sizeof(uint32_t));
    if (indices == NULL) {
        fprintf(stderr, "[example] ERROR: out of memory reading index data\n");
        goto cleanup;
    }
    if (indexAccessor != NULL) {
        if (cgltf_accessor_unpack_indices(indexAccessor, indices, sizeof(uint32_t), indexCount) !=
            indexCount) {
            fprintf(stderr, "[example] WARN: skipping a primitive with unreadable index data\n");
            result = true;
            goto cleanup;
        }
        for (size_t i = 0; i < indexCount; ++i) {
            if (indices[i] >= vertexCount) {
                fprintf(stderr, "[example] WARN: skipping a primitive with out-of-range indices\n");
                result = true;
                goto cleanup;
            }
        }
    } else {
        for (size_t i = 0; i < indexCount; ++i) {
            indices[i] = (uint32_t)i;
        }
    }

    // Interleave into the merged mesh.
    for (size_t i = 0; i < vertexCount; ++i) {
        ExampleVertex* vertex = &mesh->vertices[baseVertex + i];
        float point[3] = {positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2]};
        transform_point(world, point);
        vertex->position[0] = point[0];
        vertex->position[1] = point[1];
        vertex->position[2] = point[2];
        if (colors != NULL) {
            vertex->color[0] = colors[i * colorComponents];
            vertex->color[1] = colors[i * colorComponents + 1];
            vertex->color[2] = colors[i * colorComponents + 2];
        } else {
            vertex->color[0] = 1.0f;
            vertex->color[1] = 1.0f;
            vertex->color[2] = 1.0f;
        }
        if (uvs != NULL) {
            vertex->uv[0] = uvs[i * texcoordComponents];
            vertex->uv[1] = uvs[i * texcoordComponents + 1];
        } else {
            vertex->uv[0] = 0.0f;
            vertex->uv[1] = 0.0f;
        }
    }

    // Copy the validated indices into the merged mesh (the temporary array
    // is freed at cleanup, so the merge must not alias it).
    for (size_t i = 0; i < indexCount; ++i) {
        mesh->indices[baseIndex + i] = indices[i];
    }
    mesh->vertexCount += (uint32_t)vertexCount;
    mesh->indexCount += (uint32_t)indexCount;
    result = true;

cleanup:
    free(positions);
    free(colors);
    free(uvs);
    free(indices);
    if (result == false) {
        // Roll back any partial write (none happens in practice: the mesh is
        // only appended to after every read succeeded).
        mesh->vertexCount = (uint32_t)baseVertex;
        mesh->indexCount = (uint32_t)baseIndex;
    }
    return result;
}

// Merges every triangle primitive of every mesh in the file into one
// vertex/index pair. Pass 1 bounds the allocation sizes; pass 2 fills them.
static bool build_mesh(const cgltf_data* model, ExampleMesh* mesh)
{
    size_t vertexUpper = 0;
    size_t indexUpper = 0;
    for (cgltf_size m = 0; m < model->meshes_count; ++m) {
        const cgltf_mesh* meshData = &model->meshes[m];
        for (cgltf_size p = 0; p < meshData->primitives_count; ++p) {
            const cgltf_primitive* prim = &meshData->primitives[p];
            if (prim->type != cgltf_primitive_type_triangles) {
                continue;
            }
            const cgltf_accessor* position =
                cgltf_find_accessor(prim, cgltf_attribute_type_position, 0);
            const size_t positionCount = position != NULL ? position->count : 0;
            vertexUpper += positionCount;
            indexUpper += prim->indices != NULL ? prim->indices->count : positionCount;
        }
    }

    if (vertexUpper == 0 || indexUpper == 0) {
        fprintf(stderr, "[example] ERROR: the model contains no renderable triangle geometry\n");
        return false;
    }
    if (vertexUpper > UINT32_MAX || indexUpper > UINT32_MAX) {
        fprintf(stderr, "[example] ERROR: the model is too large (%zu vertices, %zu indices)\n",
                vertexUpper, indexUpper);
        return false;
    }

    mesh->vertices = malloc(vertexUpper * sizeof(ExampleVertex));
    mesh->indices = malloc(indexUpper * sizeof(uint32_t));
    if (mesh->vertices == NULL || mesh->indices == NULL) {
        fprintf(stderr, "[example] ERROR: out of memory merging the model\n");
        free_mesh(mesh);
        return false;
    }

    for (cgltf_size m = 0; m < model->meshes_count; ++m) {
        const cgltf_mesh* meshData = &model->meshes[m];
        const cgltf_node* node = find_mesh_node(model, meshData);
        for (cgltf_size p = 0; p < meshData->primitives_count; ++p) {
            const cgltf_primitive* prim = &meshData->primitives[p];
            if (prim->type != cgltf_primitive_type_triangles) {
                continue;
            }
            if (!append_primitive(prim, node, mesh)) {
                return false; // append_primitive already reported the error
            }
        }
    }
    return true;
}

// Tears down everything in the context, in the same order as the triangle
// examples. Handles are validity-checked because early-exit paths may not
// have created all resources yet.
static void gltf_context_destroy(GltfContext* ctx)
{
    if (ctx->device != NULL) {
        arhi_device_wait_idle(ctx->device);
        for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
            if (arhi_handle_valid(ctx->bindGroups[i])) {
                arhi_device_destroy_bind_group(ctx->device, ctx->bindGroups[i]);
                ctx->bindGroups[i] = ARHI_HANDLE_INVALID;
            }
        }
        if (arhi_handle_valid(ctx->pipeline)) {
            arhi_device_destroy_pipeline(ctx->device, ctx->pipeline);
            ctx->pipeline = ARHI_HANDLE_INVALID;
        }
        if (arhi_handle_valid(ctx->pipelineLayout)) {
            arhi_device_destroy_pipeline_layout(ctx->device, ctx->pipelineLayout);
            ctx->pipelineLayout = ARHI_HANDLE_INVALID;
        }
        if (arhi_handle_valid(ctx->bindGroupLayout)) {
            arhi_device_destroy_bind_group_layout(ctx->device, ctx->bindGroupLayout);
            ctx->bindGroupLayout = ARHI_HANDLE_INVALID;
        }
        if (arhi_handle_valid(ctx->vertexShader)) {
            arhi_device_destroy_shader_module(ctx->device, ctx->vertexShader);
            ctx->vertexShader = ARHI_HANDLE_INVALID;
        }
        if (arhi_handle_valid(ctx->fragmentShader)) {
            arhi_device_destroy_shader_module(ctx->device, ctx->fragmentShader);
            ctx->fragmentShader = ARHI_HANDLE_INVALID;
        }
        for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
            if (arhi_handle_valid(ctx->uniformBuffers[i])) {
                arhi_device_destroy_buffer(ctx->device, ctx->uniformBuffers[i]);
                ctx->uniformBuffers[i] = ARHI_HANDLE_INVALID;
            }
        }
        if (arhi_handle_valid(ctx->patternView)) {
            arhi_device_destroy_texture_view(ctx->device, ctx->patternView);
            ctx->patternView = ARHI_HANDLE_INVALID;
        }
        if (arhi_handle_valid(ctx->patternTexture)) {
            arhi_device_destroy_texture(ctx->device, ctx->patternTexture);
            ctx->patternTexture = ARHI_HANDLE_INVALID;
        }
        if (arhi_handle_valid(ctx->patternSampler)) {
            arhi_device_destroy_sampler(ctx->device, ctx->patternSampler);
            ctx->patternSampler = ARHI_HANDLE_INVALID;
        }
        if (arhi_handle_valid(ctx->indexBuffer)) {
            arhi_device_destroy_buffer(ctx->device, ctx->indexBuffer);
            ctx->indexBuffer = ARHI_HANDLE_INVALID;
        }
        if (arhi_handle_valid(ctx->vertexBuffer)) {
            arhi_device_destroy_buffer(ctx->device, ctx->vertexBuffer);
            ctx->vertexBuffer = ARHI_HANDLE_INVALID;
        }
        if (ctx->shaderLibrary != NULL) {
            example_runtime_shader_library_destroy(ctx->shaderLibrary);
            ctx->shaderLibrary = NULL;
        }
        arhi_device_destroy(ctx->device);
        ctx->device = NULL;
    }
    if (ctx->window != NULL) {
        example_window_destroy(ctx->window);
        ctx->window = NULL;
    }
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

    // Load the model before touching the GPU so path/format errors fail fast.
    char* modelPath = resolve_model_path(options.model);
    if (modelPath == NULL) {
        fprintf(stderr, "[example] ERROR: failed to resolve the glTF model path\n");
        return 1;
    }

    cgltf_options cgltfOptions = {0};
    cgltf_data* model = NULL;
    cgltf_result result = cgltf_parse_file(&cgltfOptions, modelPath, &model);
    if (result != cgltf_result_success) {
        fprintf(stderr, "[example] ERROR: failed to parse '%s': %s\n",
                modelPath, cgltf_result_name(result));
        free(modelPath);
        return 1;
    }
    result = cgltf_load_buffers(&cgltfOptions, model, modelPath);
    if (result != cgltf_result_success) {
        fprintf(stderr, "[example] ERROR: failed to load buffers for '%s': %s\n",
                modelPath, cgltf_result_name(result));
        cgltf_free(model);
        free(modelPath);
        return 1;
    }
    result = cgltf_validate(model);
    if (result != cgltf_result_success) {
        fprintf(stderr, "[example] ERROR: '%s' failed validation: %s\n",
                modelPath, cgltf_result_name(result));
        cgltf_free(model);
        free(modelPath);
        return 1;
    }

    ExampleMesh mesh = {0};
    if (!build_mesh(model, &mesh)) {
        cgltf_free(model);
        free(modelPath);
        return 1;
    }
    if (mesh.vertexCount == 0 || mesh.indexCount == 0) {
        fprintf(stderr, "[example] ERROR: the model produced no renderable geometry\n");
        cgltf_free(model);
        free(modelPath);
        return 1;
    }
    printf("[example] gltf_model loaded '%s': %u vertices, %u triangles\n",
           modelPath, mesh.vertexCount, mesh.indexCount / 3);

    ExampleWindow* window = NULL;
    ArhiDeviceDesc deviceDesc;
    memset(&deviceDesc, 0, sizeof(deviceDesc));
    deviceDesc.applicationName = "arhi gltf model";
    deviceDesc.backend = options.backend;
    deviceDesc.enableValidation = true;
    deviceDesc.width = options.width;
    deviceDesc.height = options.height;
    if (!options.headless) {
        window = example_window_create(options.width, options.height, "ARHI - glTF Model");
        if (window == NULL) {
            free_mesh(&mesh);
            cgltf_free(model);
            free(modelPath);
            return 1;
        }
        deviceDesc.window = example_window_native_window(window);
    }

    GltfContext ctx = {0};
    ctx.window = window;
    ArhiDevice* device = arhi_device_create(&deviceDesc);
    if (device == NULL) {
        gltf_context_destroy(&ctx);
        free_mesh(&mesh);
        cgltf_free(model);
        free(modelPath);
        return 1;
    }
    ctx.device = device;
    printf("[example] gltf_model backend=%s device=%s\n",
           arhi_backend_name(arhi_device_backend(device)), arhi_device_device_name(device));

    ArhiBufferDesc vertexBufferDesc;
    memset(&vertexBufferDesc, 0, sizeof(vertexBufferDesc));
    vertexBufferDesc.label = "gltf model vertices";
    vertexBufferDesc.size = (size_t)mesh.vertexCount * sizeof(ExampleVertex);
    vertexBufferDesc.usage = ARHI_BUFFER_USAGE_VERTEX;
    ctx.vertexBuffer = arhi_device_create_buffer(device, &vertexBufferDesc);
    arhi_device_update_buffer(device, ctx.vertexBuffer, mesh.vertices,
                              (size_t)mesh.vertexCount * sizeof(ExampleVertex), 0);

    ArhiBufferDesc indexBufferDesc;
    memset(&indexBufferDesc, 0, sizeof(indexBufferDesc));
    indexBufferDesc.label = "gltf model indices";
    indexBufferDesc.size = (size_t)mesh.indexCount * sizeof(uint32_t);
    indexBufferDesc.usage = ARHI_BUFFER_USAGE_INDEX;
    ctx.indexBuffer = arhi_device_create_buffer(device, &indexBufferDesc);
    arhi_device_update_buffer(device, ctx.indexBuffer, mesh.indices,
                              (size_t)mesh.indexCount * sizeof(uint32_t), 0);

    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        ArhiBufferDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.label = "gltf model MVP uniform";
        desc.size = 16 * sizeof(float);
        desc.usage = ARHI_BUFFER_USAGE_UNIFORM;
        desc.hostVisible = true;
        ctx.uniformBuffers[i] = arhi_device_create_buffer(device, &desc);
    }

    ctx.patternTexture = example_create_pattern_texture(device);
    ctx.patternView = arhi_device_create_texture_view(device, ctx.patternTexture);
    ArhiSamplerDesc samplerDesc;
    memset(&samplerDesc, 0, sizeof(samplerDesc));
    samplerDesc.label = "gltf model pattern sampler";
    samplerDesc.linear = true;
    samplerDesc.repeat = false;
    ctx.patternSampler = arhi_device_create_sampler(device, &samplerDesc);

    ctx.shaderLibrary = example_runtime_shader_library_create(device);
    if (ctx.shaderLibrary != NULL) {
        ctx.vertexShader = example_runtime_shader_create_module(
            ctx.shaderLibrary, "triangle.slang", "vsMain", ARHI_SHADER_STAGE_VERTEX, "gltf model vs");
        ctx.fragmentShader = example_runtime_shader_create_module(
            ctx.shaderLibrary, "triangle.slang", "fsMain", ARHI_SHADER_STAGE_FRAGMENT, "gltf model fs");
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
    bindGroupLayoutDesc.label = "gltf model bind group layout";
    bindGroupLayoutDesc.entries = layoutEntries;
    bindGroupLayoutDesc.entryCount = 3;
    ctx.bindGroupLayout = arhi_device_create_bind_group_layout(device, &bindGroupLayoutDesc);

    ArhiBindGroupLayout pipelineLayouts[1] = {ctx.bindGroupLayout};
    ArhiPipelineLayoutDesc pipelineLayoutDesc;
    memset(&pipelineLayoutDesc, 0, sizeof(pipelineLayoutDesc));
    pipelineLayoutDesc.label = "gltf model pipeline layout";
    pipelineLayoutDesc.bindGroupLayouts = pipelineLayouts;
    pipelineLayoutDesc.bindGroupLayoutCount = 1;
    ctx.pipelineLayout = arhi_device_create_pipeline_layout(device, &pipelineLayoutDesc);

    for (uint32_t i = 0; i < ARHI_MAX_FRAMES_IN_FLIGHT; ++i) {
        ArhiBindGroupEntry entries[3];
        memset(entries, 0, sizeof(entries));
        entries[0].binding = 0;
        entries[0].resource.buffer = ctx.uniformBuffers[i];
        entries[1].binding = 1;
        entries[1].resource.textureView = ctx.patternView;
        entries[2].binding = 2;
        entries[2].resource.sampler = ctx.patternSampler;

        ArhiBindGroupDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.label = "gltf model bind group";
        desc.layout = ctx.bindGroupLayout;
        desc.entries = entries;
        desc.entryCount = 3;
        ctx.bindGroups[i] = arhi_device_create_bind_group(device, &desc);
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
    pipelineDesc.label = "gltf model pipeline";
    pipelineDesc.vertexShader = ctx.vertexShader;
    pipelineDesc.fragmentShader = ctx.fragmentShader;
    pipelineDesc.vertexBuffers = &vertexLayout;
    pipelineDesc.vertexBufferCount = 1;
    pipelineDesc.topology = ARHI_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    pipelineDesc.cullMode = ARHI_CULL_MODE_NONE;
    pipelineDesc.colorTarget.format = arhi_device_color_format(device);
    pipelineDesc.colorTarget.blend = false;
    pipelineDesc.layout = ctx.pipelineLayout;
    ctx.pipeline = arhi_device_create_render_pipeline(device, &pipelineDesc);

    if (!arhi_handle_valid(ctx.vertexBuffer) || !arhi_handle_valid(ctx.indexBuffer) ||
        !arhi_handle_valid(ctx.uniformBuffers[0]) || !arhi_handle_valid(ctx.uniformBuffers[1]) ||
        !arhi_handle_valid(ctx.patternTexture) || !arhi_handle_valid(ctx.patternView) ||
        !arhi_handle_valid(ctx.patternSampler) || ctx.shaderLibrary == NULL ||
        !arhi_handle_valid(ctx.vertexShader) || !arhi_handle_valid(ctx.fragmentShader) ||
        !arhi_handle_valid(ctx.bindGroupLayout) || !arhi_handle_valid(ctx.pipelineLayout) ||
        !arhi_handle_valid(ctx.bindGroups[0]) || !arhi_handle_valid(ctx.bindGroups[1]) ||
        !arhi_handle_valid(ctx.pipeline)) {
        fprintf(stderr, "[example] ERROR: failed to create gltf model render resources\n");
        gltf_context_destroy(&ctx);
        free_mesh(&mesh);
        cgltf_free(model);
        free(modelPath);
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
            gltf_context_destroy(&ctx);
            free_mesh(&mesh);
            cgltf_free(model);
            free(modelPath);
            return 1;
        }

        // Same spin as the triangle examples: rotate around Y over time (with
        // a fixed X tilt), viewed from +Z, perspective-projected.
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
        arhi_device_update_buffer(device, ctx.uniformBuffers[frame.slot], mvpRows,
                                  sizeof(mvpRows), 0);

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
        arhi_command_encoder_set_pipeline(frame.encoder, ctx.pipeline);
        arhi_command_encoder_set_bind_group(frame.encoder, 0, ctx.bindGroups[frame.slot]);
        arhi_command_encoder_set_vertex_buffer(frame.encoder, 0, ctx.vertexBuffer, 0);
        arhi_command_encoder_set_index_buffer(frame.encoder, ctx.indexBuffer,
                                              ARHI_INDEX_FORMAT_U32, 0);
        arhi_command_encoder_draw_indexed(frame.encoder, mesh.indexCount, 1, 0, 0, 0);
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
            // Mirrors the triangle examples: a failed readback leaves an empty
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
                gltf_context_destroy(&ctx);
                free_mesh(&mesh);
                cgltf_free(model);
                free(modelPath);
                return 1;
            }
            free(pixels);
        }
    }

    gltf_context_destroy(&ctx);
    free_mesh(&mesh);
    cgltf_free(model);
    free(modelPath);
    return 0;
}
