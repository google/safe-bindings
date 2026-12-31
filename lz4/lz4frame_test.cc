#include "lz4frame.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>

#include <gtest/gtest.h>
#include "absl/container/fixed_array.h"
#include "absl/strings/string_view.h"

namespace security::lz4 {
namespace {

TEST(Lz4FrameCApiTest, CompressDecompressRoundTrip) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";

  char compressed[1024];
  LZ4F_preferences_t pref = LZ4F_INIT_PREFERENCES;
  pref.frameInfo.blockSizeID = LZ4F_max64KB;
  pref.frameInfo.blockChecksumFlag = LZ4F_blockChecksumEnabled;

  size_t compressed_len = LZ4F_compressFrame(
      compressed, sizeof(compressed), original.data(), original.size(), &pref);
  ASSERT_FALSE(LZ4F_isError(compressed_len));
  EXPECT_GT(compressed_len, 0);
  EXPECT_EQ(LZ4F_headerSize(compressed, compressed_len), 7);
  EXPECT_GE(LZ4F_compressFrameBound(original.size(), &pref), compressed_len);
  EXPECT_EQ(LZ4F_compressionLevel_max(), 12);

  LZ4F_dctx* dctx = nullptr;
  ASSERT_FALSE(
      LZ4F_isError(LZ4F_createDecompressionContext(&dctx, LZ4F_VERSION)));

  char decompressed[1024];
  size_t dst_size = sizeof(decompressed);
  size_t src_size = compressed_len;
  size_t decomp_res = LZ4F_decompress(dctx, decompressed, &dst_size, compressed,
                                      &src_size, nullptr);
  ASSERT_FALSE(LZ4F_isError(decomp_res));
  EXPECT_EQ(decomp_res, 0);
  EXPECT_EQ(src_size, compressed_len);
  EXPECT_EQ(dst_size, original.size());
  EXPECT_EQ(absl::string_view(decompressed, dst_size), original);

  LZ4F_resetDecompressionContext(dctx);
  LZ4F_freeDecompressionContext(dctx);
}

TEST(Lz4FrameCApiTest, HeaderSizeTooSmall) {
  char buf[4] = {1, 2, 3, 4};
  EXPECT_TRUE(LZ4F_isError(LZ4F_headerSize(buf, sizeof(buf))));
}

TEST(Lz4FrameCApiTest, ErrorHandling) {
  LZ4F_dctx* dctx = nullptr;
  ASSERT_FALSE(
      LZ4F_isError(LZ4F_createDecompressionContext(&dctx, LZ4F_VERSION)));

  char bad_input[10] = {0x00, 0x01, 0x02, 0x03, 0x04,
                        0x05, 0x06, 0x07, 0x08, 0x09};
  char out[100];
  std::memset(out, 0x5A, sizeof(out));
  size_t out_size = sizeof(out);
  size_t in_size = sizeof(bad_input);
  size_t res =
      LZ4F_decompress(dctx, out, &out_size, bad_input, &in_size, nullptr);
  EXPECT_TRUE(LZ4F_isError(res));
  EXPECT_NE(LZ4F_getErrorName(res), nullptr);
  EXPECT_EQ(out_size, sizeof(out));
  for (char c : out) {
    EXPECT_EQ(c, 0x5A);
  }

  LZ4F_freeDecompressionContext(dctx);
}

TEST(Lz4FrameCApiTest, CompressFrameTooSmallAndOverlappingBuffers) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  char small_dst[4];
  std::memset(small_dst, 0x3C, sizeof(small_dst));
  EXPECT_TRUE(LZ4F_isError(LZ4F_compressFrame(small_dst, sizeof(small_dst),
                                              original.data(), original.size(),
                                              nullptr)));
  for (char c : small_dst) {
    EXPECT_EQ(c, 0x3C);
  }

  // Overlapping src and dst buffers must work without aliasing traps.
  char overlap_buf[1024];
  std::memcpy(overlap_buf, original.data(), original.size());
  size_t compressed_len = LZ4F_compressFrame(
      overlap_buf, sizeof(overlap_buf), overlap_buf, original.size(), nullptr);
  ASSERT_FALSE(LZ4F_isError(compressed_len));

  LZ4F_dctx* dctx = nullptr;
  ASSERT_FALSE(
      LZ4F_isError(LZ4F_createDecompressionContext(&dctx, LZ4F_VERSION)));
  size_t dst_size = sizeof(overlap_buf);
  size_t src_size = compressed_len;
  size_t decomp_res = LZ4F_decompress(dctx, overlap_buf, &dst_size, overlap_buf,
                                      &src_size, nullptr);
  ASSERT_FALSE(LZ4F_isError(decomp_res));
  EXPECT_EQ(decomp_res, 0);
  EXPECT_EQ(absl::string_view(overlap_buf, dst_size), original);
  LZ4F_freeDecompressionContext(dctx);
}

