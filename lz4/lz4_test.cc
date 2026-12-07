#include "lz4.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/log/absl_log.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "crubit_helpers/string_conversions.h"

using absl::ByLength;
using absl::StrSplit;
using absl_testing::IsOk;
using absl_testing::IsOkAndHolds;
using absl_testing::StatusIs;
using security::crubit_helpers::StringViewFromVecU8;
using testing::AllOf;
using testing::Eq;
using testing::Gt;
using testing::Lt;

namespace security::lz4 {

TEST(BlockApiTest, CompressDecompressRoundTrip) {
  // Test data that should be compressible.
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";

  VecU8 compressed = block::Compress(original);
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed.len();
  absl::StatusOr<VecU8> decompression_result =
      block::Decompress(StringViewFromVecU8(compressed), original.size());
  ASSERT_THAT(decompression_result, IsOk());
  ASSERT_THAT(StringViewFromVecU8(*decompression_result), Eq(original));
}

TEST(BlockApiTest, CompressDecompressWithPrependRoundTrip) {
  // Test data that should be compressible.
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";

  VecU8 compressed = block::CompressPrependSize(original);
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed.len();
  absl::StatusOr<VecU8> decompression_result =
      block::DecompressSizePrepended(StringViewFromVecU8(compressed));
  ASSERT_THAT(decompression_result, IsOk());
  ASSERT_THAT(StringViewFromVecU8(*decompression_result), Eq(original));
}

TEST(BlockApiTest, CompressDecompressWithDictRoundTrip) {
  // Test data that should be compressible.
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  absl::string_view dict = "Test data. ";

  VecU8 compressed = block::CompressWithDict(original, dict);
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed.len();
  absl::StatusOr<VecU8> decompression_result = block::DecompressWithDict(
      StringViewFromVecU8(compressed), original.size(), dict);
  ASSERT_THAT(decompression_result, IsOk());
  ASSERT_THAT(StringViewFromVecU8(*decompression_result), Eq(original));
}

TEST(BlockApiTest, CompressDecompressWithPrependAndDictRoundTrip) {
  // Test data that should be compressible.
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  absl::string_view dict = "Test data. ";

  VecU8 compressed = block::CompressPrependSizeWithDict(original, dict);
  ABSL_LOG(INFO) << "input size: " << original.size();
  ABSL_LOG(INFO) << "compressed size: " << compressed.len();
  absl::StatusOr<VecU8> decompression_result =
      block::DecompressSizePrependedWithDict(StringViewFromVecU8(compressed),
                                             dict);
  ASSERT_THAT(decompression_result, IsOk());
  ASSERT_THAT(StringViewFromVecU8(*decompression_result), Eq(original));
}

TEST(BlockApiTest, CompressDecompressIntoRoundTrip) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  std::string compressed(block::MaximumOutputSize(original.size()), '\0');
  absl::StatusOr<size_t> compress_size =
      block::CompressInto(original, absl::MakeSpan(compressed));
  ASSERT_THAT(compress_size, IsOk());
  compressed.resize(*compress_size);

  std::string decompressed(original.size(), '\0');
  absl::StatusOr<size_t> decompressed_size =
      block::DecompressInto(compressed, absl::MakeSpan(decompressed));
  ASSERT_THAT(decompressed_size, IsOkAndHolds(original.size()));
  ASSERT_THAT(decompressed, Eq(original));
}

TEST(BlockApiTest, CompressDecompressIntoWithDictRoundTrip) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  absl::string_view dict = "Test data. ";
  std::string compressed(block::MaximumOutputSize(original.size()), '\0');
  absl::StatusOr<size_t> compress_size =
      block::CompressIntoWithDict(original, absl::MakeSpan(compressed), dict);
  ASSERT_THAT(compress_size, IsOk());
  compressed.resize(*compress_size);

  std::string decompressed(original.size(), '\0');
  absl::StatusOr<size_t> decompressed_size = block::DecompressIntoWithDict(
      compressed, absl::MakeSpan(decompressed), dict);
  ASSERT_THAT(decompressed_size, IsOkAndHolds(original.size()));
  ASSERT_THAT(decompressed, Eq(original));
}

