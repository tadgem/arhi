# Build-time Slang compilation. Every shader is compiled from the same .slang
# source to SPIR-V (for Vulkan) and/or WGSL (for WebGPU) and embedded as a C
# byte array in a generated header.

set(ARHI_EMBED_SHADER_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/EmbedShader.cmake")
set(ARHI_SHADER_OUT_DIR "${CMAKE_BINARY_DIR}/generated/shaders")
set(ARHI_SHADER_INCLUDE_DIR "${ARHI_SHADER_OUT_DIR}/include")
file(MAKE_DIRECTORY "${ARHI_SHADER_OUT_DIR}" "${ARHI_SHADER_INCLUDE_DIR}/arhi_shaders")

# arhi_compile_slang_shader(
#   NAME <unique c header base name>
#   SOURCE <path to .slang>
#   ENTRY <entry point function name>
#   STAGE <vertex|fragment|compute|raygeneration|miss|closesthit>
#   BACKEND <vulkan|webgpu>)
function(arhi_compile_slang_shader)
  cmake_parse_arguments(ARG "" "NAME;SOURCE;ENTRY;STAGE;BACKEND" "" ${ARGN})
  foreach(_required NAME SOURCE ENTRY STAGE BACKEND)
    if(NOT ARG_${_required})
      message(FATAL_ERROR "arhi_compile_slang_shader: missing ${_required}")
    endif()
  endforeach()

  if(ARG_BACKEND STREQUAL "vulkan")
    set(_ext "spv")
    set(_target_flags
      -target spirv
      -profile spirv_1_5
      -fvk-use-entrypoint-name)
  elseif(ARG_BACKEND STREQUAL "webgpu")
    set(_ext "wgsl")
    set(_target_flags -target wgsl)
  else()
    message(FATAL_ERROR "arhi_compile_slang_shader: unknown backend '${ARG_BACKEND}'")
  endif()

  set(_artifact "${ARHI_SHADER_OUT_DIR}/${ARG_BACKEND}/${ARG_NAME}.${_ext}")
  set(_header "${ARHI_SHADER_INCLUDE_DIR}/arhi_shaders/${ARG_NAME}.h")
  get_filename_component(_artifact_dir "${_artifact}" DIRECTORY)
  get_filename_component(_header_dir "${_header}" DIRECTORY)
  file(MAKE_DIRECTORY "${_artifact_dir}" "${_header_dir}")

  add_custom_command(
    OUTPUT "${_artifact}" "${_header}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_artifact_dir}"
    COMMAND "${ARHI_SLANGC}"
      "${ARG_SOURCE}"
      -entry "${ARG_ENTRY}"
      -stage "${ARG_STAGE}"
      ${_target_flags}
      -matrix-layout-column-major
      -I "${ARHI_SHADER_SOURCE_DIR}"
      -o "${_artifact}"
    COMMAND "${CMAKE_COMMAND}"
      "-DINPUT=${_artifact}"
      "-DOUTPUT=${_header}"
      "-DVAR_NAME=${ARG_NAME}"
      -P "${ARHI_EMBED_SHADER_SCRIPT}"
    DEPENDS "${ARG_SOURCE}" "${ARHI_EMBED_SHADER_SCRIPT}"
    COMMENT "Slang -> ${ARG_BACKEND}: ${ARG_NAME}"
    VERBATIM)

  set_property(GLOBAL APPEND PROPERTY ARHI_SHADER_OUTPUTS "${_artifact}" "${_header}")
endfunction()

function(arhi_finalize_shaders)
  get_property(_outputs GLOBAL PROPERTY ARHI_SHADER_OUTPUTS)
  if(_outputs)
    add_custom_target(arhi_shaders ALL DEPENDS ${_outputs})
  endif()
endfunction()
