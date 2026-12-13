#include "lzma.h"

#include <limits.h>
#include <pthread.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/algorithm/container.h"
#include "absl/cleanup/cleanup.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"

namespace {
using ::testing::AnyOf;
using ::testing::Eq;

constexpr absl::string_view kExpected = "Hello decoder from test payload.";
constexpr size_t kInitialBufferSize = 1024;

// Generated with:
// $ echo -n "Hello decoder from test payload." | xz -c | hexdump -v -e
// '1/1 "0x%02X, "'
constexpr uint8_t kXzCompressed[] = {
    0xFD, 0x37, 0x7A, 0x58, 0x5A, 0x00, 0x00, 0x04, 0xE6, 0xD6, 0xB4, 0x46,
    0x04, 0xC0, 0x24, 0x20, 0x21, 0x01, 0x16, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xDA, 0x89, 0xEA, 0xB3, 0x01, 0x00, 0x1F, 0x48,
    0x65, 0x6C, 0x6C, 0x6F, 0x20, 0x64, 0x65, 0x63, 0x6F, 0x64, 0x65, 0x72,
    0x20, 0x66, 0x72, 0x6F, 0x6D, 0x20, 0x74, 0x65, 0x73, 0x74, 0x20, 0x70,
    0x61, 0x79, 0x6C, 0x6F, 0x61, 0x64, 0x2E, 0x00, 0xFD, 0xFB, 0xBF, 0x35,
    0x38, 0x4A, 0xDA, 0xB6, 0x00, 0x01, 0x40, 0x20, 0xE6, 0xDA, 0x91, 0xEB,
    0x1F, 0xB6, 0xF3, 0x7D, 0x01, 0x00, 0x00, 0x00, 0x00, 0x04, 0x59, 0x5A};

// Generated with:
// $ echo -n "" | xz -c --check=crc32 | hexdump -v -e '1/1 "0x%02X, "'
constexpr uint8_t kXzCrc32[] = {0xFD, 0x37, 0x7A, 0x58, 0x5A, 0x00, 0x00, 0x01,
                                0x69, 0x22, 0xDE, 0x36, 0x00, 0x00, 0x00, 0x00,
                                0x1C, 0xDF, 0x44, 0x21, 0x90, 0x42, 0x99, 0x0D,
                                0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x59, 0x5A};

// Generated with:
// $ echo -n "" | xz -c --check=sha256 | hexdump -v -e '1/1 "0x%02X, "'
constexpr uint8_t kXzSha256[] = {
    0xFD, 0x37, 0x7A, 0x58, 0x5A, 0x00, 0x00, 0x0A, 0xE1, 0xFB, 0x0C,
    0xA1, 0x00, 0x00, 0x00, 0x00, 0x1C, 0xDF, 0x44, 0x21, 0x18, 0x9B,
    0x4B, 0x9A, 0x01, 0x00, 0x00, 0x00, 0x00, 0x0A, 0x59, 0x5A};

// Generated with:
// $ echo -n "" | xz -c --check=none | hexdump -v -e '1/1 "0x%02X, "'
constexpr uint8_t kXzNone[] = {0xFD, 0x37, 0x7A, 0x58, 0x5A, 0x00, 0x00, 0x00,
                               0xFF, 0x12, 0xD9, 0x41, 0x00, 0x00, 0x00, 0x00,
                               0x1C, 0xDF, 0x44, 0x21, 0x06, 0x72, 0x9E, 0x7A,
                               0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x59, 0x5A};

// Generated with:
// $ echo -n "Hello decoder from test payload." | lzma -c | hexdump -v \
// -e '1/1 "0x%02X, "'
constexpr uint8_t kAloneCompressed[] = {
    0x5D, 0x00, 0x00, 0x80, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0x00, 0x24, 0x19, 0x49, 0x98, 0x6F, 0x10, 0x15, 0x06,
    0xA4, 0x88, 0x06, 0xDE, 0xC5, 0x3A, 0xCF, 0xD5, 0x19, 0xC3, 0x11,
    0x09, 0xE1, 0x4D, 0x40, 0x70, 0x1B, 0xAA, 0xBD, 0x73, 0x30, 0x48,
    0x37, 0x63, 0x72, 0x18, 0xAB, 0xFF, 0xFF, 0xE8, 0x1F, 0x38, 0x00};

// Generated with:
// $ echo -n "Hello decoder from test payload." | \
// xz --format=raw --lzma2=dict=1MiB -c | hexdump -v -e '1/1 "0x%02X, "'
constexpr uint8_t kRawCompressed[] = {
    0x01, 0x00, 0x1F, 0x48, 0x65, 0x6C, 0x6C, 0x6F, 0x20, 0x64, 0x65, 0x63,
    0x6F, 0x64, 0x65, 0x72, 0x20, 0x66, 0x72, 0x6F, 0x6D, 0x20, 0x74, 0x65,
    0x73, 0x74, 0x20, 0x70, 0x61, 0x79, 0x6C, 0x6F, 0x61, 0x64, 0x2E, 0x00};

void VerifyBasicDecode(lzma_stream& strm, absl::Span<const uint8_t> compressed,
                       absl::string_view expected) {
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = compressed.data();
  strm.avail_in = compressed.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  lzma_ret ret;
  do {
    ret = lzma_code(&strm, LZMA_FINISH);
    if (ret == LZMA_OK && strm.avail_out == 0) {
      size_t old_size = out_buf.size();
      out_buf.resize(old_size * 2);
      strm.next_out = out_buf.data() + old_size;
      strm.avail_out = old_size;
    }
  } while (ret == LZMA_OK);
  ASSERT_EQ(ret, LZMA_STREAM_END);

  size_t produced = out_buf.size() - strm.avail_out;
  ASSERT_EQ(produced, expected.length());
  ASSERT_EQ(absl::string_view(reinterpret_cast<const char*>(out_buf.data()),
                              produced),
            expected);
}

void VerifyIncrementalDecode(lzma_stream& strm,
                             absl::Span<const uint8_t> compressed,
                             absl::string_view expected) {
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  lzma_ret ret = LZMA_OK;
  for (size_t i = 0; i < compressed.size(); ++i) {
    strm.next_in = &compressed[i];
    strm.avail_in = 1;
    lzma_action action = (i == compressed.size() - 1) ? LZMA_FINISH : LZMA_RUN;
    ret = lzma_code(&strm, action);
    if (ret == LZMA_STREAM_END) break;
    ASSERT_THAT(ret, AnyOf(Eq(LZMA_OK), Eq(LZMA_BUF_ERROR)));
    if (strm.avail_out == 0) {
      size_t old_size = out_buf.size();
      out_buf.resize(old_size * 2);
      strm.next_out = out_buf.data() + old_size;
      strm.avail_out = old_size;
      ret = LZMA_OK;
    }
  }

  while (ret == LZMA_OK) {
    ret = lzma_code(&strm, LZMA_FINISH);
    if (ret == LZMA_OK && strm.avail_out == 0) {
      size_t old_size = out_buf.size();
      out_buf.resize(old_size * 2);
      strm.next_out = out_buf.data() + old_size;
      strm.avail_out = old_size;
    }
  }
  ASSERT_EQ(ret, LZMA_STREAM_END);

  size_t produced = out_buf.size() - strm.avail_out;
  ASSERT_EQ(produced, expected.length());
  ASSERT_EQ(absl::string_view(reinterpret_cast<const char*>(out_buf.data()),
                              produced),
            expected);
}

// Verifies that data compressed with `enc_strm` can be successfully
// decompressed back to `input` using `dec_strm`.
void VerifyRoundtrip(lzma_stream& enc_strm, lzma_stream& dec_strm,
                     absl::string_view input) {
  std::vector<uint8_t> compressed(kInitialBufferSize);
  enc_strm.next_in = reinterpret_cast<const uint8_t*>(input.data());
  enc_strm.avail_in = input.size();
  enc_strm.next_out = compressed.data();
  enc_strm.avail_out = compressed.size();

  lzma_ret ret;
  do {
    ret = lzma_code(&enc_strm, LZMA_FINISH);
    if (ret == LZMA_OK && enc_strm.avail_out == 0) {
      size_t old_size = compressed.size();
      compressed.resize(old_size * 2);
      enc_strm.next_out = compressed.data() + old_size;
      enc_strm.avail_out = old_size;
    }
  } while (ret == LZMA_OK);
  size_t compressed_size = compressed.size() - enc_strm.avail_out;
  ASSERT_EQ(ret, LZMA_STREAM_END);

  std::vector<uint8_t> decompressed(kInitialBufferSize);
  dec_strm.next_in = compressed.data();
  dec_strm.avail_in = compressed_size;
  dec_strm.next_out = decompressed.data();
  dec_strm.avail_out = decompressed.size();

  do {
    ret = lzma_code(&dec_strm, LZMA_FINISH);
    if (ret == LZMA_OK && dec_strm.avail_out == 0) {
      size_t old_size = decompressed.size();
      decompressed.resize(old_size * 2);
      dec_strm.next_out = decompressed.data() + old_size;
      dec_strm.avail_out = old_size;
    }
  } while (ret == LZMA_OK);
  EXPECT_EQ(ret, LZMA_STREAM_END);
  size_t decompressed_size = decompressed.size() - dec_strm.avail_out;

  EXPECT_EQ(decompressed_size, input.size());
  EXPECT_EQ(
      absl::string_view(reinterpret_cast<const char*>(decompressed.data()),
                        decompressed_size),
      input);
}

TEST(LzmaCheckTest, CheckIsSupported) {
  EXPECT_EQ(lzma_check_is_supported(LZMA_CHECK_NONE), 1);    // NONE
  EXPECT_EQ(lzma_check_is_supported(LZMA_CHECK_CRC32), 1);   // CRC32
  EXPECT_EQ(lzma_check_is_supported(LZMA_CHECK_CRC64), 1);   // CRC64
  EXPECT_EQ(lzma_check_is_supported(LZMA_CHECK_SHA256), 1);  // SHA256
  EXPECT_EQ(lzma_check_is_supported(static_cast<lzma_check>(99)),
            0);  // unknown
}

TEST(LzmaCheckTest, Crc32KnownValues) {
  uint32_t empty_crc = lzma_crc32(nullptr, 0, 0);
  EXPECT_EQ(empty_crc, 0);

  const uint8_t data[] = "123456789";
  uint32_t crc = lzma_crc32(data, 9, 0);
  EXPECT_EQ(crc, 0xCBF43926);  // Well-known CRC-32 test vector

  // Incremental computation should give same result
  uint32_t crc1 = lzma_crc32(data, 5, 0);
  uint32_t crc2 = lzma_crc32(data + 5, 4, crc1);
  EXPECT_EQ(crc2, 0xCBF43926);
}

TEST(LzmaCheckTest, Crc64KnownValues) {
  uint64_t empty_crc = lzma_crc64(nullptr, 0, 0);
  EXPECT_EQ(empty_crc, 0);

  const uint8_t data[] = "123456789";
  uint64_t crc = lzma_crc64(data, 9, 0);
  EXPECT_EQ(crc, 0x995DC9BBDF1939FA);  // Well-known CRC-64 test vector

  // Incremental computation should give same result
  uint64_t crc1 = lzma_crc64(data, 5, 0);
  uint64_t crc2 = lzma_crc64(data + 5, 4, crc1);
  EXPECT_EQ(crc2, 0x995DC9BBDF1939FA);
}

TEST(LzmaUtilTest, CpuThreadsReturnsNonzero) {
  uint32_t threads = lzma_cputhreads();
  EXPECT_GT(threads, 0);
}

TEST(LzmaUtilTest, VersionStringIsNonEmpty) {
  const char* version = lzma_version_string();
  ASSERT_NE(version, nullptr);
  ASSERT_GT(std::strlen(version), 0);
}

TEST(LzmaDecoderTest, CheckTypesTest) {
  lzma_stream strm = LZMA_STREAM_INIT;
  uint8_t out_buf[1024];

  // Test CRC32
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);
  strm.next_in = kXzCrc32;
  strm.avail_in = sizeof(kXzCrc32);
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);
  ret = lzma_code(&strm, LZMA_FINISH);
  EXPECT_EQ(ret, LZMA_STREAM_END);
  EXPECT_EQ(lzma_get_check(&strm), LZMA_CHECK_CRC32);
  lzma_end(&strm);

  // Test SHA256
  ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);
  strm.next_in = kXzSha256;
  strm.avail_in = sizeof(kXzSha256);
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);
  ret = lzma_code(&strm, LZMA_FINISH);
  EXPECT_EQ(ret, LZMA_STREAM_END);
  EXPECT_EQ(lzma_get_check(&strm), LZMA_CHECK_SHA256);
  lzma_end(&strm);

  // Test NONE
  ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);
  strm.next_in = kXzNone;
  strm.avail_in = sizeof(kXzNone);
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);
  ret = lzma_code(&strm, LZMA_FINISH);
  EXPECT_EQ(ret, LZMA_STREAM_END);
  EXPECT_EQ(lzma_get_check(&strm), LZMA_CHECK_NONE);
  lzma_end(&strm);
}

TEST(LzmaDecoderTest, BasicDecode) {
  lzma_stream strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  VerifyBasicDecode(strm, kXzCompressed, kExpected);

  EXPECT_EQ(lzma_get_check(&strm), LZMA_CHECK_CRC64);
}

TEST(LzmaDecoderTest, IncrementalDecode) {
  lzma_stream strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  VerifyIncrementalDecode(strm, kXzCompressed, kExpected);
}

TEST(LzmaDecoderTest, AloneDecode) {
  lzma_stream strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  lzma_ret ret = lzma_alone_decoder(&strm, UINT64_MAX);
  ASSERT_EQ(ret, LZMA_OK);

  VerifyBasicDecode(strm, kAloneCompressed, kExpected);
}

TEST(LzmaDecoderTest, AloneIncrementalDecode) {
  lzma_stream strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  lzma_ret ret = lzma_alone_decoder(&strm, UINT64_MAX);
  ASSERT_EQ(ret, LZMA_OK);

  VerifyIncrementalDecode(strm, kAloneCompressed, kExpected);
}

TEST(LzmaDecoderTest, RawDecode) {
  lzma_options_lzma opt = {};
  opt.dict_size = 1 << 20;  // 1 MB dict size
  lzma_filter filters[] = {{LZMA_FILTER_LZMA2, &opt},
                           {LZMA_VLI_UNKNOWN, nullptr}};

  lzma_stream strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  lzma_ret ret = lzma_raw_decoder(&strm, filters);
  ASSERT_EQ(ret, LZMA_OK);

  VerifyBasicDecode(strm, kRawCompressed, kExpected);
}

