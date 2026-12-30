#include "test_utils/file_utils.h"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>

#include <gtest/gtest.h>
#include "absl/random/distributions.h"
#include "absl/random/random.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"

namespace security::safe_bindings::test_utils {
namespace {

struct FileCloser {
  void operator()(std::FILE* file) const { std::fclose(file); }
};

absl::Status MakeIoError(int err, absl::string_view operation,
                         absl::string_view path) {
  std::string message = absl::StrCat("Failed to ", operation, " ", path);
  if (err != 0) {
    return absl::ErrnoToStatus(err, message);
  }
  return absl::InternalError(message);
}

}  // namespace

ScopedTempFile::~ScopedTempFile() { std::remove(path_.c_str()); }

std::string JoinPath(absl::string_view base, absl::string_view child) {
  if (base.empty()) {
    return std::string(child);
  }
  if (child.empty()) {
    return std::string(base);
  }
  while (!base.empty() && base.back() == '/') {
    base.remove_suffix(1);
  }
  while (!child.empty() && child.front() == '/') {
    child.remove_prefix(1);
  }
  if (base.empty()) {
    return absl::StrCat("/", child);
  }
  return absl::StrCat(base, "/", child);
}

std::string GetTestdataPath(absl::string_view repo_relative_dir,
                            absl::string_view filename) {
#ifdef SAFE_BINDINGS_ROOT_DIR
  return JoinPath(JoinPath(SAFE_BINDINGS_ROOT_DIR, repo_relative_dir),
                  filename);
#else
  return JoinPath(repo_relative_dir, filename);
#endif
}

absl::StatusOr<std::string> ReadFileBytes(const std::string& path) {
  errno = 0;
  std::unique_ptr<std::FILE, FileCloser> file(std::fopen(path.c_str(), "rb"));
  if (file == nullptr) {
    return MakeIoError(errno, "open", path);
  }
  std::string contents;
  char buffer[4096];
  while (true) {
    errno = 0;
    const size_t n = std::fread(buffer, 1, sizeof(buffer), file.get());
    const int err = errno;
    if (n < sizeof(buffer) && std::ferror(file.get()) != 0) {
      return MakeIoError(err, "read", path);
    }
    if (n > 0) {
      contents.append(buffer, n);
    }
    if (n < sizeof(buffer)) {
      break;
    }
  }
  return contents;
}

absl::Status WriteFileBytes(const std::string& path,
                            absl::string_view content) {
  errno = 0;
  std::unique_ptr<std::FILE, FileCloser> file(std::fopen(path.c_str(), "wb"));
  if (file == nullptr) {
    return MakeIoError(errno, "open", path);
  }
  if (!content.empty()) {
    errno = 0;
    if (std::fwrite(content.data(), 1, content.size(), file.get()) !=
        content.size()) {
      return MakeIoError(errno, "write", path);
    }
  }
  errno = 0;
  if (std::fclose(file.release()) != 0) {
    return MakeIoError(errno, "close", path);
  }
  return absl::OkStatus();
}

absl::StatusOr<std::string> ReadTestdataFile(
    absl::string_view repo_relative_dir, absl::string_view filename) {
  return ReadFileBytes(GetTestdataPath(repo_relative_dir, filename));
}

absl::StatusOr<std::string> GetTempFilePathWithRandomName(
    absl::string_view prefix) {
  if (prefix.find_first_of("/\\") != absl::string_view::npos) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Temp file prefix must not contain path separators: ", prefix));
  }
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
    errno = 0;
    std::unique_ptr<std::FILE, FileCloser> existing(
        std::fopen(path.c_str(), "rb"));
    if (existing == nullptr) {
      const int err = errno;
      if (err == ENOENT) {
        return path;
      }
      return MakeIoError(err, "probe", path);
    }
  }
  return absl::InternalError("Failed to generate unused temporary file path");
}

}  // namespace security::safe_bindings::test_utils