TEST(Lz4FrameCApiTest, NullBufferErrors) {
  absl::string_view original =
      "Test data. Test data. Test data. Test data. Test data. Test data.";
  char compressed[1024];
  EXPECT_TRUE(LZ4F_isError(LZ4F_compressFrame(compressed, sizeof(compressed),
                                              nullptr, 10, nullptr)));

  size_t bound = LZ4F_compressFrameBound(original.size(), nullptr);
  EXPECT_TRUE(LZ4F_isError(LZ4F_compressFrame(nullptr, bound, original.data(),
                                              original.size(), nullptr)));

  size_t compressed_len =
      LZ4F_compressFrame(compressed, sizeof(compressed), original.data(),
                         original.size(), nullptr);
  ASSERT_FALSE(LZ4F_isError(compressed_len));

  LZ4F_dctx* dctx = nullptr;
  ASSERT_FALSE(
      LZ4F_isError(LZ4F_createDecompressionContext(&dctx, LZ4F_VERSION)));

  size_t dst_size = 1024;
  size_t src_size = compressed_len;
  EXPECT_TRUE(LZ4F_isError(LZ4F_decompress(dctx, nullptr, &dst_size, compressed,
                                           &src_size, nullptr)));
  EXPECT_EQ(dst_size, 1024);
  EXPECT_EQ(src_size, compressed_len);

  char decompressed[1024];
  dst_size = sizeof(decompressed);
  src_size = compressed_len;
  EXPECT_TRUE(LZ4F_isError(LZ4F_decompress(dctx, decompressed, &dst_size,
                                           nullptr, &src_size, nullptr)));
  EXPECT_EQ(dst_size, sizeof(decompressed));
  EXPECT_EQ(src_size, compressed_len);

  LZ4F_freeDecompressionContext(dctx);
}

TEST(Lz4FrameCApiTest, CompressFrameBoundBoundaryCases) {
  constexpr size_t kMax = std::numeric_limits<size_t>::max();
  constexpr size_t kBlockSize = 64 * 1024;

  EXPECT_EQ(LZ4F_compressFrameBound(kMax, nullptr), kMax);
  EXPECT_EQ(LZ4F_compressFrameBound(kMax - kBlockSize, nullptr), kMax);

  const size_t zero_bound = LZ4F_compressFrameBound(0, nullptr);
  EXPECT_GT(zero_bound, 0);
  EXPECT_LT(zero_bound, kMax);
  const size_t exact_block_bound = LZ4F_compressFrameBound(kBlockSize, nullptr);
  EXPECT_GT(exact_block_bound, kBlockSize);
  EXPECT_EQ(LZ4F_compressFrameBound(kBlockSize + 1, nullptr),
            exact_block_bound + 9);
}

// Builds a 128 KiB input whose second 64 KiB block begins with the last 32 KiB
// of the first block so linked-mode compression can match across the boundary.
std::string MakeCrossBlockInput() {
  constexpr size_t kBlockSize = 64 * 1024;
  constexpr size_t kOverlapSize = 32 * 1024;
  std::string input(2 * kBlockSize, '\0');
  uint32_t state = 0x12345678u;
  for (size_t i = 0; i < input.size(); ++i) {
    state = state * 1664525u + 1013904223u;
    input[i] = static_cast<char>(state >> 24);
  }
  input.replace(kBlockSize, kOverlapSize, input, kBlockSize - kOverlapSize,
                kOverlapSize);
  return input;
}