TEST(LzmaDecoderTest, RawIncrementalDecode) {
  lzma_options_lzma opt = {};
  opt.dict_size = 1 << 20;  // 1 MB dict size
  lzma_filter filters[] = {{LZMA_FILTER_LZMA2, &opt},
                           {LZMA_VLI_UNKNOWN, nullptr}};

  lzma_stream strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  lzma_ret ret = lzma_raw_decoder(&strm, filters);
  ASSERT_EQ(ret, LZMA_OK);

  VerifyIncrementalDecode(strm, kRawCompressed, kExpected);
}

TEST(LzmaDecoderTest, AloneSmallMemLimit) {
  lzma_stream strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  // 1023 bytes should result in MEMLIMIT_ERROR if data requires more
  lzma_ret ret = lzma_alone_decoder(&strm, 1023);
  ASSERT_EQ(ret, LZMA_OK);

  strm.next_in = kAloneCompressed;
  strm.avail_in = sizeof(kAloneCompressed);
  uint8_t out_buf[kInitialBufferSize];
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);

  ret = lzma_code(&strm, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_MEMLIMIT_ERROR);
}

TEST(LzmaDecoderTest, NullStrmHandling) {
  lzma_ret ret = lzma_stream_decoder(nullptr, UINT64_MAX, 0);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  ret = lzma_alone_decoder(nullptr, UINT64_MAX);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  lzma_filter filters[] = {{LZMA_VLI_UNKNOWN, nullptr}};
  ret = lzma_raw_decoder(nullptr, filters);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  ret = lzma_code(nullptr, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  lzma_end(nullptr);
}

TEST(LzmaDecoderTest, ReinitReplacesOldState) {
  lzma_stream strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  // Re-init without calling lzma_end
  ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  VerifyBasicDecode(strm, kXzCompressed, kExpected);
}

TEST(LzmaDecoderTest, ActionStateViolationFinishThenRun) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t output[10];
  strm.next_in = kXzCompressed;
  strm.avail_in = sizeof(kXzCompressed);
  strm.next_out = output;
  strm.avail_out = sizeof(output);

  ret = lzma_code(&strm, LZMA_FINISH);
  ASSERT_EQ(ret, LZMA_OK);

  ret = lzma_code(&strm, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  lzma_end(&strm);
}

TEST(LzmaDecoderTest, ReservedFieldNonzeroReturnsOptionsError) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t output[64];
  strm.next_out = output;
  strm.avail_out = sizeof(output);

  strm.reserved_int2 = 42;
  ret = lzma_code(&strm, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_OPTIONS_ERROR);

  strm.reserved_int2 = 0;
  strm.reserved_ptr1 = output;  // Invalid, this should be NULL
  ret = lzma_code(&strm, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_OPTIONS_ERROR);

  lzma_end(&strm);
}

TEST(LzmaDecoderTest, InvalidActionValue) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t output[64];
  strm.next_out = output;
  strm.avail_out = sizeof(output);

  // LZMA_FULL_BARRIER is not supported by this FFI implementation.
  ret = lzma_code(&strm, LZMA_FULL_BARRIER);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  ret = lzma_code(&strm, static_cast<lzma_action>(99));
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  lzma_end(&strm);
}

TEST(LzmaDecoderTest, CodeAfterStreamEndReturnsStreamEnd) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t output[1024];
  strm.next_in = kXzCompressed;
  strm.avail_in = sizeof(kXzCompressed);
  strm.next_out = output;
  strm.avail_out = sizeof(output);

  do {
    ret = lzma_code(&strm, LZMA_FINISH);
  } while (ret == LZMA_OK);
  EXPECT_EQ(ret, LZMA_STREAM_END);

  ret = lzma_code(&strm, LZMA_FINISH);
  EXPECT_EQ(ret, LZMA_STREAM_END);

  lzma_end(&strm);
}

TEST(LzmaCoderTest, BufferOverlapReturnsProgError) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t buffer[1024];
  strm.next_in = buffer;
  strm.avail_in = 64;
  strm.next_out = buffer + 32;  // Overlap with input buffer
  strm.avail_out = 64;

  ret = lzma_code(&strm, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  lzma_end(&strm);
}

TEST(LzmaCoderTest, AvailInTooLargeReturnsProgError) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t input_buffer[64];
  uint8_t output_buffer[64];

  strm.next_in = input_buffer;
  strm.avail_in = static_cast<size_t>(PTRDIFF_MAX) + 1;
  strm.next_out = output_buffer;
  strm.avail_out = sizeof(output_buffer);

  ret = lzma_code(&strm, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  strm.avail_in = sizeof(input_buffer);
  strm.avail_out = static_cast<size_t>(PTRDIFF_MAX) + 1;
  ret = lzma_code(&strm, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  lzma_end(&strm);
}

TEST(LzmaCoderTest, NullBufferPtrsReturnProgError) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t dummy_buf[64];

  // avail_in > 0, next_in == nullptr
  strm.next_in = nullptr;
  strm.avail_in = 1;
  strm.next_out = dummy_buf;
  strm.avail_out = sizeof(dummy_buf);
  EXPECT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_PROG_ERROR);

  // avail_out > 0, next_out == nullptr
  strm.next_in = dummy_buf;
  strm.avail_in = sizeof(dummy_buf);
  strm.next_out = nullptr;
  strm.avail_out = 1;
  EXPECT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_PROG_ERROR);

  lzma_end(&strm);
}

TEST(LzmaCoderTest, CodeAfterEndReturnsProgError) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t in_buf[64] = {0};
  uint8_t out_buf[64];
  strm.next_in = in_buf;
  strm.avail_in = sizeof(in_buf);
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);

  lzma_end(&strm);

  EXPECT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_PROG_ERROR);
}

TEST(LzmaDecoderTest, CorruptChecksum) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t corrupted[sizeof(kXzCompressed)];
  memcpy(corrupted, kXzCompressed, sizeof(kXzCompressed));
  corrupted[sizeof(kXzCompressed) - 9] ^=
      0x01;  // Corrupt the stream footer CRC32 checksum

  uint8_t out_buf[1024];
  strm.next_in = corrupted;
  strm.avail_in = sizeof(corrupted);
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);

  ret = lzma_code(&strm, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_DATA_ERROR);

  lzma_end(&strm);
}

TEST(LzmaFilterTest, LzmaPreset) {
  lzma_options_lzma opt = {};
  EXPECT_EQ(lzma_lzma_preset(&opt, 6), 0);  // returns 0 on success
  EXPECT_EQ(opt.dict_size, 8388608);
  EXPECT_EQ(opt.lc, 3);
  EXPECT_EQ(opt.lp, 0);
  EXPECT_EQ(opt.pb, 2);
  EXPECT_EQ(opt.mode, LZMA_MODE_NORMAL);
  EXPECT_EQ(opt.nice_len, 64);
  EXPECT_EQ(opt.mf, LZMA_MF_BT4);

  // Extreme
  lzma_options_lzma opt_ex = {};
  EXPECT_EQ(lzma_lzma_preset(&opt_ex, 6 | LZMA_PRESET_EXTREME), 0);
  EXPECT_EQ(opt_ex.dict_size, 8388608);
  EXPECT_EQ(opt_ex.mode, LZMA_MODE_NORMAL);
  EXPECT_EQ(opt_ex.nice_len, 273);
}

TEST(LzmaFilterTest, PropertiesSize) {
  lzma_filter filter = {};
  uint32_t size = 0;

  // Null checks
  EXPECT_EQ(lzma_properties_size(nullptr, &filter), LZMA_PROG_ERROR);
  EXPECT_EQ(lzma_properties_size(&size, nullptr), LZMA_PROG_ERROR);

  filter.id = LZMA_FILTER_LZMA1;
  EXPECT_EQ(lzma_properties_size(&size, &filter), LZMA_OK);
  EXPECT_EQ(size, 5);

  filter.id = LZMA_FILTER_LZMA2;
  EXPECT_EQ(lzma_properties_size(&size, &filter), LZMA_OK);
  EXPECT_EQ(size, 1);

  filter.id = LZMA_FILTER_DELTA;
  EXPECT_EQ(lzma_properties_size(&size, &filter), LZMA_OK);
  EXPECT_EQ(size, 1);

  filter.id = LZMA_FILTER_X86;
  EXPECT_EQ(lzma_properties_size(&size, &filter), LZMA_OK);
  EXPECT_EQ(size, 0);

  filter.id = 999;
  EXPECT_EQ(lzma_properties_size(&size, &filter), LZMA_OPTIONS_ERROR);

  filter.id = static_cast<uint64_t>(LZMA_VLI_MAX) + 1;
  EXPECT_EQ(lzma_properties_size(&size, &filter), LZMA_PROG_ERROR);
}

TEST(LzmaDecoderTest, FormatCheckProgressiveInvalidXzMagic) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  // We feed invalid header bytes, the decoder should return LZMA_FORMAT_ERROR
  // after consuming the full header (12 bytes for xz).
  constexpr uint8_t kCorrupted[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

  uint8_t out_buf[1024];

  ret = LZMA_OK;
  strm.next_in = kCorrupted;
  int bytes_consumed = 0;
  for (int i = 0; i < 12; ++i) {
    strm.avail_in = 1;
    ++bytes_consumed;
    strm.next_out = out_buf;
    strm.avail_out = sizeof(out_buf);

    ret = lzma_code(&strm, LZMA_RUN);
    if (ret != LZMA_OK) {
      break;
    }
  }
  EXPECT_EQ(ret, LZMA_FORMAT_ERROR);
  EXPECT_EQ(bytes_consumed, 12);
  lzma_end(&strm);
}

TEST(LzmaDecoderTest, FormatCheckInvalidXzFooterMagic) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t corrupted[sizeof(kXzCompressed)];
  memcpy(corrupted, kXzCompressed, sizeof(kXzCompressed));
  corrupted[sizeof(kXzCompressed) - 1] ^= 0x01;  // Corrupt footer magic

  uint8_t out_buf[1024];
  strm.next_in = corrupted;
  strm.avail_in = sizeof(corrupted);
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);

  ret = lzma_code(&strm, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_DATA_ERROR);

  lzma_end(&strm);
}

TEST(LzmaDecoderTest, TruncatedStreamUnexpectedEof) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, 0);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t out_buf[1024];
  strm.next_in = kXzCompressed;
  strm.avail_in = sizeof(kXzCompressed) - 10;
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);

  do {
    ret = lzma_code(&strm, LZMA_FINISH);
  } while (ret == LZMA_OK);

  EXPECT_EQ(ret, LZMA_BUF_ERROR);

  lzma_end(&strm);
}

TEST(LzmaFilterTest, PropertiesLzma2EncodeDecode) {
  lzma_options_lzma opt = {};
  lzma_lzma_preset(&opt, 6);
  lzma_filter filter = {LZMA_FILTER_LZMA2, &opt};

  uint32_t size = 0;
  EXPECT_EQ(lzma_properties_size(&size, &filter), LZMA_OK);
  EXPECT_EQ(size, 1);

  uint8_t props[1] = {0};
  EXPECT_EQ(lzma_properties_encode(&filter, props), LZMA_OK);
  EXPECT_EQ(props[0], 22);  // Dictionary size mapping for LZMA2 8MB

  lzma_filter filter_decode = {LZMA_FILTER_LZMA2, nullptr};
  EXPECT_EQ(
      lzma_properties_decode(&filter_decode, nullptr, props, sizeof(props)),
      LZMA_OK);
  ASSERT_NE(filter_decode.options, nullptr);

  // We use free() here to match the behavior of liblzma, which allocates
  // the options struct dynamically and expects the caller to free it.
  std::unique_ptr<lzma_options_lzma, decltype(&std::free)> opt_decode(
      static_cast<lzma_options_lzma*>(filter_decode.options), std::free);
  EXPECT_EQ(opt_decode->dict_size, 8388608);  // 8MB
}

TEST(LzmaFilterTest, PropertiesDeltaEncodeDecode) {
  lzma_options_delta opt = {};
  opt.type = LZMA_DELTA_TYPE_BYTE;
  opt.dist = 4;
  lzma_filter filter = {LZMA_FILTER_DELTA, &opt};

  uint32_t size = 0;
  EXPECT_EQ(lzma_properties_size(&size, &filter), LZMA_OK);
  EXPECT_EQ(size, 1);

  uint8_t props[1] = {0};
  EXPECT_EQ(lzma_properties_encode(&filter, props), LZMA_OK);
  EXPECT_EQ(props[0], 3);

  lzma_filter filter_decode = {LZMA_FILTER_DELTA, nullptr};
  EXPECT_EQ(
      lzma_properties_decode(&filter_decode, nullptr, props, sizeof(props)),
      LZMA_OK);
  ASSERT_NE(filter_decode.options, nullptr);

  std::unique_ptr<lzma_options_delta, decltype(&std::free)> opt_decode(
      static_cast<lzma_options_delta*>(filter_decode.options), std::free);
  EXPECT_EQ(opt_decode->type, LZMA_DELTA_TYPE_BYTE);
  EXPECT_EQ(opt_decode->dist, 4);
}

TEST(LzmaFilterTest, PropertiesLzma1EncodeDecode) {
  lzma_options_lzma opt = {};
  lzma_lzma_preset(&opt, 6);
  lzma_filter filter = {LZMA_FILTER_LZMA1, &opt};

  uint32_t size = 0;
  EXPECT_EQ(lzma_properties_size(&size, &filter), LZMA_OK);
  EXPECT_EQ(size, 5);

  uint8_t props[5] = {0};
  EXPECT_EQ(lzma_properties_encode(&filter, props), LZMA_OK);

  // (pb * 5 + lp) * 9 + lc = (2 * 5 + 0) * 9 + 3 = 93
  EXPECT_EQ(props[0], 93);
  // Dictionary size 8MB (0x00800000) in little endian
  EXPECT_EQ(props[1], 0x00);
  EXPECT_EQ(props[2], 0x00);
  EXPECT_EQ(props[3], 0x80);
  EXPECT_EQ(props[4], 0x00);

  lzma_filter filter_decode = {LZMA_FILTER_LZMA1, nullptr};
  EXPECT_EQ(
      lzma_properties_decode(&filter_decode, nullptr, props, sizeof(props)),
      LZMA_OK);
  ASSERT_NE(filter_decode.options, nullptr);

  std::unique_ptr<lzma_options_lzma, decltype(&std::free)> opt_decode(
      static_cast<lzma_options_lzma*>(filter_decode.options), std::free);
  EXPECT_EQ(opt_decode->dict_size, 8388608);
  EXPECT_EQ(opt_decode->lc, 3);
  EXPECT_EQ(opt_decode->lp, 0);
  EXPECT_EQ(opt_decode->pb, 2);
}

