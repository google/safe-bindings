#include "gzip_wrapper.h"

#include <cstddef>
#include <cstdint>
#include <utility>

#include "crubit_helpers/string_conversions.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs_std/result.h"
#include "support/rs_std/vec.h"
#include "flate2.h"
#include "crubit/rust.h"

namespace security::deflate {

using ::security::crubit_helpers::StringViewFromVecU8;

absl::StatusOr<VecU8Wrapper> CompressGzip(absl::string_view contents,
                                          int compression_level) {
  if (compression_level < 0 || compression_level > 9) {
    return absl::InvalidArgumentError("invalid compression level, must be 0-9");
  }

  auto encoder = rust::read::GzEncoder::create(
      absl::Span<const uint8_t>(
          reinterpret_cast<const uint8_t*>(contents.data()), contents.size()),
      rust::Compression::new_(compression_level));

  rs_std::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      encoder.read_to_end();
  if (!result.has_value()) {
    // Potential errors only include system errors when reading from the
    // underlying string_view.
    // NOTE: b/351976355 - Send the error code from Rust.
    return absl::InternalError(StringViewFromVecU8(std::move(result).err()));
  }
  return VecU8Wrapper(std::move(result).value());
}

absl::StatusOr<VecU8Wrapper> UncompressGzip(absl::string_view compressed) {
  auto decoder = rust::read::GzDecoder::create(absl::Span<const uint8_t>(
      reinterpret_cast<const uint8_t*>(compressed.data()), compressed.size()));
  rs_std::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      decoder.read_to_end();
  if (!result.has_value()) {
    // Potential errors from flate2 crate
    // - Invalid gzip header or invalid checksum. Error locations:
    //    - //third_party/rust/flate2/v1/src/gz/mod.rs:126
    //    - //third_party/rust/flate2/v1/src/gz/bufread.rs:310
    // - Invalid EOF due to truncated gzip stream. Error locations:
    //    - //third_party/rust/flate2/v1/src/gz/bufread.rs:304
    return absl::InvalidArgumentError(
        StringViewFromVecU8(std::move(result).err()));
  }
  return VecU8Wrapper(std::move(result).value());
}

absl::StatusOr<VecU8Wrapper> UncompressGzip(absl::string_view compressed,
                                            size_t max_size) {
  return read::GzDecoder::create(compressed).read_to_end(max_size);
}

}  // namespace security::deflate
