#include "lz4.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/container/fixed_array.h"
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

namespace {

void AppendLe32(uint32_t value, std::string& out) {
  out.push_back(static_cast<char>(value & 0xffu));
  out.push_back(static_cast<char>((value >> 8) & 0xffu));
  out.push_back(static_cast<char>((value >> 16) & 0xffu));
  out.push_back(static_cast<char>((value >> 24) & 0xffu));
}

std::string MakeSkippableFrame(uint32_t magic, absl::string_view payload) {
  std::string frame;
  frame.reserve(8 + payload.size());
  AppendLe32(magic, frame);
  AppendLe32(static_cast<uint32_t>(payload.size()), frame);
  frame.append(payload.data(), payload.size());
  return frame;
}

absl::StatusOr<std::string> EncodeFrame(absl::string_view input,
                                        const frame::FrameInfo& info = {}) {
  absl::StatusOr<frame::MemEncoder> encoder =
      frame::MemEncoder::WithFrameInfo(info);
  if (!encoder.ok()) {
    return encoder.status();
  }
  encoder->Write(input);
  absl::StatusOr<VecU8> finished = std::move(*encoder).Finish();
  if (!finished.ok()) {
    return finished.status();
  }
  return std::string(StringViewFromVecU8(*finished));
}

absl::StatusOr<std::string> DrainChunkDecoder(frame::ChunkDecoder& decoder,
                                              size_t read_size) {
  std::string buffer(read_size, '\0');
  std::string out;
  while (true) {
    absl::StatusOr<size_t> bytes_read = decoder.Read(absl::MakeSpan(buffer));
    if (!bytes_read.ok()) {
      return bytes_read.status();
    }
    if (*bytes_read == 0) {
      return out;
    }
    out.append(buffer.data(), *bytes_read);
  }
}

class ChunkDecoderSplitTest : public testing::TestWithParam<size_t> {};

TEST_P(ChunkDecoderSplitTest, DecodesSplitHeaderAndBlocksWithChecksums) {
  std::string original;
  for (int i = 0; i < 64; ++i) {
    absl::StrAppend(&original, "chunk-", i, "-payload;");
  }
  frame::FrameInfo info = {};
  info.block_size = frame::BlockSize::kMax64KB;
  info.content_size = original.size();
  info.block_checksums = true;
  info.content_checksum = true;
  absl::StatusOr<std::string> compressed = EncodeFrame(original, info);
  ASSERT_THAT(compressed, IsOk());

  frame::ChunkDecoder decoder;
  std::string decompressed;
  size_t offset = 0;
  for (absl::string_view chunk : StrSplit(*compressed, ByLength(GetParam()))) {
    decoder.AppendInput(chunk);
    absl::StatusOr<std::string> part = DrainChunkDecoder(decoder, 17);
    ASSERT_THAT(part, IsOk()) << "at offset=" << offset;
    decompressed.append(*part);
    offset += chunk.size();
  }
  EXPECT_EQ(decompressed, original);
}

INSTANTIATE_TEST_SUITE_P(ChunkSizes, ChunkDecoderSplitTest,
                         testing::Values(1, 5),
                         [](const testing::TestParamInfo<size_t>& info) {
                           return absl::StrCat("Bytes", info.param);
                         });

}  // namespace

TEST(FrameApiTest, ChunkDecoderDrainsBufferedOutputAcrossSmallReads) {
  std::string original(512, '\0');
  for (size_t i = 0; i < original.size(); ++i) {
    original[i] = static_cast<char>('a' + (i % 26));
  }
  absl::StatusOr<std::string> compressed = EncodeFrame(original);
  ASSERT_THAT(compressed, IsOk());
  ASSERT_GT(compressed->size(), 4);

  // Feed the header and block before the 4-byte EndMark arrives so the inner
  // input cursor empties while 384 decoded bytes remain buffered.
  frame::ChunkDecoder decoder;
  decoder.AppendInput(
      absl::string_view(*compressed).substr(0, compressed->size() - 4));
  EXPECT_THAT(decoder.Read(absl::Span<char>()), IsOkAndHolds(0));
  EXPECT_THAT(DrainChunkDecoder(decoder, 128), IsOkAndHolds(original));

  decoder.AppendInput(
      absl::string_view(*compressed).substr(compressed->size() - 4));
  EXPECT_THAT(DrainChunkDecoder(decoder, 128), IsOkAndHolds(""));
}

