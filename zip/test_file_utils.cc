#include "test_file_utils.h"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <ios>
#include <memory>
#include <string>

#include <gtest/gtest.h>
#include "absl/random/distributions.h"
#include "absl/random/random.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"

namespace security::zip::test_utils {
namespace {

struct FileCloser {
  void operator()(std::FILE* file) const { std::fclose(file); }
};

}  // namespace

std::string JoinPath(absl::string_view base, absl::string_view child) {
  if (base.empty()) {
    return std::string(child);
  }
  if (base.back() == '/') {
    return absl::StrCat(base, child);
  }
  return absl::StrCat(base, "/", child);
}

std::string GetTestFilePath(absl::string_view filename) {
#ifdef ZIP_TESTDATA_DIR
  return JoinPath(ZIP_TESTDATA_DIR, filename);
#else
  return JoinPath("testdata", filename);
#endif
}

absl::StatusOr<std::string> ReadFileBytes(const std::string& path) {
  std::unique_ptr<std::FILE, FileCloser> file(std::fopen(path.c_str(), "rb"));
  if (file == nullptr) {
    const int err = errno;
    return absl::ErrnoToStatus(err, absl::StrCat("Could not open ", path));
  }
  std::string contents;
  char buffer[4096];
  while (size_t n = std::fread(buffer, 1, sizeof(buffer), file.get())) {
    contents.append(buffer, n);
  }
  if (std::ferror(file.get()) != 0) {
    return absl::InternalError(absl::StrCat("Failed to read ", path));
  }
  return contents;
}

absl::Status WriteFileBytes(const std::string& path,
                            absl::string_view content) {
  std::ofstream file(path, std::ios::binary);
  if (!file.is_open()) {
    return absl::InternalError(absl::StrCat("Could not open ", path));
  }
  if (!content.empty()) {
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
  }
  file.close();
  if (!file) {
    return absl::InternalError(absl::StrCat("Failed to write ", path));
  }
  return absl::OkStatus();
}

absl::StatusOr<std::string> ReadTestFile(absl::string_view filename) {
  return ReadFileBytes(GetTestFilePath(filename));
}

absl::StatusOr<std::string> GetTempFilePathWithRandomName(
    absl::string_view prefix) {
  static const uint64_t kProcessNonce = [] {
    absl::BitGen bitgen;
    return absl::Uniform<uint64_t>(bitgen);
  }();
  static std::atomic<uint64_t> counter{0};
  for (int attempt = 0; attempt < 16; ++attempt) {
    const uint64_t seq = counter.fetch_add(1, std::memory_order_relaxed);
    std::string path =
        JoinPath(testing::TempDir(),
                 absl::StrCat(prefix, absl::Hex(kProcessNonce), "_", seq));
    std::unique_ptr<std::FILE, FileCloser> existing(
        std::fopen(path.c_str(), "rb"));
    if (existing == nullptr) {
      const int err = errno;
      if (err == ENOENT) {
        return path;
      }
      return absl::ErrnoToStatus(err, absl::StrCat("Could not probe ", path));
    }
  }
  return absl::InternalError("Failed to generate unused temporary file path");
}

}  // namespace security::zip::test_utils