TEST(Lz4FrameCApiTest, CompressFrameSetsBlockModeFlag) {
  constexpr uint8_t kFlgIndependentBlocks = 1u << 5;
  const std::string original = MakeCrossBlockInput();
  const size_t bound = LZ4F_compressFrameBound(original.size(), nullptr);

  LZ4F_preferences_t linked_pref = LZ4F_INIT_PREFERENCES;
  linked_pref.frameInfo.blockSizeID = LZ4F_max64KB;
  linked_pref.frameInfo.blockMode = LZ4F_blockLinked;
  std::string linked(bound, '\0');
  const size_t linked_len =
      LZ4F_compressFrame(linked.data(), linked.size(), original.data(),
                         original.size(), &linked_pref);
  ASSERT_FALSE(LZ4F_isError(linked_len));
  ASSERT_GE(linked_len, 7);
  EXPECT_EQ(static_cast<uint8_t>(linked[4]) & kFlgIndependentBlocks, 0);

  LZ4F_preferences_t indep_pref = LZ4F_INIT_PREFERENCES;
  indep_pref.frameInfo.blockSizeID = LZ4F_max64KB;
  indep_pref.frameInfo.blockMode = LZ4F_blockIndependent;
  std::string indep(bound, '\0');
  const size_t indep_len =
      LZ4F_compressFrame(indep.data(), indep.size(), original.data(),
                         original.size(), &indep_pref);
  ASSERT_FALSE(LZ4F_isError(indep_len));
  ASSERT_GE(indep_len, 7);
  EXPECT_EQ(static_cast<uint8_t>(indep[4]) & kFlgIndependentBlocks,
            kFlgIndependentBlocks);

  // Linked mode reuses the 32 KiB suffix of the first block in the second.
  EXPECT_LT(linked_len, indep_len);

  std::string default_pref(bound, '\0');
  const size_t default_len =
      LZ4F_compressFrame(default_pref.data(), default_pref.size(),
                         original.data(), original.size(), nullptr);
  ASSERT_FALSE(LZ4F_isError(default_len));
  ASSERT_GE(default_len, 7);
  EXPECT_EQ(static_cast<uint8_t>(default_pref[4]) & kFlgIndependentBlocks, 0);

  LZ4F_dctx* dctx = nullptr;
  ASSERT_FALSE(
      LZ4F_isError(LZ4F_createDecompressionContext(&dctx, LZ4F_VERSION)));
  std::string decompressed(original.size() + 16, '\0');
  size_t dst_size = decompressed.size();
  size_t src_size = linked_len;
  EXPECT_EQ(LZ4F_decompress(dctx, decompressed.data(), &dst_size, linked.data(),
                            &src_size, nullptr),
            0);
  EXPECT_EQ(absl::string_view(decompressed).substr(0, dst_size), original);

  LZ4F_resetDecompressionContext(dctx);
  dst_size = decompressed.size();
  src_size = indep_len;
  EXPECT_EQ(LZ4F_decompress(dctx, decompressed.data(), &dst_size, indep.data(),
                            &src_size, nullptr),
            0);
  EXPECT_EQ(absl::string_view(decompressed).substr(0, dst_size), original);
  LZ4F_freeDecompressionContext(dctx);
}

struct DctxDeleter {
  void operator()(LZ4F_dctx* dctx) const {
    LZ4F_freeDecompressionContext(dctx);
  }
};

using DctxPtr = std::unique_ptr<LZ4F_dctx, DctxDeleter>;

DctxPtr CreateDctx() {
  LZ4F_dctx* raw = nullptr;
  if (LZ4F_isError(LZ4F_createDecompressionContext(&raw, LZ4F_VERSION))) {
    return nullptr;
  }
  return DctxPtr(raw);
}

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

std::string CompressWithPrefs(absl::string_view input,
                              const LZ4F_preferences_t& prefs) {
  std::string out(LZ4F_compressFrameBound(input.size(), &prefs), '\0');
  const size_t len = LZ4F_compressFrame(out.data(), out.size(), input.data(),
                                        input.size(), &prefs);
  if (LZ4F_isError(len)) {
    return "";
  }
  out.resize(len);
  return out;
}

TEST(Lz4FrameCApiTest, DecompressConsumedBytesNeverExceedInput) {
  const std::string original =
      "Repeated payload for streaming decompression. "
      "Repeated payload for streaming decompression.";
  LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
  prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
  const std::string compressed = CompressWithPrefs(original, prefs);
  ASSERT_FALSE(compressed.empty());

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);

  // First call provides the entire frame but only 8 bytes of output space,
  // leaving decoded output buffered and the 8-byte footer unconsumed.
  std::string decompressed;
  std::string first_out(8, '\0');
  size_t dst_size = first_out.size();
  size_t src_size = compressed.size();
  size_t hint = LZ4F_decompress(dctx.get(), first_out.data(), &dst_size,
                                compressed.data(), &src_size, nullptr);
  ASSERT_FALSE(LZ4F_isError(hint));
  ASSERT_GT(hint, 0);
  ASSERT_LT(src_size, compressed.size());
  decompressed.append(first_out.data(), dst_size);

  // Subsequent calls shrink the input window to 1 byte at a time.
  size_t pos = src_size;
  std::string out(1024, '\0');
  while (pos < compressed.size()) {
    const absl::string_view remaining =
        absl::string_view(compressed).substr(pos);
    const size_t offered = std::min<size_t>(1, remaining.size());
    src_size = offered;
    dst_size = out.size();
    hint = LZ4F_decompress(dctx.get(), out.data(), &dst_size, remaining.data(),
                           &src_size, nullptr);
    ASSERT_FALSE(LZ4F_isError(hint)) << "at pos=" << pos;
    ASSERT_LE(src_size, offered) << "at pos=" << pos;
    ASSERT_TRUE(src_size > 0 || dst_size > 0) << "no progress at pos=" << pos;
    pos += src_size;
    decompressed.append(out.data(), dst_size);
  }
  EXPECT_EQ(hint, 0);
  EXPECT_EQ(decompressed, original);
}

