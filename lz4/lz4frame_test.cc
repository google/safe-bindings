#include "lz4frame.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>

#include <gtest/gtest.h>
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

}  // namespace
}  // namespace security::lz4
