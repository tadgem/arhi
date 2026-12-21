# Locate or bundle wgpu-native, which provides the native WebGPU C API
# implementation (webgpu.h + libwgpu_native).

option(ARHI_BUNDLE_WGPU_NATIVE "Download and bundle the wgpu-native WebGPU implementation" ON)
option(ARHI_WGPU_STATIC "Link wgpu-native statically when the distribution ships a static archive" ON)
set(ARHI_WGPU_NATIVE_VERSION "29.0.1.1" CACHE STRING "wgpu-native release version to bundle")
set(ARHI_WGPU_ROOT "" CACHE PATH "Path to an existing wgpu-native distribution (contains include/webgpu and lib)")

set(_arhi_wgpu_needs_download FALSE)
if(ARHI_BUNDLE_WGPU_NATIVE)
  if(ARHI_WGPU_ROOT AND EXISTS "${ARHI_WGPU_ROOT}/include/webgpu/webgpu.h")
    # User supplied an existing copy.
  else()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
      set(_arhi_wgpu_archive_name "wgpu-linux-x86_64-release.zip")
      set(_arhi_wgpu_sha256 "95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a")
      set(_arhi_wgpu_lib_name "libwgpu_native.so")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
      set(_arhi_wgpu_archive_name "wgpu-linux-aarch64-release.zip")
      set(_arhi_wgpu_sha256 "")
      set(_arhi_wgpu_lib_name "libwgpu_native.so")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
      if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
        set(_arhi_wgpu_archive_name "wgpu-macos-aarch64-release.zip")
      else()
        set(_arhi_wgpu_archive_name "wgpu-macos-x86_64-release.zip")
      endif()
      set(_arhi_wgpu_sha256 "")
      set(_arhi_wgpu_lib_name "libwgpu_native.dylib")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
      set(_arhi_wgpu_archive_name "wgpu-windows-x86_64-msvc-release.zip")
      set(_arhi_wgpu_sha256 "")
      set(_arhi_wgpu_lib_name "wgpu_native.dll")
    else()
      message(FATAL_ERROR
        "ARHI: no bundled wgpu-native archive known for ${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR}. "
        "Set ARHI_WGPU_ROOT or disable ARHI_BUNDLE_WGPU_NATIVE.")
    endif()

    set(_arhi_wgpu_url
      "https://github.com/gfx-rs/wgpu-native/releases/download/v${ARHI_WGPU_NATIVE_VERSION}/${_arhi_wgpu_archive_name}")
    set(_arhi_wgpu_dir "${CMAKE_BINARY_DIR}/_deps/wgpu-native-${ARHI_WGPU_NATIVE_VERSION}")
    if(NOT EXISTS "${_arhi_wgpu_dir}/include/webgpu/webgpu.h")
      set(_arhi_wgpu_archive "${CMAKE_BINARY_DIR}/_deps/${_arhi_wgpu_archive_name}")
      if(NOT EXISTS "${_arhi_wgpu_archive}")
        message(STATUS "ARHI: downloading wgpu-native ${ARHI_WGPU_NATIVE_VERSION} from ${_arhi_wgpu_url}")
        if(_arhi_wgpu_sha256)
          file(DOWNLOAD "${_arhi_wgpu_url}" "${_arhi_wgpu_archive}"
            SHOW_PROGRESS
            TLS_VERIFY ON
            EXPECTED_HASH SHA256=${_arhi_wgpu_sha256})
        else()
          file(DOWNLOAD "${_arhi_wgpu_url}" "${_arhi_wgpu_archive}"
            SHOW_PROGRESS
            TLS_VERIFY ON)
        endif()
      endif()
      message(STATUS "ARHI: extracting wgpu-native into ${_arhi_wgpu_dir}")
      file(MAKE_DIRECTORY "${_arhi_wgpu_dir}")
      file(ARCHIVE_EXTRACT INPUT "${_arhi_wgpu_archive}" DESTINATION "${_arhi_wgpu_dir}")
    endif()
    set(ARHI_WGPU_ROOT "${_arhi_wgpu_dir}" CACHE PATH "Bundled wgpu-native distribution root" FORCE)
  endif()

  set(_arhi_wgpu_include "${ARHI_WGPU_ROOT}/include")
  set(_arhi_wgpu_lib_dir "${ARHI_WGPU_ROOT}/lib")
  if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    if(ARHI_WGPU_STATIC AND EXISTS "${_arhi_wgpu_lib_dir}/wgpu_native.lib")
      # Prefer the static Rust archive so the wgpu runtime does not have to
      # ship as a DLL; the DLL + import library remain the fallback below.
      set(_arhi_wgpu_lib "${_arhi_wgpu_lib_dir}/wgpu_native.lib")
    else()
      set(_arhi_wgpu_lib "${_arhi_wgpu_lib_dir}/wgpu_native.dll")
    endif()
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(_arhi_wgpu_lib "${_arhi_wgpu_lib_dir}/libwgpu_native.dylib")
  else()
    set(_arhi_wgpu_lib "${_arhi_wgpu_lib_dir}/libwgpu_native.so")
  endif()
  if(NOT EXISTS "${_arhi_wgpu_lib}")
    # Some releases ship only the static archive in unusual packages.
    if(EXISTS "${_arhi_wgpu_lib_dir}/libwgpu_native.a")
      set(_arhi_wgpu_lib "${_arhi_wgpu_lib_dir}/libwgpu_native.a")
    else()
      message(FATAL_ERROR "ARHI: could not find wgpu-native library under ${_arhi_wgpu_lib_dir}")
    endif()
  endif()
  message(STATUS "ARHI: using wgpu-native from ${ARHI_WGPU_ROOT}")
  if(_arhi_wgpu_lib MATCHES "\\.lib$")
    # Static Rust archive: wgpu-core, naga and Dawn are compiled into the
    # executable, which must also link the Windows system libraries that
    # Dawn and the D3D12 backend reference, plus ntdll for the Nt* file and
    # pipe APIs Rust's std uses inside the archive (rustc passes ntdll when
    # it links the final binary itself, but a C++ link line must add it).
    add_library(arhi_wgpu_native STATIC IMPORTED GLOBAL)
    target_link_libraries(arhi_wgpu_native INTERFACE
      d3d12 dxgi dwmapi d3dcompiler ws2_32 ntdll)
  elseif(_arhi_wgpu_lib MATCHES "\\.(so|dylib)$")
    add_library(arhi_wgpu_native SHARED IMPORTED GLOBAL)
    set_target_properties(arhi_wgpu_native PROPERTIES IMPORTED_NO_SONAME TRUE)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows" AND EXISTS "${_arhi_wgpu_lib_dir}/wgpu_native.dll.lib")
    # MSVC cannot link a DLL directly (LNK1107): link against the import
    # library that ships next to it and keep the DLL as the runtime location
    # so CMake copies it next to the executables.
    add_library(arhi_wgpu_native SHARED IMPORTED GLOBAL)
    set_target_properties(arhi_wgpu_native PROPERTIES
      IMPORTED_IMPLIB "${_arhi_wgpu_lib_dir}/wgpu_native.dll.lib")
  else()
    add_library(arhi_wgpu_native UNKNOWN IMPORTED GLOBAL)
  endif()
  set_target_properties(arhi_wgpu_native PROPERTIES
    IMPORTED_LOCATION "${_arhi_wgpu_lib}"
    INTERFACE_INCLUDE_DIRECTORIES "${_arhi_wgpu_include}")
  set(ARHI_WGPU_RUNTIME_DIR "${_arhi_wgpu_lib_dir}")