TEST(BlockApiTest, IntoErrorMessages) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  std::string tiny_output(2, '\0');
  EXPECT_THAT(
      block::CompressInto(original, absl::MakeSpan(tiny_output)),
      StatusIs(absl::StatusCode::kInvalidArgument, "output buffer too small"));

  VecU8 compressed = block::Compress(original);
  EXPECT_THAT(
      block::DecompressInto(StringViewFromVecU8(compressed),
                            absl::MakeSpan(tiny_output)),
      StatusIs(absl::StatusCode::kInvalidArgument, "output buffer too small"));

  std::string output(original.size(), '\0');
  EXPECT_THAT(
      block::DecompressInto(absl::string_view(""), absl::MakeSpan(output)),
      StatusIs(absl::StatusCode::kInvalidArgument, "expected another byte"));
}

TEST(FrameApiTest, MemRoundTrip) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";

  // Test multiple writes to an encoder.
  frame::MemEncoder encoder;
  for (absl::string_view chunk : StrSplit(original, ByLength(5))) {
    encoder.Write(chunk);
  }
  absl::StatusOr<VecU8> result = std::move(encoder).Finish();
  ASSERT_THAT(result, IsOk());
  VecU8 compressed = *std::move(result);

  // Test multiple reads from a decoder.
  std::string buffer(8, '\0');
  std::string decompressed;
  frame::MemDecoder decoder(StringViewFromVecU8(compressed));
  while (true) {
    absl::StatusOr<size_t> read_result = decoder.Read(absl::MakeSpan(buffer));
    ASSERT_THAT(read_result, IsOk());
    if (*read_result == 0) {
      break;
    }
    decompressed += absl::string_view(buffer).substr(0, *read_result);
  }
  ASSERT_THAT(decompressed, Eq(original));
}

TEST(FrameApiTest, MemRoundTripReadToEnd) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";

  frame::MemEncoder encoder;
  encoder.Write(original);
  absl::StatusOr<VecU8> result = std::move(encoder).Finish();
  ASSERT_THAT(result, IsOk());
  VecU8 compressed = *std::move(result);

  frame::MemDecoder decoder(StringViewFromVecU8(compressed));
  VecU8 decompressed;
  absl::StatusOr<size_t> read_result = decoder.ReadToEnd(decompressed);
  ASSERT_THAT(read_result, IsOk());
  ASSERT_THAT(*read_result, Eq(original.size()));
  ASSERT_THAT(StringViewFromVecU8(decompressed), Eq(original));
}

TEST(FrameApiTest, MemRoundTripReadToEndConcatenatedFrames) {
  absl::string_view part1 = "Hello, ";
  absl::string_view part2 = "World!";

  frame::MemEncoder encoder1;
  encoder1.Write(part1);
  absl::StatusOr<VecU8> result1 = std::move(encoder1).Finish();
  ASSERT_THAT(result1, IsOk());

  frame::MemEncoder encoder2;
  encoder2.Write(part2);
  absl::StatusOr<VecU8> result2 = std::move(encoder2).Finish();
  ASSERT_THAT(result2, IsOk());

  std::string combined_str = absl::StrCat(StringViewFromVecU8(*result1),
                                          StringViewFromVecU8(*result2));

  frame::MemDecoder decoder(combined_str);
  VecU8 decompressed;
  absl::StatusOr<size_t> read_result = decoder.ReadToEnd(decompressed);
  ASSERT_THAT(read_result, IsOk());
  ASSERT_THAT(StringViewFromVecU8(decompressed), Eq("Hello, World!"));
}

TEST(FrameApiTest, MemRoundTripReadToEndSkippableFrames) {
  absl::string_view original = "Hello, World!";

  frame::MemEncoder encoder;
  encoder.Write(original);
  absl::StatusOr<VecU8> result = std::move(encoder).Finish();
  ASSERT_THAT(result, IsOk());

  std::string combined_str(StringViewFromVecU8(*result));
  // Append a skippable frame: Magic number 0x184D2A50 (Little Endian)
  uint32_t skippable_magic = 0x184D2A50;
  uint32_t skippable_len = 4;
  combined_str.append(reinterpret_cast<const char*>(&skippable_magic), 4);
  combined_str.append(reinterpret_cast<const char*>(&skippable_len), 4);
  combined_str.append("xxxx");

  frame::MemDecoder decoder(combined_str);
  VecU8 decompressed;
  absl::StatusOr<size_t> read_result = decoder.ReadToEnd(decompressed);
  ASSERT_THAT(read_result, IsOk());
  ASSERT_THAT(StringViewFromVecU8(decompressed), Eq(original));
}