TEST(LzmaFilterTest, PropertiesEncodeSkipsEncoderOnlyValidation) {
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  opt.nice_len = 0;
  opt.dict_size = 0;
  lzma_filter filter = {LZMA_FILTER_LZMA1, &opt};

  uint8_t props[5] = {0};
  EXPECT_EQ(lzma_properties_encode(&filter, props), LZMA_OK);
  EXPECT_EQ(props[0], 93);  // lclppb is still encoded from the preset.

  // The unvalidated dict_size is written through verbatim.
  EXPECT_EQ(props[1], 0x00);
  EXPECT_EQ(props[2], 0x00);
  EXPECT_EQ(props[3], 0x00);
  EXPECT_EQ(props[4], 0x00);

  // The same options are rejected when used to initialize an encoder.
  lzma_stream strm = LZMA_STREAM_INIT;
  EXPECT_EQ(lzma_alone_encoder(&strm, &opt), LZMA_OPTIONS_ERROR);
}

TEST(LzmaFilterTest, InvalidLzma1PropertiesDecode) {
  lzma_filter filter_decode = {LZMA_FILTER_LZMA1, nullptr};

  // LZMA1 properties require 5 bytes. A shorter buffer should return
  // LZMA_OPTIONS_ERROR.
  uint8_t short_props[4] = {93, 0x00, 0x00, 0x80};
  EXPECT_EQ(lzma_properties_decode(&filter_decode, nullptr, short_props,
                                   sizeof(short_props)),
            LZMA_OPTIONS_ERROR);

  // Property byte > 224 is invalid.
  uint8_t invalid_props[5] = {225, 0x00, 0x00, 0x80, 0x00};
  EXPECT_EQ(lzma_properties_decode(&filter_decode, nullptr, invalid_props,
                                   sizeof(invalid_props)),
            LZMA_OPTIONS_ERROR);
}

TEST(LzmaFilterTest, InvalidLzma2PropertiesDecode) {
  lzma_filter filter_decode = {LZMA_FILTER_LZMA2, nullptr};

  // Property byte > 40 is invalid.
  uint8_t props[1] = {41};
  EXPECT_EQ(
      lzma_properties_decode(&filter_decode, nullptr, props, sizeof(props)),
      LZMA_OPTIONS_ERROR);

  // Buffer length < 1 should also return LZMA_OPTIONS_ERROR.
  EXPECT_EQ(lzma_properties_decode(&filter_decode, nullptr, props, 0),
            LZMA_OPTIONS_ERROR);
}

TEST(LzmaFilterTest, InvalidDeltaProperties) {
  lzma_options_delta opt = {};
  opt.type = LZMA_DELTA_TYPE_BYTE;

  // dist = 0 is invalid, valid range is 1-256.
  opt.dist = 0;
  lzma_filter filter_encode = {LZMA_FILTER_DELTA, &opt};
  uint8_t enc_props[1] = {0};

  EXPECT_EQ(lzma_properties_encode(&filter_encode, enc_props), LZMA_PROG_ERROR);

  lzma_filter filter_decode = {LZMA_FILTER_DELTA, nullptr};

  // decode buffer length < 1 is invalid.
  EXPECT_EQ(lzma_properties_decode(&filter_decode, nullptr, enc_props, 0),
            LZMA_OPTIONS_ERROR);
}

TEST(LzmaFilterTest, DeltaInvalidOptionsRejectedByEncoderAndRawDecoder) {
  lzma_options_lzma lzma2_opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&lzma2_opt, 6));

  struct InvalidCase {
    const char* name;
    bool has_opts;
    std::underlying_type_t<lzma_delta_type> raw_type;
    uint32_t dist;
  };
  static constexpr InvalidCase kCases[] = {
      {.name = "null_options", .has_opts = false, .raw_type = 0, .dist = 0},
      {.name = "invalid_type", .has_opts = true, .raw_type = 1, .dist = 1},
      {.name = "dist_zero",
       .has_opts = true,
       .raw_type = LZMA_DELTA_TYPE_BYTE,
       .dist = 0},
      {.name = "dist_too_large",
       .has_opts = true,
       .raw_type = LZMA_DELTA_TYPE_BYTE,
       .dist = 257},
  };

  for (const InvalidCase& tc : kCases) {
    SCOPED_TRACE(tc.name);
    lzma_options_delta delta_opt = {};
    std::memcpy(&delta_opt.type, &tc.raw_type, sizeof(delta_opt.type));
    delta_opt.dist = tc.dist;
    lzma_filter filters[] = {
        {LZMA_FILTER_DELTA, tc.has_opts ? &delta_opt : nullptr},
        {LZMA_FILTER_LZMA2, &lzma2_opt},
        {LZMA_VLI_UNKNOWN, nullptr},
    };

    lzma_stream enc_strm = LZMA_STREAM_INIT;
    EXPECT_EQ(lzma_stream_encoder(&enc_strm, filters, LZMA_CHECK_CRC32),
              LZMA_OPTIONS_ERROR);
    lzma_end(&enc_strm);

    lzma_mt mt = {};
    mt.threads = 1;
    mt.filters = filters;
    mt.check = LZMA_CHECK_CRC32;
    lzma_stream mt_strm = LZMA_STREAM_INIT;
    EXPECT_EQ(lzma_stream_encoder_mt(&mt_strm, &mt), LZMA_OPTIONS_ERROR);
    lzma_end(&mt_strm);

    lzma_stream dec_strm = LZMA_STREAM_INIT;
    EXPECT_EQ(lzma_raw_decoder(&dec_strm, filters), LZMA_OPTIONS_ERROR);
    lzma_end(&dec_strm);
  }
}

TEST(LzmaFilterTest, DeltaValidBoundaryDistances) {
  // Exceed 256 bytes so dist=256 exercises history-buffer wraparound.
  std::string input(512, '\0');
  for (size_t i = 0; i < input.size(); ++i) {
    input[i] = static_cast<char>(((i * 31) ^ (i >> 8)) & 0xFF);
  }

  lzma_options_lzma lzma2_opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&lzma2_opt, 6));

  for (uint32_t dist : {1U, 256U}) {
    SCOPED_TRACE(absl::StrCat("dist=", dist));
    // Leave `reserved_*` uninitialized to match liblzma's contract.
    lzma_options_delta delta_opt;
    delta_opt.type = LZMA_DELTA_TYPE_BYTE;
    delta_opt.dist = dist;
    lzma_filter filters[] = {
        {LZMA_FILTER_DELTA, &delta_opt},
        {LZMA_FILTER_LZMA2, &lzma2_opt},
        {LZMA_VLI_UNKNOWN, nullptr},
    };

    lzma_stream enc_strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_stream_encoder(&enc_strm, filters, LZMA_CHECK_CRC32),
              LZMA_OK);
    absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

    lzma_stream dec_strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_stream_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
    absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
    VerifyRoundtrip(enc_strm, dec_strm, input);

    lzma_stream raw_dec_strm = LZMA_STREAM_INIT;
    EXPECT_EQ(lzma_raw_decoder(&raw_dec_strm, filters), LZMA_OK);
    lzma_end(&raw_dec_strm);
  }
}

TEST(LzmaFilterTest, CustomAllocatorRejection) {
  lzma_filter filter_decode = {LZMA_FILTER_LZMA2, nullptr};
  uint8_t props[1] = {22};

  // Custom allocators are not supported.
  lzma_allocator dummy_allocator = {};  // Non-NULL allocator.
  EXPECT_EQ(lzma_properties_decode(&filter_decode, &dummy_allocator, props,
                                   sizeof(props)),
            LZMA_PROG_ERROR);
}

TEST(LzmaFilterTest, PropertiesDecodeClearsOptionsOnErrorOrEmptyProps) {
  int sentinel_storage = 0;
  void* const sentinel = &sentinel_storage;
  auto free_if_allocated = [&](void* options) {
    if (options != nullptr && options != sentinel) {
      std::free(options);
    }
  };

  // Null filter pointer returns LZMA_PROG_ERROR.
  const uint8_t valid_lzma2_prop[1] = {22};
  EXPECT_EQ(lzma_properties_decode(nullptr, nullptr, valid_lzma2_prop,
                                   sizeof(valid_lzma2_prop)),
            LZMA_PROG_ERROR);

  // Custom allocator rejection clears `options`.
  lzma_allocator dummy_allocator = {};
  lzma_filter alloc_filter = {LZMA_FILTER_LZMA2, sentinel};
  EXPECT_EQ(lzma_properties_decode(&alloc_filter, &dummy_allocator,
                                   valid_lzma2_prop, sizeof(valid_lzma2_prop)),
            LZMA_PROG_ERROR);
  EXPECT_EQ(alloc_filter.options, nullptr);
  free_if_allocated(alloc_filter.options);

  // Null `props` with non-zero `props_size` clears `options`.
  lzma_filter null_props_filter = {LZMA_FILTER_LZMA2, sentinel};
  EXPECT_EQ(lzma_properties_decode(&null_props_filter, nullptr, nullptr, 1),
            LZMA_OPTIONS_ERROR);
  EXPECT_EQ(null_props_filter.options, nullptr);
  free_if_allocated(null_props_filter.options);

  struct Case {
    const char* name;
    lzma_vli id;
    std::vector<uint8_t> props;
    lzma_ret expected_ret;
  };

  const std::vector<Case> cases = {
      {"lzma1_short", LZMA_FILTER_LZMA1, {93, 0, 0, 0x80}, LZMA_OPTIONS_ERROR},
      {"lzma1_long",
       LZMA_FILTER_LZMA1,
       {93, 0, 0, 0x80, 0, 0},
       LZMA_OPTIONS_ERROR},
      {"lzma1_invalid_pb",
       LZMA_FILTER_LZMA1,
       {225, 0, 0, 0x80, 0},
       LZMA_OPTIONS_ERROR},
      // (pb=0 * 5 + lp=1) * 9 + lc=4 = 13 -> lc + lp = 5 > 4.
      {"lzma1_invalid_lclp",
       LZMA_FILTER_LZMA1,
       {13, 0, 0, 0x80, 0},
       LZMA_OPTIONS_ERROR},
      {"lzma2_empty", LZMA_FILTER_LZMA2, {}, LZMA_OPTIONS_ERROR},
      {"lzma2_long", LZMA_FILTER_LZMA2, {22, 0}, LZMA_OPTIONS_ERROR},
      {"lzma2_prop_over_max", LZMA_FILTER_LZMA2, {41}, LZMA_OPTIONS_ERROR},
      {"lzma2_reserved_bits", LZMA_FILTER_LZMA2, {0xC0}, LZMA_OPTIONS_ERROR},
      {"delta_empty", LZMA_FILTER_DELTA, {}, LZMA_OPTIONS_ERROR},
      {"delta_long", LZMA_FILTER_DELTA, {0, 0}, LZMA_OPTIONS_ERROR},
      {"bcj_nonempty", LZMA_FILTER_X86, {0}, LZMA_OPTIONS_ERROR},
      {"bcj_empty_ok", LZMA_FILTER_X86, {}, LZMA_OK},
      {"unknown_valid_vli", 0x1234, {}, LZMA_OPTIONS_ERROR},
      {"invalid_vli", LZMA_VLI_UNKNOWN, {}, LZMA_PROG_ERROR},
  };

  for (const Case& tc : cases) {
    SCOPED_TRACE(tc.name);
    lzma_filter filter = {tc.id, sentinel};
    const uint8_t* props_ptr = tc.props.empty() ? nullptr : tc.props.data();
    EXPECT_EQ(
        lzma_properties_decode(&filter, nullptr, props_ptr, tc.props.size()),
        tc.expected_ret);
    EXPECT_EQ(filter.options, nullptr);
    free_if_allocated(filter.options);
  }
}

TEST(LzmaFilterTest, PropertiesDecodeAcceptsUninitializedOptions) {
  const uint8_t bad_lzma2_prop[1] = {41};
  lzma_filter err_filter;
  err_filter.id = LZMA_FILTER_LZMA2;
  EXPECT_EQ(lzma_properties_decode(&err_filter, nullptr, bad_lzma2_prop,
                                   sizeof(bad_lzma2_prop)),
            LZMA_OPTIONS_ERROR);
  EXPECT_EQ(err_filter.options, nullptr);

  const uint8_t good_lzma2_prop[1] = {22};
  lzma_allocator dummy_allocator = {};
  lzma_filter alloc_filter;
  alloc_filter.id = LZMA_FILTER_LZMA2;
  EXPECT_EQ(lzma_properties_decode(&alloc_filter, &dummy_allocator,
                                   good_lzma2_prop, sizeof(good_lzma2_prop)),
            LZMA_PROG_ERROR);
  EXPECT_EQ(alloc_filter.options, nullptr);

  lzma_filter bcj_filter;
  bcj_filter.id = LZMA_FILTER_X86;
  EXPECT_EQ(lzma_properties_decode(&bcj_filter, nullptr, nullptr, 0), LZMA_OK);
  EXPECT_EQ(bcj_filter.options, nullptr);

  lzma_filter ok_filter;
  ok_filter.id = LZMA_FILTER_LZMA2;
  ASSERT_EQ(lzma_properties_decode(&ok_filter, nullptr, good_lzma2_prop,
                                   sizeof(good_lzma2_prop)),
            LZMA_OK);
  ASSERT_NE(ok_filter.options, nullptr);
  std::unique_ptr<lzma_options_lzma, decltype(&std::free)> opt_decode(
      static_cast<lzma_options_lzma*>(ok_filter.options), std::free);
  EXPECT_EQ(opt_decode->dict_size, 8388608);
}

TEST(LzmaFilterTest, NullOptionsEncodeRejection) {
  lzma_filter filter_encode = {LZMA_FILTER_LZMA2, nullptr};
  uint8_t props[1] = {0};

  EXPECT_EQ(lzma_properties_encode(&filter_encode, props), LZMA_PROG_ERROR);
}

TEST(LzmaEncoderTest, EasyEncoderSuccess) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_easy_encoder(&strm, 6, LZMA_CHECK_CRC64);
  ASSERT_EQ(ret, LZMA_OK);
  lzma_end(&strm);
}

TEST(LzmaEncoderTest, EasyEncoderInvalidPreset) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_easy_encoder(&strm, 999, LZMA_CHECK_CRC64);
  EXPECT_EQ(ret, LZMA_OPTIONS_ERROR);
}

TEST(LzmaEncoderTest, EasyEncoderNullStream) {
  lzma_ret ret = lzma_easy_encoder(nullptr, 6, LZMA_CHECK_CRC64);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);
}

TEST(LzmaEncoderTest, StreamEncoderSuccess) {
  lzma_stream strm = LZMA_STREAM_INIT;

  lzma_options_lzma opt = {};
  ASSERT_EQ(lzma_lzma_preset(&opt, 6), 0);
  lzma_filter filters[] = {{LZMA_FILTER_LZMA2, &opt},
                           {LZMA_VLI_UNKNOWN, nullptr}};

  lzma_ret ret = lzma_stream_encoder(&strm, filters, LZMA_CHECK_CRC64);
  ASSERT_EQ(ret, LZMA_OK);
  lzma_end(&strm);
}

