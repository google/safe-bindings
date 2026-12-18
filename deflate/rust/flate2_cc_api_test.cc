#include <cstdint>
#include <string>
#include <utility>

#include "crubit_helpers/string_conversions.h"
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs_std/result.h"
#include "support/rs_std/unit.h"
#include "support/rs_std/vec.h"
#include "gzip_test_util.h"
#include "crubit/rust.h"

namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::security::crubit_helpers::StringViewFromVecU8;
using ::security::deflate::BytesToString;
using ::security::deflate::kEmptyGzipBytes;
using ::security::deflate::kHelloGzipBytes;
using ::security::deflate::kHelloWorldGzipBytes;
using ::security::deflate::MakeLargeCompressiblePayload;
using ::security::deflate::ValidateGzipWireFormat;

absl::StatusOr<std::string> Flate2ReaderCompress(absl::string_view input) {
  auto encoder = rust::read::GzEncoder::create(
      absl::Span<const uint8_t>(reinterpret_cast<const uint8_t*>(input.data()),
                                input.size()),
      rust::Compression::best());
  rs_std::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      encoder.read_to_end();
  if (!result.has_value()) {
    return absl::InternalError(StringViewFromVecU8(std::move(result).err()));
  }
  return std::string(StringViewFromVecU8(std::move(result).value()));
}

absl::StatusOr<std::string> Flate2ReaderDecompress(
    absl::string_view compressed) {
  auto decoder = rust::read::GzDecoder::create(absl::Span<const uint8_t>(
      reinterpret_cast<const uint8_t*>(compressed.data()), compressed.size()));
  rs_std::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      decoder.read_to_end();
  if (!result.has_value()) {
    return absl::InternalError(StringViewFromVecU8(std::move(result).err()));
  }
  return std::string(StringViewFromVecU8(std::move(result).value()));
}

absl::StatusOr<std::string> Flate2WriterCompress(absl::string_view input) {
  auto encoder =
      rust::write::GzEncoder::create(rust::Compression::best());
  rs_std::Result<rs_std::unit_t, rs::Vec<uint8_t>> write_result =
      encoder.write_all(absl::Span<const uint8_t>(
          reinterpret_cast<const uint8_t*>(input.data()), input.size()));
  if (!write_result.has_value()) {
    return absl::InternalError(
        StringViewFromVecU8(std::move(write_result).err()));
  }
  rs_std::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> encode_result =
      encoder.finish();
  if (!encode_result.has_value()) {
    return absl::InternalError(
        StringViewFromVecU8(std::move(encode_result).err()));
  }
  return std::string(StringViewFromVecU8(std::move(encode_result).value()));
}

absl::StatusOr<std::string> Flate2WriterDecompress(
    absl::string_view compressed) {
  auto decoder = rust::write::GzDecoder::create();
  rs_std::Result<rs_std::unit_t, rs::Vec<uint8_t>> write_result =
      decoder.write_all(absl::Span<const uint8_t>(
          reinterpret_cast<const uint8_t*>(compressed.data()),
          compressed.size()));
  if (!write_result.has_value()) {
    return absl::InternalError(
        StringViewFromVecU8(std::move(write_result).err()));
  }
  rs_std::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> decode_result =
      decoder.finish();
  if (!decode_result.has_value()) {
    return absl::InternalError(
        StringViewFromVecU8(std::move(decode_result).err()));
  }
  return std::string(StringViewFromVecU8(std::move(decode_result).value()));
}

TEST(Flate2CcApiTest, ReaderGzipCompress) {
  std::string input = "hello world";
  input.append(500, 'a');
  absl::StatusOr<std::string> gzip_data = Flate2ReaderCompress(input);
  ASSERT_THAT(gzip_data, IsOk());

  EXPECT_GT(gzip_data->size(), 0);
  EXPECT_LT(gzip_data->size(), input.size());
  EXPECT_THAT(ValidateGzipWireFormat(*gzip_data, input), IsOk());

  EXPECT_THAT(Flate2WriterDecompress(*gzip_data), IsOkAndHolds(input));
}

TEST(Flate2CcApiTest, ReaderGzipCompressLarge) {
  std::string input = MakeLargeCompressiblePayload();
  absl::StatusOr<std::string> gzip_data = Flate2ReaderCompress(input);
  ASSERT_THAT(gzip_data, IsOk());
  EXPECT_GT(gzip_data->size(), 0);
  EXPECT_LT(gzip_data->size(), input.size());
  EXPECT_THAT(ValidateGzipWireFormat(*gzip_data, input), IsOk());

  EXPECT_THAT(Flate2WriterDecompress(*gzip_data), IsOkAndHolds(input));
}