TEST(FrameApiTest, EncoderWithValidFrameInfo) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";

  frame::FrameInfo frame_info = {};
  // Set some arbitrary non-default values, just to test that we can.
  frame_info.content_size = original.size();
  frame_info.block_mode = frame::BlockMode::kLinked;
  frame_info.block_size = frame::BlockSize::kMax4MB;
  auto encoder_or = frame::MemEncoder::WithFrameInfo(frame_info);
  ASSERT_THAT(encoder_or, IsOk());

  auto encoder = *std::move(encoder_or);
  encoder.Write(original);
  absl::StatusOr<VecU8> result = std::move(encoder).Finish();
  ASSERT_THAT(result, IsOk());
  VecU8 compressed = *std::move(result);

  frame::MemDecoder decoder(StringViewFromVecU8(compressed));
  VecU8 decompressed;
  absl::StatusOr<size_t> read_result = decoder.ReadToEnd(decompressed);
  ASSERT_THAT(read_result, IsOk());
  ASSERT_THAT(*read_result, Eq(original.size()));
  ASSERT_THAT(StringViewFromVecU8(decompressed), Eq(original));
}

TEST(FrameApiTest, EncoderWithInvalidFrameInfo) {
  frame::FrameInfo frame_info = {};
  // Set a value that is not one of the currently-defined enumerators, and
  // unlikely to collide with future values.
  frame_info.block_size = static_cast<frame::BlockSize>(0xDEADBEEF);
  auto encoder_or = frame::MemEncoder::WithFrameInfo(frame_info);
  ASSERT_THAT(encoder_or, StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(FrameApiTest, GetFrameInfo) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";

  frame::FrameInfo frame_info = {};
  // Set some arbitrary non-default values, to check that they come back
  // when using `GetFrameInfo`.
  frame_info.content_size = original.size();
  frame_info.block_mode = frame::BlockMode::kLinked;
  frame_info.block_size = frame::BlockSize::kMax4MB;
  auto encoder_or = frame::MemEncoder::WithFrameInfo(frame_info);
  ASSERT_THAT(encoder_or, IsOk());
  frame::MemEncoder encoder = *std::move(encoder_or);

  auto frame_info_or = encoder.GetFrameInfo();
  ASSERT_THAT(frame_info_or, IsOk());
  frame::FrameInfo encoder_frame_info = *frame_info_or;
  ASSERT_THAT(encoder_frame_info.content_size, Eq(frame_info.content_size));
  ASSERT_THAT(encoder_frame_info.block_mode, Eq(frame_info.block_mode));
  ASSERT_THAT(encoder_frame_info.block_size, Eq(frame_info.block_size));
}

TEST(FrameApiTest, FrameEncoderUserBufferRoundTrip) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  frame::FrameInfo frame_info = {};
  frame_info.compression_level = 3;

  auto encoder_or = frame::FrameEncoder::WithFrameInfo(frame_info);
  ASSERT_THAT(encoder_or, IsOk());
  frame::FrameEncoder encoder = *std::move(encoder_or);

  std::string compressed_buffer(1024, '\0');
  absl::StatusOr<size_t> write_res =
      encoder.Write(original, absl::MakeSpan(compressed_buffer));
  ASSERT_THAT(write_res, IsOk());
  size_t total_compressed = *write_res;

  absl::StatusOr<size_t> finish_res = std::move(encoder).Finish(
      absl::MakeSpan(compressed_buffer).subspan(total_compressed));
  ASSERT_THAT(finish_res, IsOk());
  total_compressed += *finish_res;

  frame::MemDecoder decoder(
      absl::string_view(compressed_buffer).substr(0, total_compressed));
  VecU8 decompressed;
  absl::StatusOr<size_t> read_result = decoder.ReadToEnd(decompressed);
  ASSERT_THAT(read_result, IsOk());
  ASSERT_THAT(StringViewFromVecU8(decompressed), Eq(original));
}

