cmake_minimum_required(VERSION 3.22)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)

project(xml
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

add_library(crubit_helpers INTERFACE)
target_include_directories(crubit_helpers INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(crubit_helpers INTERFACE absl::core_headers absl::strings)

add_library(xml_lib
  quick_reader.cc
  quick_writer.cc
  xmltree.cc
)
target_include_directories(xml_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(xml_lib
  PUBLIC
    absl::any_invocable
    absl::die_if_null
    absl::status
    absl::statusor
    absl::strings
    absl::span
    rust
  PRIVATE
    absl::absl_log
    absl::cleanup
    absl::core_headers
    absl::overload
    absl::status_macros
)

add_executable(xml_example main.cc)
target_link_libraries(xml_example PRIVATE xml_lib absl::status_macros)

enable_testing()
include(GoogleTest)

add_test(NAME xml_example COMMAND xml_example)
set_tests_properties(xml_example PROPERTIES LABELS example)

add_executable(xmltree_test xmltree_test.cc)
target_link_libraries(xmltree_test PRIVATE
  xml_lib
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(xmltree_test TEST_PREFIX "xmltree_test.")

add_executable(quick_reader_test quick_reader_test.cc)
target_link_libraries(quick_reader_test PRIVATE
  xml_lib
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(quick_reader_test TEST_PREFIX "quick_reader_test.")

add_executable(quick_writer_test quick_writer_test.cc)
target_link_libraries(quick_writer_test PRIVATE
  xml_lib
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(quick_writer_test TEST_PREFIX "quick_writer_test.")

add_executable(xmltree_rust_bindings_test rust/xmltree_rust_bindings_test.cc)
target_link_libraries(xmltree_rust_bindings_test PRIVATE
  rust
  absl::span
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(xmltree_rust_bindings_test TEST_PREFIX "xmltree_rust_bindings_test.")

add_executable(quick_reader_rust_bindings_test rust/quick_reader_rust_bindings_test.cc)
target_link_libraries(quick_reader_rust_bindings_test PRIVATE
  rust
  crubit_helpers
  absl::status
  absl::status_matchers
  absl::statusor
  absl::strings
  GTest::gmock
  GTest::gtest_main
)
gtest_discover_tests(quick_reader_rust_bindings_test TEST_PREFIX "quick_reader_rust_bindings_test.")

find_program(CARGO_EXECUTABLE cargo REQUIRED)
add_test(
  NAME xml_rust_test
  COMMAND "${CARGO_EXECUTABLE}" test
    --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml"
    --target-dir "${CMAKE_CURRENT_BINARY_DIR}/cargo_test"
)
