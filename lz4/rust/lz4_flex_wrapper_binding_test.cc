#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include "absl/log/absl_log.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs/result.h"
#include "support/rs/slice_ref.h"
#include "support/rs/vec.h"
#include "crubit_helpers/string_conversions.h"
#include "crubit/rust.h"

namespace {

using security::crubit_helpers::StringViewFromVecU8;

// Numeric discriminants matching BlockSize::from_u32() and
// BlockMode::from_u32() in frame.rs (note: BlockMode::from_u32() uses 1 for
// Linked, unlike the LZ4 frame header flag bit).
// NOTE(b/489126000): Restore Variant::Make() once OSS cargo-cpp_api_from_rust
// enables Crubit's repr_c_enum_api_v2 feature.
constexpr uint32_t kBlockSizeAuto = 0;
constexpr uint32_t kBlockSizeMax64KB = 4;
constexpr uint32_t kBlockSizeMax8MB = 8;
constexpr uint32_t kBlockModeLinked = 1;

rs::SliceRef<const uint8_t> SliceFromStringView(absl::string_view sv) {
  return rs::SliceRef<const uint8_t>(sv);
}

TEST(BlockApiTest, CompressDecompressWithPrependRoundTrip) {
  // Test data that should be compressible.
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  rs::Vec<uint8_t> compressed = rust::block::compress_prepend_size(
      SliceFromStringView(original));
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed.size();
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> decompression_result =
      rust::block::decompress_size_prepended(
          absl::MakeConstSpan(compressed));
  ASSERT_TRUE(decompression_result.has_value());
  rs::Vec<uint8_t> decompressed = std::move(decompression_result).value();
  ASSERT_EQ(StringViewFromVecU8(decompressed), original);
}

TEST(BlockApiTest, CompressDecompressRoundTrip) {
  // Test data that should be compressible.
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  rs::Vec<uint8_t> compressed =
      rust::block::compress(SliceFromStringView(original));
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed.size();
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> decompression_result =
      rust::block::decompress(absl::MakeConstSpan(compressed),
                                          original.size());
  ASSERT_TRUE(decompression_result.has_value());
  rs::Vec<uint8_t> decompressed = std::move(decompression_result).value();
  ASSERT_EQ(StringViewFromVecU8(decompressed), original);
}

TEST(BlockApiTest, CompressDecompressInto) {
  // Test data that should be compressible.
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  // Use compress_into to compress into an existing buffer. The output must be
  // preallocated to the maximum possible output size for the input.
  std::vector<uint8_t> compression_buffer(
      rust::block::get_maximum_output_size(original.size()), 0);
  auto input_slice = SliceFromStringView(original);
  auto output_slice = rs::SliceRef<uint8_t>(absl::MakeSpan(compression_buffer));
  rs::Result<std::uintptr_t, rust::block::CompressError>
      compression_result =
          rust::block::compress_into(input_slice, output_slice);
  ASSERT_TRUE(compression_result.has_value());

  // We need to truncate the compressed buffer to the returned size.
  // Otherwise decompression will keep decoding the extra bytes at the end.
  size_t compressed_size = std::move(compression_result).value();
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed_size;

  // The output for decompress_into must be preallocated to the decompressed
  // size.
  std::vector<uint8_t> decompressed(original.size(), 0);
  auto compressed_slice = rs::SliceRef<const uint8_t>(
      absl::Span<const uint8_t>(compression_buffer.data(), compressed_size));
  auto decompressed_slice = rs::SliceRef<uint8_t>(absl::MakeSpan(decompressed));
  rs::Result<std::uintptr_t, rust::block::DecompressError>
      decompression_result = rust::block::decompress_into(
          compressed_slice, decompressed_slice);
  ASSERT_TRUE(decompression_result.has_value());
  ASSERT_EQ(
      absl::string_view(reinterpret_cast<const char*>(decompressed.data()),
                        decompressed.size()),
      original);
}

TEST(BlockApiTest, CompressDecompressPrependWithDict) {
  // Test data that should be compressible.
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  // We'll use as a dict a sequence of bytes from the input data so the
  // compression algorithm can refer to it. This does result in smaller
  // output, but we're don't check the size because we're not testing the
  // performance of the algorithm here, just the C++ bindings.
  absl::string_view dict_data = "Test data. ";

  rs::Vec<uint8_t> compressed =
      rust::block::compress_prepend_size_with_dict(
          SliceFromStringView(original), SliceFromStringView(dict_data));
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed.size();

  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> decompression_result =
      rust::block::decompress_size_prepended_with_dict(
          absl::MakeConstSpan(compressed), SliceFromStringView(dict_data));
  ASSERT_TRUE(decompression_result.has_value());
  rs::Vec<uint8_t> decompressed = std::move(decompression_result).value();
  ASSERT_EQ(StringViewFromVecU8(decompressed), original);
}

TEST(FrameApiTest, MemIncrementalReadWrite) {
  // Test data that should be compressible. We'll split it into two chunks to
  // test that the FrameEncoder can handle multiple writes.
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  absl::string_view chunk1_sv = original.substr(0, 20);
  absl::string_view chunk2_sv = original.substr(20);

  rust::frame::MemFrameEncoder encoder =
      rust::frame::MemFrameEncoder::new_();
  uint64_t write_result = encoder.write(SliceFromStringView(chunk1_sv)).value();
  (void)write_result;
  uint64_t write_result2 =
      encoder.write(SliceFromStringView(chunk2_sv)).value();
  (void)write_result2;
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> finish_result =
      std::move(encoder).finish();
  ASSERT_TRUE(finish_result.has_value());
  rs::Vec<uint8_t> compressed = std::move(finish_result).value();
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed.size();

  rust::frame::MemFrameDecoder decoder =
      rust::frame::MemFrameDecoder::new_(
          absl::MakeConstSpan(compressed));

  // We need to read in a loop because one read might not return all data.
  std::string decompressed_str;
  while (true) {
    std::vector<uint8_t> read_buf(16, 0);
    auto read_slice = rs::SliceRef<uint8_t>(absl::MakeSpan(read_buf));
    rs::Result<std::uint64_t, rs::Vec<uint8_t>> read_result =
        decoder.read(read_slice);
    ASSERT_TRUE(read_result.has_value());
    size_t bytes_read = std::move(read_result).value();
    if (bytes_read == 0) {
      break;
    }
    absl::string_view chunk(reinterpret_cast<const char*>(read_buf.data()),
                            bytes_read);
    decompressed_str += chunk;
  }

  ASSERT_EQ(decompressed_str, original);
}

TEST(FrameApiTest, MemReadToEnd) {
  // Test data that should be compressible. For this test we'll write all
  // at once, and read all at once with `read_to_end`.
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";

  rust::frame::MemFrameEncoder encoder =
      rust::frame::MemFrameEncoder::new_();
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> write_result =
      encoder.write(SliceFromStringView(original));
  ASSERT_TRUE(write_result.has_value());
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> finish_result =
      std::move(encoder).finish();
  ASSERT_TRUE(finish_result.has_value());
  rs::Vec<uint8_t> compressed = std::move(finish_result).value();
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed.size();

  rust::frame::MemFrameDecoder decoder =
      rust::frame::MemFrameDecoder::new_(
          absl::MakeConstSpan(compressed));

  rs::Vec<uint8_t> decompressed;
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> read_result =
      decoder.read_to_end(decompressed);
  ASSERT_TRUE(read_result.has_value());
  ASSERT_EQ(std::move(read_result).value(), original.size());
  ASSERT_EQ(StringViewFromVecU8(decompressed), original);
}

TEST(FrameApiTest, MemReadToEndConcatenatedFrames) {
  absl::string_view part1 = "Hello, ";
  absl::string_view part2 = "World!";
  rust::frame::MemFrameEncoder encoder1 =
      rust::frame::MemFrameEncoder::new_();
  ASSERT_TRUE(encoder1.write(SliceFromStringView(part1)).has_value());
  rs::Vec<uint8_t> compressed1 = std::move(encoder1).finish().value();

  rust::frame::MemFrameEncoder encoder2 =
      rust::frame::MemFrameEncoder::new_();
  ASSERT_TRUE(encoder2.write(SliceFromStringView(part2)).has_value());
  rs::Vec<uint8_t> compressed2 = std::move(encoder2).finish().value();

  std::string combined_str = absl::StrCat(StringViewFromVecU8(compressed1),
                                          StringViewFromVecU8(compressed2));

  rust::frame::MemFrameDecoder decoder =
      rust::frame::MemFrameDecoder::new_(
          SliceFromStringView(combined_str));

  rs::Vec<uint8_t> decompressed;
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> read_result =
      decoder.read_to_end(decompressed);
  ASSERT_TRUE(read_result.has_value());
  ASSERT_EQ(StringViewFromVecU8(decompressed), "Hello, World!");
}

TEST(FrameApiTest, MemReadToEndSkippableFrames) {
  absl::string_view original = "Hello, World!";
  rust::frame::MemFrameEncoder encoder =
      rust::frame::MemFrameEncoder::new_();
  ASSERT_TRUE(encoder.write(SliceFromStringView(original)).has_value());
  rs::Vec<uint8_t> compressed_orig = std::move(encoder).finish().value();

  std::string combined_str(StringViewFromVecU8(compressed_orig));
  // Append a skippable frame: Magic number 0x184D2A50 (Little Endian)
  uint32_t skippable_magic = 0x184D2A50;
  uint32_t skippable_len = 4;
  combined_str.append(reinterpret_cast<const char*>(&skippable_magic), 4);
  combined_str.append(reinterpret_cast<const char*>(&skippable_len), 4);
  combined_str.append("xxxx");

  rust::frame::MemFrameDecoder decoder =
      rust::frame::MemFrameDecoder::new_(
          SliceFromStringView(combined_str));

  rs::Vec<uint8_t> decompressed;
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> read_result =
      decoder.read_to_end(decompressed);
  ASSERT_TRUE(read_result.has_value());
  ASSERT_EQ(StringViewFromVecU8(decompressed), original);
}

TEST(FrameApiTest, CompressDecompressRoundTripWithFrameInfo) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  // Create a FrameInfo and pass it to the encoder.
  rust::frame::FrameInfo frame_info =
      rust::frame::FrameInfo();
  rs::Result<rust::frame::BlockSize, rs::Vec<uint8_t>> block_size =
      rust::frame::BlockSize::from_u32(kBlockSizeAuto);
  ASSERT_TRUE(block_size.has_value());
  frame_info.block_size = std::move(block_size).value();

