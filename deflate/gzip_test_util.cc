#include "gzip_test_util.h"

#include <cstdint>
#include <string>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"

namespace security::deflate {
namespace {

// Computes the IEEE 802.3 CRC-32 checksum (RFC 1952 section 2.3.1.2, reflected
// polynomial 0xedb88320) used in gzip trailers.
uint32_t ComputeCrc32(absl::string_view data) {
  uint32_t crc = 0xffffffffu;
  for (unsigned char byte : data) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
}

// Reads the first 4 bytes of `bytes` (which must have size >= 4) as a
// little-endian unsigned 32-bit integer.
uint32_t ReadLittleEndianU32(absl::string_view bytes) {
  return static_cast<uint32_t>(static_cast<uint8_t>(bytes[0])) |
         (static_cast<uint32_t>(static_cast<uint8_t>(bytes[1])) << 8) |
         (static_cast<uint32_t>(static_cast<uint8_t>(bytes[2])) << 16) |
         (static_cast<uint32_t>(static_cast<uint8_t>(bytes[3])) << 24);
}

}  // namespace

std::string BytesToString(absl::Span<const uint8_t> bytes) {
  if (bytes.empty()) {
    return "";
  }
  return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

absl::Status ValidateGzipWireFormat(absl::string_view compressed,
                                    absl::string_view original) {
  if (compressed.size() < 20) {
    return absl::InvalidArgumentError(
        "gzip stream shorter than 20-byte minimum");
  }
  if (static_cast<uint8_t>(compressed[0]) != 0x1f ||
      static_cast<uint8_t>(compressed[1]) != 0x8b ||
      static_cast<uint8_t>(compressed[2]) != 0x08) {
    return absl::InvalidArgumentError(
        "invalid RFC 1952 gzip magic or compression method");
  }
  const uint32_t actual_crc =
      ReadLittleEndianU32(compressed.substr(compressed.size() - 8, 4));
  const uint32_t expected_crc = ComputeCrc32(original);
  if (actual_crc != expected_crc) {
    return absl::InvalidArgumentError(absl::StrCat(
        "gzip CRC32 mismatch: got ", actual_crc, ", want ", expected_crc));
  }
  const uint32_t actual_isize =
      ReadLittleEndianU32(compressed.substr(compressed.size() - 4, 4));
  const uint32_t expected_isize = static_cast<uint32_t>(original.size());
  if (actual_isize != expected_isize) {
    return absl::InvalidArgumentError(absl::StrCat(
        "gzip ISIZE mismatch: got ", actual_isize, ", want ", expected_isize));
  }
  return absl::OkStatus();
}

std::string MakeLargeCompressiblePayload() {
  std::string payload;
  payload.reserve(200 * 1024);
  for (int i = 0; i < 2000; ++i) {
    absl::StrAppend(&payload, "record=", i, " section=", i % 17, " status=",
                    (i % 3 == 0 ? "active" : (i % 3 == 1 ? "pending" : "done")),
                    " payload=deterministic-compressible-text-line-",
                    (i * 7) % 97, " alpha=0123456789abcdef\n");
  }
  return payload;
}

}  // namespace security::deflate
