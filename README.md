# ARHI

ARHI is a C11 rendering hardware interface (RHI) with two backends:

- **Vulkan** (`src/vulkan`): Vulkan 1.3 dynamic rendering, swapchain/window
  surface, compute, and hardware ray tracing (`VK_KHR_acceleration_structure`,
  `VK_KHR_ray_tracing_pipeline`).
- **WebGPU** (`src/webgpu`): WebGPU via `wgpu-native` (`webgpu.h`), swapchain/
  window surface, render and compute pipelines.

The API lives in `include/arhi/`. A single set of Slang shaders is
compiled at runtime to **SPIR-V** for Vulkan and **WGSL** for WebGPU using
Slang's in-process compiler API (`ArhiSlangCompiler`). Edits to
`shaders/*.slang` take effect on the next run without rebuilding.

## Features

- Backend-agnostic handles and descriptors for buffers, textures, samplers,
  shader modules, bind groups/layouts, pipelines, render passes, compute
  dispatches, and frame presentation.
- Buffer and texture uploads (`arhi_device_update_buffer`,
  `arhi_device_update_texture`) with built-in staging and layout transitions
  on both backends.
- Built-in allocator interface (`ArhiAllocator`, `arhi_device_allocator()`):
  - **Vulkan**: suballocating `VkDeviceMemory` block allocator with
    alignment-aware free lists, coalescing, persistently mapped host-visible
    blocks, device-address-aware blocks, and allocation statistics.
  - **WebGPU**: resource/upload allocator that tracks live/peak logical
    allocations, alignment-rounded sizes, blocks, and upload traffic for the
    WebGPU-owned memory.
- Runtime Slang shader compilation (`ArhiSlangCompiler`) using the bundled
  Slang compiler library (`ARHI_BUNDLE_SLANG`), targeting SPIR-V and WGSL from
  the same `.slang` source. The CMake build-time shader helper remains
  available for shaders that stay static during development.
- Headless offscreen rendering and readback for tests/CI, in addition to
  GLFW windowed surfaces (X11 and Wayland on Linux).
- Warning-free code enforced with `-Wall -Wextra -Werror` (or `/W4 /WX`).

## Building

Requirements: CMake 3.24+, C11 compiler, Vulkan headers/loader, GLFW 3
(`pkg-config`), and network access only on the first configure when bundling
Slang/wgpu-native. Linux X11 and Wayland development headers are needed for
GLFW native access. ARHI links the Slang runtime compiler library
(`libslang.so` / `libslang-compiler.so`, bundled by default) for runtime shader
compilation.

```sh
cmake -S repos/arhi -B repos/arhi/build -G Ninja
cmake --build repos/arhi/build
ctest --test-dir repos/arhi/build --output-on-failure
```

### CMake options

| Option | Default | Description |
| --- | --- | --- |
| `ARHI_BUNDLE_SLANG` | `ON` | Download a prebuilt Slang distribution into `build/_deps`; its headers and runtime library are linked for runtime shader compilation and its `slangc` is used by the optional CMake static-shader helper. Set to `OFF` to use an existing distribution via `ARHI_SLANG_ROOT` or `slangc` on `PATH`. |
| `ARHI_SLANG_ROOT` | empty | Path to an existing Slang distribution containing `include/slang.h`, `lib/libslang.so` (or platform equivalent), and `bin/slangc`. |
| `ARHI_SLANG_VERSION` | `2026.24.1` | Slang release to bundle. |
| `ARHI_BUNDLE_WGPU_NATIVE` | `ON` | Download wgpu-native (`webgpu.h` + `libwgpu_native`) into `build/_deps`. Set to `OFF` to use a system/existing SDK. |
| `ARHI_WGPU_ROOT` | empty | Path to an existing wgpu-native distribution containing `include/webgpu` and `lib`. |
| `ARHI_WGPU_NATIVE_VERSION` | `29.0.1.1` | wgpu-native release to bundle. |
| `ARHI_BUILD_EXAMPLES` | `ON` | Build the three example executables. |
| `ARHI_BUILD_TESTS` | `ON` | Build `arhi_check_image` and register CTest headless render tests. |

