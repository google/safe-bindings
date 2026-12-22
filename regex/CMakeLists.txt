cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)

project(regex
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

corrosion_experimental_crubit(regex_cpp_bindings)
corrosion_import_crate(MANIFEST_PATH Cargo.toml)

# Crubit names the static library after the package (libregex-cpp-bindings.a),
# while Corrosion expects Cargo library target naming (libregex_cpp_bindings.a).
# Copy the byproduct before Corrosion attempts to copy it.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/copy_crubit_lib.cmake"
"file(GLOB_RECURSE libs
  \"${CMAKE_CURRENT_BINARY_DIR}/cargo/*regex-cpp-bindings.a\"
  \"${CMAKE_CURRENT_BINARY_DIR}/cargo/*regex-cpp-bindings.lib\"
)
foreach(lib IN LISTS libs)
  string(REPLACE \"regex-cpp-bindings\" \"regex_cpp_bindings\" target_lib \"\${lib}\")
  file(COPY_FILE \"\${lib}\" \"\${target_lib}\")
endforeach()
")
add_custom_command(
  TARGET _cargo-build_regex_cpp_bindings
  POST_BUILD
  COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/copy_crubit_lib.cmake"
)

FetchContent_Declare(
  re2
  GIT_REPOSITORY https://github.com/google/re2.git
  GIT_TAG main
  FIND_PACKAGE_ARGS NAMES re2
)
set(RE2_BUILD_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(re2)

FetchContent_Declare(
  google_benchmark
  GIT_REPOSITORY https://github.com/google/benchmark.git
  GIT_TAG main
  FIND_PACKAGE_ARGS NAMES benchmark
)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(google_benchmark)

add_library(regex regex.cc regex.h regex_internal.h)
target_link_libraries(regex PUBLIC
  regex_cpp_bindings
  absl::absl_check
  absl::core_headers
  absl::status
  absl::statusor
  absl::strings
  absl::str_format
  absl::span
)

add_executable(regex_example main.cc)
target_link_libraries(regex_example PRIVATE
  regex_cpp_bindings
  regex
  absl::statusor
  absl::strings
)

add_executable(regex_benchmark regex_benchmark.cc)
target_link_libraries(regex_benchmark PRIVATE
  regex_cpp_bindings
  regex
  re2::re2
  benchmark::benchmark
  absl::absl_check
  absl::random_random
  absl::statusor
  absl::strings
  absl::str_format
)

enable_testing()
include(GoogleTest)

add_test(NAME regex_example COMMAND regex_example)
set_tests_properties(regex_example PROPERTIES LABELS example)

add_executable(regex_test regex_test.cc)
target_link_libraries(regex_test PRIVATE
  regex
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(regex_test TEST_PREFIX "regex_test.")

add_executable(regex_flag_test regex_flag_test.cc regex_flag.h)
target_link_libraries(regex_flag_test PRIVATE
  regex
  absl::flags
  absl::flags_commandlineflag
  absl::flags_reflection
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(regex_flag_test TEST_PREFIX "regex_flag_test.")

add_executable(re2_differences_test re2_differences_test.cc)
target_link_libraries(re2_differences_test PRIVATE
  regex
  re2::re2
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(re2_differences_test TEST_PREFIX "re2_differences_test.")

add_executable(regex_wrapper_binding_test rust/regex_wrapper_binding_test.cc)
target_link_libraries(regex_wrapper_binding_test PRIVATE
  regex_cpp_bindings
  absl::span
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(regex_wrapper_binding_test TEST_PREFIX "regex_wrapper_binding_test.")

find_program(CARGO_EXECUTABLE cargo REQUIRED)
add_test(
  NAME regex_rust_test
  COMMAND "${CARGO_EXECUTABLE}" test --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml" --target-dir "${CMAKE_CURRENT_BINARY_DIR}/cargo_test"
)
