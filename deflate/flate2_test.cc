#include "flate2.h"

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
#include "gzip_test_util.h"

namespace security::deflate {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;

TEST(Flate2CcApiTest, ReaderGzipCompressLarge) {
  std::string input = MakeLargeCompressiblePayload();
  auto encoder = read::GzEncoder::create(input, Compression::best());
  absl::StatusOr<VecU8Wrapper> gzip_data_wrapper = encoder.read_to_end();
  ASSERT_THAT(gzip_data_wrapper, IsOk());
  absl::Cord gzip_data = std::move(*gzip_data_wrapper).as_cord();
  EXPECT_GT(gzip_data.size(), 0);
  EXPECT_LT(gzip_data.size(), input.size());
  EXPECT_THAT(ValidateGzipWireFormat(gzip_data.Flatten(), input), IsOk());

  auto decoder = write::GzDecoder::create();
  ASSERT_THAT(decoder.write_all(gzip_data.Flatten()), IsOk());
  absl::StatusOr<VecU8Wrapper> decompressed = std::move(decoder).finish();
  ASSERT_THAT(decompressed, IsOk());
  EXPECT_EQ(decompressed->as_string_view(), input);
}

TEST(Flate2CcApiTest, ReaderGzipDecompressLarge) {
  std::string input = MakeLargeCompressiblePayload();
  auto encoder = write::GzEncoder::create(Compression::best());
  ASSERT_THAT(encoder.write_all(input), IsOk());
  absl::StatusOr<VecU8Wrapper> compressed = std::move(encoder).finish();
  ASSERT_THAT(compressed, IsOk());

  auto decoder = read::GzDecoder::create(compressed->as_string_view());
  absl::StatusOr<VecU8Wrapper> decoded_data_wrapper = decoder.read_to_end();
  ASSERT_THAT(decoded_data_wrapper, IsOk());
  absl::Cord decoded_data = std::move(*decoded_data_wrapper).as_cord();
  EXPECT_EQ(decoded_data, input);
}

TEST(Flate2CcApiTest, ReaderMultiGzDecompress) {
  std::string input1 = MakeLargeCompressiblePayload();
  auto encoder1 = write::GzEncoder::create(Compression::best());
  ASSERT_THAT(encoder1.write_all(input1), IsOk());
  absl::StatusOr<VecU8Wrapper> compressed1 = std::move(encoder1).finish();
  ASSERT_THAT(compressed1, IsOk());

  std::string input2 = "another string";
  auto encoder2 = write::GzEncoder::create(Compression::best());
  ASSERT_THAT(encoder2.write_all(input2), IsOk());
  absl::StatusOr<VecU8Wrapper> compressed2 = std::move(encoder2).finish();
  ASSERT_THAT(compressed2, IsOk());

  std::string compressed = absl::StrCat(compressed1->as_string_view(),
                                        compressed2->as_string_view());

  auto decoder = read::MultiGzDecoder::create(compressed);
  absl::StatusOr<VecU8Wrapper> decoded_data_wrapper = decoder.read_to_end();
  ASSERT_THAT(decoded_data_wrapper, IsOk());
  absl::Cord decoded_data = std::move(*decoded_data_wrapper).as_cord();
  EXPECT_EQ(decoded_data, absl::StrCat(input1, input2));
}

TEST(Flate2CcApiTest, WriterGzipCompressLarge) {
  std::string input = MakeLargeCompressiblePayload();
  auto encoder = write::GzEncoder::create(Compression::best());

  ASSERT_THAT(encoder.write_all(input.substr(0, input.size() / 2)), IsOk());
  ASSERT_THAT(encoder.write_all(input.substr(input.size() / 2)), IsOk());

  absl::StatusOr<VecU8Wrapper> gzip_data_wrapper = std::move(encoder).finish();
  ASSERT_THAT(gzip_data_wrapper, IsOk());
  absl::Cord gzip_data = std::move(*gzip_data_wrapper).as_cord();
  EXPECT_GT(gzip_data.size(), 0);
  EXPECT_LT(gzip_data.size(), input.size());
  EXPECT_THAT(ValidateGzipWireFormat(gzip_data.Flatten(), input), IsOk());

  auto decoder = read::GzDecoder::create(gzip_data.Flatten());
  absl::StatusOr<VecU8Wrapper> decompressed = decoder.read_to_end();
  ASSERT_THAT(decompressed, IsOk());
  EXPECT_EQ(decompressed->as_string_view(), input);
}

TEST(Flate2CcApiTest, WriterGzipDecompressLarge) {
  std::string input = MakeLargeCompressiblePayload();
  auto encoder = read::GzEncoder::create(input, Compression::best());
  absl::StatusOr<VecU8Wrapper> compressed_wrapper = encoder.read_to_end();
  ASSERT_THAT(compressed_wrapper, IsOk());
  absl::string_view compressed = compressed_wrapper->as_string_view();

  auto decoder = write::GzDecoder::create();
  ASSERT_THAT(decoder.write_all(compressed.substr(0, compressed.size() / 2)),
              IsOk());
  ASSERT_THAT(decoder.write_all(compressed.substr(compressed.size() / 2)),
              IsOk());

  absl::StatusOr<VecU8Wrapper> decoded_data_wrapper =
      std::move(decoder).finish();
  ASSERT_THAT(decoded_data_wrapper, IsOk());
  absl::Cord decoded_data = std::move(*decoded_data_wrapper).as_cord();
  EXPECT_EQ(decoded_data, input);
}

TEST(Flate2CcApiTest, WriterMultiGzDecompress) {
  std::string input1 = MakeLargeCompressiblePayload();
  auto encoder1 = read::GzEncoder::create(input1, Compression::best());
  absl::StatusOr<VecU8Wrapper> compressed1 = encoder1.read_to_end();
  ASSERT_THAT(compressed1, IsOk());

  std::string input2 = "another string";
  auto encoder2 = read::GzEncoder::create(input2, Compression::best());
  absl::StatusOr<VecU8Wrapper> compressed2 = encoder2.read_to_end();
  ASSERT_THAT(compressed2, IsOk());

  auto decoder = write::MultiGzDecoder::create();
  ASSERT_THAT(decoder.write_all(compressed1->as_string_view()), IsOk());
  ASSERT_THAT(decoder.write_all(compressed2->as_string_view()), IsOk());

  absl::StatusOr<VecU8Wrapper> decoded_data_wrapper =
      std::move(decoder).finish();
  ASSERT_THAT(decoded_data_wrapper, IsOk());
  absl::Cord decoded_data = std::move(*decoded_data_wrapper).as_cord();
  EXPECT_EQ(decoded_data, absl::StrCat(input1, input2));
}

// Verifies reader decompression against independently known-valid RFC 1952
// gzip streams (including multi-member streams), ensuring standard wire-format
// interoperability rather than relying solely on self-roundtrip tests that
// could mask symmetric framing bugs.
TEST(Flate2CcApiTest, ReaderDecompressGoldenRfc1952) {
  {
    auto decoder = read::GzDecoder::create(BytesToString(kEmptyGzipBytes));
    absl::StatusOr<VecU8Wrapper> decoded = decoder.read_to_end();
    ASSERT_THAT(decoded, IsOk());
    EXPECT_EQ(decoded->as_string_view(), "");
  }
  {
    auto decoder = read::GzDecoder::create(BytesToString(kHelloGzipBytes));
    absl::StatusOr<VecU8Wrapper> decoded = decoder.read_to_end();
    ASSERT_THAT(decoded, IsOk());
    EXPECT_EQ(decoded->as_string_view(), "hello");
  }
  {
    auto decoder = read::GzDecoder::create(BytesToString(kHelloWorldGzipBytes));
    absl::StatusOr<VecU8Wrapper> decoded = decoder.read_to_end();
    ASSERT_THAT(decoded, IsOk());
    EXPECT_EQ(decoded->as_string_view(), "hello world");
  }
  {
    std::string multi = absl::StrCat(BytesToString(kHelloGzipBytes),
                                     BytesToString(kHelloWorldGzipBytes));
    auto decoder = read::MultiGzDecoder::create(multi);
    absl::StatusOr<VecU8Wrapper> decoded = decoder.read_to_end();
    ASSERT_THAT(decoded, IsOk());
    EXPECT_EQ(decoded->as_string_view(), "hellohello world");
  }
}

// Verifies writer decompression against independently known-valid RFC 1952
// gzip streams (including multi-member streams), ensuring standard wire-format
// interoperability rather than relying solely on self-roundtrip tests that
// could mask symmetric framing bugs.
TEST(Flate2CcApiTest, WriterDecompressGoldenRfc1952) {
  {
    auto decoder = write::GzDecoder::create();
    ASSERT_THAT(decoder.write_all(BytesToString(kEmptyGzipBytes)), IsOk());
    absl::StatusOr<VecU8Wrapper> decoded = std::move(decoder).finish();
    ASSERT_THAT(decoded, IsOk());
    EXPECT_EQ(decoded->as_string_view(), "");
  }
  {
    auto decoder = write::GzDecoder::create();
    ASSERT_THAT(decoder.write_all(BytesToString(kHelloWorldGzipBytes)), IsOk());
    absl::StatusOr<VecU8Wrapper> decoded = std::move(decoder).finish();
    ASSERT_THAT(decoded, IsOk());
    EXPECT_EQ(decoded->as_string_view(), "hello world");
  }
  {
    auto decoder = write::MultiGzDecoder::create();
    ASSERT_THAT(decoder.write_all(BytesToString(kHelloGzipBytes)), IsOk());
    ASSERT_THAT(decoder.write_all(BytesToString(kHelloWorldGzipBytes)), IsOk());
    absl::StatusOr<VecU8Wrapper> decoded = std::move(decoder).finish();
    ASSERT_THAT(decoded, IsOk());
    EXPECT_EQ(decoded->as_string_view(), "hellohello world");
  }
}

TEST(Flate2CcApiTest, ReaderGzipDecompressFailNonGzip) {
  std::string input = "not a gzipped string";

  auto reader_decoder = read::GzDecoder::create(input);
  absl::StatusOr<VecU8Wrapper> reader_decode_status =
      reader_decoder.read_to_end();
  ASSERT_THAT(reader_decode_status,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(Flate2CcApiTest, ReaderMultiGzDecompressFailNonGzip) {
  std::string input = "not a gzipped string";

  auto reader_decoder = read::MultiGzDecoder::create(input);
  absl::StatusOr<VecU8Wrapper> reader_decode_status =
      reader_decoder.read_to_end();
  ASSERT_THAT(reader_decode_status,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(Flate2CcApiTest, ReaderGzipDecompressFailTruncated) {
  std::string input = MakeLargeCompressiblePayload();
  auto encoder = read::GzEncoder::create(input, Compression::best());
  absl::StatusOr<VecU8Wrapper> compressed_wrapper = encoder.read_to_end();
  ASSERT_THAT(compressed_wrapper, IsOk());
  absl::string_view full = compressed_wrapper->as_string_view();
  std::string compressed(full.substr(0, full.size() / 2));

  auto reader_decoder = read::GzDecoder::create(compressed);
  absl::StatusOr<VecU8Wrapper> reader_decode_status =
      reader_decoder.read_to_end();
  ASSERT_THAT(reader_decode_status,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(Flate2CcApiTest, WriterGzipDecompressFailNonGzip) {
  std::string input = "not a gzipped string";

  auto writer_decoder = write::GzDecoder::create();
  absl::Status write_result = writer_decoder.write_all(input);
  ASSERT_THAT(write_result, StatusIs(absl::StatusCode::kInvalidArgument));
  ASSERT_THAT(std::move(writer_decoder).finish(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(Flate2CcApiTest, WriterMultiGzDecompressFailNonGzip) {
  std::string input = "not a gzipped string";

  auto decoder = write::MultiGzDecoder::create();
  absl::Status write_result = decoder.write_all(input);
  ASSERT_THAT(write_result, StatusIs(absl::StatusCode::kInvalidArgument));
  ASSERT_THAT(std::move(decoder).finish(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(Flate2CcApiTest, WriterGzipDecompressFailTruncated) {
  std::string input = MakeLargeCompressiblePayload();
  auto encoder = read::GzEncoder::create(input, Compression::best());
  absl::StatusOr<VecU8Wrapper> compressed_wrapper = encoder.read_to_end();
  ASSERT_THAT(compressed_wrapper, IsOk());
  absl::string_view full = compressed_wrapper->as_string_view();
  std::string compressed(full.substr(0, full.size() / 2));

  auto decoder = write::GzDecoder::create();

  ASSERT_THAT(decoder.write_all(compressed), IsOk());
  ASSERT_THAT(std::move(decoder).finish(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(Flate2CcApiTest, ReaderGzipDecompressWithMaxSize) {
  std::string input = "hello world repeated payload";
  auto encoder = read::GzEncoder::create(input, Compression::best());
  absl::StatusOr<VecU8Wrapper> compressed_wrapper = encoder.read_to_end();
  ASSERT_THAT(compressed_wrapper, IsOk());
  std::string compressed(compressed_wrapper->as_string_view());

  {
    auto decoder = read::GzDecoder::create(compressed);
    absl::StatusOr<VecU8Wrapper> decoded = decoder.read_to_end(input.size());
    ASSERT_THAT(decoded, IsOk());
    EXPECT_EQ(decoded->as_string_view(), input);
  }
  {
    auto decoder = read::GzDecoder::create(compressed);
    EXPECT_THAT(decoder.read_to_end(input.size() - 1),
                StatusIs(absl::StatusCode::kOutOfRange));
  }
  {
    auto corrupt_decoder = read::GzDecoder::create("not valid gzip");
    EXPECT_THAT(corrupt_decoder.read_to_end(input.size()),
                StatusIs(absl::StatusCode::kInvalidArgument));
  }
  {
    std::string multi_compressed = absl::StrCat(compressed, compressed);
    auto multi_decoder = read::MultiGzDecoder::create(multi_compressed);
    absl::StatusOr<VecU8Wrapper> decoded =
        multi_decoder.read_to_end(input.size() * 2);
    ASSERT_THAT(decoded, IsOk());
    EXPECT_EQ(decoded->as_string_view(), absl::StrCat(input, input));

    auto multi_exceeded = read::MultiGzDecoder::create(multi_compressed);
    EXPECT_THAT(multi_exceeded.read_to_end(input.size() * 2 - 1),
                StatusIs(absl::StatusCode::kOutOfRange));
  }
}

template <typename T>
concept CanCallAsStringView =
    requires(T v) { std::forward<T>(v).as_string_view(); };

static_assert(CanCallAsStringView<const VecU8Wrapper&>);
static_assert(CanCallAsStringView<VecU8Wrapper&>);
static_assert(!CanCallAsStringView<VecU8Wrapper&&>);
static_assert(!CanCallAsStringView<const VecU8Wrapper&&>);

}  // namespace
}  // namespace security::deflate