TEST(Lz4FrameCApiTest, DecompressReusesContextAfterTrailingBytes) {
  const std::string first_plain = "First frame payload with trailing bytes.";
  const std::string second_plain = "Second frame payload in a separate buffer.";

  // Use a larger linked frame followed by a smaller independent frame to also
  // verify internal decoder buffers are reset between frames.
  LZ4F_preferences_t first_prefs = LZ4F_INIT_PREFERENCES;
  first_prefs.frameInfo.blockSizeID = LZ4F_max256KB;
  first_prefs.frameInfo.blockMode = LZ4F_blockLinked;
  first_prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
  const std::string first_frame = CompressWithPrefs(first_plain, first_prefs);
  ASSERT_FALSE(first_frame.empty());

  LZ4F_preferences_t second_prefs = LZ4F_INIT_PREFERENCES;
  second_prefs.frameInfo.blockSizeID = LZ4F_max64KB;
  second_prefs.frameInfo.blockMode = LZ4F_blockIndependent;
  const std::string second_frame =
      CompressWithPrefs(second_plain, second_prefs);
  ASSERT_FALSE(second_frame.empty());

  std::string first_with_trailing = first_frame;
  first_with_trailing.append("NOT_AN_LZ4_FRAME");

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);

  std::string out(1024, '\0');
  size_t dst_size = out.size();
  size_t src_size = first_with_trailing.size();
  EXPECT_EQ(LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                            first_with_trailing.data(), &src_size, nullptr),
            0);
  EXPECT_EQ(src_size, first_frame.size());
  EXPECT_EQ(absl::string_view(out).substr(0, dst_size), first_plain);

  // Reuse the same context without calling LZ4F_resetDecompressionContext.
  dst_size = out.size();
  src_size = second_frame.size();
  EXPECT_EQ(LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                            second_frame.data(), &src_size, nullptr),
            0);
  EXPECT_EQ(src_size, second_frame.size());
  EXPECT_EQ(absl::string_view(out).substr(0, dst_size), second_plain);
}

class Lz4FrameChunkedDecompressTest : public testing::TestWithParam<size_t> {};

TEST_P(Lz4FrameChunkedDecompressTest, CompressedUncompressedAndEmptyFrames) {
  const size_t chunk_size = GetParam();
  LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
  prefs.frameInfo.blockSizeID = LZ4F_max64KB;
  prefs.frameInfo.blockChecksumFlag = LZ4F_blockChecksumEnabled;
  prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;

  // Deterministic pseudo-random input produces an uncompressed LZ4 block.
  std::string incompressible(256, '\0');
  uint32_t state = 0x9e3779b9u;
  for (char& c : incompressible) {
    state = state * 1664525u + 1013904223u;
    c = static_cast<char>(state >> 24);
  }
  const std::string uncompressed_frame =
      CompressWithPrefs(incompressible, prefs);
  ASSERT_GE(uncompressed_frame.size(), 11);
  ASSERT_NE(static_cast<uint8_t>(uncompressed_frame[10]) & 0x80u, 0);

  const std::string compressible(512, 'A');
  const std::string compressed_frame = CompressWithPrefs(compressible, prefs);
  ASSERT_FALSE(compressed_frame.empty());

  const std::string empty_frame = CompressWithPrefs("", prefs);
  ASSERT_FALSE(empty_frame.empty());

  struct Case {
    absl::string_view name;
    absl::string_view frame;
    absl::string_view expected;
  };
  const Case cases[] = {
      {"compressed", compressed_frame, compressible},
      {"uncompressed", uncompressed_frame, incompressible},
      {"empty", empty_frame, ""},
  };

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);
  for (const Case& tc : cases) {
    SCOPED_TRACE(tc.name);
    std::string decompressed;
    std::string out(13, '\0');
    size_t pos = 0;
    size_t hint = 1;
    while (pos < tc.frame.size() || hint != 0) {
      const absl::string_view remaining = tc.frame.substr(pos);
      const size_t offered = std::min(chunk_size, remaining.size());
      size_t src_size = offered;
      size_t dst_size = out.size();
      hint = LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                             remaining.data(), &src_size, nullptr);
      ASSERT_FALSE(LZ4F_isError(hint)) << "at pos=" << pos;
      ASSERT_LE(src_size, offered) << "at pos=" << pos;
      ASSERT_TRUE(src_size > 0 || dst_size > 0 || hint == 0)
          << "no progress at pos=" << pos;
      pos += src_size;
      decompressed.append(out.data(), dst_size);
    }
    EXPECT_EQ(pos, tc.frame.size());
    EXPECT_EQ(decompressed, tc.expected);
  }
}

INSTANTIATE_TEST_SUITE_P(ChunkSizes, Lz4FrameChunkedDecompressTest,
                         testing::Values(1, 5),
                         [](const testing::TestParamInfo<size_t>& info) {
                           return std::string("Bytes").append(
                               std::to_string(info.param));
                         });