### Runtime shader compilation

`ArhiSlangCompiler` (`include/arhi/shader_compiler.h`,
`src/slang_compiler.c`) wraps Slang's runtime compilation API. It creates a
Slang global session once and, for each compile, a session configured with:

- target format `SLANG_SPIRV` / profile `spirv_1_5` (Vulkan) or `SLANG_WGSL`
  (WebGPU),
- column-major matrix layout,
- `VulkanUseEntryPointName` for SPIR-V so entry point names match the RHI
  `ShaderModuleDesc::entryPoint`,
- search paths for `#include`/`import` resolution.

It loads a module, finds the requested entry point, links, and returns the
generated SPIR-V or WGSL bytes plus diagnostics. The examples use
`examples/common/runtime_shader.{h,c}` (`ExampleRuntimeShaderLibrary`) to
compile `triangle.slang`, `blit.slang`, `compute_pattern.slang`, and
`raytrace.slang` at startup and upload the result through
`arhi_device_create_shader_module`.

The shaders directory is located in this order:

1. `ARHI_SHADER_DIR` environment variable (if set);
2. `shaders/` next to the executable;
3. `shaders/` in the current working directory;
4. the configured source shaders directory (`shaders/` in this repository).

Compilation failures print the Slang diagnostics to stderr.

### Optional build-time shader helper

`cmake/ArhiShaders.cmake` is still included and provides the
`arhi_compile_slang_shader(...)` / `arhi_finalize_shaders()` helpers for
shaders that will not change during development. For example:

```cmake
arhi_compile_slang_shader(NAME my_shader_vulkan
  SOURCE "${ARHI_SHADER_SOURCE_DIR}/my_shader.slang"
  ENTRY vsMain STAGE vertex BACKEND vulkan)
arhi_finalize_shaders()
```

It invokes the bundled `slangc` at build time to produce SPIR-V or WGSL and
embeds the result as a C byte array header under
`${ARHI_SHADER_INCLUDE_DIR}/arhi_shaders` via `cmake/EmbedShader.cmake`. The
existing example shaders are not registered with it; they are compiled at
runtime instead.

## Examples

All examples accept:

```
--backend <auto|vulkan|webgpu>   RHI backend (default: auto -> Vulkan, then WebGPU)
--headless                       Offscreen rendering (no window)
--width <pixels>                 Framebuffer width (default 960)
--height <pixels>                Framebuffer height (default 540)
--frames <count>                 Quit after N frames
--screenshot <path.ppm>          Save the last headless frame as a PPM image
--model <path>                   glTF model to load (gltf_model example only)
--help
```

Built executables are placed in `build/examples/`:

### 1. Rasterized triangle

```sh
./build/examples/raster_triangle --backend vulkan
./build/examples/raster_triangle --backend webgpu
```

Draws a textured triangle from a vertex/index buffer. A per-frame MVP matrix
(`projection * view * model`, rotating the triangle in place around its center)
is packed into a uniform buffer and applied in `shaders/triangle.slang`.
A procedurally generated RGBA8 checker/stripe texture (created and uploaded via
`arhi_device_update_texture`, see `examples/common/pattern_texture.h`) is
bound with a linear sampler and sampled using per-vertex UVs in the fragment
shader, blended with the interpolated vertex colors. The Vulkan backend uses a
negative-height viewport so both backends share the same Y-up clip-space
convention.

### 2. Ray traced triangle (Vulkan only)

```sh
./build/examples/raytraced_triangle --backend vulkan
```

Builds a bottom-level acceleration structure from the triangle vertex/index
buffers, an identity top-level instance, a ray tracing pipeline from Slang
ray generation / miss / closest-hit shaders, and a shader binding table. The
ray generation shader uses the inverse of the same MVP matrix to unproject each
pixel into model space and traces against the triangle. The closest-hit shader
interpolates the triangle's UVs from the hit barycentrics and samples the same
procedurally uploaded pattern texture bound to the ray tracing descriptor set,
blending it with the barycentric vertex colors. The result is written to a
storage texture and blitted to the framebuffer.