TEST(FrameApiTest, ChunkDecoderStreamingRoundTrip) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  frame::MemEncoder encoder;
  encoder.Write(original);
  absl::StatusOr<VecU8> result = std::move(encoder).Finish();
  ASSERT_THAT(result, IsOk());
  VecU8 compressed = *std::move(result);
  absl::string_view compressed_str = StringViewFromVecU8(compressed);

  frame::ChunkDecoder decoder;
  std::string output(1024, '\0');
  std::string decompressed;

  for (absl::string_view chunk : StrSplit(compressed_str, ByLength(10))) {
    decoder.AppendInput(chunk);
    while (true) {
      absl::StatusOr<size_t> read_res = decoder.Read(absl::MakeSpan(output));
      ASSERT_THAT(read_res, IsOk());
      if (*read_res == 0) {
        break;
      }
      decompressed += absl::string_view(output).substr(0, *read_res);
    }
  }
  ASSERT_THAT(decompressed, Eq(original));
}

TEST(FrameApiTest, MaximumOutputSize) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";

  size_t max_size_default = frame::MaximumOutputSize(original.size());
  frame::MemEncoder encoder_default;
  encoder_default.Write(original);
  absl::StatusOr<VecU8> compressed_default =
      std::move(encoder_default).Finish();
  ASSERT_THAT(compressed_default, IsOk());
  EXPECT_GE(max_size_default, compressed_default->len());

  frame::FrameInfo custom_info = {};
  custom_info.block_size = frame::BlockSize::kMax64KB;
  custom_info.block_checksums = true;
  custom_info.content_checksum = true;
  custom_info.content_size = original.size();

  size_t max_size_custom =
      frame::MaximumOutputSize(original.size(), custom_info);
  auto encoder_custom_or = frame::MemEncoder::WithFrameInfo(custom_info);
  ASSERT_THAT(encoder_custom_or, IsOk());
  frame::MemEncoder encoder_custom = *std::move(encoder_custom_or);
  encoder_custom.Write(original);
  absl::StatusOr<VecU8> compressed_custom = std::move(encoder_custom).Finish();
  ASSERT_THAT(compressed_custom, IsOk());
  EXPECT_GE(max_size_custom, compressed_custom->len());

  // Test edge cases.
  constexpr size_t kMax = std::numeric_limits<size_t>::max();
  EXPECT_EQ(frame::MaximumOutputSize(kMax), kMax);

  // Near-max input with largest block size (8MB) + checksums.
  // input_size + block_size fits in size_t, but total frame overhead overflows.
  frame::FrameInfo max_block_info = {};
  max_block_info.block_size = frame::BlockSize::kMax8MB;
  max_block_info.block_checksums = true;
  max_block_info.content_checksum = true;
  EXPECT_EQ(frame::MaximumOutputSize(kMax - 8 * 1024 * 1024, max_block_info),
            kMax);

  // Zero input should still account for frame header + footer, not underflow.
  EXPECT_THAT(frame::MaximumOutputSize(0), AllOf(Gt(0), Lt(kMax)));

  // Non-saturating 8 MiB block size must stay distinct from the 64 KiB default:
  // 19 (max header) + 4 (1 block header) + 8 MiB + 4 (end mark) = 8,388,635.
  frame::FrameInfo max8mb_no_checksum_info = {};
  max8mb_no_checksum_info.block_size = frame::BlockSize::kMax8MB;
  EXPECT_EQ(frame::MaximumOutputSize(0, max8mb_no_checksum_info),
            size_t{19 + 4 + 8 * 1024 * 1024 + 4});
  EXPECT_GT(frame::MaximumOutputSize(0, max8mb_no_checksum_info),
            frame::MaximumOutputSize(0));

  // Invalid BlockSize falls back safely to the default block size without UB.
  frame::FrameInfo invalid_block_info = {};
  invalid_block_info.block_size = static_cast<frame::BlockSize>(0xDEADBEEF);
  EXPECT_EQ(frame::MaximumOutputSize(original.size(), invalid_block_info),
            frame::MaximumOutputSize(original.size()));
}

TEST(FrameApiTest, MemDecoderOutlivesInputBuffer) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  frame::MemEncoder encoder;
  encoder.Write(original);
  absl::StatusOr<VecU8> compressed = std::move(encoder).Finish();
  ASSERT_THAT(compressed, IsOk());

  std::unique_ptr<frame::MemDecoder> decoder;
  {
    std::string temp_input(StringViewFromVecU8(*compressed));
    decoder = std::make_unique<frame::MemDecoder>(temp_input);
    temp_input.assign(temp_input.size(), '\0');
  }

  VecU8 decompressed;
  EXPECT_THAT(decoder->ReadToEnd(decompressed), IsOkAndHolds(original.size()));
  EXPECT_THAT(StringViewFromVecU8(decompressed), Eq(original));
}