TEST(Lz4FrameCApiTest, DecompressDrainsBufferedOutputWithEmptyInput) {
  const std::string original(64, 'Z');
  LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
  const std::string compressed = CompressWithPrefs(original, prefs);
  ASSERT_FALSE(compressed.empty());

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);

  std::string out(16, '\0');
  size_t dst_size = out.size();
  size_t src_size = compressed.size();
  size_t hint = LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                                compressed.data(), &src_size, nullptr);
  ASSERT_FALSE(LZ4F_isError(hint));
  ASSERT_GT(hint, 0);
  EXPECT_EQ(dst_size, 16);
  std::string decompressed = out.substr(0, dst_size);
  const size_t consumed_first = src_size;

  // Drain with *srcSizePtr == 0 and a null srcBuffer.
  dst_size = out.size();
  src_size = 0;
  hint = LZ4F_decompress(dctx.get(), out.data(), &dst_size, nullptr, &src_size,
                         nullptr);
  ASSERT_FALSE(LZ4F_isError(hint));
  EXPECT_GT(hint, 0);
  EXPECT_EQ(src_size, 0);
  EXPECT_EQ(dst_size, 16);
  decompressed.append(out.data(), dst_size);

  // Drain the remaining buffered bytes with *srcSizePtr == 0 and a non-null
  // srcBuffer.
  std::string rest(64, '\0');
  dst_size = rest.size();
  src_size = 0;
  hint = LZ4F_decompress(dctx.get(), rest.data(), &dst_size, compressed.data(),
                         &src_size, nullptr);
  ASSERT_FALSE(LZ4F_isError(hint));
  EXPECT_GT(hint, 0);
  EXPECT_EQ(src_size, 0);
  EXPECT_EQ(dst_size, 32);
  decompressed.append(rest.data(), dst_size);

  // Finish the frame by passing the remaining footer.
  const absl::string_view footer =
      absl::string_view(compressed).substr(consumed_first);
  dst_size = rest.size();
  src_size = footer.size();
  hint = LZ4F_decompress(dctx.get(), rest.data(), &dst_size, footer.data(),
                         &src_size, nullptr);
  EXPECT_EQ(hint, 0);
  EXPECT_EQ(src_size, footer.size());
  EXPECT_EQ(dst_size, 0);
  EXPECT_EQ(decompressed, original);
}

TEST(Lz4FrameCApiTest, DecompressExactSizedOutputCompletesFrame) {
  const std::string original =
      "Exact-size output buffer test data. Exact-size output buffer test data.";
  for (LZ4F_contentChecksum_t checksum :
       {LZ4F_noContentChecksum, LZ4F_contentChecksumEnabled}) {
    SCOPED_TRACE(static_cast<int>(checksum));
    LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
    prefs.frameInfo.contentChecksumFlag = checksum;
    const std::string compressed = CompressWithPrefs(original, prefs);
    ASSERT_FALSE(compressed.empty());

    DctxPtr dctx = CreateDctx();
    ASSERT_NE(dctx, nullptr);
    std::string out(original.size(), '\0');
    size_t dst_size = out.size();
    size_t src_size = compressed.size();
    EXPECT_EQ(LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                              compressed.data(), &src_size, nullptr),
              0);
    EXPECT_EQ(src_size, compressed.size());
    EXPECT_EQ(dst_size, original.size());
    EXPECT_EQ(out, original);
  }
}

TEST(Lz4FrameCApiTest, DecompressZeroOutputCapacityAdvancesFraming) {
  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);

  size_t dst_size = 0;
  size_t src_size = 0;
  size_t hint = LZ4F_decompress(dctx.get(), nullptr, &dst_size, nullptr,
                                &src_size, nullptr);
  EXPECT_FALSE(LZ4F_isError(hint));
  EXPECT_GT(hint, 0);

  const std::string skippable = MakeSkippableFrame(0x184d2a50u, "meta");
  dst_size = 0;
  src_size = skippable.size();
  EXPECT_EQ(LZ4F_decompress(dctx.get(), nullptr, &dst_size, skippable.data(),
                            &src_size, nullptr),
            0);
  EXPECT_EQ(src_size, skippable.size());
  EXPECT_EQ(dst_size, 0);

  const std::string original = "Payload decoded after zero-capacity call.";
  const std::string compressed =
      CompressWithPrefs(original, LZ4F_INIT_PREFERENCES);
  ASSERT_FALSE(compressed.empty());

  dst_size = 0;
  src_size = compressed.size();
  hint = LZ4F_decompress(dctx.get(), nullptr, &dst_size, compressed.data(),
                         &src_size, nullptr);
  ASSERT_FALSE(LZ4F_isError(hint));
  EXPECT_GT(hint, 0);
  EXPECT_EQ(dst_size, 0);
  EXPECT_GT(src_size, 0);
  ASSERT_LT(src_size, compressed.size());

  const absl::string_view tail = absl::string_view(compressed).substr(src_size);
  std::string out(original.size(), '\0');
  dst_size = out.size();
  src_size = tail.size();
  EXPECT_EQ(LZ4F_decompress(dctx.get(), out.data(), &dst_size, tail.data(),
                            &src_size, nullptr),
            0);
  EXPECT_EQ(src_size, tail.size());
  EXPECT_EQ(out, original);
}

