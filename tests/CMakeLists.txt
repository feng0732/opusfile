# Standalone CMake entry point for the decode-callback unit tests.
#
# This file is intentionally separate from the project's top-level
# CMakeLists.txt: the suite is test-only code and must not change the
# library's production build. It links the public opusfile interface and
# the system libogg/libopus, then registers one CTest target.
#
# Typical use:
#   cmake -S tests -B tests/build-cmake
#        -DOPF_LIB=/path/to/libopusfile.a
#        -DOPF_INCLUDE=/path/to/include
#   cmake --build tests/build-cmake
#   ctest --test-dir tests/build-cma --output-on-failure
cmake_minimum_required(VERSION 3.16)

project(OpusFileDecodeCallbackTests LANGUAGES C)

# Locate the public headers and the library under test. The defaults point
# at the sibling source tree and its existing CMake build directory.
set(OPF_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/../include"
  CACHE PATH "Directory containing the public opusfile.h")
set(OPF_LIB "${CMAKE_CURRENT_LIST_DIR}/../build/libopusfile.a"
  CACHE FILEPATH "Path to the libopusfile static or shared library")

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(OPUS REQUIRED opus)
  pkg_check_modules(OGG REQUIRED ogg)
else()
  find_library(OPUS_LIBRARY opus REQUIRED)
  find_library(OGG_LIBRARY ogg REQUIRED)
  set(OPUS_LIBRARIES "${OPUS_LIBRARY}")
  set(OGG_LIBRARIES "${OGG_LIBRARY}")
  find_path(OPUS_INCLUDE_DIR opus/opus.h)
  set(OPUS_INCLUDE_DIRS "${OPUS_INCLUDE_DIR}")
endif()

add_executable(opf_tests
  opf_test_harness.c
  opf_test_fixtures.c
  opf_test_callbacks.c
  test_decode_callback.c
  test_gain_responsibilities.c
)

target_include_directories(opf_tests PRIVATE
  "${OPF_INCLUDE}"
  "${OPUS_INCLUDE_DIRS}"
  "${CMAKE_CURRENT_LIST_DIR}"
)

target_link_libraries(opf_tests PRIVATE
  "${OPF_LIB}"
  ${OGG_LIBRARIES}
  ${OPUS_LIBRARIES}
  m
)

target_compile_options(opf_tests PRIVATE
  $<$<C_COMPILER_ID:Clang,GNU>:-std=c99>
  $<$<C_COMPILER_ID:Clang,GNU>:-Wall>
  $<$<C_COMPILER_ID:Clang,GNU>:-Wextra>
  $<$<C_COMPILER_ID:Clang,GNU>:-Wpedantic>
)

enable_testing()
add_test(NAME decode_callback_tests COMMAND opf_tests)