TEST(FrameApiTest, MemDecoderReadEmptyAndSmallBuffers) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  frame::MemEncoder encoder;
  encoder.Write(original);
  absl::StatusOr<VecU8> compressed = std::move(encoder).Finish();
  ASSERT_THAT(compressed, IsOk());

  frame::MemDecoder decoder(StringViewFromVecU8(*compressed));
  EXPECT_THAT(decoder.Read(absl::Span<char>()), IsOkAndHolds(0));

  std::string chunk(5, '\0');
  std::string decompressed;
  while (true) {
    absl::StatusOr<size_t> bytes_read = decoder.Read(absl::MakeSpan(chunk));
    ASSERT_THAT(bytes_read, IsOk());
    if (*bytes_read == 0) {
      break;
    }
    decompressed.append(chunk.data(), *bytes_read);
  }
  EXPECT_THAT(decompressed, Eq(original));
}

TEST(FrameApiTest, FrameEncoderBufferTooSmall) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  std::string tiny_output(2, '\x5A');

  // Write emits the frame header and fails if `output` cannot fit it.
  {
    frame::FrameEncoder encoder;
    EXPECT_THAT(encoder.Write(original, absl::MakeSpan(tiny_output)),
                StatusIs(absl::StatusCode::kInvalidArgument));
    EXPECT_EQ(tiny_output, std::string(2, '\x5A'));
  }

  // Finish fails if `output` cannot fit the flushed compressed block + footer.
  {
    frame::FrameEncoder encoder;
    std::string write_output(1024, '\0');
    ASSERT_THAT(encoder.Write(original, absl::MakeSpan(write_output)), IsOk());
    EXPECT_THAT(std::move(encoder).Finish(absl::MakeSpan(tiny_output)),
                StatusIs(absl::StatusCode::kInvalidArgument));
    EXPECT_EQ(tiny_output, std::string(2, '\x5A'));
  }
}

TEST(FrameApiTest, FrameEncoderOverlappingBuffers) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  std::string buffer(frame::MaximumOutputSize(original.size()), '\0');
  buffer.replace(0, original.size(), original);

  frame::FrameEncoder encoder;
  absl::StatusOr<size_t> written =
      encoder.Write(absl::string_view(buffer).substr(0, original.size()),
                    absl::MakeSpan(buffer));
  ASSERT_THAT(written, IsOk());
  absl::StatusOr<size_t> finished =
      std::move(encoder).Finish(absl::MakeSpan(buffer).subspan(*written));
  ASSERT_THAT(finished, IsOk());

  frame::MemDecoder decoder(
      absl::string_view(buffer).substr(0, *written + *finished));
  VecU8 decompressed;
  EXPECT_THAT(decoder.ReadToEnd(decompressed), IsOkAndHolds(original.size()));
  EXPECT_THAT(StringViewFromVecU8(decompressed), Eq(original));
}

TEST(FrameApiTest, WithFrameInfoRejectsMax8MB) {
  frame::FrameInfo max8mb_info = {};
  max8mb_info.block_size = frame::BlockSize::kMax8MB;
  EXPECT_THAT(frame::MemEncoder::WithFrameInfo(max8mb_info),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(frame::FrameEncoder::WithFrameInfo(max8mb_info),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(BlockApiTest, AsStringViewPreservesBytesIncludingEmbeddedNulls) {
  const std::string original("hello\0world\0lz4", 15);
  VecU8 compressed = block::Compress(original);
  absl::StatusOr<VecU8> decompressed =
      block::Decompress(as_string_view(&compressed), original.size());
  ASSERT_THAT(decompressed, IsOk());
  absl::string_view view = as_string_view(&*decompressed);
  EXPECT_EQ(view, original);

  // Consuming a view from a temporary StatusOr<VecU8> within the same
  // full-expression is safe and must remain well-formed.
  std::string owned(as_string_view(
      block::Decompress(as_string_view(&compressed), original.size())
          .operator->()));
  EXPECT_EQ(owned, original);
}

}  // namespace security::lz4
