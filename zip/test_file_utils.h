// Portable filesystem, runfiles, and temporary-path helpers for zip unit tests.
#ifndef SAFE_BINDINGS_ZIP_TEST_FILE_UTILS_H_
#define SAFE_BINDINGS_ZIP_TEST_FILE_UTILS_H_

#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"

namespace security::zip::test_utils {

// Joins a directory prefix and child path component with a path separator.
std::string JoinPath(absl::string_view base, absl::string_view child);

// Resolves a fixture filename under the `zip/testdata` directory.
std::string GetTestFilePath(absl::string_view filename);

// Reads the entire contents of `path` in binary mode.
absl::StatusOr<std::string> ReadFileBytes(const std::string& path);

// Writes `content` to `path` in binary mode, verifying flush and close.
absl::Status WriteFileBytes(const std::string& path, absl::string_view content);

// Reads a fixture file under `zip/testdata` in binary mode.
absl::StatusOr<std::string> ReadTestFile(absl::string_view filename);

// Returns a unique, non-existent file path inside `testing::TempDir()`.
absl::StatusOr<std::string> GetTempFilePathWithRandomName(
    absl::string_view prefix = "zip_test_");

}  // namespace security::zip::test_utils

#endif  // SAFE_BINDINGS_ZIP_TEST_FILE_UTILS_H_
