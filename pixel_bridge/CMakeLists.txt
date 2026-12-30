cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)

project(pixel_bridge
  VERSION 0.1.0
  LANGUAGES CXX)

set(CMAKE_SKIP_INSTALL_RULES ON)
include(FetchContent)

FetchContent_Declare(
  Corrosion
  GIT_REPOSITORY https://github.com/corrosion-rs/corrosion
  # Post-v0.6.1 commit with Crubit support (PR #666).
  GIT_TAG c4a90eaef5700fcfd2630e8d886563bfc2385d8f
)

FetchContent_MakeAvailable(Corrosion)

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

corrosion_experimental_crubit(rust)
corrosion_import_crate(MANIFEST_PATH rust/Cargo.toml)

add_library(pixel_bridge pixel_bridge.cc pixel_bridge.h)
target_include_directories(pixel_bridge PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(pixel_bridge
  PUBLIC
    rust
    absl::core_headers
    absl::status
    absl::statusor
    absl::strings
    absl::span
  PRIVATE
    absl::absl_check
)

add_executable(pixel_bridge_example main.cc)
target_link_libraries(pixel_bridge_example PRIVATE
  pixel_bridge
  absl::statusor
  absl::strings
)

enable_testing()
include(GoogleTest)

add_test(NAME pixel_bridge_example COMMAND pixel_bridge_example)
set_tests_properties(pixel_bridge_example PROPERTIES LABELS example)

add_subdirectory(
  "${CMAKE_CURRENT_SOURCE_DIR}/../test_utils"
  "${CMAKE_CURRENT_BINARY_DIR}/test_utils"
)

add_executable(pixel_bridge_test pixel_bridge_test.cc)
target_link_libraries(pixel_bridge_test PRIVATE
  pixel_bridge
  safe_bindings_test_file_utils
  absl::span
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(pixel_bridge_test
  TEST_PREFIX "pixel_bridge_test."
)

add_executable(pixel_bridge_rust_bindings_test
  rust/pixel_bridge_rust_bindings_test.cc
)
target_link_libraries(pixel_bridge_rust_bindings_test PRIVATE
  rust
  safe_bindings_test_file_utils
  absl::span
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(pixel_bridge_rust_bindings_test
  TEST_PREFIX "pixel_bridge_rust_bindings_test."
)

find_program(CARGO_EXECUTABLE cargo REQUIRED)
add_test(
  NAME pixel_bridge_rust_test
  COMMAND "${CARGO_EXECUTABLE}" test
    --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml"
    --target-dir "${CMAKE_CURRENT_BINARY_DIR}/cargo_test"
)