TEST(FrameApiTest, ChunkDecoderSkipsSkippableFrames) {
  absl::StatusOr<std::string> frame1 = EncodeFrame("alpha-");
  absl::StatusOr<std::string> frame2 = EncodeFrame("beta");
  ASSERT_THAT(frame1, IsOk());
  ASSERT_THAT(frame2, IsOk());

  const std::string stream =
      absl::StrCat(MakeSkippableFrame(0x184d2a50u, "leading-metadata"), *frame1,
                   MakeSkippableFrame(0x184d2a55u, ""), *frame2,
                   MakeSkippableFrame(0x184d2a5fu, "trailing"));

  frame::ChunkDecoder decoder;
  std::string decompressed;
  size_t offset = 0;
  for (absl::string_view chunk : StrSplit(stream, ByLength(3))) {
    decoder.AppendInput(chunk);
    absl::StatusOr<std::string> part = DrainChunkDecoder(decoder, 64);
    ASSERT_THAT(part, IsOk()) << "at offset=" << offset;
    decompressed.append(*part);
    offset += chunk.size();
  }
  EXPECT_EQ(decompressed, "alpha-beta");

  // Feed the full stream at once so draining must continue past both the
  // non-empty leading and empty middle skippable frames without returning 0.
  frame::ChunkDecoder whole_stream_decoder;
  whole_stream_decoder.AppendInput(stream);
  EXPECT_THAT(DrainChunkDecoder(whole_stream_decoder, 64),
              IsOkAndHolds("alpha-beta"));
}

TEST(FrameApiTest, ChunkDecoderReadsConcatenatedFrames) {
  const std::string part1(40, '1');
  const std::string part2(40, '2');
  frame::FrameInfo first_info = {};
  first_info.block_size = frame::BlockSize::kMax256KB;
  first_info.block_mode = frame::BlockMode::kLinked;
  frame::FrameInfo second_info = {};
  second_info.block_size = frame::BlockSize::kMax64KB;
  second_info.block_mode = frame::BlockMode::kIndependent;

  absl::StatusOr<std::string> empty_frame = EncodeFrame("");
  absl::StatusOr<std::string> frame1 = EncodeFrame(part1, first_info);
  absl::StatusOr<std::string> frame2 = EncodeFrame(part2, second_info);
  ASSERT_THAT(empty_frame, IsOk());
  ASSERT_THAT(frame1, IsOk());
  ASSERT_THAT(frame2, IsOk());

  frame::ChunkDecoder decoder;
  decoder.AppendInput(absl::StrCat(*empty_frame, *frame1, *frame2));
  EXPECT_THAT(DrainChunkDecoder(decoder, 1024),
              IsOkAndHolds(absl::StrCat(part1, part2)));

  // Drain frame1 before its 4-byte EndMark arrives, then queue the EndMark
  // with frame2 so Read must continue past the zero-output trailing footer.
  constexpr size_t kEndMarkSize = 4;
  ASSERT_GT(frame1->size(), kEndMarkSize);
  absl::string_view frame1_view = *frame1;
  const size_t footer_offset = frame1_view.size() - kEndMarkSize;
  frame::ChunkDecoder split_decoder;
  split_decoder.AppendInput(frame1_view.substr(0, footer_offset));
  EXPECT_THAT(DrainChunkDecoder(split_decoder, 1024), IsOkAndHolds(part1));
  split_decoder.AppendInput(
      absl::StrCat(frame1_view.substr(footer_offset), *frame2));
  EXPECT_THAT(DrainChunkDecoder(split_decoder, 1024), IsOkAndHolds(part2));
}

TEST(FrameApiTest, ChunkDecoderCompactsLargeQueuedInput) {
  constexpr size_t kCompactThreshold = 64 * 1024;
  constexpr size_t kFirstSize = 80 * 1024;
  constexpr size_t kEndMarkSize = 4;

  // Deterministic pseudo-random input produces a single uncompressed block
  // larger than the 64 KiB compaction threshold when using kMax256KB.
  std::string first_plain(kFirstSize, '\0');
  uint32_t state = 0x9e3779b9u;
  for (char& c : first_plain) {
    state = state * 1664525u + 1013904223u;
    c = static_cast<char>(state >> 24);
  }
  constexpr absl::string_view kSecondPlain = "tail frame after compaction";
  constexpr absl::string_view kThirdPlain = "frame after drain reset";

  frame::FrameInfo first_info = {};
  first_info.block_size = frame::BlockSize::kMax256KB;
  absl::StatusOr<std::string> frame1 = EncodeFrame(first_plain, first_info);
  absl::StatusOr<std::string> frame2 = EncodeFrame(kSecondPlain);
  absl::StatusOr<std::string> frame3 = EncodeFrame(kThirdPlain);
  ASSERT_THAT(frame1, IsOk());
  ASSERT_THAT(frame2, IsOk());
  ASSERT_THAT(frame3, IsOk());
  // Ensure the first frame's header and block alone reach 64 KiB and make up at
  // least half of the queued bytes while its EndMark and frame2 remain.
  ASSERT_GE(frame1->size(), kCompactThreshold + kEndMarkSize);
  ASSERT_GE(frame1->size() - kEndMarkSize, frame2->size() + kEndMarkSize);

  frame::ChunkDecoder decoder;
  decoder.AppendInput(absl::StrCat(*frame1, *frame2));

  // A partial read consumes frame1's header and single block, leaving its
  // EndMark and frame2 queued and triggering prefix compaction.
  std::string first_out(1024, '\0');
  ASSERT_THAT(decoder.Read(absl::MakeSpan(first_out)),
              IsOkAndHolds(first_out.size()));

  absl::StatusOr<std::string> rest = DrainChunkDecoder(decoder, 4096);
  ASSERT_THAT(rest, IsOk());
  EXPECT_EQ(absl::StrCat(first_out, *rest),
            absl::StrCat(first_plain, kSecondPlain));

  // Verify decoding continues cleanly after draining releases the oversized
  // pending buffer.
  decoder.AppendInput(*frame3);
  EXPECT_THAT(DrainChunkDecoder(decoder, 64), IsOkAndHolds(kThirdPlain));
}

