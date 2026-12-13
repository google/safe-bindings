#include "gzip_wrapper.h"

#include <string>
#include <utility>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/cord.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "flate2.h"
#include "gzip_test_util.h"

namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using ::security::deflate::BytesToString;
using ::security::deflate::kEmptyGzipBytes;
using ::security::deflate::kHelloGzipBytes;
using ::security::deflate::kHelloWorldGzipBytes;
using ::security::deflate::MakeLargeCompressiblePayload;
using ::security::deflate::ValidateGzipWireFormat;
using ::security::deflate::VecU8Wrapper;

TEST(GzipWrapperTest, GzipCompress) {
  std::string input = absl::StrCat("hello world", std::string(500, 'a'));
  absl::StatusOr<VecU8Wrapper> compressed_wrapper =
      security::deflate::CompressGzip(input, 9);
  ASSERT_THAT(compressed_wrapper, IsOk());
  absl::Cord compressed = std::move(*compressed_wrapper).as_cord();
  EXPECT_GT(compressed.size(), 0);
  EXPECT_LT(compressed.size(), input.size());
  EXPECT_THAT(ValidateGzipWireFormat(compressed.Flatten(), input), IsOk());

  absl::StatusOr<VecU8Wrapper> decompressed =
      security::deflate::UncompressGzip(compressed.Flatten());
  ASSERT_THAT(decompressed, IsOk());
  EXPECT_EQ(decompressed->as_string_view(), input);
}

TEST(GzipWrapperTest, GzipCompressLarge) {
  std::string input = MakeLargeCompressiblePayload();
  absl::StatusOr<VecU8Wrapper> compressed_wrapper =
      security::deflate::CompressGzip(input, 9);
  ASSERT_THAT(compressed_wrapper, IsOk());
  absl::Cord compressed = std::move(*compressed_wrapper).as_cord();
  EXPECT_GT(compressed.size(), 0);
  EXPECT_LT(compressed.size(), input.size());
  EXPECT_THAT(ValidateGzipWireFormat(compressed.Flatten(), input), IsOk());

  absl::StatusOr<VecU8Wrapper> decompressed =
      security::deflate::UncompressGzip(compressed.Flatten());
  ASSERT_THAT(decompressed, IsOk());
  EXPECT_EQ(decompressed->as_string_view(), input);
}

TEST(GzipWrapperTest, GzipIncompressible) {
  std::string original = "abc";

  absl::StatusOr<VecU8Wrapper> compressed_wrapper =
      security::deflate::CompressGzip(original, 6);

  ASSERT_THAT(compressed_wrapper, IsOk());
  absl::Cord output = (*std::move(compressed_wrapper)).as_cord();
  EXPECT_GT(output.size(), original.size());
  EXPECT_THAT(ValidateGzipWireFormat(output.Flatten(), original), IsOk());

  absl::StatusOr<VecU8Wrapper> decompressed =
      security::deflate::UncompressGzip(output.Flatten());
  ASSERT_THAT(decompressed, IsOk());
  EXPECT_EQ(decompressed->as_string_view(), original);
}

