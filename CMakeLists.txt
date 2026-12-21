cmake_minimum_required(VERSION 3.24)
project(arhi VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(ARHI_BUILD_EXAMPLES "Build ARHI example applications" ON)
option(ARHI_BUILD_TESTS "Build and register ARHI tests" ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

find_package(Vulkan REQUIRED)
find_package(Threads REQUIRED)
if(ARHI_BUILD_EXAMPLES)
  # GLFW (used by the example apps) is discovered via pkg-config, so only
  # require it when examples are actually being built.
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(GLFW3 REQUIRED IMPORTED_TARGET glfw3)
endif()

function(arhi_enable_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror)
  endif()
endfunction()

# Slang compiler (bundled by default) and wgpu-native WebGPU SDK (bundled by default).
include(BundleSlang)
include(BundleWgpuNative)
include(ArhiShaders)

# ---------------------------------------------------------------------------
# Shaders
#
# The example shaders are compiled at runtime through the Slang compiler API
# (see src/slang_compiler.c), so edits to shaders/*.slang take effect without
# a rebuild. The CMake helper in cmake/ArhiShaders.cmake remains available for
# shaders that are static during development:
#
#   arhi_compile_slang_shader(NAME my_shader_vulkan
#     SOURCE "${ARHI_SHADER_SOURCE_DIR}/my_shader.slang"
#     ENTRY vsMain STAGE vertex BACKEND vulkan)
#   arhi_finalize_shaders()
#
# Static shader headers are emitted under ARHI_SHADER_INCLUDE_DIR/arhi_shaders.
# ---------------------------------------------------------------------------
set(ARHI_SHADER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
arhi_finalize_shaders()

# ---------------------------------------------------------------------------
# ARHI library
# ---------------------------------------------------------------------------
add_library(arhi STATIC
  src/device.c
  src/types.c
  src/common/slots.c
  src/slang_compiler.c
  src/vulkan/vulkan_allocator.c
  src/vulkan/vulkan_device.c
  src/webgpu/webgpu_allocator.c
  src/webgpu/webgpu_device.c)

target_include_directories(arhi PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(arhi PRIVATE Vulkan::Vulkan arhi_wgpu_native arhi_slang Threads::Threads)
# The inline math helpers in arhi/math.h pull in libm symbols (sincosf and
# friends); link it publicly so executables get it too.
find_library(ARHI_M_LIBRARY m)
if(ARHI_M_LIBRARY)
  target_link_libraries(arhi PUBLIC "${ARHI_M_LIBRARY}")
endif()
arhi_enable_warnings(arhi)

# ---------------------------------------------------------------------------
# Examples
# ---------------------------------------------------------------------------
if(ARHI_BUILD_EXAMPLES)
  add_library(arhi_example_common STATIC
    examples/common/args.c
    examples/common/window.c
    examples/common/blit.c
    examples/common/runtime_shader.c
    examples/common/pattern_texture.c)
  target_include_directories(arhi_example_common PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/common")
  target_compile_definitions(arhi_example_common PRIVATE
    "ARHI_DEFAULT_SHADER_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/shaders\"")
  target_link_libraries(arhi_example_common PUBLIC arhi PkgConfig::GLFW3)
  arhi_enable_warnings(arhi_example_common)

  function(arhi_add_example name source)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE arhi_example_common arhi)
    set_target_properties(${name} PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/examples"
      BUILD_RPATH "$ORIGIN;${ARHI_WGPU_RUNTIME_DIR};${ARHI_SLANG_RUNTIME_DIR}")
    arhi_enable_warnings(${name})
  endfunction()

  # cgltf (MIT, single-file glTF loader) is vendored for the gltf_model
  # example only; it is deliberately NOT a dependency of the arhi library.
  add_library(arhi_example_gltf STATIC examples/third_party/cgltf/cgltf.c)
  target_include_directories(arhi_example_gltf PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/third_party/cgltf")
  arhi_enable_warnings(arhi_example_gltf)

  arhi_add_example(raster_triangle examples/raster_triangle.c)
  arhi_add_example(raytraced_triangle examples/raytraced_triangle.c)
  arhi_add_example(compute_pattern examples/compute_pattern.c)
  arhi_add_example(gltf_model examples/gltf_model.c)
  target_link_libraries(gltf_model PRIVATE arhi_example_gltf)
  target_compile_definitions(gltf_model PRIVATE
    ARHI_DEFAULT_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples/assets")
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(ARHI_BUILD_TESTS AND ARHI_BUILD_EXAMPLES)
  enable_testing()
  add_executable(arhi_check_image tests/check_image.c)
  set_target_properties(arhi_check_image PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
  arhi_enable_warnings(arhi_check_image)

  function(arhi_add_render_test name example backend min_coverage expect_stderr)
    set(_output "${CMAKE_BINARY_DIR}/test_output/${name}.ppm")
    add_test(NAME ${name} COMMAND "${CMAKE_COMMAND}"
      "-DEXE=$<TARGET_FILE:${example}>"
      "-DBACKEND=${backend}"
      "-DWIDTH=320"
      "-DHEIGHT=240"
      "-DFRAMES=2"
      "-DOUTPUT=${_output}"
      "-DCHECK_IMAGE=$<TARGET_FILE:arhi_check_image>"
      "-DMIN_COVERAGE=${min_coverage}"
      "-DEXPECT_STDERR=${expect_stderr}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/RunRenderTest.cmake")
  endfunction()

  arhi_add_render_test(raster_vulkan raster_triangle vulkan "0.05" "")
  arhi_add_render_test(raster_webgpu raster_triangle webgpu "0.05" "")
  arhi_add_render_test(compute_vulkan compute_pattern vulkan "0.90" "")
  arhi_add_render_test(compute_webgpu compute_pattern webgpu "0.90" "")
  arhi_add_render_test(raytrace_vulkan raytraced_triangle vulkan "0.05" "")
  arhi_add_render_test(raytrace_webgpu_unsupported raytraced_triangle webgpu "" "unsupported")
  arhi_add_render_test(gltf_vulkan gltf_model vulkan "0.05" "")
  arhi_add_render_test(gltf_webgpu gltf_model webgpu "0.05" "")
endif()
