cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)

project(zip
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

corrosion_experimental_crubit(rust)
corrosion_import_crate(MANIFEST_PATH rust/Cargo.toml)

FetchContent_Declare(
  absl
  GIT_REPOSITORY https://github.com/abseil/abseil-cpp.git
  GIT_TAG 20260817.0
  GIT_SHALLOW TRUE
  FIND_PACKAGE_ARGS NAMES absl
)
FetchContent_MakeAvailable(absl)

add_library(zip_reader INTERFACE reader.h)
target_link_libraries(zip_reader INTERFACE absl::statusor absl::span)
target_include_directories(zip_reader INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_library(zip_reader_status reader_status.cc reader_status.h)
target_link_libraries(zip_reader_status PUBLIC absl::status PRIVATE absl::absl_check absl::cord absl::strings)
target_include_directories(zip_reader_status PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_library(zip_converters converters.cc converters.h)
target_link_libraries(zip_converters PUBLIC rust absl::core_headers absl::status absl::statusor absl::strings absl::span PRIVATE zip_reader_status)

# Include the root directory for crubit_helpers/string_conversions.h
target_include_directories(zip_converters PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_library(zip_file file.cc file.h)
target_link_libraries(zip_file PUBLIC zip_converters rust absl::status absl::statusor absl::span PRIVATE zip_reader_status absl::status_macros)

add_library(zip_read read.cc read.h)
target_link_libraries(zip_read PUBLIC zip_converters zip_file zip_reader rust absl::core_headers absl::status absl::statusor absl::strings PRIVATE zip_reader_status absl::overload absl::status_macros absl::span)

add_library(zip_write write.cc write.h)
target_link_libraries(zip_write PUBLIC zip_converters zip_file rust absl::status absl::statusor absl::strings PRIVATE zip_reader_status absl::overload absl::status_macros)

add_executable(zip_example main.cc)
target_link_libraries(zip_example PRIVATE rust zip_converters zip_reader zip_file zip_read zip_write absl::statusor absl::strings)

enable_testing()

add_test(NAME zip_example COMMAND zip_example)
set_tests_properties(zip_example PROPERTIES LABELS example)

find_program(CARGO_EXECUTABLE cargo REQUIRED)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/cargo_test_tmp")
add_test(
  NAME zip_rust_test
  COMMAND "${CARGO_EXECUTABLE}" test
    --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml"
    --target-dir "${CMAKE_CURRENT_BINARY_DIR}/cargo_test"
)
set_tests_properties(
  zip_rust_test
  PROPERTIES ENVIRONMENT "TEST_TMPDIR=${CMAKE_CURRENT_BINARY_DIR}/cargo_test_tmp"
)