TEST(Lz4FrameCApiTest, DecompressSkippableAndConcatenatedFrames) {
  LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
  prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
  const std::string frame1 = CompressWithPrefs("Hello, ", prefs);
  const std::string frame2 = CompressWithPrefs("World!", prefs);
  ASSERT_FALSE(frame1.empty());
  ASSERT_FALSE(frame2.empty());

  std::string stream;
  stream.append(MakeSkippableFrame(0x184d2a50u, "skip-me-12345"));
  stream.append(frame1);
  stream.append(MakeSkippableFrame(0x184d2a5fu, ""));
  stream.append(frame2);

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);

  std::string decompressed;
  std::string out(64, '\0');
  size_t pos = 0;
  int completed_frames = 0;
  while (pos < stream.size()) {
    const absl::string_view remaining = absl::string_view(stream).substr(pos);
    const size_t offered = std::min<size_t>(3, remaining.size());
    size_t src_size = offered;
    size_t dst_size = out.size();
    const size_t hint = LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                                        remaining.data(), &src_size, nullptr);
    ASSERT_FALSE(LZ4F_isError(hint)) << "at pos=" << pos;
    ASSERT_LE(src_size, offered) << "at pos=" << pos;
    ASSERT_TRUE(src_size > 0 || dst_size > 0) << "no progress at pos=" << pos;
    pos += src_size;
    decompressed.append(out.data(), dst_size);
    if (hint == 0) {
      ++completed_frames;
    }
  }
  EXPECT_EQ(completed_frames, 4);
  EXPECT_EQ(decompressed, "Hello, World!");
}

TEST(Lz4FrameCApiTest, DecompressZeroByteUncompressedBlock) {
  const std::string base = CompressWithPrefs("abc", LZ4F_INIT_PREFERENCES);
  ASSERT_GT(base.size(), 7);

  // Insert a zero-byte uncompressed block (0x80000000) right after the header.
  std::string frame = base.substr(0, 7);
  AppendLe32(0x80000000u, frame);
  frame.append(base.substr(7));

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);
  std::string out(16, '\0');
  size_t dst_size = out.size();
  size_t src_size = frame.size();
  EXPECT_EQ(LZ4F_decompress(dctx.get(), out.data(), &dst_size, frame.data(),
                            &src_size, nullptr),
            0);
  EXPECT_EQ(src_size, frame.size());
  EXPECT_EQ(absl::string_view(out).substr(0, dst_size), "abc");
}