TEST(LzmaEncoderTest, StreamEncoderNullFilters) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_encoder(&strm, nullptr, LZMA_CHECK_CRC64);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);
}

TEST(LzmaEncoderTest, StreamEncoderNullStream) {
  lzma_options_lzma opt = {};
  ASSERT_EQ(lzma_lzma_preset(&opt, 6), 0);
  lzma_filter filters[] = {{LZMA_FILTER_LZMA2, &opt},
                           {LZMA_VLI_UNKNOWN, nullptr}};

  lzma_ret ret = lzma_stream_encoder(nullptr, filters, LZMA_CHECK_CRC64);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);
}

TEST(LzmaEncoderTest, BasicEasyEncodeDecodeRoundtrip) {
  constexpr absl::string_view kInput =
      "Hello XZ encoder from test payload. Let's see if this roundtrips!";
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_easy_encoder(&enc_strm, 6, LZMA_CHECK_CRC32);
  ASSERT_EQ(ret, LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };
  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };

  VerifyRoundtrip(enc_strm, dec_strm, kInput);
}

TEST(LzmaEncoderTest, StreamEncodeDecodeRoundtrip) {
  constexpr absl::string_view kInput =
      "Hello XZ encoder from test payload. Let's see if this roundtrips!";
  lzma_options_lzma opt = {};
  ASSERT_EQ(lzma_lzma_preset(&opt, 6), false);
  lzma_filter filters[] = {{LZMA_FILTER_LZMA2, &opt},
                           {LZMA_VLI_UNKNOWN, nullptr}};
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_stream_encoder(&enc_strm, filters, LZMA_CHECK_CRC32);
  ASSERT_EQ(ret, LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };
  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };

  VerifyRoundtrip(enc_strm, dec_strm, kInput);
}

TEST(LzmaEncoderTest, InvalidActionValue) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_ret ret = lzma_easy_encoder(&strm, 6, LZMA_CHECK_CRC32);
  ASSERT_EQ(ret, LZMA_OK);

  uint8_t output[64];
  strm.next_out = output;
  strm.avail_out = sizeof(output);

  // LZMA_FULL_BARRIER is not supported by this FFI implementation.
  ret = lzma_code(&strm, LZMA_FULL_BARRIER);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  // LZMA_FULL_FLUSH is not supported by this FFI implementation.
  ret = lzma_code(&strm, LZMA_FULL_FLUSH);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  ret = lzma_code(&strm, static_cast<lzma_action>(99));
  EXPECT_EQ(ret, LZMA_PROG_ERROR);

  lzma_end(&strm);
}

TEST(LzmaEncoderTest, MtEncodeDecodeRoundtrip) {
  constexpr absl::string_view kInput =
      "Hello multithreaded XZ encoder test payload. Let's check!";
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  lzma_mt mt = {};
  mt.threads = 2;
  mt.preset = 6;
  mt.check = LZMA_CHECK_CRC32;
  lzma_ret ret = lzma_stream_encoder_mt(&enc_strm, &mt);
  ASSERT_EQ(ret, LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };
  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
  VerifyRoundtrip(enc_strm, dec_strm, kInput);
}

TEST(LzmaEncoderTest, MtEncoderUnsupportedSyncFlushDoesNotSwallowData) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_mt mt_opts = {};
  mt_opts.threads = 1;
  mt_opts.preset = 0;
  mt_opts.check = LZMA_CHECK_CRC32;
  ASSERT_EQ(lzma_stream_encoder_mt(&strm, &mt_opts), LZMA_OK);
  absl::Cleanup strm_cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> input(4096, 'A');
  std::vector<uint8_t> output(10000);
  strm.next_in = input.data();
  strm.avail_in = input.size();
  strm.next_out = output.data();
  strm.avail_out = output.size();

  // Call 1: SYNC_FLUSH (Unsupported on MT encoder)
  lzma_ret ret = lzma_code(&strm, LZMA_SYNC_FLUSH);
  EXPECT_EQ(ret, LZMA_PROG_ERROR);
  // Verify data was NOT swallowed
  EXPECT_EQ(strm.avail_in, input.size());
  EXPECT_EQ(strm.avail_out, output.size());

  // Call 2: RUN (Should recover and proceed normally)
  ret = lzma_code(&strm, LZMA_RUN);
  EXPECT_EQ(ret, LZMA_OK);

  // Call 3: FINISH
  ret = lzma_code(&strm, LZMA_FINISH);
  EXPECT_EQ(ret, LZMA_STREAM_END);

  // We should have produced some output
  EXPECT_LT(strm.avail_out, output.size());
}

TEST(LzmaEncoderTest, MtEncoderPresetCheckedUnconditionally) {
  lzma_stream strm = LZMA_STREAM_INIT;
  absl::Cleanup strm_cleanup = [&strm] { lzma_end(&strm); };
  lzma_options_lzma opt = {};
  lzma_lzma_preset(&opt, 6);
  lzma_filter filters[] = {
      {LZMA_FILTER_LZMA2, &opt},
      {LZMA_VLI_UNKNOWN, nullptr},
  };

  lzma_mt mt = {};
  mt.threads = 1;
  // Garbage preset (or EXTREME flag) which should be ignored since filters is
  // non-null.
  mt.preset = 999;
  mt.filters = filters;
  mt.check = LZMA_CHECK_CRC32;

  EXPECT_EQ(lzma_stream_encoder_mt(&strm, &mt), LZMA_OK);
}

TEST(LzmaEncoderTest, MtEncoderFullFlushInfiniteLoop) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_mt mt = {};
  mt.threads = 1;
  mt.preset = 6;
  mt.check = LZMA_CHECK_CRC32;
  ASSERT_EQ(lzma_stream_encoder_mt(&strm, &mt), LZMA_OK);
  absl::Cleanup strm_cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> input(100, 'A');
  std::vector<uint8_t> output(10000);
  strm.next_in = input.data();
  strm.avail_in = input.size();
  strm.next_out = output.data();
  strm.avail_out = output.size();

  // Run first to consume input
  EXPECT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_OK);

  // Now we ask for full flush. Liblzma states we should call it repeatedly
  // until LZMA_STREAM_END.
  lzma_ret ret;
  int attempts = 0;
  do {
    ret = lzma_code(&strm, LZMA_FULL_FLUSH);
    attempts++;
  } while (ret == LZMA_OK && attempts < 100);

  EXPECT_EQ(ret, LZMA_STREAM_END);
}

TEST(LzmaEncoderTest, MtEncoderAcceptsTimeoutMemlimitsAndReservedFields) {
  constexpr absl::string_view kInput =
      "Payload for multithreaded encoder ignored-options coverage.";
  lzma_mt mt;
  std::memset(&mt, 0xA5, sizeof(mt));
  mt.flags = 0;
  mt.threads = 1;
  mt.block_size = 0;
  mt.timeout = 300;
  mt.preset = 0;
  mt.filters = nullptr;
  mt.check = LZMA_CHECK_CRC32;
  mt.memlimit_threading = uint64_t{64} << 20;
  mt.memlimit_stop = uint64_t{64} << 20;

  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_encoder_mt(&enc_strm, &mt), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
  VerifyRoundtrip(enc_strm, dec_strm, kInput);

  lzma_stream bad_strm = LZMA_STREAM_INIT;
  mt.flags = 1;
  EXPECT_EQ(lzma_stream_encoder_mt(&bad_strm, &mt), LZMA_OPTIONS_ERROR);
  lzma_end(&bad_strm);
}

TEST(LzmaEncoderTest, MtEncoderIgnoresUninitializedReservedFields) {
  constexpr absl::string_view kInput =
      "Payload for partially-initialized lzma_mt coverage.";
  // Leave `memlimit_threading`, `memlimit_stop`, and `reserved_*` uninitialized
  // to match liblzma's documented contract.
  lzma_mt mt;
  mt.flags = 0;
  mt.threads = 1;
  mt.block_size = 0;
  mt.timeout = 100;
  mt.preset = 0;
  mt.filters = nullptr;
  mt.check = LZMA_CHECK_CRC32;

  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_encoder_mt(&enc_strm, &mt), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
  VerifyRoundtrip(enc_strm, dec_strm, kInput);

  // When `filters` is non-null, `preset` may also remain uninitialized.
  lzma_options_lzma opt = {};
  ASSERT_EQ(lzma_lzma_preset(&opt, 0), 0);
  lzma_filter filters[] = {
      {LZMA_FILTER_LZMA2, &opt},
      {LZMA_VLI_UNKNOWN, nullptr},
  };
  lzma_mt filter_mt;
  filter_mt.flags = 0;
  filter_mt.threads = 1;
  filter_mt.block_size = 0;
  filter_mt.timeout = 100;
  filter_mt.filters = filters;
  filter_mt.check = LZMA_CHECK_CRC32;
  lzma_stream filter_enc = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_encoder_mt(&filter_enc, &filter_mt), LZMA_OK);
  lzma_end(&filter_enc);
}

#ifndef USE_LZMA_C_FALLBACK
// NOTE(b/595978195): Remove this guard and test MT pre-filter roundtrips once
// upstream `lzma_rust2::XzWriterMt` applies pre-filters in worker threads.
TEST(LzmaEncoderTest, MtEncoderRejectsPreFilters) {
  lzma_options_lzma lzma2_opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&lzma2_opt, 0));

  lzma_options_delta delta_opt = {};
  delta_opt.type = LZMA_DELTA_TYPE_BYTE;
  delta_opt.dist = 4;
  lzma_options_bcj bcj_opt = {};
  bcj_opt.start_offset = 4;

  const lzma_filter delta_filters[] = {
      {LZMA_FILTER_DELTA, &delta_opt},
      {LZMA_FILTER_LZMA2, &lzma2_opt},
      {LZMA_VLI_UNKNOWN, nullptr},
  };
  const lzma_filter bcj_x86_filters[] = {
      {LZMA_FILTER_X86, nullptr},
      {LZMA_FILTER_LZMA2, &lzma2_opt},
      {LZMA_VLI_UNKNOWN, nullptr},
  };
  const lzma_filter bcj_arm64_filters[] = {
      {LZMA_FILTER_ARM64, &bcj_opt},
      {LZMA_FILTER_LZMA2, &lzma2_opt},
      {LZMA_VLI_UNKNOWN, nullptr},
  };

  struct FilterCase {
    const char* name;
    const lzma_filter* filters;
  };
  for (const FilterCase& tc : {FilterCase{"delta", delta_filters},
                               FilterCase{"bcj_x86", bcj_x86_filters},
                               FilterCase{"bcj_arm64", bcj_arm64_filters}}) {
    SCOPED_TRACE(tc.name);
    lzma_mt mt = {};
    mt.threads = 1;
    mt.filters = tc.filters;
    mt.check = LZMA_CHECK_CRC32;
    lzma_stream mt_strm = LZMA_STREAM_INIT;
    EXPECT_EQ(lzma_stream_encoder_mt(&mt_strm, &mt), LZMA_OPTIONS_ERROR);
    lzma_end(&mt_strm);
  }
}
#endif  // !USE_LZMA_C_FALLBACK

TEST(LzmaEncoderTest, MtEncoderPlainLzma2FilterRoundtrip) {
  constexpr absl::string_view kInput =
      "Payload for multithreaded encoder filter-chain validation.";
  lzma_options_lzma lzma2_opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&lzma2_opt, 0));

  const lzma_filter lzma2_only[] = {
      {LZMA_FILTER_LZMA2, &lzma2_opt},
      {LZMA_VLI_UNKNOWN, nullptr},
  };
  lzma_mt mt = {};
  mt.threads = 2;
  mt.filters = lzma2_only;
  mt.check = LZMA_CHECK_CRC32;
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_encoder_mt(&enc_strm, &mt), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
  VerifyRoundtrip(enc_strm, dec_strm, kInput);
}

TEST(LzmaDecoderTest, RawDecodeErrors) {
  lzma_stream strm = LZMA_STREAM_INIT;

  // Null filters array
  EXPECT_EQ(lzma_raw_decoder(&strm, nullptr), LZMA_PROG_ERROR);

  // Unsupported filter ID (only LZMA1/LZMA2 are supported for now)
  lzma_filter unsupported_filters[] = {{LZMA_FILTER_DELTA, nullptr},
                                       {LZMA_VLI_UNKNOWN, nullptr}};
  EXPECT_EQ(lzma_raw_decoder(&strm, unsupported_filters), LZMA_OPTIONS_ERROR);

  // LZMA1 or LZMA2 must be the last filter in the chain.
  lzma_filter non_terminal_lzma2[] = {{LZMA_FILTER_LZMA2, nullptr},
                                      {LZMA_FILTER_LZMA2, nullptr},
                                      {LZMA_VLI_UNKNOWN, nullptr}};
  EXPECT_EQ(lzma_raw_decoder(&strm, non_terminal_lzma2), LZMA_OPTIONS_ERROR);

  // Missing LZMA1 or LZMA2 filter
  lzma_filter missing_lzma[] = {{LZMA_FILTER_X86, nullptr},
                                {LZMA_VLI_UNKNOWN, nullptr}};
  EXPECT_EQ(lzma_raw_decoder(&strm, missing_lzma), LZMA_OPTIONS_ERROR);
}

TEST(LzmaDecoderTest, RawDecodeMissingBoundsCheck) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_options_lzma opt = {};
  opt.lc = 100;
  opt.lp = 100;
  opt.pb = 100;
  opt.dict_size = 1 << 20;
  lzma_filter filters[] = {
      {LZMA_FILTER_LZMA1, &opt},
      {LZMA_VLI_UNKNOWN, nullptr},
  };
  EXPECT_EQ(lzma_raw_decoder(&strm, filters), LZMA_OPTIONS_ERROR);
}

constexpr uint32_t kNiceLenMin = 2;
constexpr uint32_t kNiceLenMax = 273;
constexpr uint32_t kDictSizeMax = (1U << 30) + (1U << 29);

TEST(LzmaEncoderTest, AloneEncodeDecodeRoundtrip) {
  constexpr absl::string_view kInput =
      "Hello LZMA alone encoder test payload. Alone we encode!";
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };
  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_alone_decoder(&dec_strm, UINT64_MAX), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
  VerifyRoundtrip(enc_strm, dec_strm, kInput);
}

TEST(LzmaEncoderTest, RawEncodeDecodeRoundtrip) {
  constexpr absl::string_view kInput =
      "Hello raw LZMA2 encoder test payload. Very raw indeed.";
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  lzma_filter filters[] = {{LZMA_FILTER_LZMA2, &opt},
                           {LZMA_VLI_UNKNOWN, nullptr}};
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_raw_encoder(&enc_strm, filters), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };
  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_raw_decoder(&dec_strm, filters), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
  VerifyRoundtrip(enc_strm, dec_strm, kInput);
}

