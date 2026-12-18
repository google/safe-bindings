// Shared RFC 1952 gzip test fixtures and wire-format validation helpers for
// deflate unit tests.
#ifndef SAFE_BINDINGS_DEFLATE_GZIP_TEST_UTIL_H_
#define SAFE_BINDINGS_DEFLATE_GZIP_TEST_UTIL_H_

#include <array>
#include <cstdint>
#include <string>

#include "absl/status/status.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"

namespace security::deflate {

// Minimal RFC 1952 gzip streams (10-byte header + fixed-Huffman deflate block +
// 8-byte CRC32/ISIZE trailer) for "", "hello", and "hello world".
inline constexpr std::array<uint8_t, 20> kEmptyGzipBytes = {
    0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff,
    0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

inline constexpr std::array<uint8_t, 25> kHelloGzipBytes = {
    0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00, 0x86,
    0xa6, 0x10, 0x36, 0x05, 0x00, 0x00, 0x00,
};

inline constexpr std::array<uint8_t, 31> kHelloWorldGzipBytes = {
    0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xcb,
    0x48, 0xcd, 0xc9, 0xc9, 0x57, 0x28, 0xcf, 0x2f, 0xca, 0x49, 0x01,
    0x00, 0x85, 0x11, 0x4a, 0x0d, 0x0b, 0x00, 0x00, 0x00,
};

// Converts a span of raw bytes into an owning `std::string` with identical byte
// contents.
std::string BytesToString(absl::Span<const uint8_t> bytes);

// Validates that `compressed` has the minimum 20-byte RFC 1952 single-member
// gzip length, starts with the gzip magic bytes (0x1f, 0x8b) and deflate method
// (0x08), and ends with a little-endian IEEE 802.3 CRC-32 and ISIZE (mod 2^32)
// matching `original`. Returns `absl::OkStatus()` if all checks pass, or
// `absl::InvalidArgumentError` describing the first mismatch.
absl::Status ValidateGzipWireFormat(absl::string_view compressed,
                                    absl::string_view original);

// Returns a deterministic ~200 KiB multi-line text payload suitable for
// verifying compression ratio and multi-chunk streaming.
std::string MakeLargeCompressiblePayload();

}  // namespace security::deflate

#endif  // SAFE_BINDINGS_DEFLATE_GZIP_TEST_UTIL_H_