TEST(FrameApiTest, ChunkDecoderRejectsInvalidInputAndLatchesError) {
  std::string out(64, '\0');

  frame::ChunkDecoder bad_magic_decoder;
  bad_magic_decoder.AppendInput(std::string(7, '\0'));
  EXPECT_THAT(bad_magic_decoder.Read(absl::Span<char>()), IsOkAndHolds(0));
  EXPECT_THAT(bad_magic_decoder.Read(absl::MakeSpan(out)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(bad_magic_decoder.Read(absl::Span<char>()),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(bad_magic_decoder.Read(absl::MakeSpan(out)),
              StatusIs(absl::StatusCode::kInvalidArgument));

  frame::FrameInfo info = {};
  info.block_size = frame::BlockSize::kMax64KB;
  absl::StatusOr<std::string> valid = EncodeFrame("ok", info);
  ASSERT_THAT(valid, IsOk());
  bad_magic_decoder.AppendInput(*valid);
  EXPECT_THAT(bad_magic_decoder.Read(absl::MakeSpan(out)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  ASSERT_GE(valid->size(), 7);
  std::string oversized = valid->substr(0, 7);
  AppendLe32(64 * 1024 + 1, oversized);

  frame::ChunkDecoder oversized_decoder;
  oversized_decoder.AppendInput(oversized);
  EXPECT_THAT(oversized_decoder.Read(absl::MakeSpan(out)),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(FrameApiTest, ChunkDecoderReadsIntoUninitializedAndLargeBuffer) {
  constexpr size_t kLargeCapacity = 1024 * 1024;
  constexpr absl::string_view kSmall = "tiny chunk payload";
  absl::StatusOr<std::string> small_frame = EncodeFrame(kSmall);
  ASSERT_THAT(small_frame, IsOk());

  frame::ChunkDecoder decoder;
  decoder.AppendInput(*small_frame);
  absl::FixedArray<char> large_out(kLargeCapacity);
  ASSERT_THAT(decoder.Read(absl::MakeSpan(large_out)),
              IsOkAndHolds(kSmall.size()));
  EXPECT_EQ(absl::string_view(large_out.data(), kSmall.size()), kSmall);

  const std::string multi_plain(256 * 1024, 'R');
  frame::FrameInfo info = {};
  info.block_size = frame::BlockSize::kMax64KB;
  info.content_checksum = true;
  absl::StatusOr<std::string> multi_frame = EncodeFrame(multi_plain, info);
  ASSERT_THAT(multi_frame, IsOk());

  decoder.AppendInput(*multi_frame);
  absl::FixedArray<char> multi_out(multi_plain.size());
  ASSERT_THAT(decoder.Read(absl::MakeSpan(multi_out)),
              IsOkAndHolds(multi_plain.size()));
  EXPECT_EQ(absl::string_view(multi_out.data(), multi_plain.size()),
            multi_plain);

  // Bytes beyond the returned length are left untouched.
  constexpr char kSentinel = 0x5a;
  std::string sentinel_out(kSmall.size() + 8, kSentinel);
  decoder.AppendInput(*small_frame);
  ASSERT_THAT(decoder.Read(absl::MakeSpan(sentinel_out)),
              IsOkAndHolds(kSmall.size()));
  EXPECT_EQ(absl::string_view(sentinel_out).substr(0, kSmall.size()), kSmall);
  EXPECT_EQ(absl::string_view(sentinel_out).substr(kSmall.size()),
            std::string(8, kSentinel));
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