TEST(LzmaEncoderTest, RawLzma1EncodeDecodeRoundtrip) {
  constexpr absl::string_view kInput = "Hello raw LZMA1 encoder test payload.";
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  lzma_filter filters[] = {{LZMA_FILTER_LZMA1, &opt},
                           {LZMA_VLI_UNKNOWN, nullptr}};
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_raw_encoder(&enc_strm, filters), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };
  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_raw_decoder(&dec_strm, filters), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
  VerifyRoundtrip(enc_strm, dec_strm, kInput);
}

TEST(LzmaEncoderTest, RawEncoderNULLOptions) {
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_filter filters[] = {
      {LZMA_FILTER_LZMA2, nullptr},
      {LZMA_VLI_UNKNOWN, nullptr},
  };
  EXPECT_EQ(lzma_raw_encoder(&strm, filters), LZMA_PROG_ERROR);
  lzma_end(&strm);
}

TEST(LzmaEncoderTest, AloneEncoderRoundsDictSizeInHeader) {
  constexpr absl::string_view kInput = "Dictionary size rounding test payload.";
  constexpr uint32_t kUnroundedDictSize = 5000;
  // 5000 rounds up to 6144 == 2^12 + 2^11 == 0x1800, not to 8192.
  constexpr uint32_t kRoundedDictSize = 6144;

  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  opt.dict_size = kUnroundedDictSize;

  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  std::vector<uint8_t> compressed(kInitialBufferSize);
  enc_strm.next_in = reinterpret_cast<const uint8_t*>(kInput.data());
  enc_strm.avail_in = kInput.size();
  enc_strm.next_out = compressed.data();
  enc_strm.avail_out = compressed.size();
  ASSERT_EQ(lzma_code(&enc_strm, LZMA_FINISH), LZMA_STREAM_END);
  compressed.resize(compressed.size() - enc_strm.avail_out);
  ASSERT_GE(compressed.size(), 13);

  // Bytes 1..4 of the header hold dict_size in little endian.
  uint32_t header_dict_size = compressed[1] | (compressed[2] << 8) |
                              (compressed[3] << 16) | (compressed[4] << 24);
  EXPECT_EQ(header_dict_size, kRoundedDictSize);

  // The rounded header must be decodable by the alone decoder.
  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_alone_decoder(&dec_strm, UINT64_MAX), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
  VerifyBasicDecode(dec_strm, compressed, kInput);
}

TEST(LzmaEncoderTest, AloneEncoderInvalidNiceLen) {
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  lzma_stream enc_strm = LZMA_STREAM_INIT;

  opt.nice_len = 0;
  EXPECT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OPTIONS_ERROR);

  opt.nice_len = kNiceLenMin - 1;
  EXPECT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OPTIONS_ERROR);

  opt.nice_len = kNiceLenMax + 1;
  EXPECT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OPTIONS_ERROR);
}

TEST(LzmaEncoderTest, AloneEncoderInvalidDictSize) {
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  lzma_stream enc_strm = LZMA_STREAM_INIT;

  opt.dict_size = 0;
  EXPECT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OPTIONS_ERROR);

  opt.dict_size = LZMA_DICT_SIZE_MIN - 1;
  EXPECT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OPTIONS_ERROR);

  opt.dict_size = kDictSizeMax + 1;
  EXPECT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OPTIONS_ERROR);
}

TEST(LzmaEncoderTest, RawEncoderInvalidOptions) {
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  for (uint64_t filter_id : {LZMA_FILTER_LZMA1, LZMA_FILTER_LZMA2}) {
    SCOPED_TRACE(filter_id == LZMA_FILTER_LZMA1 ? "LZMA1" : "LZMA2");
    lzma_options_lzma opt = {};
    ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
    lzma_filter filters[] = {{filter_id, &opt}, {LZMA_VLI_UNKNOWN, nullptr}};

    opt.nice_len = 0;
    EXPECT_EQ(lzma_raw_encoder(&enc_strm, filters), LZMA_OPTIONS_ERROR);

    opt.nice_len = kNiceLenMin - 1;
    EXPECT_EQ(lzma_raw_encoder(&enc_strm, filters), LZMA_OPTIONS_ERROR);

    opt.nice_len = kNiceLenMax + 1;
    EXPECT_EQ(lzma_raw_encoder(&enc_strm, filters), LZMA_OPTIONS_ERROR);

    opt.nice_len = 64;

    opt.dict_size = 0;
    EXPECT_EQ(lzma_raw_encoder(&enc_strm, filters), LZMA_OPTIONS_ERROR);

    opt.dict_size = LZMA_DICT_SIZE_MIN - 1;
    EXPECT_EQ(lzma_raw_encoder(&enc_strm, filters), LZMA_OPTIONS_ERROR);

    opt.dict_size = kDictSizeMax + 1;
    EXPECT_EQ(lzma_raw_encoder(&enc_strm, filters), LZMA_OPTIONS_ERROR);
  }
}

TEST(LzmaEncoderTest, EncoderValidBoundaryOptions) {
  constexpr absl::string_view kInput =
      "Testing roundtrip with boundary options: nice_len=2, 273, "
      "dict_size=4096.";
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));

  // Minimum valid nice_len.
  {
    opt.nice_len = kNiceLenMin;
    lzma_stream enc_strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OK);
    absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };
    lzma_stream dec_strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_alone_decoder(&dec_strm, UINT64_MAX), LZMA_OK);
    absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
    VerifyRoundtrip(enc_strm, dec_strm, kInput);
  }

  // Maximum valid nice_len.
  {
    opt.nice_len = kNiceLenMax;
    lzma_stream enc_strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OK);
    absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };
    lzma_stream dec_strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_alone_decoder(&dec_strm, UINT64_MAX), LZMA_OK);
    absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
    VerifyRoundtrip(enc_strm, dec_strm, kInput);
  }

  // Minimum valid dict_size.
  {
    opt.nice_len = 64;
    opt.dict_size = LZMA_DICT_SIZE_MIN;
    lzma_stream enc_strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OK);
    absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };
    lzma_stream dec_strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_alone_decoder(&dec_strm, UINT64_MAX), LZMA_OK);
    absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
    VerifyRoundtrip(enc_strm, dec_strm, kInput);
  }

  // Raw encoders with boundary options.
  for (uint64_t filter_id : {LZMA_FILTER_LZMA1, LZMA_FILTER_LZMA2}) {
    SCOPED_TRACE(filter_id == LZMA_FILTER_LZMA1 ? "LZMA1" : "LZMA2");
    opt.nice_len = kNiceLenMin;
    opt.dict_size = LZMA_DICT_SIZE_DEFAULT;
    lzma_filter filters[] = {{filter_id, &opt}, {LZMA_VLI_UNKNOWN, nullptr}};

    lzma_stream enc_strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_raw_encoder(&enc_strm, filters), LZMA_OK);
    absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };
    lzma_stream dec_strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_raw_decoder(&dec_strm, filters), LZMA_OK);
    absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };
    VerifyRoundtrip(enc_strm, dec_strm, kInput);
  }
}

TEST(LzmaEncoderTest, AloneEncoderUnsupportedActions) {
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_alone_encoder(&strm, &opt), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> input(100, 'A');
  std::vector<uint8_t> output(1000);
  strm.next_in = input.data();
  strm.avail_in = input.size();
  strm.next_out = output.data();
  strm.avail_out = output.size();

  // alone_encoder only supports LZMA_RUN and LZMA_FINISH.
  EXPECT_EQ(lzma_code(&strm, LZMA_SYNC_FLUSH), LZMA_PROG_ERROR);
  EXPECT_EQ(lzma_code(&strm, LZMA_FULL_FLUSH), LZMA_PROG_ERROR);
  EXPECT_EQ(lzma_code(&strm, LZMA_FULL_BARRIER), LZMA_PROG_ERROR);

  // Recovery with RUN and FINISH should succeed.
  EXPECT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_OK);
  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);
}

TEST(LzmaEncoderTest, RawEncoderRejectsFullFlushAndBarrier) {
  for (uint64_t filter_id : {LZMA_FILTER_LZMA1, LZMA_FILTER_LZMA2}) {
    lzma_options_lzma opt = {};
    ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
    lzma_filter filters[] = {{filter_id, &opt}, {LZMA_VLI_UNKNOWN, nullptr}};
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_raw_encoder(&strm, filters), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

    std::vector<uint8_t> input(100, 'A');
    std::vector<uint8_t> output(1000);
    strm.next_in = input.data();
    strm.avail_in = input.size();
    strm.next_out = output.data();
    strm.avail_out = output.size();

    // raw_encoder advertises RUN, SYNC_FLUSH, and FINISH, but NOT FULL_FLUSH or
    // FULL_BARRIER. Unadvertised actions are rejected before the coder runs, so
    // they leave the stream usable.
    EXPECT_EQ(lzma_code(&strm, LZMA_FULL_FLUSH), LZMA_PROG_ERROR);
    EXPECT_EQ(lzma_code(&strm, LZMA_FULL_BARRIER), LZMA_PROG_ERROR);
    EXPECT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_OK);
  }
}

TEST(LzmaEncoderTest, RawLzma1EncoderRejectsSyncFlush) {
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  lzma_filter filters[] = {{LZMA_FILTER_LZMA1, &opt},
                           {LZMA_VLI_UNKNOWN, nullptr}};
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_raw_encoder(&strm, filters), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> input(100, 'A');
  std::vector<uint8_t> output(1000);
  strm.next_in = input.data();
  strm.avail_in = input.size();
  strm.next_out = output.data();
  strm.avail_out = output.size();

  EXPECT_EQ(lzma_code(&strm, LZMA_SYNC_FLUSH), LZMA_OPTIONS_ERROR);

  // The error is fatal: coding cannot be continued with any action.
  EXPECT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_PROG_ERROR);
  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_PROG_ERROR);
}

TEST(LzmaDecoderTest, AloneDecoderUnsupportedActions) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_alone_decoder(&strm, UINT64_MAX), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> input(100, 0);
  std::vector<uint8_t> output(1000);
  strm.next_in = input.data();
  strm.avail_in = input.size();
  strm.next_out = output.data();
  strm.avail_out = output.size();

  // alone_decoder only supports LZMA_RUN and LZMA_FINISH.
  EXPECT_EQ(lzma_code(&strm, LZMA_SYNC_FLUSH), LZMA_PROG_ERROR);
  EXPECT_EQ(lzma_code(&strm, LZMA_FULL_FLUSH), LZMA_PROG_ERROR);
  EXPECT_EQ(lzma_code(&strm, LZMA_FULL_BARRIER), LZMA_PROG_ERROR);
}

// `.lz` support is opt-in. Only builds with lzip support enabled define
// LZMA_TEST_LZIP and can reference the lzip entry points; the default build
// must not.
#ifdef LZMA_TEST_LZIP

TEST(LzmaEncoderTest, LzipEncodeDecodeRoundtrip) {
  constexpr absl::string_view kInput =
      "Hello Lzip encoder from test. Let's see if this roundtrips!";
  const uint64_t preset = 6;
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup_enc = [&enc_strm] { lzma_end(&enc_strm); };
  lzma_ret ret = lzma_lzip_encoder(&enc_strm, preset);
  ASSERT_EQ(ret, LZMA_OK);
  lzma_stream dec_strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup_dec = [&dec_strm] { lzma_end(&dec_strm); };
  ASSERT_EQ(lzma_lzip_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
  VerifyRoundtrip(enc_strm, dec_strm, kInput);
}

std::vector<uint8_t> LzipCompress(absl::string_view input) {
  lzma_stream strm = LZMA_STREAM_INIT;
  EXPECT_EQ(lzma_lzip_encoder(&strm, 6), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  std::vector<uint8_t> compressed(kInitialBufferSize);
  strm.next_in = reinterpret_cast<const uint8_t*>(input.data());
  strm.avail_in = input.size();
  strm.next_out = compressed.data();
  strm.avail_out = compressed.size();
  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);
  compressed.resize(compressed.size() - strm.avail_out);
  return compressed;
}

TEST(LzmaDecoderTest, LzipDecoderKeepsTrailingData) {
  constexpr absl::string_view kInput = "Hello Lzip decoder from test.";
  constexpr absl::string_view kTrailing = "trailing non-.lz data";
  std::vector<uint8_t> compressed = LzipCompress(kInput);
  const size_t member_size = compressed.size();
  compressed.insert(compressed.end(), kTrailing.begin(), kTrailing.end());

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_lzip_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = compressed.data();
  strm.avail_in = compressed.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();
  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);

  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(out_buf.data()),
                              out_buf.size() - strm.avail_out),
            kInput);
  // The trailing data belongs to the caller, not to the .lz member.
  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(strm.next_in),
                              strm.avail_in),
            kTrailing);
  EXPECT_EQ(strm.total_in, member_size);
}

TEST(LzmaDecoderTest, LzipDecoderRejectsUnsupportedVersion) {
  std::vector<uint8_t> compressed = LzipCompress("Hello Lzip decoder.");
  ASSERT_GE(compressed.size(), 6u);
  compressed[4] = 2;  // Byte 4 of the member header is the .lz format version.

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_lzip_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = compressed.data();
  strm.avail_in = compressed.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_OPTIONS_ERROR);
}

// Rewrites a `.lz` format version 1 member as the equivalent version 0 member.
// Per liblzma's lzip_decoder.c the only difference between the two formats is
// that the version 0 footer has no Member size field.
std::vector<uint8_t> LzipV1MemberToV0(std::vector<uint8_t> member) {
  constexpr size_t kVersionOffset = 4;
  constexpr size_t kMemberSizeFieldSize = 8;
  EXPECT_GT(member.size(), kVersionOffset + kMemberSizeFieldSize);
  EXPECT_EQ(member[kVersionOffset], 1);
  member[kVersionOffset] = 0;
  member.resize(member.size() - kMemberSizeFieldSize);
  return member;
}

// NOTE(b/562256728): liblzma decodes both `.lz` version 0 and unextended
// version 1, while `lzma_rust2::LzipStream` only accepts version 1. Enable this
// test once the upstream crate supports version 0.
TEST(LzmaDecoderTest, DISABLED_LzipDecoderAcceptsFormatVersion0) {
  constexpr absl::string_view kInput = "Hello .lz version 0 decoder.";
  const std::vector<uint8_t> compressed =
      LzipV1MemberToV0(LzipCompress(kInput));

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_lzip_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = compressed.data();
  strm.avail_in = compressed.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);
  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(out_buf.data()),
                              out_buf.size() - strm.avail_out),
            kInput);
}