  rs::Result<rust::frame::BlockMode, rs::Vec<uint8_t>> block_mode =
      rust::frame::BlockMode::from_u32(kBlockModeLinked);
  ASSERT_TRUE(block_mode.has_value());
  frame_info.block_mode = std::move(block_mode).value();
  rust::frame::MemFrameEncoder encoder =
      rust::frame::MemFrameEncoder::with_frame_info(
          std::move(frame_info))
          .value();

  // There doesn't seem to be a way to, using the FrameDecoder API, check that
  // the compressed stream honors the flags set in frame_info. So we can't
  // really test that setting the FrameInfo worked, just that we can create an
  // encoder with `with_frame_info`. Check the roundtrip anyway, just to check
  // that the resulting encoder is functional.
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> write_result =
      encoder.write(SliceFromStringView(original));
  ASSERT_TRUE(write_result.has_value());
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> finish_result =
      std::move(encoder).finish();
  ASSERT_TRUE(finish_result.has_value());
  rs::Vec<uint8_t> compressed = std::move(finish_result).value();
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed.size();

  rust::frame::MemFrameDecoder decoder =
      rust::frame::MemFrameDecoder::new_(
          absl::MakeConstSpan(compressed));

  rs::Vec<uint8_t> decompressed;
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> read_result =
      decoder.read_to_end(decompressed);
  ASSERT_TRUE(read_result.has_value());
  ASSERT_EQ(std::move(read_result).value(), original.size());
  ASSERT_EQ(StringViewFromVecU8(decompressed), original);
}

