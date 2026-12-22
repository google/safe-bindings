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
