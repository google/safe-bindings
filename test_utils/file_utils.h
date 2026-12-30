// Portable filesystem, runfiles, and temporary-path helpers for safe_bindings
// unit tests.
#ifndef SAFE_BINDINGS_TEST_UTILS_FILE_UTILS_H_
#define SAFE_BINDINGS_TEST_UTILS_FILE_UTILS_H_

#include <string>
#include <utility>

#include "absl/base/attributes.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"

namespace security::safe_bindings::test_utils {

// Removes a temporary file path on scope exit (best-effort cleanup).
class ScopedTempFile {
 public:
  explicit ScopedTempFile(std::string path) : path_(std::move(path)) {}

  ScopedTempFile(const ScopedTempFile&) = delete;
  ScopedTempFile& operator=(const ScopedTempFile&) = delete;

  ~ScopedTempFile();

  const std::string& path() const& ABSL_ATTRIBUTE_LIFETIME_BOUND {
    return path_;
  }
  const std::string& path() const&& = delete;

 private:
  std::string path_;
};

// Joins a directory prefix and child path component with a single `/`
// separator, normalizing trailing slashes on `base` and leading slashes on
// `child`.
std::string JoinPath(absl::string_view base, absl::string_view child);

// Resolves `filename` under `repo_relative_dir` (a path relative to the
// safe_bindings repository root, such as `"zip/testdata"` or `"elf/testdata"`).
//
// In CMake builds, resolves relative to the repository source root.
// In non-CMake builds, joins `repo_relative_dir` and `filename`.
std::string GetTestdataPath(absl::string_view repo_relative_dir,
                            absl::string_view filename);

// Reads the entire contents of `path` in binary mode.
absl::StatusOr<std::string> ReadFileBytes(const std::string& path);

// Writes `content` to `path` in binary mode, verifying write and close.
absl::Status WriteFileBytes(const std::string& path, absl::string_view content);

// Reads a fixture file resolved via `GetTestdataPath(repo_relative_dir,
// filename)` in binary mode.
absl::StatusOr<std::string> ReadTestdataFile(
    absl::string_view repo_relative_dir, absl::string_view filename);

// Returns a unique, non-existent file path inside `testing::TempDir()`.
//
// `prefix` must be a filename prefix without path separators. The file is
// neither created nor automatically deleted; wrap the returned path in
// `ScopedTempFile` when teardown cleanup is desired.
absl::StatusOr<std::string> GetTempFilePathWithRandomName(
    absl::string_view prefix = "safe_bindings_test_");

}  // namespace security::safe_bindings::test_utils

#endif  // SAFE_BINDINGS_TEST_UTILS_FILE_UTILS_H_