TEST(LzmaDecoderTest, LzipDecoderStopsAfterFirstMember) {
  constexpr absl::string_view kFirst = "First .lz member.";
  constexpr absl::string_view kSecond = "Second .lz member.";
  std::vector<uint8_t> compressed = LzipCompress(kFirst);
  const size_t first_member_size = compressed.size();
  const std::vector<uint8_t> second_member = LzipCompress(kSecond);
  compressed.insert(compressed.end(), second_member.begin(),
                    second_member.end());

  lzma_stream strm = LZMA_STREAM_INIT;
  // Without LZMA_CONCATENATED only the first member may be decoded.
  ASSERT_EQ(lzma_lzip_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = compressed.data();
  strm.avail_in = compressed.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);
  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(out_buf.data()),
                              out_buf.size() - strm.avail_out),
            kFirst);
  // The second member stays untouched and belongs to the caller.
  EXPECT_EQ(strm.total_in, first_member_size);
  EXPECT_EQ(strm.avail_in, second_member.size());
}

TEST(LzmaDecoderTest, LzipDecoderCheckIsCrc32) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_lzip_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  EXPECT_EQ(lzma_get_check(&strm), LZMA_CHECK_CRC32);
}

// With lzip compiled in, the auto decoder probes for the .lz magic byte.
TEST(LzmaDecoderTest, AutoDecodeLzipRoundtrip) {
  constexpr absl::string_view kInput = "Hello auto decoder, this is a .lz.";
  std::vector<uint8_t> compressed = LzipCompress(kInput);

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = compressed.data();
  strm.avail_in = compressed.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);
  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(out_buf.data()),
                              out_buf.size() - strm.avail_out),
            kInput);
  EXPECT_EQ(lzma_get_check(&strm), LZMA_CHECK_CRC32);
}

#else  // LZMA_TEST_LZIP

constexpr uint8_t kLzipCompressed[] = {
    0x4C, 0x5A, 0x49, 0x50, 0x01, 0x17, 0x00, 0x24, 0x19, 0x49, 0x98, 0x6F,
    0x10, 0x14, 0x48, 0xFF, 0x64, 0x5A, 0xD4, 0x0A, 0xD5, 0x35, 0x88, 0x70,
    0xD7, 0xE6, 0x0A, 0x9B, 0x00, 0x19, 0xF6, 0x3E, 0xB1, 0x7E, 0xCB, 0x8D,
    0xCC, 0x91, 0xF5, 0x8C, 0xA6, 0x53, 0x46, 0xFF, 0xFF, 0x9C, 0xCA, 0x40,
    0x00, 0x00, 0xBF, 0x70, 0xEF, 0x22, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x45, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

TEST(LzmaDecoderTest, AutoDecodeRejectsLzipWhenLzipIsNotCompiledIn) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  uint8_t out_buf[kInitialBufferSize];
  strm.next_in = kLzipCompressed;
  strm.avail_in = sizeof(kLzipCompressed);
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);

  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_FORMAT_ERROR);
  EXPECT_EQ(strm.total_in, 0);
  EXPECT_EQ(strm.total_out, 0);
  EXPECT_EQ(strm.avail_out, sizeof(out_buf));
}

#endif  // LZMA_TEST_LZIP

TEST(LzmaDecoderTest, AutoDecodeXzRoundtrip) {
  constexpr absl::string_view kInput =
      "Hello XZ auto decoder test. Will it detect 0xFD?";
  const uint64_t preset = 6;
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_easy_encoder(&enc_strm, preset, LZMA_CHECK_CRC32), LZMA_OK);

  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };

  VerifyRoundtrip(enc_strm, dec_strm, kInput);

  EXPECT_EQ(lzma_get_check(&dec_strm), LZMA_CHECK_CRC32);
}

TEST(LzmaDecoderTest, AutoDecodeAloneRoundtrip) {
  constexpr absl::string_view kInput =
      "Hello LZMA alone auto decoder test. Will it fall back?";
  const uint64_t preset = 6;

  lzma_options_lzma opt = {};
  lzma_lzma_preset(&opt, preset);

  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OK);

  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };

  VerifyRoundtrip(enc_strm, dec_strm, kInput);

  // The .lzma format carries no integrity check.
  EXPECT_EQ(lzma_get_check(&dec_strm), LZMA_CHECK_NONE);
}

TEST(LzmaDecoderTest, AutoDecodeRejectsUnsupportedFlags) {
  lzma_stream strm = LZMA_STREAM_INIT;
  EXPECT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0xFFFFFFFF),
            LZMA_OPTIONS_ERROR);
}

TEST(LzmaDecoderTest, AutoDecodeGetCheckBeforeDecode) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  EXPECT_EQ(lzma_get_check(&strm), LZMA_CHECK_NONE);
}

TEST(LzmaDecoderTest, AutoDecodeXzSmallMemLimit) {
  lzma_stream strm = LZMA_STREAM_INIT;
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  ASSERT_EQ(lzma_auto_decoder(&strm, 1023, 0), LZMA_OK);

  strm.next_in = kXzCompressed;
  strm.avail_in = sizeof(kXzCompressed);
  uint8_t out_buf[kInitialBufferSize];
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);

  EXPECT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_MEMLIMIT_ERROR);
}

TEST(LzmaDecoderTest, MemLimitErrorIsNotFatal) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, 1023, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  uint8_t out_buf[kInitialBufferSize];
  strm.next_in = kXzCompressed;
  strm.avail_in = sizeof(kXzCompressed);
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);

  ASSERT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_MEMLIMIT_ERROR);
  // The stream header and the block header have been consumed by now.
  EXPECT_GT(strm.total_in, 0);
  // The error repeats instead of degrading into LZMA_PROG_ERROR.
  EXPECT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_MEMLIMIT_ERROR);
}

TEST(LzmaDecoderTest, MemLimitSetBelowUsageIsRejected) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, 1023, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  uint8_t out_buf[kInitialBufferSize];
  strm.next_in = kXzCompressed;
  strm.avail_in = sizeof(kXzCompressed);
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);
  ASSERT_EQ(lzma_code(&strm, LZMA_RUN), LZMA_MEMLIMIT_ERROR);

  EXPECT_EQ(lzma_memlimit_set(&strm, lzma_memusage(&strm) - 1),
            LZMA_MEMLIMIT_ERROR);
}

TEST(LzmaDecoderTest, MemLimitSetZeroIsRejected) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  EXPECT_EQ(lzma_memlimit_set(&strm, 0), LZMA_MEMLIMIT_ERROR);
  VerifyBasicDecode(strm, kXzCompressed, kExpected);
}

TEST(LzmaDecoderTest, MemLimitSetLetsDecodingContinue) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, 1023, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  uint8_t out_buf[kInitialBufferSize];
  strm.next_in = kXzCompressed;
  strm.avail_in = sizeof(kXzCompressed);
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);
  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_MEMLIMIT_ERROR);

  const uint64_t needed = lzma_memusage(&strm);
  ASSERT_EQ(lzma_memlimit_set(&strm, needed), LZMA_OK);

  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);
  EXPECT_EQ(strm.avail_in, 0);
  EXPECT_EQ(
      absl::string_view(reinterpret_cast<const char*>(out_buf), strm.total_out),
      kExpected);
}

TEST(LzmaDecoderTest, AutoDecodeAloneTellNoCheck) {
  constexpr absl::string_view kInput = "Test payload for alone tell no check";
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  lzma_options_lzma opt = {};
  lzma_lzma_preset(&opt, 6);
  ASSERT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  std::vector<uint8_t> compressed(kInitialBufferSize);
  enc_strm.next_in = reinterpret_cast<const uint8_t*>(kInput.data());
  enc_strm.avail_in = kInput.size();
  enc_strm.next_out = compressed.data();
  enc_strm.avail_out = compressed.size();
  ASSERT_EQ(lzma_code(&enc_strm, LZMA_FINISH), LZMA_STREAM_END);
  compressed.resize(compressed.size() - enc_strm.avail_out);

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&dec_strm, UINT64_MAX, LZMA_TELL_NO_CHECK),
            LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };

  std::vector<uint8_t> decompressed(kInitialBufferSize);
  dec_strm.next_in = compressed.data();
  dec_strm.avail_in = compressed.size();
  dec_strm.next_out = decompressed.data();
  dec_strm.avail_out = decompressed.size();

  EXPECT_EQ(lzma_code(&dec_strm, LZMA_RUN), LZMA_NO_CHECK);
  EXPECT_EQ(lzma_get_check(&dec_strm), LZMA_CHECK_NONE);

  EXPECT_EQ(lzma_code(&dec_strm, LZMA_FINISH), LZMA_STREAM_END);
  decompressed.resize(decompressed.size() - dec_strm.avail_out);
  EXPECT_EQ(
      absl::string_view(reinterpret_cast<const char*>(decompressed.data()),
                        decompressed.size()),
      kInput);
}

TEST(LzmaDecoderTest, AutoDecodeAloneTellAnyCheck) {
  constexpr absl::string_view kInput = "Test payload for alone tell any check";
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  lzma_options_lzma opt = {};
  lzma_lzma_preset(&opt, 6);
  ASSERT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  std::vector<uint8_t> compressed(kInitialBufferSize);
  enc_strm.next_in = reinterpret_cast<const uint8_t*>(kInput.data());
  enc_strm.avail_in = kInput.size();
  enc_strm.next_out = compressed.data();
  enc_strm.avail_out = compressed.size();
  ASSERT_EQ(lzma_code(&enc_strm, LZMA_FINISH), LZMA_STREAM_END);
  compressed.resize(compressed.size() - enc_strm.avail_out);

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&dec_strm, UINT64_MAX, LZMA_TELL_ANY_CHECK),
            LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };

  std::vector<uint8_t> decompressed(kInitialBufferSize);
  dec_strm.next_in = compressed.data();
  dec_strm.avail_in = compressed.size();
  dec_strm.next_out = decompressed.data();
  dec_strm.avail_out = decompressed.size();

  EXPECT_EQ(lzma_code(&dec_strm, LZMA_RUN), LZMA_GET_CHECK);
  EXPECT_EQ(lzma_get_check(&dec_strm), LZMA_CHECK_NONE);

  EXPECT_EQ(lzma_code(&dec_strm, LZMA_FINISH), LZMA_STREAM_END);
  decompressed.resize(decompressed.size() - dec_strm.avail_out);
  EXPECT_EQ(
      absl::string_view(reinterpret_cast<const char*>(decompressed.data()),
                        decompressed.size()),
      kInput);
}

TEST(LzmaDecoderTest, AutoDecodeXzTellNoCheck) {
  constexpr absl::string_view kInput = "Test payload for xz tell no check";
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_easy_encoder(&enc_strm, 6, LZMA_CHECK_NONE), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  std::vector<uint8_t> compressed(kInitialBufferSize);
  enc_strm.next_in = reinterpret_cast<const uint8_t*>(kInput.data());
  enc_strm.avail_in = kInput.size();
  enc_strm.next_out = compressed.data();
  enc_strm.avail_out = compressed.size();
  ASSERT_EQ(lzma_code(&enc_strm, LZMA_FINISH), LZMA_STREAM_END);
  compressed.resize(compressed.size() - enc_strm.avail_out);

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&dec_strm, UINT64_MAX, LZMA_TELL_NO_CHECK),
            LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };

  std::vector<uint8_t> decompressed(kInitialBufferSize);
  dec_strm.next_in = compressed.data();
  dec_strm.avail_in = compressed.size();
  dec_strm.next_out = decompressed.data();
  dec_strm.avail_out = decompressed.size();

  EXPECT_EQ(lzma_code(&dec_strm, LZMA_RUN), LZMA_NO_CHECK);
  EXPECT_EQ(lzma_get_check(&dec_strm), LZMA_CHECK_NONE);

  EXPECT_EQ(lzma_code(&dec_strm, LZMA_FINISH), LZMA_STREAM_END);
  decompressed.resize(decompressed.size() - dec_strm.avail_out);
  EXPECT_EQ(
      absl::string_view(reinterpret_cast<const char*>(decompressed.data()),
                        decompressed.size()),
      kInput);
}

TEST(LzmaDecoderTest, AutoDecodeXzTellAnyCheck) {
  constexpr absl::string_view kInput = "Test payload for xz tell any check";
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_easy_encoder(&enc_strm, 6, LZMA_CHECK_CRC32), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  std::vector<uint8_t> compressed(kInitialBufferSize);
  enc_strm.next_in = reinterpret_cast<const uint8_t*>(kInput.data());
  enc_strm.avail_in = kInput.size();
  enc_strm.next_out = compressed.data();
  enc_strm.avail_out = compressed.size();
  ASSERT_EQ(lzma_code(&enc_strm, LZMA_FINISH), LZMA_STREAM_END);
  compressed.resize(compressed.size() - enc_strm.avail_out);

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&dec_strm, UINT64_MAX, LZMA_TELL_ANY_CHECK),
            LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };

  std::vector<uint8_t> decompressed(kInitialBufferSize);
  dec_strm.next_in = compressed.data();
  dec_strm.avail_in = compressed.size();
  dec_strm.next_out = decompressed.data();
  dec_strm.avail_out = decompressed.size();

  EXPECT_EQ(lzma_code(&dec_strm, LZMA_RUN), LZMA_GET_CHECK);
  EXPECT_EQ(lzma_get_check(&dec_strm), LZMA_CHECK_CRC32);

  EXPECT_EQ(lzma_code(&dec_strm, LZMA_FINISH), LZMA_STREAM_END);
  decompressed.resize(decompressed.size() - dec_strm.avail_out);
  EXPECT_EQ(
      absl::string_view(reinterpret_cast<const char*>(decompressed.data()),
                        decompressed.size()),
      kInput);
}

TEST(LzmaDecoderTest, AutoDecodeXzTellNoCheckSilentForChecked) {
  constexpr absl::string_view kInput = "Test payload for silent tell no check";
  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_easy_encoder(&enc_strm, 6, LZMA_CHECK_CRC64), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  std::vector<uint8_t> compressed(kInitialBufferSize);
  enc_strm.next_in = reinterpret_cast<const uint8_t*>(kInput.data());
  enc_strm.avail_in = kInput.size();
  enc_strm.next_out = compressed.data();
  enc_strm.avail_out = compressed.size();
  ASSERT_EQ(lzma_code(&enc_strm, LZMA_FINISH), LZMA_STREAM_END);
  compressed.resize(compressed.size() - enc_strm.avail_out);

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&dec_strm, UINT64_MAX, LZMA_TELL_NO_CHECK),
            LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };

  std::vector<uint8_t> decompressed(kInitialBufferSize);
  dec_strm.next_in = compressed.data();
  dec_strm.avail_in = compressed.size();
  dec_strm.next_out = decompressed.data();
  dec_strm.avail_out = decompressed.size();

  // Checked stream does not trigger LZMA_NO_CHECK; finishes in single step.
  EXPECT_EQ(lzma_code(&dec_strm, LZMA_FINISH), LZMA_STREAM_END);
  EXPECT_EQ(lzma_get_check(&dec_strm), LZMA_CHECK_CRC64);
  decompressed.resize(decompressed.size() - dec_strm.avail_out);
  EXPECT_EQ(
      absl::string_view(reinterpret_cast<const char*>(decompressed.data()),
                        decompressed.size()),
      kInput);
}