TEST(FrameApiTest, RejectsMax8MBBlockSizeForCompression) {
  rust::frame::FrameInfo frame_info;
  rs::Result<rust::frame::BlockSize, rs::Vec<uint8_t>> block_size =
      rust::frame::BlockSize::from_u32(kBlockSizeMax8MB);
  ASSERT_TRUE(block_size.has_value());
  frame_info.block_size = std::move(block_size).value();
  EXPECT_FALSE(
      rust::frame::MemFrameEncoder::with_frame_info(frame_info)
          .has_value());
  EXPECT_FALSE(rust::frame::UserMemFrameEncoder::with_frame_info(
                   std::move(frame_info))
                   .has_value());
  EXPECT_FALSE(rust::frame::compress_frame(
                   SliceFromStringView("hello"), 1024, 8, 0, false, false)
                   .has_value());
}

TEST(FrameApiTest, RejectsInvalidBlockModeForCompression) {
  EXPECT_FALSE(rust::frame::compress_frame(
                   SliceFromStringView("hello"), 1024, 4, 2, false, false)
                   .has_value());
}

TEST(FrameApiTest, FrameDecoderWritesDirectlyIntoCallerBuffer) {
  constexpr absl::string_view kOriginal = "small payload";
  constexpr uint8_t kSentinel = 0x5a;
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> encoded =
      rust::frame::compress_frame(SliceFromStringView(kOriginal),
                                              1024, 4, 0, false, false);
  ASSERT_TRUE(encoded.has_value());
  rs::Vec<uint8_t> compressed = std::move(encoded).value();

  std::vector<uint8_t> output(1024 * 1024, kSentinel);
  rust::frame::FrameDecoder frame_decoder =
      rust::frame::FrameDecoder::new_();
  rust::frame::DecompressResult result =
      frame_decoder.decompress(absl::MakeConstSpan(compressed),
                               rs::SliceRef<uint8_t>(absl::MakeSpan(output)));
  EXPECT_EQ(result.ret_hint, 0);
  EXPECT_EQ(result.consumed_src, compressed.size());
  ASSERT_EQ(result.written_dst, kOriginal.size());
  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(output.data()),
                              result.written_dst),
            kOriginal);
  EXPECT_EQ(output[result.written_dst], kSentinel);
  EXPECT_EQ(output.back(), kSentinel);
}

