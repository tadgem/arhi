# Locate or bundle a Slang compiler (slangc) for build-time shader compilation.
#
# ARHI_BUNDLE_SLANG=ON downloads a prebuilt Slang distribution into the build
# tree if no existing copy is supplied through ARHI_SLANG_ROOT. Set
# ARHI_SLANG_ROOT to point at an existing Slang distribution (the directory
# containing bin/slangc).

option(ARHI_BUNDLE_SLANG "Download and bundle the Slang shader compiler" ON)
set(ARHI_SLANG_VERSION "2026.24.1" CACHE STRING "Slang release version to bundle")
set(ARHI_SLANG_ROOT "" CACHE PATH "Path to an existing Slang distribution (contains bin/slangc)")

# The compiler executable carries a .exe suffix in Windows distributions.
if(WIN32)
  set(_arhi_slang_exe "slangc.exe")
else()
  set(_arhi_slang_exe "slangc")
endif()

if(ARHI_SLANG_ROOT AND EXISTS "${ARHI_SLANG_ROOT}/bin/${_arhi_slang_exe}")
  set(ARHI_SLANGC "${ARHI_SLANG_ROOT}/bin/${_arhi_slang_exe}")
  message(STATUS "ARHI: using Slang compiler at ${ARHI_SLANGC}")
elseif(ARHI_BUNDLE_SLANG)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    set(_arhi_slang_archive_name "slang-${ARHI_SLANG_VERSION}-linux-x86_64.tar.gz")
    set(_arhi_slang_sha256 "1363fee47ee95a0b6041504fea1d8a89d83d96f546a38a53fe4584bd77a912c9")
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    set(_arhi_slang_archive_name "slang-${ARHI_SLANG_VERSION}-linux-aarch64.tar.gz")
    set(_arhi_slang_sha256 "")
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
      set(_arhi_slang_archive_name "slang-${ARHI_SLANG_VERSION}-macos-aarch64.tar.gz")
    else()
      set(_arhi_slang_archive_name "slang-${ARHI_SLANG_VERSION}-macos-x86_64.tar.gz")
    endif()
    set(_arhi_slang_sha256 "")
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
      set(_arhi_slang_archive_name "slang-${ARHI_SLANG_VERSION}-windows-aarch64.zip")
    else()
      set(_arhi_slang_archive_name "slang-${ARHI_SLANG_VERSION}-windows-x86_64.zip")
    endif()
    set(_arhi_slang_sha256 "")
  else()
    message(FATAL_ERROR "ARHI: no bundled Slang archive known for ${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR}. Set ARHI_SLANG_ROOT.")
  endif()

  set(_arhi_slang_url
    "https://github.com/shader-slang/slang/releases/download/v${ARHI_SLANG_VERSION}/${_arhi_slang_archive_name}")
  set(_arhi_slang_dir "${CMAKE_BINARY_DIR}/_deps/slang-${ARHI_SLANG_VERSION}")
  set(_arhi_slangc "${_arhi_slang_dir}/bin/${_arhi_slang_exe}")

  if(NOT EXISTS "${_arhi_slangc}")
    set(_arhi_slang_archive "${CMAKE_BINARY_DIR}/_deps/${_arhi_slang_archive_name}")
    if(NOT EXISTS "${_arhi_slang_archive}")
      message(STATUS "ARHI: downloading Slang ${ARHI_SLANG_VERSION} from ${_arhi_slang_url}")
      if(_arhi_slang_sha256)
        file(DOWNLOAD "${_arhi_slang_url}" "${_arhi_slang_archive}"
          SHOW_PROGRESS
          TLS_VERIFY ON
          EXPECTED_HASH SHA256=${_arhi_slang_sha256})
      else()
        file(DOWNLOAD "${_arhi_slang_url}" "${_arhi_slang_archive}"
          SHOW_PROGRESS
          TLS_VERIFY ON)
      endif()
    endif()
    message(STATUS "ARHI: extracting Slang into ${_arhi_slang_dir}")
    file(MAKE_DIRECTORY "${_arhi_slang_dir}")
    file(ARCHIVE_EXTRACT INPUT "${_arhi_slang_archive}" DESTINATION "${_arhi_slang_dir}")
  endif()

  if(NOT EXISTS "${_arhi_slangc}")
    message(FATAL_ERROR "ARHI: bundled Slang extraction did not produce ${_arhi_slangc}")
  endif()
  set(ARHI_SLANG_ROOT "${_arhi_slang_dir}" CACHE PATH "Bundled Slang distribution root" FORCE)
  set(ARHI_SLANGC "${_arhi_slangc}" CACHE FILEPATH "Slang compiler executable" FORCE)
  message(STATUS "ARHI: using bundled Slang compiler at ${ARHI_SLANGC}")