// Returns `input` compressed as a standalone `.xz` stream using `check`.
std::vector<uint8_t> XzCompress(absl::string_view input, lzma_check check) {
  lzma_stream strm = LZMA_STREAM_INIT;
  EXPECT_EQ(lzma_easy_encoder(&strm, 6, check), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  std::vector<uint8_t> compressed(kInitialBufferSize);
  strm.next_in = reinterpret_cast<const uint8_t*>(input.data());
  strm.avail_in = input.size();
  strm.next_out = compressed.data();
  strm.avail_out = compressed.size();
  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);
  compressed.resize(compressed.size() - strm.avail_out);
  return compressed;
}

TEST(LzmaDecoderTest, ConcatenatedTellNoCheckReportsEveryStream) {
  constexpr absl::string_view kFirst = "First xz stream, no check.";
  constexpr absl::string_view kSecond = "Second xz stream, no check.";
  std::vector<uint8_t> compressed = XzCompress(kFirst, LZMA_CHECK_NONE);
  const std::vector<uint8_t> second = XzCompress(kSecond, LZMA_CHECK_NONE);
  compressed.insert(compressed.end(), second.begin(), second.end());

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX,
                                LZMA_TELL_NO_CHECK | LZMA_CONCATENATED),
            LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = compressed.data();
  strm.avail_in = compressed.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  int no_check_count = 0;
  lzma_ret ret = LZMA_OK;
  // Bounded so that a decoder that never finishes fails instead of hanging.
  for (int i = 0; i < 16 && (ret == LZMA_OK || ret == LZMA_NO_CHECK); ++i) {
    ret = lzma_code(&strm, LZMA_FINISH);
    if (ret == LZMA_NO_CHECK) ++no_check_count;
  }
  EXPECT_EQ(ret, LZMA_STREAM_END);
  // One LZMA_NO_CHECK per concatenated stream.
  EXPECT_EQ(no_check_count, 2);
  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(out_buf.data()),
                              out_buf.size() - strm.avail_out),
            std::string(kFirst) + std::string(kSecond));
}

// With LZMA_TELL_ANY_CHECK, every stream header is reported with
// LZMA_GET_CHECK, whatever its check type, and lzma_get_check answers for the
// stream that just started.
TEST(LzmaDecoderTest, ConcatenatedTellAnyCheckReportsEveryStream) {
  constexpr absl::string_view kFirst = "First xz stream, crc32.";
  constexpr absl::string_view kSecond = "Second xz stream, no check.";
  constexpr absl::string_view kThird = "Third xz stream, crc64.";
  std::vector<uint8_t> compressed = XzCompress(kFirst, LZMA_CHECK_CRC32);
  const std::vector<uint8_t> second = XzCompress(kSecond, LZMA_CHECK_NONE);
  const std::vector<uint8_t> third = XzCompress(kThird, LZMA_CHECK_CRC64);
  compressed.insert(compressed.end(), second.begin(), second.end());
  compressed.insert(compressed.end(), third.begin(), third.end());

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX,
                                LZMA_TELL_ANY_CHECK | LZMA_CONCATENATED),
            LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = compressed.data();
  strm.avail_in = compressed.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  std::vector<std::pair<lzma_ret, lzma_check>> reports;
  lzma_ret ret = LZMA_OK;
  // Bounded so that a decoder that never finishes fails instead of hanging.
  for (int i = 0; i < 16 && ret != LZMA_STREAM_END; ++i) {
    ret = lzma_code(&strm, LZMA_FINISH);
    if (ret == LZMA_NO_CHECK || ret == LZMA_GET_CHECK) {
      reports.emplace_back(ret, lzma_get_check(&strm));
    }
  }
  ASSERT_EQ(ret, LZMA_STREAM_END);
  const std::vector<std::pair<lzma_ret, lzma_check>> expected_reports = {
      {LZMA_GET_CHECK, LZMA_CHECK_CRC32},
      {LZMA_GET_CHECK, LZMA_CHECK_NONE},
      {LZMA_GET_CHECK, LZMA_CHECK_CRC64},
  };
  EXPECT_EQ(reports, expected_reports);
  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(out_buf.data()),
                              out_buf.size() - strm.avail_out),
            std::string(kFirst) + std::string(kSecond) + std::string(kThird));
}

TEST(LzmaDecoderTest, ConcatenatedTellNoCheckSkipsCheckedStreams) {
  constexpr absl::string_view kFirst = "First xz stream, crc32.";
  constexpr absl::string_view kSecond = "Second xz stream, no check.";
  constexpr absl::string_view kThird = "Third xz stream, crc64.";
  std::vector<uint8_t> compressed = XzCompress(kFirst, LZMA_CHECK_CRC32);
  const std::vector<uint8_t> second = XzCompress(kSecond, LZMA_CHECK_NONE);
  const std::vector<uint8_t> third = XzCompress(kThird, LZMA_CHECK_CRC64);
  compressed.insert(compressed.end(), second.begin(), second.end());
  compressed.insert(compressed.end(), third.begin(), third.end());

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX,
                                LZMA_TELL_NO_CHECK | LZMA_CONCATENATED),
            LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = compressed.data();
  strm.avail_in = compressed.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_NO_CHECK);
  EXPECT_EQ(lzma_get_check(&strm), LZMA_CHECK_NONE);
  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);
  EXPECT_EQ(lzma_get_check(&strm), LZMA_CHECK_CRC64);
  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(out_buf.data()),
                              out_buf.size() - strm.avail_out),
            std::string(kFirst) + std::string(kSecond) + std::string(kThird));
}

TEST(LzmaDecoderTest,
     TruncatedCheckedHeaderWithTellNoCheckReturnsBufErrorOnFinish) {
  constexpr size_t kXzStreamHeaderSize = 12;
  std::vector<uint8_t> truncated = XzCompress("payload", LZMA_CHECK_CRC32);
  truncated.resize(kXzStreamHeaderSize);

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX,
                                LZMA_TELL_NO_CHECK | LZMA_CONCATENATED),
            LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = truncated.data();
  strm.avail_in = truncated.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  // Call 1 consumes all 12 header bytes and makes progress -> LZMA_OK.
  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_OK);
  EXPECT_EQ(strm.avail_in, 0u);
  // Call 2 makes zero progress (strike 1) -> LZMA_OK.
  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_OK);
  // Call 3 makes zero progress again (strike 2) -> LZMA_BUF_ERROR.
  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_BUF_ERROR);
}

TEST(LzmaDecoderTest,
     TruncatedAfterBlockHeaderSizeWithTellNoCheckConsumesAllInput) {
  constexpr size_t kXzStreamHeaderSize = 12;
  constexpr size_t kXzBlockHeaderSizeFieldBytes = 1;
  std::vector<uint8_t> truncated = XzCompress("payload", LZMA_CHECK_CRC32);
  truncated.resize(kXzStreamHeaderSize + kXzBlockHeaderSizeFieldBytes);

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX,
                                LZMA_TELL_NO_CHECK | LZMA_CONCATENATED),
            LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> out_buf(kInitialBufferSize);
  strm.next_in = truncated.data();
  strm.avail_in = truncated.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();

  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_OK);
  EXPECT_EQ(strm.avail_in, 0u);
  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_OK);
  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_BUF_ERROR);
}

TEST(LzmaDecoderTest, AutoDecodeAloneConcatenatedRejectsTrailingGarbage) {
  // A short tail is the interesting case: the LZMA1 decoder reads ahead by up
  // to 40 bytes, so these bytes are already absorbed when the stream ends.
  constexpr size_t kGarbageSizes[] = {4, 100};
  for (size_t garbage_size : kGarbageSizes) {
    SCOPED_TRACE(garbage_size);
    std::vector<uint8_t> input(kAloneCompressed,
                               kAloneCompressed + sizeof(kAloneCompressed));
    input.insert(input.end(), garbage_size, 0xAB);

    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, LZMA_CONCATENATED), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

    std::vector<uint8_t> out_buf(kInitialBufferSize);
    strm.next_in = input.data();
    strm.avail_in = input.size();
    strm.next_out = out_buf.data();
    strm.avail_out = out_buf.size();

    EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_DATA_ERROR);
  }
}

// Feeds `input` to `strm` in `chunk_size`-byte calls (0 means all at once)
// until `lzma_code` returns something other than `LZMA_OK`, discarding the
// output.
lzma_ret Decode(lzma_stream& strm, absl::Span<const uint8_t> input,
                size_t chunk_size = 0) {
  if (chunk_size == 0) chunk_size = input.size();
  std::vector<uint8_t> out_buf(kInitialBufferSize);
  lzma_ret ret = LZMA_OK;
  size_t pos = 0;
  while (ret == LZMA_OK) {
    const size_t n = std::min(chunk_size, input.size() - pos);
    strm.next_in = input.data() + pos;
    strm.avail_in = n;
    strm.next_out = out_buf.data();
    strm.avail_out = out_buf.size();
    ret = lzma_code(&strm, pos + n == input.size() ? LZMA_FINISH : LZMA_RUN);
    pos += n - strm.avail_in;
  }
  return ret;
}

// `kXzCompressed` with its leading 0xFD zeroed: the auto decoder takes it for
// `.lzma`, with "7zXZ" (0x5A587A37, i.e. 1.41 GiB) as the dictionary size.
std::vector<uint8_t> XzWithCorruptedMagic() {
  std::vector<uint8_t> input(std::begin(kXzCompressed),
                             std::end(kXzCompressed));
  input[0] = 0;
  return input;
}

// Enough for the 8 MiB dictionary of `kXzCompressed`, far below the 1.41 GiB
// one `XzWithCorruptedMagic()` claims.
constexpr uint64_t kSmallMemlimit = 64 << 20;

TEST(LzmaDecoderTest, AutoDecodeRejectsCorruptedXzMagicAsFormatError) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, kSmallMemlimit, LZMA_CONCATENATED),
            LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  EXPECT_EQ(Decode(strm, XzWithCorruptedMagic()), LZMA_FORMAT_ERROR);
  EXPECT_EQ(strm.total_in, 0);
  EXPECT_EQ(strm.total_out, 0);
}

TEST(LzmaDecoderTest, AutoDecodeRejectsCorruptedXzMagicWithoutMemlimit) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, LZMA_CONCATENATED), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  EXPECT_EQ(Decode(strm, XzWithCorruptedMagic()), LZMA_FORMAT_ERROR);
  EXPECT_EQ(strm.total_in, 0);
  EXPECT_EQ(strm.total_out, 0);
}

TEST(LzmaDecoderTest, AutoDecodeRejectsCorruptedXzMagicByteByByte) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, kSmallMemlimit, LZMA_CONCATENATED),
            LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  // The last dictionary size byte is the one rejected.
  EXPECT_EQ(Decode(strm, XzWithCorruptedMagic(), /*chunk_size=*/1),
            LZMA_FORMAT_ERROR);
  EXPECT_EQ(strm.total_in, 4);
  EXPECT_EQ(strm.total_out, 0);
}

TEST(LzmaDecoderTest, AutoDecodeAloneWithHeaderAsFirstChunk) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  EXPECT_EQ(Decode(strm, kAloneCompressed, /*chunk_size=*/13), LZMA_STREAM_END);
  EXPECT_EQ(strm.total_out, kExpected.size());
}

TEST(LzmaDecoderTest, AutoDecodeRejectsSingleByteCorruption) {
  for (size_t i = 0; i < sizeof(kXzCompressed); ++i) {
    const uint8_t original = kXzCompressed[i];
    for (const uint8_t replacement :
         {static_cast<uint8_t>(original ^ 0x01),
          static_cast<uint8_t>(original ^ 0x80), uint8_t{0}}) {
      if (replacement == original) continue;
      SCOPED_TRACE(absl::StrFormat("byte %d: 0x%02x -> 0x%02x", i, original,
                                   replacement));
      std::vector<uint8_t> input(std::begin(kXzCompressed),
                                 std::end(kXzCompressed));
      input[i] = replacement;

      lzma_stream strm = LZMA_STREAM_INIT;
      ASSERT_EQ(lzma_auto_decoder(&strm, kSmallMemlimit, LZMA_CONCATENATED),
                LZMA_OK);
      absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

      EXPECT_THAT(Decode(strm, input),
                  AnyOf(LZMA_FORMAT_ERROR, LZMA_DATA_ERROR, LZMA_OPTIONS_ERROR,
                        LZMA_BUF_ERROR));
    }
  }
}

// Returns the 13-byte `.lzma` header for the given fields.
std::vector<uint8_t> LzmaHeader(uint8_t props, uint32_t dict_size,
                                uint64_t uncompressed_size) {
  std::vector<uint8_t> header(13);
  header[0] = props;
  for (int i = 0; i < 4; ++i) {
    header[1 + i] = static_cast<uint8_t>(dict_size >> (8 * i));
  }
  for (int i = 0; i < 8; ++i) {
    header[5 + i] = static_cast<uint8_t>(uncompressed_size >> (8 * i));
  }
  return header;
}

// Encodes `input` into a `.lzma` stream with `lzma_alone_encoder(opt)`.
std::vector<uint8_t> AloneEncode(absl::string_view input,
                                 const lzma_options_lzma& opt) {
  lzma_stream strm = LZMA_STREAM_INIT;
  EXPECT_EQ(lzma_alone_encoder(&strm, &opt), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> compressed(kInitialBufferSize + input.size());
  strm.next_in = reinterpret_cast<const uint8_t*>(input.data());
  strm.avail_in = input.size();
  strm.next_out = compressed.data();
  strm.avail_out = compressed.size();
  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);
  compressed.resize(compressed.size() - strm.avail_out);
  return compressed;
}

// Default `lc=3, lp=0, pb=2` properties byte.
constexpr uint8_t kDefaultLzmaProps = 0x5D;

TEST(LzmaDecoderTest, AutoDecodeRejectsOutOfRangeLzmaPropertiesByte) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  // (4 * 5 + 4) * 9 + 8 = 224 is the largest encodable properties byte.
  EXPECT_EQ(Decode(strm, LzmaHeader(225, 1 << 23, UINT64_MAX)),
            LZMA_FORMAT_ERROR);
  EXPECT_EQ(strm.total_in, 0);
}