WebGPU has no ray tracing. On the WebGPU backend all ray tracing RHI functions
(`arhi_device_create_bottom_level_acceleration_structure`,
`arhi_device_create_top_level_acceleration_structure`,
`arhi_device_destroy_acceleration_structure`,
`arhi_device_create_ray_tracing_pipeline`,
`arhi_device_destroy_ray_tracing_pipeline`, `arhi_command_encoder_trace_rays`,
plus acceleration-structure bindings) are implemented but log an error such as:

```
[arhi:webgpu] ERROR: ray tracing is unsupported by the WebGPU backend (createRayTracingPipeline)
```

The example detects `arhi_device_supports_ray_tracing() == false`, invokes a
ray tracing entry point so the backend gap log is visible, then exits
gracefully.

### 3. Compute shader pattern

```sh
./build/examples/compute_pattern --backend vulkan
./build/examples/compute_pattern --backend webgpu
```

Runs an 8x8 workgroup compute shader (`shaders/compute_pattern.slang`) writing
an animated procedural pattern to an `RGBA8Unorm` storage texture, then copies
it to the main framebuffer with a fullscreen-triangle blit pipeline. The compute
uniform holds the resolution and time.

### 4. glTF model

```sh
./build/examples/gltf_model --backend vulkan
./build/examples/gltf_model --backend webgpu
./build/examples/gltf_model --model path/to/model.glb --backend vulkan
```

Loads a glTF 2.0 model (GLB, or glTF with external `.bin` buffers) using
[cgltf](https://github.com/jkuhlmann/cgltf) — vendored under
`examples/third_party/cgltf` (MIT) as an example-only dependency; it is never
linked into the `arhi` library. Every triangle primitive of every mesh in the
file is merged into a single vertex/index buffer pair, baking each mesh's node
world transform into the vertex positions. Missing `COLOR_0`/`TEXCOORD_0`
attributes fall back to white/(0,0), and primitives with invalid data are
skipped with a warning.

The merged mesh is drawn through the same pipeline as the rasterized triangle
example (`shaders/triangle.slang` plus the procedural pattern texture), and it
spins around the Y axis exactly like the triangle examples: the same
time-based rotation (`rotation_y(t * 1.1) * rotation_x(0.3)`), camera, and
projection. Indices are uploaded as `uint32`, so models larger than 65535
vertices work too.

Without `--model`, the bundled `examples/assets/gltf_cube.glb` (a minimal
colored cube, regenerated by `examples/assets/generate_cube.py`) is used; it
is located next to the executable, in the working directory, or at the
build-time default assets directory, mirroring the shaders-directory lookup.

Headless examples write a PPM when `--screenshot` is passed and print allocator
statistics:

```sh
./build/examples/compute_pattern --backend webgpu --headless \
  --width 640 --height 360 --frames 2 --screenshot pattern.ppm
```

## Tests

CTest runs headless examples and verifies their screenshots with
`arhi_check_image`, plus checks the WebGPU ray tracing unsupported log:

- `raster_vulkan`, `raster_webgpu`
- `compute_vulkan`, `compute_webgpu`
- `raytrace_vulkan`
- `raytrace_webgpu_unsupported` (expects `"unsupported"` in stderr)

## Layout

```
include/arhi/       Public RHI API (types, math, allocator, devices, command encoder,
                    runtime Slang compiler)
shaders/            Runtime-compiled Slang shader sources
src/vulkan/         Vulkan backend + block allocator
src/webgpu/         WebGPU backend + resource/upload allocator
src/slang_compiler.c     In-process Slang runtime compiler wrapper
examples/           Three example applications + GLFW/blit/runtime-shader helpers
tests/              PPM image coverage checker
cmake/              Bundled Slang/wgpu-native download, optional static Slang
                    build-time helper, render test scripts
```