else()
  find_program(ARHI_SLANGC NAMES slangc
    HINTS "${ARHI_SLANG_ROOT}/bin" /usr/local/bin /usr/bin)
  if(NOT ARHI_SLANGC)
    message(FATAL_ERROR
      "ARHI: ARHI_BUNDLE_SLANG is OFF and no slangc was found. "
      "Set ARHI_SLANG_ROOT or enable ARHI_BUNDLE_SLANG.")
  endif()
  message(STATUS "ARHI: using system Slang compiler at ${ARHI_SLANGC}")
endif()

# Locate the Slang headers and runtime compiler library from the same
# distribution. Runtime shader compilation links against this shared library.
if(ARHI_SLANG_ROOT AND EXISTS "${ARHI_SLANG_ROOT}/include/slang.h")
  set(_arhi_slang_prefix "${ARHI_SLANG_ROOT}")
else()
  get_filename_component(_arhi_slang_bin_dir "${ARHI_SLANGC}" DIRECTORY)
  get_filename_component(_arhi_slang_prefix "${_arhi_slang_bin_dir}" DIRECTORY)
endif()
set(ARHI_SLANG_INCLUDE_DIR "${_arhi_slang_prefix}/include")
set(ARHI_SLANG_LIB_DIR "${_arhi_slang_prefix}/lib")
if(NOT EXISTS "${ARHI_SLANG_INCLUDE_DIR}/slang.h")
  message(FATAL_ERROR "ARHI: could not find Slang headers at ${ARHI_SLANG_INCLUDE_DIR}/slang.h")
endif()

if(APPLE)
  set(_arhi_slang_lib_candidates "${ARHI_SLANG_LIB_DIR}/libslang.dylib")
elseif(WIN32)
  # Windows distributions ship the import library in lib/ and keep the
  # runtime DLLs (slang.dll and its dependencies) in bin/ next to slangc.
  set(_arhi_slang_lib_candidates "${ARHI_SLANG_LIB_DIR}/slang.lib")
else()
  set(_arhi_slang_lib_candidates
    "${ARHI_SLANG_LIB_DIR}/libslang.so"
    "${ARHI_SLANG_LIB_DIR}/libslang-compiler.so")
endif()
set(_arhi_slang_library "")
foreach(_candidate IN LISTS _arhi_slang_lib_candidates)
  if(EXISTS "${_candidate}")
    set(_arhi_slang_library "${_candidate}")
    break()
  endif()
endforeach()
if(_arhi_slang_library STREQUAL "")
  message(FATAL_ERROR "ARHI: could not find the Slang runtime library under ${ARHI_SLANG_LIB_DIR}")
endif()
get_filename_component(ARHI_SLANG_RUNTIME_DIR "${_arhi_slang_library}" DIRECTORY)
if(WIN32)
  set(ARHI_SLANG_RUNTIME_DIR "${_arhi_slang_prefix}/bin")
endif()
set(ARHI_SLANG_LIBRARY "${_arhi_slang_library}" CACHE FILEPATH "Slang runtime compiler library" FORCE)
# Expose the runtime directory through the cache so executables outside this
# directory scope (e.g. the parent project's game target) can stage the
# Windows DLLs next to themselves.
set(ARHI_SLANG_RUNTIME_DIR "${ARHI_SLANG_RUNTIME_DIR}" CACHE PATH "Directory holding the Slang runtime DLLs" FORCE)

add_library(arhi_slang SHARED IMPORTED GLOBAL)
if(WIN32)
  set_target_properties(arhi_slang PROPERTIES
    IMPORTED_IMPLIB "${ARHI_SLANG_LIBRARY}"
    IMPORTED_LOCATION "${_arhi_slang_prefix}/bin/slang.dll"
    INTERFACE_INCLUDE_DIRECTORIES "${ARHI_SLANG_INCLUDE_DIR}"
    INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${ARHI_SLANG_INCLUDE_DIR}")
else()
  set_target_properties(arhi_slang PROPERTIES
    IMPORTED_LOCATION "${ARHI_SLANG_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${ARHI_SLANG_INCLUDE_DIR}"
    INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${ARHI_SLANG_INCLUDE_DIR}")
endif()
message(STATUS "ARHI: using Slang runtime library at ${ARHI_SLANG_LIBRARY}")
