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
