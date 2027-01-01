#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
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
                   SliceFromStringView("hello"), 8, 0, false, false)
                   .has_value());
}

TEST(FrameApiTest, RejectsInvalidBlockModeForCompression) {
  EXPECT_FALSE(rust::frame::compress_frame(
                   SliceFromStringView("hello"), 4, 2, false, false)
                   .has_value());
}

TEST(FrameApiTest, MemFrameDecoderOutlivesInputBuffer) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  rust::frame::MemFrameEncoder encoder =
      rust::frame::MemFrameEncoder::new_();
  ASSERT_TRUE(encoder.write(SliceFromStringView(original)).has_value());
  rs::Vec<uint8_t> compressed = std::move(encoder).finish().value();

  auto temp_input =
      std::make_unique<std::string>(StringViewFromVecU8(compressed));
  rust::frame::MemFrameDecoder decoder =
      rust::frame::MemFrameDecoder::new_(
          SliceFromStringView(*temp_input));
  temp_input->assign(temp_input->size(), '\0');
  temp_input.reset();

  rs::Vec<uint8_t> decompressed;
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> read_result =
      decoder.read_to_end(decompressed);
  ASSERT_TRUE(read_result.has_value());
  EXPECT_EQ(std::move(read_result).value(), original.size());
  EXPECT_EQ(StringViewFromVecU8(decompressed), original);
}

TEST(FrameApiTest, UserMemFrameEncoderWriteDrainIntoAndFinish) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  rust::frame::UserMemFrameEncoder encoder =
      rust::frame::UserMemFrameEncoder::new_();
  ASSERT_TRUE(encoder.write(SliceFromStringView(original)).has_value());

  std::vector<uint8_t> tiny_output(2, 0x5A);
  EXPECT_FALSE(
      encoder.drain_into(rs::SliceRef<uint8_t>(absl::MakeSpan(tiny_output)))
          .has_value());
  EXPECT_EQ(tiny_output, (std::vector<uint8_t>{0x5A, 0x5A}));

  std::vector<uint8_t> compressed(1024, 0);
  rs::Result<size_t, rs::Vec<uint8_t>> drain_result =
      encoder.drain_into(rs::SliceRef<uint8_t>(absl::MakeSpan(compressed)));
  ASSERT_TRUE(drain_result.has_value());
  size_t total_written = std::move(drain_result).value();

  rs::Result<size_t, rs::Vec<uint8_t>> finish_result =
      std::move(encoder).finish(rs::SliceRef<uint8_t>(
          absl::MakeSpan(compressed).subspan(total_written)));
  ASSERT_TRUE(finish_result.has_value());
  total_written += std::move(finish_result).value();

  rust::frame::MemFrameDecoder decoder =
      rust::frame::MemFrameDecoder::new_(
          absl::Span<const uint8_t>(compressed.data(), total_written));
  rs::Vec<uint8_t> decompressed;
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> read_result =
      decoder.read_to_end(decompressed);
  ASSERT_TRUE(read_result.has_value());
  EXPECT_EQ(StringViewFromVecU8(decompressed), original);
}

TEST(FrameApiTest, CompressFrameAndCopyIntoRoundTrip) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  rs::Result<rust::frame::CompressedFrame, rs::Vec<uint8_t>>
      compressed = rust::frame::compress_frame(
          SliceFromStringView(original), /*block_size_id=*/4,
          /*block_mode=*/0, /*block_checksums=*/false,
          /*content_checksum=*/false);
  ASSERT_TRUE(compressed.has_value());

  std::vector<uint8_t> tiny_output(2, 0x5A);
  EXPECT_FALSE(
      compressed.value()
          .copy_into(rs::SliceRef<uint8_t>(absl::MakeSpan(tiny_output)))
          .has_value());
  EXPECT_EQ(tiny_output, (std::vector<uint8_t>{0x5A, 0x5A}));

  std::vector<uint8_t> output(1024, 0);
  rs::Result<size_t, rs::Vec<uint8_t>> written = compressed.value().copy_into(
      rs::SliceRef<uint8_t>(absl::MakeSpan(output)));
  ASSERT_TRUE(written.has_value());

  rust::frame::MemFrameDecoder decoder =
      rust::frame::MemFrameDecoder::new_(
          absl::Span<const uint8_t>(output.data(), written.value()));
  rs::Vec<uint8_t> decompressed;
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> read_result =
      decoder.read_to_end(decompressed);
  ASSERT_TRUE(read_result.has_value());
  EXPECT_EQ(StringViewFromVecU8(decompressed), original);
}