TEST(GzipWrapperTest, GzipCompressFailBadCompressionLevel) {
  std::string original = absl::StrCat("abc", std::string(500, 'a'));

  absl::StatusOr<VecU8Wrapper> result =
      security::deflate::CompressGzip(original, -1);
  EXPECT_THAT(result, StatusIs(absl::StatusCode::kInvalidArgument));

  result = security::deflate::CompressGzip(original, 10);
  EXPECT_THAT(result, StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(GzipWrapperTest, GzipDecompressCord) {
  std::string input = absl::StrCat("abc", std::string(500, 'a'));
  absl::StatusOr<VecU8Wrapper> compressed_wrapper =
      security::deflate::CompressGzip(input, 6);
  ASSERT_THAT(compressed_wrapper, IsOk());
  absl::Cord compressed = std::move(*compressed_wrapper).as_cord();

  absl::StatusOr<VecU8Wrapper> decompressed_wrapper =
      security::deflate::UncompressGzip(compressed.Flatten());
  ASSERT_THAT(decompressed_wrapper, IsOk());
  absl::Cord decompressed = std::move(*decompressed_wrapper).as_cord();
  EXPECT_EQ(decompressed, input);
}

TEST(GzipWrapperTest, GzipDecompressCordLarge) {
  std::string input = MakeLargeCompressiblePayload();
  absl::StatusOr<VecU8Wrapper> compressed_wrapper =
      security::deflate::CompressGzip(input, 6);
  ASSERT_THAT(compressed_wrapper, IsOk());
  absl::Cord compressed = std::move(*compressed_wrapper).as_cord();

  absl::StatusOr<VecU8Wrapper> decompressed_wrapper =
      security::deflate::UncompressGzip(compressed.Flatten());
  ASSERT_THAT(decompressed_wrapper, IsOk());
  absl::Cord decompressed = std::move(*decompressed_wrapper).as_cord();
  EXPECT_EQ(decompressed, input);
}

TEST(GzipWrapperTest, GzipDecompressCordFailNonGzip) {
  absl::Cord compressed("not a gzipped string");

  absl::StatusOr<VecU8Wrapper> decompressed_wrapper =
      security::deflate::UncompressGzip(compressed.Flatten());
  EXPECT_THAT(decompressed_wrapper,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(GzipWrapperTest, DecompressStringGzip) {
  std::string input = absl::StrCat("abc", std::string(500, 'a'));
  absl::StatusOr<VecU8Wrapper> compressed_wrapper =
      security::deflate::CompressGzip(input, 6);
  ASSERT_THAT(compressed_wrapper, IsOk());
  std::string compressed(compressed_wrapper->as_string_view());

  absl::StatusOr<VecU8Wrapper> decompressed_wrapper =
      security::deflate::UncompressGzip(absl::string_view(compressed));
  ASSERT_THAT(decompressed_wrapper, IsOk());

  std::string decompressed(decompressed_wrapper->as_string_view());
  EXPECT_EQ(decompressed, input);
}

TEST(GzipWrapperTest, GzipDecompressStringLarge) {
  std::string input = MakeLargeCompressiblePayload();
  absl::StatusOr<VecU8Wrapper> compressed_wrapper =
      security::deflate::CompressGzip(input, 6);
  ASSERT_THAT(compressed_wrapper, IsOk());
  std::string compressed(compressed_wrapper->as_string_view());

  absl::StatusOr<VecU8Wrapper> decompressed_wrapper =
      security::deflate::UncompressGzip(absl::string_view(compressed));
  ASSERT_THAT(decompressed_wrapper, IsOk());

  std::string decompressed(decompressed_wrapper->as_string_view());
  EXPECT_EQ(decompressed, input);
}

// Verifies decompression against independently known-valid RFC 1952 gzip
// streams, ensuring standard wire-format interoperability rather than relying
// solely on self-roundtrip tests that could mask symmetric framing bugs.
TEST(GzipWrapperTest, DecompressGoldenRfc1952) {
  {
    absl::StatusOr<VecU8Wrapper> decompressed =
        security::deflate::UncompressGzip(BytesToString(kEmptyGzipBytes));
    ASSERT_THAT(decompressed, IsOk());
    EXPECT_EQ(decompressed->as_string_view(), "");
  }
  {
    absl::StatusOr<VecU8Wrapper> decompressed =
        security::deflate::UncompressGzip(BytesToString(kHelloGzipBytes));
    ASSERT_THAT(decompressed, IsOk());
    EXPECT_EQ(decompressed->as_string_view(), "hello");
  }
  {
    absl::StatusOr<VecU8Wrapper> decompressed =
        security::deflate::UncompressGzip(BytesToString(kHelloWorldGzipBytes));
    ASSERT_THAT(decompressed, IsOk());
    EXPECT_EQ(decompressed->as_string_view(), "hello world");
  }
}

TEST(GzipWrapperTest, DecompressStringFailNonGzip) {
  std::string compressed = "not a gzipped string";

  absl::StatusOr<VecU8Wrapper> decompressed_wrapper =
      security::deflate::UncompressGzip(compressed);
  EXPECT_THAT(decompressed_wrapper,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(GzipWrapperTest, DecompressStringFailTruncated) {
  std::string input = MakeLargeCompressiblePayload();
  absl::StatusOr<VecU8Wrapper> compressed_wrapper =
      security::deflate::CompressGzip(input, 6);
  ASSERT_THAT(compressed_wrapper, IsOk());
  absl::string_view full = compressed_wrapper->as_string_view();
  std::string compressed(full.substr(0, full.size() / 2));

  absl::StatusOr<VecU8Wrapper> decompressed_wrapper =
      security::deflate::UncompressGzip(compressed);
  EXPECT_THAT(decompressed_wrapper,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(GzipWrapperTest, CompressDecompressEmptyString) {
  std::string input = "";
  absl::StatusOr<VecU8Wrapper> compressed_wrapper =
      security::deflate::CompressGzip(input, 9);
  ASSERT_THAT(compressed_wrapper, IsOk());
  absl::Cord compressed = std::move(*compressed_wrapper).as_cord();
  EXPECT_GT(compressed.size(), 0);
  EXPECT_THAT(ValidateGzipWireFormat(compressed.Flatten(), input), IsOk());

  absl::StatusOr<VecU8Wrapper> decompressed_wrapper =
      security::deflate::UncompressGzip(compressed.Flatten());
  ASSERT_THAT(decompressed_wrapper, IsOk());

  EXPECT_EQ(decompressed_wrapper->as_string_view(), input);
}

TEST(GzipWrapperTest, UncompressGzipWithMaxSize) {
  std::string input = absl::StrCat("abc", std::string(500, 'a'));
  absl::StatusOr<VecU8Wrapper> compressed_wrapper =
      security::deflate::CompressGzip(input, 6);
  ASSERT_THAT(compressed_wrapper, IsOk());
  std::string compressed(compressed_wrapper->as_string_view());

  absl::StatusOr<VecU8Wrapper> decompressed_ok =
      security::deflate::UncompressGzip(compressed, input.size());
  ASSERT_THAT(decompressed_ok, IsOk());
  EXPECT_EQ(decompressed_ok->as_string_view(), input);

  EXPECT_THAT(security::deflate::UncompressGzip(compressed, input.size() - 1),
              StatusIs(absl::StatusCode::kOutOfRange));
  EXPECT_THAT(security::deflate::UncompressGzip("not valid gzip", input.size()),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

}  // namespace