TEST(Lz4FrameCApiTest, DecompressRejectsInvalidHeadersAndOversizedBlocks) {
  LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
  prefs.frameInfo.blockSizeID = LZ4F_max64KB;
  prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
  const std::string valid = CompressWithPrefs("valid payload", prefs);
  ASSERT_GE(valid.size(), 15);

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);
  std::string out(64, '\0');

  // Unknown magic waits for the 7-byte minimum header, matching C LZ4F.
  const std::string bad_magic("\x00\x01\x02\x03\x04\x05\x06", 7);
  size_t dst_size = out.size();
  size_t src_size = 4;
  size_t hint = LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                                bad_magic.data(), &src_size, nullptr);
  EXPECT_FALSE(LZ4F_isError(hint));
  EXPECT_EQ(src_size, 4);
  EXPECT_EQ(hint, 3);
  const absl::string_view bad_tail = absl::string_view(bad_magic).substr(4);
  dst_size = out.size();
  src_size = bad_tail.size();
  EXPECT_TRUE(LZ4F_isError(LZ4F_decompress(
      dctx.get(), out.data(), &dst_size, bad_tail.data(), &src_size, nullptr)));

  // Corrupted header checksum is rejected once the 7-byte header arrives.
  LZ4F_resetDecompressionContext(dctx.get());
  std::string bad_header_checksum = valid.substr(0, 7);
  bad_header_checksum[6] =
      static_cast<char>(static_cast<uint8_t>(bad_header_checksum[6]) ^ 0xffu);
  dst_size = out.size();
  src_size = bad_header_checksum.size();
  EXPECT_TRUE(LZ4F_isError(LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                                           bad_header_checksum.data(),
                                           &src_size, nullptr)));

  // Unsupported version, reserved bit, and unsupported block size.
  std::string bad_version = valid.substr(0, 7);
  bad_version[4] =
      static_cast<char>((static_cast<uint8_t>(bad_version[4]) & 0x3fu) | 0x80u);
  std::string bad_reserved = valid.substr(0, 7);
  bad_reserved[4] =
      static_cast<char>(static_cast<uint8_t>(bad_reserved[4]) | 0x02u);
  std::string bad_block_size = valid.substr(0, 7);
  bad_block_size[5] = static_cast<char>(3u << 4);
  struct HeaderCase {
    absl::string_view name;
    absl::string_view header;
  };
  const HeaderCase bad_headers[] = {
      {"version", bad_version},
      {"reserved", bad_reserved},
      {"block_size", bad_block_size},
  };
  for (const HeaderCase& tc : bad_headers) {
    SCOPED_TRACE(tc.name);
    LZ4F_resetDecompressionContext(dctx.get());
    dst_size = out.size();
    src_size = tc.header.size();
    EXPECT_TRUE(
        LZ4F_isError(LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                                     tc.header.data(), &src_size, nullptr)));
  }

  // Block header exceeding maxBlockSize (64 KiB) fails before payload arrives.
  LZ4F_resetDecompressionContext(dctx.get());
  std::string oversized_block = valid.substr(0, 7);
  AppendLe32(64 * 1024 + 1, oversized_block);
  dst_size = out.size();
  src_size = oversized_block.size();
  EXPECT_TRUE(LZ4F_isError(LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                                           oversized_block.data(), &src_size,
                                           nullptr)));

  // Corrupted content checksum is rejected at frame completion.
  LZ4F_resetDecompressionContext(dctx.get());
  std::string bad_content_checksum = valid;
  bad_content_checksum.back() = static_cast<char>(
      static_cast<uint8_t>(bad_content_checksum.back()) ^ 0xffu);
  dst_size = out.size();
  src_size = bad_content_checksum.size();
  EXPECT_TRUE(LZ4F_isError(LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                                           bad_content_checksum.data(),
                                           &src_size, nullptr)));
}

TEST(Lz4FrameCApiTest, DecompressErrorPersistsUntilReset) {
  const std::string valid =
      CompressWithPrefs("recovered", LZ4F_INIT_PREFERENCES);
  ASSERT_FALSE(valid.empty());

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);
  std::string out(64, '\0');
  const std::string bad(7, '\0');
  size_t dst_size = out.size();
  size_t src_size = bad.size();
  ASSERT_TRUE(LZ4F_isError(LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                                           bad.data(), &src_size, nullptr)));

  dst_size = out.size();
  src_size = valid.size();
  EXPECT_TRUE(LZ4F_isError(LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                                           valid.data(), &src_size, nullptr)));

  LZ4F_resetDecompressionContext(dctx.get());
  dst_size = out.size();
  src_size = valid.size();
  EXPECT_EQ(LZ4F_decompress(dctx.get(), out.data(), &dst_size, valid.data(),
                            &src_size, nullptr),
            0);
  EXPECT_EQ(absl::string_view(out).substr(0, dst_size), "recovered");
}

TEST(Lz4FrameCApiTest, DecompressPartiallyOverlappingAndAdjacentBuffers) {
  const std::string original =
      "Overlapping buffer payload repeated to compress well. "
      "Overlapping buffer payload repeated to compress well.";
  const std::string compressed =
      CompressWithPrefs(original, LZ4F_INIT_PREFERENCES);
  ASSERT_GT(compressed.size(), 8);

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);

  struct Layout {
    absl::string_view name;
    size_t src_offset;
    size_t dst_offset;
  };
  const Layout layouts[] = {
      {"src_before_dst_overlap", 0, 4},
      {"dst_before_src_overlap", 4, 0},
      {"src_adjacent_before_dst", 0, compressed.size()},
      {"dst_adjacent_before_src", original.size(), 0},
  };
  for (const Layout& layout : layouts) {
    SCOPED_TRACE(layout.name);
    const size_t total = std::max(layout.src_offset + compressed.size(),
                                  layout.dst_offset + original.size());
    std::string buf(total, '\0');
    buf.replace(layout.src_offset, compressed.size(), compressed);
    size_t src_size = compressed.size();
    size_t dst_size = original.size();
    EXPECT_EQ(LZ4F_decompress(dctx.get(), &buf[layout.dst_offset], &dst_size,
                              &buf[layout.src_offset], &src_size, nullptr),
              0);
    EXPECT_EQ(src_size, compressed.size());
    EXPECT_EQ(dst_size, original.size());
    EXPECT_EQ(absl::string_view(buf).substr(layout.dst_offset, dst_size),
              original);
  }

  // Multi-block in-place decompression where block 1's output extends past the
  // entire compressed frame (covering block 2 and the footer).
  constexpr size_t kBlockSize = 64 * 1024;
  std::string multi_plain(kBlockSize, 'M');
  multi_plain.append(kBlockSize, 'N');
  LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
  prefs.frameInfo.blockSizeID = LZ4F_max64KB;
  prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
  const std::string multi_compressed = CompressWithPrefs(multi_plain, prefs);
  ASSERT_FALSE(multi_compressed.empty());
  ASSERT_LT(multi_compressed.size(), kBlockSize);

  std::string in_place(multi_plain.size(), '\0');
  in_place.replace(0, multi_compressed.size(), multi_compressed);
  size_t src_size = multi_compressed.size();
  size_t dst_size = in_place.size();
  EXPECT_EQ(LZ4F_decompress(dctx.get(), in_place.data(), &dst_size,
                            in_place.data(), &src_size, nullptr),
            0);
  EXPECT_EQ(src_size, multi_compressed.size());
  EXPECT_EQ(dst_size, multi_plain.size());
  EXPECT_EQ(in_place, multi_plain);

  // Zero-length slice sharing the same pointer as the non-empty partner.
  std::string shared = compressed;
  src_size = shared.size();
  dst_size = 0;
  const size_t probe_hint = LZ4F_decompress(
      dctx.get(), shared.data(), &dst_size, shared.data(), &src_size, nullptr);
  ASSERT_FALSE(LZ4F_isError(probe_hint));
  EXPECT_GT(probe_hint, 0);
  EXPECT_EQ(dst_size, 0);

  src_size = 0;
  dst_size = shared.size();
  const size_t drain_hint = LZ4F_decompress(
      dctx.get(), shared.data(), &dst_size, shared.data(), &src_size, nullptr);
  ASSERT_FALSE(LZ4F_isError(drain_hint));
  EXPECT_GT(drain_hint, 0);
  EXPECT_EQ(src_size, 0);
  EXPECT_EQ(dst_size, 0);
}

