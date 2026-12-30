#include "test_utils/file_utils.h"

#include <cstddef>
#include <string>
#include <utility>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/container/flat_hash_set.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"

namespace security::safe_bindings::test_utils {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::Each;
using ::testing::EndsWith;
using ::testing::Not;
using ::testing::SizeIs;
using ::testing::StartsWith;
using ::testing::TestParamInfo;
using ::testing::TestWithParam;
using ::testing::Values;

constexpr absl::string_view kTestdataDir = "test_utils/testdata";
constexpr char kSampleBinBytes[] = "safe_bindings\x00\x01\xff";
constexpr absl::string_view kExpectedSampleBin(kSampleBinBytes,
                                               sizeof(kSampleBinBytes) - 1);

std::string ExpectedTempPathPrefix(absl::string_view prefix) {
  std::string dir = testing::TempDir();
  while (dir.size() > 1 && dir.back() == '/') {
    dir.pop_back();
  }
  if (dir.empty()) {
    return std::string(prefix);
  }
  if (dir == "/") {
    return absl::StrCat("/", prefix);
  }
  return absl::StrCat(dir, "/", prefix);
}

struct JoinPathCase {
  std::string name;
  absl::string_view base;
  absl::string_view child;
  std::string expected;
};

class JoinPathTest : public TestWithParam<JoinPathCase> {};

TEST_P(JoinPathTest, JoinsAndNormalizesSlashes) {
  const JoinPathCase& tc = GetParam();
  EXPECT_EQ(JoinPath(tc.base, tc.child), tc.expected);
}

INSTANTIATE_TEST_SUITE_P(
    Cases, JoinPathTest,
    Values(
        JoinPathCase{"StandardJoin", "dir", "file.bin", "dir/file.bin"},
        JoinPathCase{"NestedPaths", "/a/b", "c/d", "/a/b/c/d"},
        JoinPathCase{"EmptyBase", "", "file.bin", "file.bin"},
        JoinPathCase{"EmptyChild", "dir", "", "dir"},
        JoinPathCase{"BothEmpty", "", "", ""},
        JoinPathCase{"TrailingSlashOnBase", "dir/", "file.bin", "dir/file.bin"},
        JoinPathCase{"MultipleTrailingSlashesOnBase", "dir///", "file.bin",
                     "dir/file.bin"},
        JoinPathCase{"LeadingSlashOnChild", "dir", "/file.bin", "dir/file.bin"},
        JoinPathCase{"MultipleLeadingSlashesOnChild", "dir", "///file.bin",
                     "dir/file.bin"},
        JoinPathCase{"SlashesOnBothSides", "dir///", "///file.bin",
                     "dir/file.bin"},
        JoinPathCase{"RootBaseWithChild", "/", "file.bin", "/file.bin"},
        JoinPathCase{"RootBaseWithLeadingSlashChild", "///", "/file.bin",
                     "/file.bin"},
        JoinPathCase{"RootBaseWithSlashChild", "/", "/", "/"}),
    [](const TestParamInfo<JoinPathCase>& info) { return info.param.name; });

TEST(FileIoTest, RoundTripsEmptyFile) {
  absl::StatusOr<std::string> path =
      GetTempFilePathWithRandomName("file_utils_empty_");
  ASSERT_THAT(path, IsOk());
  ScopedTempFile cleanup(*std::move(path));

  ASSERT_THAT(WriteFileBytes(cleanup.path(), absl::string_view()), IsOk());
  EXPECT_THAT(ReadFileBytes(cleanup.path()), IsOkAndHolds(""));
  ASSERT_THAT(WriteFileBytes(cleanup.path(), ""), IsOk());
  EXPECT_THAT(ReadFileBytes(cleanup.path()), IsOkAndHolds(""));
}

TEST(FileIoTest, RoundTripsBinaryWithEmbeddedNuls) {
  absl::StatusOr<std::string> path =
      GetTempFilePathWithRandomName("file_utils_binary_");
  ASSERT_THAT(path, IsOk());
  ScopedTempFile cleanup(*std::move(path));

  constexpr char kRawBytes[] = "\x00hello\x00\x01\x7f\x80\xffworld\x00";
  const std::string payload(kRawBytes, sizeof(kRawBytes) - 1);

  ASSERT_THAT(WriteFileBytes(cleanup.path(), payload), IsOk());
  EXPECT_THAT(ReadFileBytes(cleanup.path()), IsOkAndHolds(payload));
}

TEST(FileIoTest, RoundTripsMultiChunkPayloadExceedingReadBuffer) {
  absl::StatusOr<std::string> path =
      GetTempFilePathWithRandomName("file_utils_multichunk_");
  ASSERT_THAT(path, IsOk());
  ScopedTempFile cleanup(*std::move(path));

  // Exceeds the internal 4 KiB read chunk size across multiple iterations with
  // a non-chunk-aligned tail and embedded NUL/high bytes.
  constexpr size_t kPayloadSize = 4096 * 2 + 317;
  std::string payload;
  payload.reserve(kPayloadSize);
  for (size_t i = 0; i < kPayloadSize; ++i) {
    payload.push_back(static_cast<char>((i * 31 + 17) & 0xff));
  }

  ASSERT_THAT(WriteFileBytes(cleanup.path(), payload), IsOk());
  EXPECT_THAT(ReadFileBytes(cleanup.path()), IsOkAndHolds(payload));
}

TEST(FileIoTest, WriteOverwritesExistingFileContents) {
  absl::StatusOr<std::string> path =
      GetTempFilePathWithRandomName("file_utils_overwrite_");
  ASSERT_THAT(path, IsOk());
  ScopedTempFile cleanup(*std::move(path));

  ASSERT_THAT(WriteFileBytes(cleanup.path(), "longer initial content"), IsOk());
  ASSERT_THAT(WriteFileBytes(cleanup.path(), "short"), IsOk());
  EXPECT_THAT(ReadFileBytes(cleanup.path()), IsOkAndHolds("short"));
}

TEST(FileIoTest, ReadMissingFileReturnsNotFound) {
  absl::StatusOr<std::string> missing_path =
      GetTempFilePathWithRandomName("file_utils_missing_");
  ASSERT_THAT(missing_path, IsOk());

  EXPECT_THAT(ReadFileBytes(*missing_path),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST(FileIoTest, ReadDirectoryReturnsError) {
  EXPECT_THAT(ReadFileBytes(testing::TempDir()), Not(IsOk()));
}

TEST(FileIoTest, WriteToMissingParentDirectoryReturnsNotFound) {
  absl::StatusOr<std::string> missing_dir =
      GetTempFilePathWithRandomName("file_utils_missing_dir_");
  ASSERT_THAT(missing_dir, IsOk());

  EXPECT_THAT(WriteFileBytes(JoinPath(*missing_dir, "child.bin"), "data"),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST(ScopedTempFileTest, RemovesFileOnDestruction) {
  absl::StatusOr<std::string> path =
      GetTempFilePathWithRandomName("file_utils_scoped_");
  ASSERT_THAT(path, IsOk());

  {
    ScopedTempFile scoped(*path);
    ASSERT_THAT(WriteFileBytes(scoped.path(), "ephemeral"), IsOk());
    EXPECT_THAT(ReadFileBytes(scoped.path()), IsOkAndHolds("ephemeral"));
  }
  EXPECT_THAT(ReadFileBytes(*path), StatusIs(absl::StatusCode::kNotFound));
}

TEST(TempFilePathTest, ReturnsUniqueNonExistentPathsUnderTempDir) {
  const std::string expected_prefix = ExpectedTempPathPrefix("custom_prefix_");
  constexpr int kNumPaths = 32;
  absl::flat_hash_set<std::string> paths;
  paths.reserve(kNumPaths);

  for (int i = 0; i < kNumPaths; ++i) {
    absl::StatusOr<std::string> path =
        GetTempFilePathWithRandomName("custom_prefix_");
    ASSERT_THAT(path, IsOk()) << "at iteration " << i;
    paths.insert(*std::move(path));
  }

  EXPECT_THAT(paths, Each(StartsWith(expected_prefix)));
  EXPECT_THAT(paths, SizeIs(kNumPaths));
  for (const std::string& path : paths) {
    EXPECT_THAT(ReadFileBytes(path), StatusIs(absl::StatusCode::kNotFound))
        << "for path " << path;
  }
}

TEST(TempFilePathTest, UsesDefaultPrefixUnderTempDir) {
  const std::string expected_prefix =
      ExpectedTempPathPrefix("safe_bindings_test_");

  absl::StatusOr<std::string> path = GetTempFilePathWithRandomName();
  ASSERT_THAT(path, IsOk());
  EXPECT_THAT(*path, StartsWith(expected_prefix));
  EXPECT_THAT(ReadFileBytes(*path), StatusIs(absl::StatusCode::kNotFound));
}

TEST(TempFilePathTest, RejectsPrefixWithPathSeparators) {
  EXPECT_THAT(GetTempFilePathWithRandomName("sub/test_"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(GetTempFilePathWithRandomName("sub\\test_"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(GetTempFilePathWithRandomName("../escape_"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(GetTempFilePathWithRandomName("/"),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(TestdataTest, GetTestdataPathResolvesSampleFixture) {
  const std::string path = GetTestdataPath(kTestdataDir, "sample.bin");

  EXPECT_THAT(path, EndsWith("test_utils/testdata/sample.bin"));
  EXPECT_THAT(ReadFileBytes(path),
              IsOkAndHolds(std::string(kExpectedSampleBin)));
}

TEST(TestdataTest, ReadTestdataFileReadsExactBinaryFixture) {
  EXPECT_THAT(ReadTestdataFile(kTestdataDir, "sample.bin"),
              IsOkAndHolds(std::string(kExpectedSampleBin)));
}

TEST(TestdataTest, ReadTestdataFileReturnsNotFoundForMissingFixture) {
  EXPECT_THAT(ReadTestdataFile(kTestdataDir, "does_not_exist.bin"),
              StatusIs(absl::StatusCode::kNotFound));
}

}  // namespace
}  // namespace security::safe_bindings::test_utils
