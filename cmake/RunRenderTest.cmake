# Runs a headless example and optionally verifies its screenshot coverage and
# captured stderr. Invoked through CTest with -D variables.

if(NOT DEFINED EXE OR NOT DEFINED BACKEND)
  message(FATAL_ERROR "RunRenderTest.cmake requires EXE and BACKEND")
endif()
if(NOT DEFINED WIDTH)
  set(WIDTH 320)
endif()
if(NOT DEFINED HEIGHT)
  set(HEIGHT 240)
endif()
if(NOT DEFINED FRAMES)
  set(FRAMES 2)
endif()
if(NOT DEFINED OUTPUT)
  set(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/test_output/${BACKEND}.ppm")
endif()
if(NOT DEFINED MIN_COVERAGE)
  set(MIN_COVERAGE "")
endif()
if(NOT DEFINED EXPECT_STDERR)
  set(EXPECT_STDERR "")
endif()

get_filename_component(_output_dir "${OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${_output_dir}")

set(_args
  --headless
  --backend "${BACKEND}"
  --width "${WIDTH}"
  --height "${HEIGHT}"
  --frames "${FRAMES}")
if(NOT MIN_COVERAGE STREQUAL "")
  list(APPEND _args --screenshot "${OUTPUT}")
endif()

execute_process(
  COMMAND "${EXE}" ${_args}
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _stdout
  ERROR_VARIABLE _stderr)

message(STATUS "stdout:\n${_stdout}")
if(NOT _stderr STREQUAL "")
  message(STATUS "stderr:\n${_stderr}")
endif()

if(NOT _result EQUAL 0)
  message(FATAL_ERROR "example exited with code ${_result}")
endif()

if(NOT EXPECT_STDERR STREQUAL "")
  if(NOT _stderr MATCHES "${EXPECT_STDERR}")
    message(FATAL_ERROR "stderr did not match expected pattern '${EXPECT_STDERR}'")
  endif()
endif()

if(NOT MIN_COVERAGE STREQUAL "")
  if(NOT DEFINED CHECK_IMAGE)
    message(FATAL_ERROR "MIN_COVERAGE set but CHECK_IMAGE was not provided")
  endif()
  execute_process(
    COMMAND "${CHECK_IMAGE}" "${OUTPUT}" "${MIN_COVERAGE}"
    RESULT_VARIABLE _check_result
    OUTPUT_VARIABLE _check_stdout
    ERROR_VARIABLE _check_stderr)
  message(STATUS "check_image: ${_check_stdout}${_check_stderr}")
  if(NOT _check_result EQUAL 0)
    message(FATAL_ERROR "image verification failed for ${OUTPUT}")
  endif()
endif()
