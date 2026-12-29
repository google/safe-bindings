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

find_package(Threads REQUIRED)

corrosion_experimental_crubit(rust)
corrosion_import_crate(MANIFEST_PATH rust/Cargo.toml)

add_library(crubit_helpers INTERFACE)
target_include_directories(crubit_helpers INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(crubit_helpers INTERFACE absl::core_headers absl::strings)

add_library(zip_reader INTERFACE reader.h)
target_link_libraries(zip_reader INTERFACE absl::statusor absl::span)
target_include_directories(zip_reader INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_library(zip_reader_status reader_status.cc reader_status.h)
target_link_libraries(zip_reader_status PUBLIC absl::status PRIVATE absl::absl_check absl::cord absl::strings)
target_include_directories(zip_reader_status PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_library(zip_converters converters.cc converters.h)
target_link_libraries(zip_converters PUBLIC crubit_helpers rust absl::core_headers absl::status absl::statusor absl::strings absl::span PRIVATE zip_reader_status)

add_library(zip_file file.cc file.h)
target_link_libraries(zip_file PUBLIC zip_converters rust absl::status absl::statusor absl::span PRIVATE crubit_helpers zip_reader_status absl::status_macros)

add_library(zip_read read.cc read.h)
target_link_libraries(zip_read PUBLIC zip_converters zip_file zip_reader rust absl::core_headers absl::status absl::statusor absl::strings PRIVATE crubit_helpers zip_reader_status absl::overload absl::status_macros absl::span)

add_library(zip_write write.cc write.h)
target_link_libraries(zip_write PUBLIC zip_converters zip_file rust absl::status absl::statusor absl::strings PRIVATE zip_reader_status absl::overload absl::status_macros)

add_executable(zip_example main.cc)
target_link_libraries(zip_example PRIVATE rust zip_converters zip_reader zip_file zip_read zip_write absl::statusor absl::strings)

enable_testing()
include(GoogleTest)

add_test(NAME zip_example COMMAND zip_example)
set_tests_properties(zip_example PROPERTIES LABELS example)

add_library(zip_test_file_utils test_file_utils.cc test_file_utils.h)
target_include_directories(zip_test_file_utils PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(zip_test_file_utils PRIVATE
  ZIP_TESTDATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/testdata"
)
target_link_libraries(zip_test_file_utils
  PUBLIC
    absl::status
    absl::statusor
    absl::strings
  PRIVATE
    absl::random_distributions
    absl::random_random
    GTest::gtest
)

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ctest_tmp")

add_executable(zip_tests tests.cc)
target_link_libraries(zip_tests PRIVATE
  zip_converters
  zip_file
  zip_read
  zip_reader
  zip_reader_status
  zip_test_file_utils
  zip_write
  absl::absl_check
  absl::core_headers
  absl::function_ref
  absl::status
  absl::status_macros
  absl::status_matchers
  absl::statusor
  absl::strings
  absl::synchronization
  absl::span
  Threads::Threads
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(zip_tests
  TEST_PREFIX "zip_tests."
  PROPERTIES ENVIRONMENT "TEST_TMPDIR=${CMAKE_CURRENT_BINARY_DIR}/ctest_tmp"
)

add_executable(zip_wrapper_binding_tests rust/zip_wrapper_binding_tests.cc)
target_link_libraries(zip_wrapper_binding_tests PRIVATE
  rust
  crubit_helpers
  zip_test_file_utils
  absl::status
  absl::status_macros
  absl::status_matchers
  absl::statusor
  absl::strings
  absl::span
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(zip_wrapper_binding_tests
  TEST_PREFIX "zip_wrapper_binding_tests."
  PROPERTIES ENVIRONMENT "TEST_TMPDIR=${CMAKE_CURRENT_BINARY_DIR}/ctest_tmp"
)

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
