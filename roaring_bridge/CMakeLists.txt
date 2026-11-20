cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)

project(roaring_bridge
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

corrosion_experimental_crubit(roaring_bridge)
corrosion_import_crate(MANIFEST_PATH rust/Cargo.toml)

add_library(roaring_bridge_lib INTERFACE)
target_include_directories(roaring_bridge_lib INTERFACE
  "${CMAKE_CURRENT_BINARY_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
)
target_link_libraries(roaring_bridge_lib INTERFACE
  roaring_bridge
)
target_link_libraries(roaring_bridge_lib INTERFACE crubit_support)
add_dependencies(roaring_bridge_lib crubit_support)

enable_testing()
include(GoogleTest)

add_executable(roaring_bridge_cc_test roaring_bridge_cc_test.cc)
target_include_directories(roaring_bridge_cc_test PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(roaring_bridge_cc_test PRIVATE
  roaring_bridge_lib
  absl::span
  GTest::gtest_main
  GTest::gmock
)
gtest_discover_tests(roaring_bridge_cc_test TEST_PREFIX "roaring_bridge_cc_test.")

FetchContent_Declare(
  google_benchmark
  GIT_REPOSITORY https://github.com/google/benchmark.git
  GIT_TAG v1.9.1
  FIND_PACKAGE_ARGS NAMES benchmark
)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(google_benchmark)

add_executable(roaring_bridge_benchmark roaring_bridge_benchmark.cc)
target_include_directories(roaring_bridge_benchmark PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(roaring_bridge_benchmark PRIVATE
  roaring_bridge_lib
  absl::span
  benchmark::benchmark
)