TEST(Lz4FrameCApiTest, DecompressIntoUninitializedAndLargeReusableOutput) {
  constexpr size_t kLargeCapacity = 1024 * 1024;
  constexpr absl::string_view kSmall = "tiny frame";
  const std::string small_compressed =
      CompressWithPrefs(kSmall, LZ4F_INIT_PREFERENCES);
  ASSERT_FALSE(small_compressed.empty());

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);

  absl::FixedArray<char> large_out(kLargeCapacity);
  size_t dst_size = kLargeCapacity;
  size_t src_size = small_compressed.size();
  EXPECT_EQ(LZ4F_decompress(dctx.get(), large_out.data(), &dst_size,
                            small_compressed.data(), &src_size, nullptr),
            0);
  EXPECT_EQ(src_size, small_compressed.size());
  EXPECT_EQ(absl::string_view(large_out.data(), dst_size), kSmall);

  const std::string multi_plain(256 * 1024, 'Q');
  LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
  prefs.frameInfo.blockSizeID = LZ4F_max64KB;
  prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
  const std::string multi_compressed = CompressWithPrefs(multi_plain, prefs);
  ASSERT_FALSE(multi_compressed.empty());

  absl::FixedArray<char> exact_out(multi_plain.size());
  dst_size = multi_plain.size();
  src_size = multi_compressed.size();
  EXPECT_EQ(LZ4F_decompress(dctx.get(), exact_out.data(), &dst_size,
                            multi_compressed.data(), &src_size, nullptr),
            0);
  EXPECT_EQ(src_size, multi_compressed.size());
  EXPECT_EQ(absl::string_view(exact_out.data(), dst_size), multi_plain);
}

TEST(Lz4FrameCApiTest, DecompressSequentialFramesWithoutReset) {
  constexpr size_t kFrameSize = 256 * 1024;
  std::string plain(kFrameSize, '\0');
  uint32_t state = 0x243f6a88u;
  for (char& c : plain) {
    state = state * 1664525u + 1013904223u;
    c = static_cast<char>(state >> 24);
  }
  LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
  prefs.frameInfo.blockSizeID = LZ4F_max256KB;
  prefs.frameInfo.blockMode = LZ4F_blockIndependent;
  const std::string compressed = CompressWithPrefs(plain, prefs);
  ASSERT_FALSE(compressed.empty());

  DctxPtr dctx = CreateDctx();
  ASSERT_NE(dctx, nullptr);
  std::string out(kFrameSize, '\0');
  for (int i = 0; i < 16; ++i) {
    size_t dst_size = out.size();
    size_t src_size = compressed.size();
    ASSERT_EQ(LZ4F_decompress(dctx.get(), out.data(), &dst_size,
                              compressed.data(), &src_size, nullptr),
              0)
        << "frame " << i;
    ASSERT_EQ(src_size, compressed.size()) << "frame " << i;
    ASSERT_EQ(dst_size, plain.size()) << "frame " << i;
    ASSERT_EQ(out, plain) << "frame " << i;
  }
}

}  // namespace
}  // namespace security::lz4
