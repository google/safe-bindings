cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)

project(fft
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

add_library(fft INTERFACE)
target_include_directories(fft INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(fft INTERFACE
  rust
  absl::status
  absl::status_macros
  absl::span
  absl::strings
)

add_executable(fft_example main.cc)
target_link_libraries(fft_example PRIVATE rust fft absl::status)

enable_testing()
include(GoogleTest)

add_test(NAME fft_example COMMAND fft_example)
set_tests_properties(fft_example PROPERTIES LABELS example)

add_executable(fft_test fft_test.cc)
target_link_libraries(fft_test PRIVATE
  fft
  absl::status
  absl::status_matchers
  absl::str_format
  absl::span
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(fft_test TEST_PREFIX "fft_test.")

add_executable(ndrustfft_wrapper_binding_test rust/ndrustfft_wrapper_binding_test.cc)
target_link_libraries(ndrustfft_wrapper_binding_test PRIVATE
  rust
  absl::status
  absl::status_matchers
  absl::statusor
  absl::str_format
  absl::strings
  absl::span
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(ndrustfft_wrapper_binding_test TEST_PREFIX "ndrustfft_wrapper_binding_test.")

find_program(CARGO_EXECUTABLE cargo REQUIRED)
add_test(
  NAME fft_rust_test
  COMMAND "${CARGO_EXECUTABLE}" test
    --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml"
    --target-dir "${CMAKE_CURRENT_BINARY_DIR}/cargo_test"
)
