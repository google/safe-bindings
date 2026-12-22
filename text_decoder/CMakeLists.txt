cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)

project(text_decoder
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

add_library(text_decoder text_decoder.cc text_decoder.h)
target_include_directories(text_decoder PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(text_decoder
  PUBLIC
    absl::core_headers
    absl::statusor
    absl::strings
    rust
  PRIVATE
    absl::status
)

add_executable(text_decoder_example main.cc)
target_link_libraries(text_decoder_example PRIVATE text_decoder absl::status absl::statusor absl::strings)

enable_testing()
include(GoogleTest)

add_test(NAME text_decoder_example COMMAND text_decoder_example)
set_tests_properties(text_decoder_example PROPERTIES LABELS example)

add_executable(text_decoder_test text_decoder_test.cc)
target_link_libraries(text_decoder_test PRIVATE
  text_decoder
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(text_decoder_test TEST_PREFIX "text_decoder_test.")

add_executable(text_decoder_bindings_test rust/text_decoder_bindings_test.cc)
target_link_libraries(text_decoder_bindings_test PRIVATE
  rust
  absl::strings
  GTest::gtest_main
)
gtest_discover_tests(text_decoder_bindings_test TEST_PREFIX "text_decoder_bindings_test.")

find_program(CARGO_EXECUTABLE cargo REQUIRED)
add_test(
  NAME text_decoder_rust_test
  COMMAND "${CARGO_EXECUTABLE}" test
    --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml"
    --target-dir "${CMAKE_CURRENT_BINARY_DIR}/cargo_test"
)
