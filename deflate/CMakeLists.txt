cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)

project(deflate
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

add_library(crubit_helpers INTERFACE)
target_include_directories(crubit_helpers INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(crubit_helpers INTERFACE absl::core_headers absl::strings)

add_library(flate2 flate2.cc flate2.h)
target_include_directories(flate2 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(flate2
  PUBLIC
    rust
    absl::core_headers
    absl::status
    absl::statusor
    absl::cord
    absl::strings
  PRIVATE
    crubit_helpers
    absl::span
)

add_library(gzip_wrapper gzip_wrapper.cc gzip_wrapper.h)
target_include_directories(gzip_wrapper PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(gzip_wrapper
  PUBLIC
    flate2
    absl::statusor
    absl::strings
  PRIVATE
    crubit_helpers
    rust
    absl::status
    absl::span
)

add_executable(deflate_example main.cc)
target_link_libraries(deflate_example PRIVATE rust flate2 gzip_wrapper absl::statusor absl::strings)

enable_testing()
include(GoogleTest)

add_test(NAME deflate_example COMMAND deflate_example)
set_tests_properties(deflate_example PROPERTIES LABELS example)

add_library(gzip_test_util gzip_test_util.cc gzip_test_util.h)
target_include_directories(gzip_test_util PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(gzip_test_util
  PUBLIC
    absl::status
    absl::strings
    absl::span
)

add_executable(flate2_test flate2_test.cc)
target_link_libraries(flate2_test PRIVATE
  flate2
  gzip_test_util
  absl::cord
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(flate2_test TEST_PREFIX "flate2_test.")

add_executable(gzip_wrapper_test gzip_wrapper_test.cc)
target_link_libraries(gzip_wrapper_test PRIVATE
  flate2
  gzip_wrapper
  gzip_test_util
  absl::cord
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(gzip_wrapper_test TEST_PREFIX "gzip_wrapper_test.")

add_executable(flate2_cc_api_test rust/flate2_cc_api_test.cc)
target_link_libraries(flate2_cc_api_test PRIVATE
  rust
  crubit_helpers
  gzip_test_util
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  absl::span
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(flate2_cc_api_test TEST_PREFIX "flate2_cc_api_test.")

find_program(CARGO_EXECUTABLE cargo REQUIRED)
add_test(
  NAME deflate_rust_test
  COMMAND "${CARGO_EXECUTABLE}" test
    --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml"
    --target-dir "${CMAKE_CURRENT_BINARY_DIR}/cargo_test"
)
