cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)

project(lz4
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

# Enable absl::status_matchers and reuse the FetchContent googletest target.
set(ABSL_BUILD_TEST_HELPERS ON CACHE BOOL "" FORCE)
set(ABSL_USE_EXTERNAL_GOOGLETEST ON CACHE BOOL "" FORCE)
set(ABSL_FIND_GOOGLETEST OFF CACHE BOOL "" FORCE)
# Declare Abseil before importing the crate so this pin is the one used.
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

add_library(lz4frame lz4frame.cc lz4frame.h)
target_include_directories(lz4frame PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(lz4frame PRIVATE rust absl::span)

add_library(lz4 lz4.cc lz4.h lz4frame.h)
target_include_directories(lz4 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(lz4
  PUBLIC
    lz4frame
    rust
    absl::core_headers
    absl::statusor
    absl::strings
    absl::span
  PRIVATE
    absl::status
)

add_executable(lz4_example main.cc)
target_link_libraries(lz4_example PRIVATE lz4)

enable_testing()
include(GoogleTest)

add_test(NAME lz4_example COMMAND lz4_example)
set_tests_properties(lz4_example PROPERTIES LABELS example)

add_executable(lz4_test lz4_test.cc)
target_link_libraries(lz4_test PRIVATE
  lz4
  crubit_helpers
  absl::absl_log
  absl::fixed_array
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  absl::span
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(lz4_test TEST_PREFIX "lz4_test.")

add_executable(lz4frame_test lz4frame_test.cc)
target_link_libraries(lz4frame_test PRIVATE
  lz4frame
  absl::fixed_array
  absl::strings
  GTest::gtest_main
)
gtest_discover_tests(lz4frame_test TEST_PREFIX "lz4frame_test.")

add_executable(lz4_flex_wrapper_binding_test rust/lz4_flex_wrapper_binding_test.cc)
target_link_libraries(lz4_flex_wrapper_binding_test PRIVATE
  rust
  crubit_helpers
  absl::absl_log
  absl::strings
  absl::span
  GTest::gtest_main
)
gtest_discover_tests(lz4_flex_wrapper_binding_test TEST_PREFIX "lz4_flex_wrapper_binding_test.")

find_program(CARGO_EXECUTABLE cargo REQUIRED)
add_test(
  NAME lz4_rust_test
  COMMAND "${CARGO_EXECUTABLE}" test
    --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml"
    --target-dir "${CMAKE_CURRENT_BINARY_DIR}/cargo_test"
)