TEST(LzmaDecoderTest, AutoDecodeAcceptsThreeHalvesPowerOfTwoDictSize) {
  constexpr absl::string_view kInput = "12 MiB is 2^23 + 2^22";
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  opt.dict_size = 12 << 20;

  lzma_stream enc_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_alone_encoder(&enc_strm, &opt), LZMA_OK);
  absl::Cleanup enc_cleanup = [&enc_strm] { lzma_end(&enc_strm); };

  lzma_stream dec_strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&dec_strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup dec_cleanup = [&dec_strm] { lzma_end(&dec_strm); };

  VerifyRoundtrip(enc_strm, dec_strm, kInput);
}

TEST(LzmaDecoderTest, AutoDecodeAcceptsMaxDictSize) {
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  std::vector<uint8_t> input = AloneEncode("dict_size = UINT32_MAX", opt);
  std::fill(input.begin() + 1, input.begin() + 5, 0xFF);

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, kSmallMemlimit, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  // The header check lets UINT32_MAX through; lzma_rust2 then rejects the
  // dictionary itself.
  EXPECT_NE(Decode(strm, input), LZMA_FORMAT_ERROR);
}

TEST(LzmaDecoderTest, AutoDecodeAcceptsDictSizeOne) {
  constexpr absl::string_view kInput = "dict_size = 1";
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  std::vector<uint8_t> input = AloneEncode(kInput, opt);
  std::fill(input.begin() + 1, input.begin() + 5, 0);
  input[1] = 1;

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  VerifyBasicDecode(strm, input, kInput);
}

TEST(LzmaDecoderTest, AutoDecodeRejectsNonStandardDictSize) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  EXPECT_EQ(
      Decode(strm, LzmaHeader(kDefaultLzmaProps, (1 << 23) + 1, UINT64_MAX)),
      LZMA_FORMAT_ERROR);
  EXPECT_EQ(strm.total_in, 0);
}

TEST(LzmaDecoderTest, AutoDecodeAcceptsUncompressedSizeBelowLimit) {
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  std::vector<uint8_t> input = AloneEncode("size = 2^38 - 1", opt);
  absl::c_copy(LzmaHeader(input[0], 1 << 23, (uint64_t{1} << 38) - 1),
               input.begin());

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  EXPECT_NE(Decode(strm, input), LZMA_FORMAT_ERROR);
}

TEST(LzmaDecoderTest, AutoDecodeRejectsUncompressedSizeAtLimit) {
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  // Fed byte by byte, the header is rejected once its last byte arrives.
  EXPECT_EQ(
      Decode(strm, LzmaHeader(kDefaultLzmaProps, 1 << 23, uint64_t{1} << 38),
             /*chunk_size=*/1),
      LZMA_FORMAT_ERROR);
  EXPECT_EQ(strm.total_in, 12);
}

// Encodes `input` into a `.xz` stream with `lzma_easy_encoder(preset)`.
std::vector<uint8_t> XzEncode(absl::string_view input, uint32_t preset) {
  lzma_stream strm = LZMA_STREAM_INIT;
  EXPECT_EQ(lzma_easy_encoder(&strm, preset, LZMA_CHECK_CRC32), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> compressed(kInitialBufferSize + input.size());
  strm.next_in = reinterpret_cast<const uint8_t*>(input.data());
  strm.avail_in = input.size();
  strm.next_out = compressed.data();
  strm.avail_out = compressed.size();
  EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_STREAM_END);
  compressed.resize(compressed.size() - strm.avail_out);
  return compressed;
}

// 64 KiB of pseudo-random lowercase letters: fits one LZMA2 chunk once
// compressed, so halving the encoding cuts it inside compressed data.
std::string TruncationPayload() {
  std::minstd_rand generator;
  std::string payload(64 * 1024, '\0');
  for (char& c : payload) c = static_cast<char>('a' + generator() % 26);
  return payload;
}

// One `lzma_code(LZMA_FINISH)` call over `input` with room for `out_size`
// bytes of output; leaves `strm` for the caller to inspect.
lzma_ret FinishOnce(lzma_stream& strm, absl::Span<const uint8_t> input,
                    std::vector<uint8_t>& out_buf) {
  strm.next_in = input.data();
  strm.avail_in = input.size();
  strm.next_out = out_buf.data();
  strm.avail_out = out_buf.size();
  return lzma_code(&strm, LZMA_FINISH);
}

TEST(LzmaDecoderTest, TruncatedXzInsideCompressedDataConsumesAllInput) {
  const std::string payload = TruncationPayload();
  std::vector<uint8_t> input = XzEncode(payload, 6);
  input.resize(input.size() / 2);

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> out_buf(2 * payload.size());
  EXPECT_EQ(FinishOnce(strm, input, out_buf), LZMA_OK);
  EXPECT_EQ(strm.avail_in, 0);
  EXPECT_EQ(strm.total_in, input.size());
}

TEST(LzmaDecoderTest, TruncatedAloneInsideCompressedDataConsumesAllInput) {
  const std::string payload = TruncationPayload();
  lzma_options_lzma opt = {};
  ASSERT_FALSE(lzma_lzma_preset(&opt, 6));
  std::vector<uint8_t> input = AloneEncode(payload, opt);
  input.resize(input.size() / 2);

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_alone_decoder(&strm, UINT64_MAX), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> out_buf(2 * payload.size());
  EXPECT_EQ(FinishOnce(strm, input, out_buf), LZMA_OK);
  EXPECT_EQ(strm.avail_in, 0);
  EXPECT_EQ(strm.total_in, input.size());
}

TEST(LzmaDecoderTest, TruncatedInsideLzma2ChunkReportsProgressOnFinish) {
  // Cut inside the block's uncompressed LZMA2 chunk, after 30 literal bytes.
  constexpr size_t kCut = 65;
  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };

  std::vector<uint8_t> out_buf(kInitialBufferSize);
  EXPECT_EQ(FinishOnce(strm, absl::MakeConstSpan(kXzCompressed, kCut), out_buf),
            LZMA_OK);
  EXPECT_EQ(strm.avail_in, 0);
  EXPECT_EQ(strm.total_in, kCut);
  EXPECT_EQ(strm.total_out, 30);
  EXPECT_EQ(absl::string_view(reinterpret_cast<const char*>(out_buf.data()),
                              strm.total_out),
            kExpected.substr(0, 30));
}

TEST(LzmaUtilTest, MemUsageForVariousCoders) {
  lzma_stream strm = LZMA_STREAM_INIT;

  // Easy encoder (XzEncoder) sets lzma_options and calculates memory usage.
  ASSERT_EQ(lzma_easy_encoder(&strm, 6, LZMA_CHECK_CRC32), LZMA_OK);
  EXPECT_EQ(lzma_memusage(&strm), 0);
  lzma_end(&strm);

#ifdef LZMA_TEST_LZIP
  // Lzip encoder sets lzma_options and calculates memory usage.
  ASSERT_EQ(lzma_lzip_encoder(&strm, 6), LZMA_OK);
  EXPECT_EQ(lzma_memusage(&strm), 0);
  lzma_end(&strm);
#endif

  // Raw LZMA2 Encoder.
  lzma_options_lzma opt;
  lzma_lzma_preset(&opt, 6);
  lzma_filter filters[] = {{LZMA_FILTER_LZMA2, &opt},
                           {LZMA_VLI_UNKNOWN, nullptr}};
  ASSERT_EQ(lzma_raw_encoder(&strm, filters), LZMA_OK);
  EXPECT_EQ(lzma_memusage(&strm), 0);
  lzma_end(&strm);

  // Raw LZMA2 Decoder.
  ASSERT_EQ(lzma_raw_decoder(&strm, filters), LZMA_OK);
  EXPECT_GT(lzma_memusage(&strm), 0);
  lzma_end(&strm);
}

TEST(LzmaDecoderTest, AutoDecodeXzOn64KiBStack) {
  auto worker = +[](void*) -> void* {
    lzma_stream strm = LZMA_STREAM_INIT;
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    if (lzma_auto_decoder(&strm, UINT64_MAX, 0) != LZMA_OK) {
      return reinterpret_cast<void*>(1);
    }
    VerifyBasicDecode(strm, kXzCompressed, kExpected);
    return nullptr;
  };

  pthread_attr_t attr;
  ASSERT_EQ(pthread_attr_init(&attr), 0);
  absl::Cleanup attr_cleanup = [&attr] { pthread_attr_destroy(&attr); };
  ASSERT_EQ(pthread_attr_setstacksize(
                &attr, std::max<size_t>(64 * 1024, PTHREAD_STACK_MIN)),
            0);

  pthread_t thread;
  ASSERT_EQ(pthread_create(&thread, &attr, worker, nullptr), 0);
  void* retval = nullptr;
  ASSERT_EQ(pthread_join(thread, &retval), 0);
  EXPECT_EQ(retval, nullptr);
}

TEST(LzmaUtilTest, MemUsageForStreamAutoAloneAndLzipDecoders) {
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, kXzCompressed, kExpected);
    EXPECT_GT(lzma_memusage(&strm), 0);
  }
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, kXzCompressed, kExpected);
    EXPECT_GT(lzma_memusage(&strm), 0);
  }
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_alone_decoder(&strm, UINT64_MAX), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, kAloneCompressed, kExpected);
    EXPECT_GT(lzma_memusage(&strm), 0);
  }
#ifdef LZMA_TEST_LZIP
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_lzip_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, LzipCompress(kExpected), kExpected);
    EXPECT_GT(lzma_memusage(&strm), 0);
  }
#endif  // LZMA_TEST_LZIP
}

// `lzma_memusage` is the figure checked against the memory limit: a limit equal
// to it decodes the stream, one byte below it does not.
TEST(LzmaUtilTest, MemUsageIsTheMemLimitForStreamDecoder) {
  uint64_t memusage;
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, kXzCompressed, kExpected);
    memusage = lzma_memusage(&strm);
    ASSERT_GT(memusage, 0);
  }
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_stream_decoder(&strm, memusage, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, kXzCompressed, kExpected);
  }
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_stream_decoder(&strm, memusage - 1, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    uint8_t out_buf[kInitialBufferSize];
    strm.next_in = kXzCompressed;
    strm.avail_in = sizeof(kXzCompressed);
    strm.next_out = out_buf;
    strm.avail_out = sizeof(out_buf);
    EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_MEMLIMIT_ERROR);
  }
}

TEST(LzmaUtilTest, MemUsageIsTheMemLimitForAutoDecoder) {
  uint64_t memusage;
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_auto_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, kXzCompressed, kExpected);
    memusage = lzma_memusage(&strm);
    ASSERT_GT(memusage, 0);
  }
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_auto_decoder(&strm, memusage, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, kXzCompressed, kExpected);
  }
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_auto_decoder(&strm, memusage - 1, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    uint8_t out_buf[kInitialBufferSize];
    strm.next_in = kXzCompressed;
    strm.avail_in = sizeof(kXzCompressed);
    strm.next_out = out_buf;
    strm.avail_out = sizeof(out_buf);
    EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_MEMLIMIT_ERROR);
  }
}

TEST(LzmaUtilTest, MemUsageIsTheMemLimitForAloneDecoder) {
  uint64_t memusage;
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_alone_decoder(&strm, UINT64_MAX), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, kAloneCompressed, kExpected);
    memusage = lzma_memusage(&strm);
    ASSERT_GT(memusage, 0);
  }
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_alone_decoder(&strm, memusage), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, kAloneCompressed, kExpected);
  }
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_alone_decoder(&strm, memusage - 1), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    uint8_t out_buf[kInitialBufferSize];
    strm.next_in = kAloneCompressed;
    strm.avail_in = sizeof(kAloneCompressed);
    strm.next_out = out_buf;
    strm.avail_out = sizeof(out_buf);
    EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_MEMLIMIT_ERROR);
  }
}

#ifdef LZMA_TEST_LZIP
TEST(LzmaUtilTest, MemUsageIsTheMemLimitForLzipDecoder) {
  const std::vector<uint8_t> lzip_compressed = LzipCompress(kExpected);
  uint64_t memusage;
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_lzip_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, lzip_compressed, kExpected);
    memusage = lzma_memusage(&strm);
    ASSERT_GT(memusage, 0);
  }
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_lzip_decoder(&strm, memusage, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, lzip_compressed, kExpected);
  }
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_lzip_decoder(&strm, memusage - 1, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    uint8_t out_buf[kInitialBufferSize];
    strm.next_in = lzip_compressed.data();
    strm.avail_in = lzip_compressed.size();
    strm.next_out = out_buf;
    strm.avail_out = sizeof(out_buf);
    EXPECT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_MEMLIMIT_ERROR);
  }
}
#endif  // LZMA_TEST_LZIP

TEST(LzmaDecoderTest, MemLimitSetIsCheckedAgainstTheNextStream) {
  constexpr absl::string_view kSecond = "second stream, bigger dictionary";
  const std::vector<uint8_t> second = XzEncode(kSecond, 6);
  uint64_t second_needed;
  {
    lzma_stream strm = LZMA_STREAM_INIT;
    ASSERT_EQ(lzma_stream_decoder(&strm, UINT64_MAX, 0), LZMA_OK);
    absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
    VerifyBasicDecode(strm, second, kSecond);
    second_needed = lzma_memusage(&strm);
  }

  std::vector<uint8_t> compressed = XzEncode(kExpected, 0);
  compressed.insert(compressed.end(), second.begin(), second.end());

  lzma_stream strm = LZMA_STREAM_INIT;
  ASSERT_EQ(lzma_stream_decoder(&strm, 1023, LZMA_CONCATENATED), LZMA_OK);
  absl::Cleanup cleanup = [&strm] { lzma_end(&strm); };
  uint8_t out_buf[kInitialBufferSize];
  strm.next_in = compressed.data();
  strm.avail_in = compressed.size();
  strm.next_out = out_buf;
  strm.avail_out = sizeof(out_buf);
  ASSERT_EQ(lzma_code(&strm, LZMA_FINISH), LZMA_MEMLIMIT_ERROR);
  ASSERT_LT(lzma_memusage(&strm), second_needed);

  // Enough for the first stream, one byte short for the second.
  ASSERT_EQ(lzma_memlimit_set(&strm, second_needed - 1), LZMA_OK);
  lzma_ret ret;
  do {
    ret = lzma_code(&strm, LZMA_FINISH);
  } while (ret == LZMA_OK);
  EXPECT_EQ(ret, LZMA_MEMLIMIT_ERROR);
  EXPECT_EQ(strm.total_out, kExpected.size());

  ASSERT_EQ(lzma_memlimit_set(&strm, second_needed), LZMA_OK);
  do {
    ret = lzma_code(&strm, LZMA_FINISH);
  } while (ret == LZMA_OK);
  EXPECT_EQ(ret, LZMA_STREAM_END);
  EXPECT_EQ(
      absl::string_view(reinterpret_cast<const char*>(out_buf), strm.total_out),
      absl::StrCat(kExpected, kSecond));
}

}  // namespace