TEST(FrameApiTest, MaximumOutputSizeMatchesCompressFrameBoundAndSaturates) {
  rs::Result<rust::frame::BlockSize, rs::Vec<uint8_t>>
      block_size_64k =
          rust::frame::BlockSize::from_u32(kBlockSizeMax64KB);
  ASSERT_TRUE(block_size_64k.has_value());
  EXPECT_EQ(rust::frame::maximum_output_size(
                12345, block_size_64k.value(), /*block_checksums=*/true,
                /*content_checksum=*/true),
            rust::frame::compress_frame_bound(12345));

  rs::Result<rust::frame::BlockSize, rs::Vec<uint8_t>>
      block_size_8m =
          rust::frame::BlockSize::from_u32(kBlockSizeMax8MB);
  ASSERT_TRUE(block_size_8m.has_value());
  EXPECT_EQ(rust::frame::maximum_output_size(
                0, block_size_8m.value(), /*block_checksums=*/false,
                /*content_checksum=*/false),
            size_t{19 + 4 + 8 * 1024 * 1024 + 4});

  constexpr size_t kMax = std::numeric_limits<size_t>::max();
  EXPECT_EQ(rust::frame::maximum_output_size(
                kMax, block_size_64k.value(), /*block_checksums=*/true,
                /*content_checksum=*/true),
            kMax);
  EXPECT_EQ(rust::frame::compress_frame_bound(kMax), kMax);
}

TEST(FrameApiTest, UserMemFrameEncoderMultipleWritesBufferReuse) {
  constexpr size_t kChunk1Size = 40 * 1024;
  constexpr size_t kChunk2Size = 40 * 1024;
  constexpr size_t kChunk3Size = 60 * 1024;
  constexpr size_t kTotalSize = kChunk1Size + kChunk2Size + kChunk3Size;

  std::string original(kTotalSize, '\0');
  for (size_t i = 0; i < kTotalSize; ++i) {
    original[i] = static_cast<char>((i * 31 + (i / 257)) & 0xFF);
  }

  rs::Result<rust::frame::BlockSize, rs::Vec<uint8_t>> block_size =
      rust::frame::BlockSize::from_u32(kBlockSizeMax64KB);
  ASSERT_TRUE(block_size.has_value());
  rust::frame::FrameInfo frame_info =
      rust::frame::FrameInfo();
  frame_info.block_size = block_size.value();
  rs::Result<rust::frame::UserMemFrameEncoder, rs::Vec<uint8_t>>
      encoder_result =
          rust::frame::UserMemFrameEncoder::with_frame_info(
              std::move(frame_info));
  ASSERT_TRUE(encoder_result.has_value());
  rust::frame::UserMemFrameEncoder encoder =
      std::move(encoder_result).value();

  std::vector<uint8_t> compressed(
      rust::frame::maximum_output_size(
          kTotalSize, block_size.value(), /*block_checksums=*/false,
          /*content_checksum=*/false),
      0);
  size_t total_written = 0;

  absl::string_view full_view(original);
  for (absl::string_view chunk :
       {full_view.substr(0, kChunk1Size),
        full_view.substr(kChunk1Size, kChunk2Size),
        full_view.substr(kChunk1Size + kChunk2Size)}) {
    ASSERT_TRUE(encoder.write(SliceFromStringView(chunk)).has_value());
    rs::Result<size_t, rs::Vec<uint8_t>> drain_result =
        encoder.drain_into(rs::SliceRef<uint8_t>(
            absl::MakeSpan(compressed).subspan(total_written)));
    ASSERT_TRUE(drain_result.has_value());
    size_t written = std::move(drain_result).value();
    EXPECT_GT(written, 0);
    total_written += written;
  }

  rs::Result<size_t, rs::Vec<uint8_t>> finish_result =
      std::move(encoder).finish(rs::SliceRef<uint8_t>(
          absl::MakeSpan(compressed).subspan(total_written)));
  ASSERT_TRUE(finish_result.has_value());
  size_t finish_written = std::move(finish_result).value();
  EXPECT_GT(finish_written, 0);
  total_written += finish_written;

  rust::frame::MemFrameDecoder decoder =
      rust::frame::MemFrameDecoder::new_(
          absl::Span<const uint8_t>(compressed.data(), total_written));
  rs::Vec<uint8_t> decompressed;
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> read_result =
      decoder.read_to_end(decompressed);
  ASSERT_TRUE(read_result.has_value());
  EXPECT_EQ(std::move(read_result).value(), original.size());
  EXPECT_EQ(StringViewFromVecU8(decompressed), original);
}

}  // namespace
