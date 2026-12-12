cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

project(lzma
  VERSION 0.1.0
  LANGUAGES CXX)

set(CMAKE_SKIP_INSTALL_RULES ON)
include(FetchContent)

option(LZMA_ENABLE_LZIP "Build lzma with .lz (lzip) support" OFF)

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

FetchContent_Declare(
  absl
  GIT_REPOSITORY https://github.com/abseil/abseil-cpp.git
  GIT_TAG 20260817.0
  GIT_SHALLOW TRUE
  FIND_PACKAGE_ARGS NAMES absl
)
FetchContent_MakeAvailable(absl)

find_package(Threads REQUIRED)

if(LZMA_ENABLE_LZIP)
  corrosion_import_crate(MANIFEST_PATH rust/Cargo.toml FEATURES lzip)
else()
  corrosion_import_crate(MANIFEST_PATH rust/Cargo.toml)
endif()

add_library(lzma INTERFACE)
target_include_directories(lzma INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(lzma INTERFACE rust)

add_executable(lzma_example main.cc)
target_link_libraries(lzma_example PRIVATE lzma)

enable_testing()
include(GoogleTest)

add_test(NAME lzma_example COMMAND lzma_example)
set_tests_properties(lzma_example PROPERTIES LABELS example)

add_executable(lzma_test lzma_test.cc)
target_link_libraries(lzma_test PRIVATE
  lzma
  absl::algorithm_container
  absl::cleanup
  absl::strings
  absl::str_format
  absl::span
  Threads::Threads
  GTest::gmock
  GTest::gtest_main
)
if(LZMA_ENABLE_LZIP)
  target_compile_definitions(lzma_test PRIVATE LZMA_TEST_LZIP)
endif()
gtest_discover_tests(lzma_test TEST_PREFIX "lzma_test.")