else()
  find_path(ARHI_WGPU_INCLUDE_DIR webgpu/webgpu.h
    HINTS "${ARHI_WGPU_ROOT}/include" /usr/local/include /usr/include)
  find_library(ARHI_WGPU_LIBRARY NAMES wgpu_native
    HINTS "${ARHI_WGPU_ROOT}/lib" /usr/local/lib /usr/lib)
  if(NOT ARHI_WGPU_INCLUDE_DIR OR NOT ARHI_WGPU_LIBRARY)
    message(FATAL_ERROR
      "ARHI: ARHI_BUNDLE_WGPU_NATIVE is OFF and wgpu-native was not found. "
      "Set ARHI_WGPU_ROOT or enable ARHI_BUNDLE_WGPU_NATIVE.")
  endif()
  if(ARHI_WGPU_LIBRARY MATCHES "\\.(so|dylib)$")
    add_library(arhi_wgpu_native SHARED IMPORTED GLOBAL)
    set_target_properties(arhi_wgpu_native PROPERTIES IMPORTED_NO_SONAME TRUE)
  else()
    add_library(arhi_wgpu_native UNKNOWN IMPORTED GLOBAL)
  endif()
  set_target_properties(arhi_wgpu_native PROPERTIES
    IMPORTED_LOCATION "${ARHI_WGPU_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${ARHI_WGPU_INCLUDE_DIR}")
  get_filename_component(ARHI_WGPU_RUNTIME_DIR "${ARHI_WGPU_LIBRARY}" DIRECTORY)
  message(STATUS "ARHI: using system wgpu-native at ${ARHI_WGPU_LIBRARY}")
endif()

# wgpu-native headers are third-party; consume them as SYSTEM includes so that
# -Wall -Wextra -Werror only applies to ARHI's own sources.
get_target_property(_arhi_wgpu_includes arhi_wgpu_native INTERFACE_INCLUDE_DIRECTORIES)
set_target_properties(arhi_wgpu_native PROPERTIES
  INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_arhi_wgpu_includes}")
