cmake_minimum_required(VERSION 3.22)

# This file supports two CMake usage modes:
#   1. Standalone build (top-level project): configures toolchain/deps (block 1),
#      defines `safe_bindings_test_file_utils` (block 2), and registers
#      `file_utils_test` with CTest (block 3).
#   2. Subproject inclusion via `add_subdirectory(...)` from a binding's
#      CMakeLists.txt: skips blocks 1 and 3 (the parent binding already owns
#      toolchain setup, googletest/absl, and test registration) and runs only
#      block 2 to expose the shared `safe_bindings_test_file_utils` library.

# Block 1: Standalone toolchain and dependency setup. Only needed when
# test_utils is configured directly; parent bindings provide C++20/Clang,
# googletest, and absl before calling `add_subdirectory(../test_utils ...)`.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_C_COMPILER clang)
  set(CMAKE_CXX_COMPILER clang++)

  project(test_utils
    VERSION 0.1.0
    LANGUAGES CXX)

  set(CMAKE_SKIP_INSTALL_RULES ON)
  include(FetchContent)

  FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.18.0
    FIND_PACKAGE_ARGS NAMES GTest
  )
  FetchContent_MakeAvailable(googletest)

  set(ABSL_BUILD_TEST_HELPERS ON CACHE BOOL "" FORCE)
  set(ABSL_USE_EXTERNAL_GOOGLETEST ON CACHE BOOL "" FORCE)
  set(ABSL_FIND_GOOGLETEST OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    absl
    GIT_REPOSITORY https://github.com/abseil/abseil-cpp.git
    GIT_TAG 20260817.0
    GIT_SHALLOW TRUE
    FIND_PACKAGE_ARGS NAMES absl
  )
  FetchContent_MakeAvailable(absl)
endif()

# Block 2: Shared test helper library target, used in both standalone and
# subproject modes. Guarded by `NOT TARGET` so multiple subprojects or repeated
# inclusions in the same CMake tree do not redefine the target.
if(NOT TARGET safe_bindings_test_file_utils)
  get_filename_component(
    SAFE_BINDINGS_ROOT_DIR
    "${CMAKE_CURRENT_LIST_DIR}/.."
    ABSOLUTE
  )
  add_library(safe_bindings_test_file_utils
    "${CMAKE_CURRENT_LIST_DIR}/file_utils.cc"
    "${CMAKE_CURRENT_LIST_DIR}/file_utils.h"
  )
  target_compile_features(safe_bindings_test_file_utils PUBLIC cxx_std_17)
  target_include_directories(safe_bindings_test_file_utils
    PUBLIC "${SAFE_BINDINGS_ROOT_DIR}"
  )
  target_compile_definitions(safe_bindings_test_file_utils
    PRIVATE SAFE_BINDINGS_ROOT_DIR="${SAFE_BINDINGS_ROOT_DIR}"
  )
  target_link_libraries(safe_bindings_test_file_utils
    PUBLIC
      absl::core_headers
      absl::status
      absl::statusor
      absl::strings
    PRIVATE
      absl::random_distributions
      absl::random_random
      GTest::gtest
  )
endif()

# Block 3: Standalone unit tests for `file_utils`. Registered only when
# test_utils is the top-level project so parent bindings do not inherit
# duplicate `file_utils_test` CTest cases or extra test-only dependencies.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  enable_testing()
  include(GoogleTest)

  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ctest_tmp")

  add_executable(file_utils_test file_utils_test.cc)
  target_link_libraries(file_utils_test PRIVATE
    safe_bindings_test_file_utils
    absl::flat_hash_set
    absl::status
    absl::status_matchers
    absl::statusor
    absl::strings
    GTest::gmock
    GTest::gtest_main
  )
  gtest_discover_tests(file_utils_test
    TEST_PREFIX "file_utils_test."
    PROPERTIES ENVIRONMENT "TEST_TMPDIR=${CMAKE_CURRENT_BINARY_DIR}/ctest_tmp"
  )
endif()