TEST(FrameApiTest, ChunkFrameDecoderWritesDirectlyIntoCallerBuffer) {
  constexpr absl::string_view kOriginal = "small payload";
  constexpr uint8_t kSentinel = 0x5a;
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> encoded =
      rust::frame::compress_frame(SliceFromStringView(kOriginal),
                                              1024, 4, 0, false, false);
  ASSERT_TRUE(encoded.has_value());
  rs::Vec<uint8_t> compressed = std::move(encoded).value();

  rust::frame::ChunkFrameDecoder chunk_decoder =
      rust::frame::ChunkFrameDecoder::new_();
  chunk_decoder.append_input(absl::MakeConstSpan(compressed));

  rs::Result<size_t, rs::Vec<uint8_t>> empty_out =
      chunk_decoder.read(rs::SliceRef<uint8_t>());
  ASSERT_TRUE(empty_out.has_value());
  EXPECT_EQ(empty_out.value(), 0);

  std::vector<uint8_t> output(1024 * 1024, kSentinel);
  rs::Result<size_t, rs::Vec<uint8_t>> chunk_out =
      chunk_decoder.read(rs::SliceRef<uint8_t>(absl::MakeSpan(output)));
  ASSERT_TRUE(chunk_out.has_value());
  ASSERT_EQ(chunk_out.value(), kOriginal.size());
  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(output.data()),
                              chunk_out.value()),
            kOriginal);
  EXPECT_EQ(output[chunk_out.value()], kSentinel);
  EXPECT_EQ(output.back(), kSentinel);
}

TEST(FrameApiTest, FrameDecoderStreamsFrameWithContentSizeHeader) {
  constexpr absl::string_view kOriginal =
      "Frame with 15-byte header including content size and checksums.";
  rust::frame::FrameInfo info;
  info.content_size = kOriginal.size();
  rs::Result<rust::frame::BlockSize, rs::Vec<uint8_t>> block_size =
      rust::frame::BlockSize::from_u32(kBlockSizeMax64KB);
  ASSERT_TRUE(block_size.has_value());
  info.block_size = std::move(block_size).value();
  info.block_checksums = true;
  info.content_checksum = true;
  rust::frame::MemFrameEncoder encoder =
      rust::frame::MemFrameEncoder::with_frame_info(std::move(info))
          .value();
  ASSERT_TRUE(encoder.write(SliceFromStringView(kOriginal)).has_value());
  rs::Vec<uint8_t> compressed = std::move(encoder).finish().value();
  ASSERT_EQ(
      rust::frame::header_size(absl::MakeConstSpan(compressed)),
      15);

  rust::frame::FrameDecoder decoder =
      rust::frame::FrameDecoder::new_();
  std::string decompressed;
  std::vector<uint8_t> out(1024, 0);
  size_t hint = 1;
  const absl::Span<const uint8_t> span = absl::MakeConstSpan(compressed);
  for (size_t i = 0; i < span.size(); ++i) {
    rust::frame::DecompressResult result = decoder.decompress(
        span.subspan(i, 1), rs::SliceRef<uint8_t>(absl::MakeSpan(out)));
    ASSERT_FALSE(rust::frame::is_error(result.ret_hint))
        << "at byte " << i;
    ASSERT_EQ(result.consumed_src, 1) << "at byte " << i;
    decompressed.append(reinterpret_cast<const char*>(out.data()),
                        result.written_dst);
    hint = result.ret_hint;
  }
  EXPECT_EQ(hint, 0);
  EXPECT_EQ(decompressed, kOriginal);
}

}  // namespace