TEST(Flate2CcApiTest, ReaderGzipDecompress) {
  std::string input = "abc";
  input.append(500, 'a');
  absl::StatusOr<std::string> compressed = Flate2WriterCompress(input);
  ASSERT_THAT(compressed, IsOk());

  EXPECT_THAT(Flate2ReaderDecompress(*compressed), IsOkAndHolds(input));
}

TEST(Flate2CcApiTest, ReaderGzipDecompressLarge) {
  std::string input = MakeLargeCompressiblePayload();
  absl::StatusOr<std::string> compressed = Flate2WriterCompress(input);
  ASSERT_THAT(compressed, IsOk());

  EXPECT_THAT(Flate2ReaderDecompress(*compressed), IsOkAndHolds(input));
}

TEST(Flate2CcApiTest, WriterGzipCompress) {
  std::string input = absl::StrCat("hello world", std::string(500, 'a'));

  absl::StatusOr<std::string> gzip_data = Flate2WriterCompress(input);
  ASSERT_THAT(gzip_data, IsOk());
  EXPECT_GT(gzip_data->size(), 0);
  EXPECT_LT(gzip_data->size(), input.size());
  EXPECT_THAT(ValidateGzipWireFormat(*gzip_data, input), IsOk());

  EXPECT_THAT(Flate2ReaderDecompress(*gzip_data), IsOkAndHolds(input));
}

TEST(Flate2CcApiTest, WriterGzipCompressLarge) {
  std::string input = MakeLargeCompressiblePayload();
  absl::StatusOr<std::string> gzip_data = Flate2WriterCompress(input);
  ASSERT_THAT(gzip_data, IsOk());
  EXPECT_GT(gzip_data->size(), 0);
  EXPECT_LT(gzip_data->size(), input.size());
  EXPECT_THAT(ValidateGzipWireFormat(*gzip_data, input), IsOk());

  EXPECT_THAT(Flate2ReaderDecompress(*gzip_data), IsOkAndHolds(input));
}

TEST(Flate2CcApiTest, WriterGzipDecompress) {
  std::string input = absl::StrCat("abc", std::string(500, 'a'));
  absl::StatusOr<std::string> compressed = Flate2ReaderCompress(input);
  ASSERT_THAT(compressed, IsOk());

  EXPECT_THAT(Flate2WriterDecompress(*compressed), IsOkAndHolds(input));
}

TEST(Flate2CcApiTest, WriterGzipDecompressLarge) {
  std::string input = MakeLargeCompressiblePayload();
  absl::StatusOr<std::string> compressed = Flate2ReaderCompress(input);
  ASSERT_THAT(compressed, IsOk());

  EXPECT_THAT(Flate2WriterDecompress(*compressed), IsOkAndHolds(input));
}

// Verifies both reader and writer decompression against independently
// known-valid RFC 1952 gzip streams, ensuring standard wire-format
// interoperability rather than relying solely on self-roundtrip tests that
// could mask symmetric framing bugs.
TEST(Flate2CcApiTest, DecompressGoldenRfc1952) {
  EXPECT_THAT(Flate2ReaderDecompress(BytesToString(kEmptyGzipBytes)),
              IsOkAndHolds(""));
  EXPECT_THAT(Flate2WriterDecompress(BytesToString(kEmptyGzipBytes)),
              IsOkAndHolds(""));

  EXPECT_THAT(Flate2ReaderDecompress(BytesToString(kHelloGzipBytes)),
              IsOkAndHolds("hello"));
  EXPECT_THAT(Flate2WriterDecompress(BytesToString(kHelloGzipBytes)),
              IsOkAndHolds("hello"));

  EXPECT_THAT(Flate2ReaderDecompress(BytesToString(kHelloWorldGzipBytes)),
              IsOkAndHolds("hello world"));
  EXPECT_THAT(Flate2WriterDecompress(BytesToString(kHelloWorldGzipBytes)),
              IsOkAndHolds("hello world"));
}

TEST(Flate2CcApiTest, ReaderGzipDecompressFailNonGzip) {
  std::string input = "not a gzipped string";

  absl::StatusOr<std::string> reader_decode_result =
      Flate2ReaderDecompress(input);
  EXPECT_THAT(reader_decode_result, StatusIs(absl::StatusCode::kInternal));
}

TEST(Flate2CcApiTest, WriterGzipDecompressFailNonGzip) {
  std::string input = "not a gzipped string";

  absl::StatusOr<std::string> gzip_data = Flate2WriterDecompress(input);
  EXPECT_THAT(gzip_data, StatusIs(absl::StatusCode::kInternal));
}

}  // namespace
