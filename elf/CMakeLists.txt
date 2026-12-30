cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)

project(elf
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

corrosion_experimental_crubit(elf_cpp_bindings)
corrosion_import_crate(MANIFEST_PATH Cargo.toml)

# Crubit names the static library after the package (libelf-cpp-bindings.a),
# while Corrosion expects Cargo library target naming (libelf_cpp_bindings.a).
# Copy the byproduct before Corrosion attempts to copy it.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/copy_crubit_lib.cmake"
"file(GLOB_RECURSE libs
  \"${CMAKE_CURRENT_BINARY_DIR}/cargo/*elf-cpp-bindings.a\"
  \"${CMAKE_CURRENT_BINARY_DIR}/cargo/*elf-cpp-bindings.lib\"
)
foreach(lib IN LISTS libs)
  string(REPLACE \"elf-cpp-bindings\" \"elf_cpp_bindings\" target_lib \"\${lib}\")
  file(COPY_FILE \"\${lib}\" \"\${target_lib}\")
endforeach()
")
add_custom_command(
  TARGET _cargo-build_elf_cpp_bindings
  POST_BUILD
  COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/copy_crubit_lib.cmake"
)

add_library(crubit_helpers INTERFACE)
target_include_directories(crubit_helpers INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(crubit_helpers INTERFACE absl::strings absl::span)

add_library(elf_bridge elf_bridge.cc elf_bridge.h dump.cc dump.h)
target_include_directories(elf_bridge PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(elf_bridge PUBLIC
  elf_cpp_bindings
  crubit_helpers
  absl::status
  absl::statusor
  absl::strings
  absl::str_format
)

add_executable(elf_example main.cc)
target_link_libraries(elf_example PRIVATE
  elf_bridge
  absl::statusor
  absl::strings
  absl::str_format
)

enable_testing()
include(GoogleTest)

add_test(NAME elf_example COMMAND elf_example)
set_tests_properties(elf_example PROPERTIES LABELS example)

add_subdirectory(
  "${CMAKE_CURRENT_SOURCE_DIR}/../test_utils"
  "${CMAKE_CURRENT_BINARY_DIR}/test_utils"
)

add_executable(elf_bridge_test elf_bridge_test.cc)
target_link_libraries(elf_bridge_test PRIVATE
  elf_bridge
  elf_cpp_bindings
  safe_bindings_test_file_utils
  absl::status
  absl::status_macros
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
set(ELF_CTEST_TMPDIR "${CMAKE_CURRENT_BINARY_DIR}/ctest_tmp")
file(MAKE_DIRECTORY "${ELF_CTEST_TMPDIR}")
gtest_discover_tests(elf_bridge_test
  TEST_PREFIX "elf_bridge_test."
  PROPERTIES ENVIRONMENT "TEST_TMPDIR=${ELF_CTEST_TMPDIR}"
)

find_program(CARGO_EXECUTABLE cargo REQUIRED)
add_test(
  NAME elf_rust_test
  COMMAND "${CARGO_EXECUTABLE}" test
    --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml"
    --target-dir "${CMAKE_CURRENT_BINARY_DIR}/cargo_test"
)
