#include "lz4.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>

#include "absl/base/attributes.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs/result.h"
#include "support/rs/slice_ref.h"
#include "support/rs/vec.h"
#include "crubit/rust.h"

using InnerBlockMode = rust::frame::BlockMode;
using InnerBlockSize = rust::frame::BlockSize;
using InnerFrameInfo = rust::frame::FrameInfo;
using InnerMemFrameEncoder = rust::frame::MemFrameEncoder;
using InnerMemFrameDecoder = rust::frame::MemFrameDecoder;
using InnerUserMemFrameEncoder = rust::frame::UserMemFrameEncoder;
using InnerChunkFrameDecoder = rust::frame::ChunkFrameDecoder;

namespace security::lz4 {

namespace {

rs::SliceRef<const uint8_t> ToConstSlice(absl::Span<const char> s) {
  return rs::SliceRef<const uint8_t>(absl::Span<const uint8_t>(
      reinterpret_cast<const uint8_t*>(s.data()), s.size()));
}

rs::SliceRef<uint8_t> ToMutSlice(absl::Span<char> s) {
  return rs::SliceRef<uint8_t>(
      absl::Span<uint8_t>(reinterpret_cast<uint8_t*>(s.data()), s.size()));
}

absl::string_view ToStringView(const rs::Vec<uint8_t>& v) {
  return absl::string_view(reinterpret_cast<const char*>(v.data()), v.size());
}

absl::string_view ToStringView(rs::SliceRef<const uint8_t> s) {
  return absl::string_view(reinterpret_cast<const char*>(s.data()), s.size());
}

}  // namespace

namespace block {

size_t MaximumOutputSize(size_t input_size) {
  return rust::block::get_maximum_output_size(input_size);
}

VecU8 Compress(absl::Span<const char> buffer) {
  return VecU8(rust::block::compress(ToConstSlice(buffer)));
}

VecU8 CompressPrependSize(absl::Span<const char> buffer) {
  return VecU8(
      rust::block::compress_prepend_size(ToConstSlice(buffer)));
}

VecU8 CompressWithDict(absl::Span<const char> buffer,
                       absl::Span<const char> dict) {
  return VecU8(rust::block::compress_with_dict(ToConstSlice(buffer),
                                                           ToConstSlice(dict)));
}

VecU8 CompressPrependSizeWithDict(absl::Span<const char> buffer,
                                  absl::Span<const char> dict) {
  return VecU8(rust::block::compress_prepend_size_with_dict(
      ToConstSlice(buffer), ToConstSlice(dict)));
}

absl::StatusOr<size_t> CompressInto(absl::Span<const char> input,
                                    absl::Span<char> output) {
  auto result = rust::block::compress_into(ToConstSlice(input),
                                                       ToMutSlice(output));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err().message()));
  }
  return std::move(result).value();
}

absl::StatusOr<size_t> CompressIntoWithDict(absl::Span<const char> input,
                                            absl::Span<char> output,
                                            absl::Span<const char> dict) {
  auto result = rust::block::compress_into_with_dict(
      ToConstSlice(input), ToMutSlice(output), ToConstSlice(dict));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err().message()));
  }
  return std::move(result).value();
}

absl::StatusOr<VecU8> Decompress(absl::Span<const char> buffer,
                                 size_t min_uncompressed_size) {
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      rust::block::decompress(ToConstSlice(buffer),
                                          min_uncompressed_size);
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err()));
  }
  return VecU8(std::move(result).value());
}

absl::StatusOr<VecU8> DecompressSizePrepended(absl::Span<const char> buffer) {
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      rust::block::decompress_size_prepended(ToConstSlice(buffer));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err()));
  }
  return VecU8(std::move(result).value());
}

absl::StatusOr<VecU8> DecompressWithDict(absl::Span<const char> buffer,
                                         size_t min_uncompressed_size,
                                         absl::Span<const char> dict) {
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      rust::block::decompress_with_dict(
          ToConstSlice(buffer), min_uncompressed_size, ToConstSlice(dict));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err()));
  }
  return VecU8(std::move(result).value());
}

absl::StatusOr<VecU8> DecompressSizePrependedWithDict(
    absl::Span<const char> buffer, absl::Span<const char> dict) {
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      rust::block::decompress_size_prepended_with_dict(
          ToConstSlice(buffer), ToConstSlice(dict));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err()));
  }
  return VecU8(std::move(result).value());
}

absl::StatusOr<size_t> DecompressInto(absl::Span<const char> input,
                                      absl::Span<char> output) {
  auto result = rust::block::decompress_into(ToConstSlice(input),
                                                         ToMutSlice(output));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err().message()));
  }
  return std::move(result).value();
}

absl::StatusOr<size_t> DecompressIntoWithDict(absl::Span<const char> input,
                                              absl::Span<char> output,
                                              absl::Span<const char> dict) {
  auto result = rust::block::decompress_into_with_dict(
      ToConstSlice(input), ToMutSlice(output), ToConstSlice(dict));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err().message()));
  }
  return std::move(result).value();
}

}  // namespace block

namespace frame {

// Helper functions to convert to/from FrameInfo and InnerFrameInfo and related
// enums, with error checking to turn invalid enum values into runtime errors.
namespace {

// Converts a BlockSize to an InnerBlockSize.
absl::StatusOr<InnerBlockSize> ToInnerBlockSize(BlockSize block_size) {
  if (block_size == BlockSize::kMax8MB) {
    return absl::InvalidArgumentError(
        "BlockSize::kMax8MB is only valid for legacy frames");
  }
  rs::Result<InnerBlockSize, rs::Vec<uint8_t>> inner =
      InnerBlockSize::from_u32(static_cast<uint32_t>(block_size));
  if (!inner.has_value()) {
    return absl::InvalidArgumentError(ToStringView(inner.err()));
  }
  return std::move(inner).value();
}

// Converts a InnerBlockSize to a BlockSize. The numeric values of the two
// enums match.
BlockSize ToBlockSize(InnerBlockSize inner) {
  return static_cast<BlockSize>(inner.to_u32());
}

// Converts a BlockMode to an InnerBlockMode.
absl::StatusOr<InnerBlockMode> ToInnerBlockMode(BlockMode block_mode) {
  rs::Result<InnerBlockMode, rs::Vec<uint8_t>> inner =
      InnerBlockMode::from_u32(static_cast<uint32_t>(block_mode));
  if (!inner.has_value()) {
    return absl::InvalidArgumentError(ToStringView(inner.err()));
  }
  return std::move(inner).value();
}

// Converts a InnerBlockMode to a BlockMode. The numeric values of the two
// enums match.
BlockMode ToBlockMode(InnerBlockMode inner) {
  return static_cast<BlockMode>(inner.to_u32());
}

// Converts a FrameInfo to an InnerFrameInfo.
absl::StatusOr<InnerFrameInfo> ToInnerFrameInfo(FrameInfo info) {
  InnerFrameInfo result;
  if (info.content_size.has_value()) {
    result.content_size = *info.content_size;
  }
  auto block_size = ToInnerBlockSize(info.block_size);
  if (!block_size.ok()) {
    return block_size.status();
  }
  result.block_size = *block_size;
  auto block_mode = ToInnerBlockMode(info.block_mode);
  if (!block_mode.ok()) {
    return block_mode.status();
  }
  result.block_mode = *block_mode;
  result.block_checksums = info.block_checksums;
  result.content_checksum = info.content_checksum;
  result.legacy_frame = info.legacy_frame;
  result.compression_level = info.compression_level;
  return result;
}

// Converts an InnerFrameInfo to a FrameInfo.
FrameInfo ToFrameInfo(InnerFrameInfo inner) {
  FrameInfo result;
  if (inner.content_size.has_value()) {
    result.content_size = std::move(inner.content_size);
  }
  result.block_size = ToBlockSize(inner.block_size);
  result.block_mode = ToBlockMode(inner.block_mode);
  result.block_checksums = inner.block_checksums;
  result.content_checksum = inner.content_checksum;
  result.legacy_frame = inner.legacy_frame;
  result.compression_level = inner.compression_level;
  return result;
}

}  // namespace

size_t MaximumOutputSize(size_t input_size, const FrameInfo& info) {
  size_t block_size = 64 * 1024;
  switch (info.block_size) {
    case BlockSize::kAuto:
    case BlockSize::kMax64KB:
      block_size = 64 * 1024;
      break;
    case BlockSize::kMax256KB:
      block_size = 256 * 1024;
      break;
    case BlockSize::kMax1MB:
      block_size = 1024 * 1024;
      break;
    case BlockSize::kMax4MB:
      block_size = 4 * 1024 * 1024;
      break;
    case BlockSize::kMax8MB:
      block_size = 8 * 1024 * 1024;
      break;
  }

  // Max header size: Magic (4) + FLG/BD (2) + ContentSize (8) + DictID (4) + HC
  // (1) = 19 bytes.
  size_t header_size = 19;

  // Every block has a 4-byte header, plus optional 4-byte checksum.
  size_t block_header_size = 4 + (info.block_checksums ? 4 : 0);

  // Calculate worst-case overhead without intermediate `size_t` wraparound.
  // In the worst case, already buffered data could be `block_size - 1`, so up
  // to `ceil(input_size / block_size)` blocks plus one full buffered block.
  size_t q = input_size / block_size;
  size_t ceil_blocks = (input_size % block_size == 0) ? q : q + 1;
  size_t nb_blocks = ceil_blocks + 1;

  // Footer: EndMark (4) + optional ContentChecksum (4).
  size_t footer_size = 4 + (info.content_checksum ? 4 : 0);

  size_t overhead =
      header_size + (nb_blocks * block_header_size) + block_size + footer_size;
  if (input_size > std::numeric_limits<size_t>::max() - overhead) {
    return std::numeric_limits<size_t>::max();
  }
  return overhead + input_size;
}

MemEncoder::MemEncoder() : encoder_(InnerMemFrameEncoder::new_()) {}

MemEncoder::MemEncoder(InnerMemFrameEncoder encoder)
    : encoder_(std::move(encoder)) {}

absl::StatusOr<MemEncoder> MemEncoder::WithFrameInfo(FrameInfo info) {
  absl::StatusOr<InnerFrameInfo> inner_info = ToInnerFrameInfo(info);
  if (!inner_info.ok()) {
    return inner_info.status();
  }
  rs::Result<InnerMemFrameEncoder, rs::Vec<uint8_t>> encoder =
      InnerMemFrameEncoder::with_frame_info(*inner_info);
  if (!encoder.has_value()) {
    return absl::InvalidArgumentError(ToStringView(encoder.err()));
  }
  return MemEncoder(std::move(encoder).value());
}

absl::StatusOr<FrameInfo> MemEncoder::GetFrameInfo() {
  return ToFrameInfo(encoder_.frame_info());
}

void MemEncoder::Write(absl::Span<const char> buf) {
  encoder_.write(ToConstSlice(buf));
}

absl::StatusOr<VecU8> MemEncoder::Finish() && {
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      std::move(encoder_).finish();
  if (!result.has_value()) {
    return absl::UnknownError(ToStringView(result.err()));
  }
  return VecU8(std::move(result).value());
}

MemDecoder::MemDecoder(absl::Span<const char> input)
    : data_(input.begin(), input.end()),
      decoder_(InnerMemFrameDecoder::new_(absl::MakeConstSpan(data_))) {}

absl::StatusOr<size_t> MemDecoder::Read(absl::Span<char> output) {
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> result =
      decoder_.read(ToMutSlice(output));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err()));
  }
  size_t bytes_read = std::move(result).value();
  return bytes_read;
}

absl::StatusOr<size_t> MemDecoder::ReadToEnd(VecU8& output) {
  rs::Result<std::uint64_t, rs::Vec<uint8_t>> result =
      decoder_.read_to_end(output.vec_);
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err()));
  }
  return std::move(result).value();
}

FrameEncoder::FrameEncoder() : encoder_(InnerUserMemFrameEncoder::new_()) {}

FrameEncoder::FrameEncoder(InnerUserMemFrameEncoder encoder)
    : encoder_(std::move(encoder)) {}

absl::StatusOr<FrameEncoder> FrameEncoder::WithFrameInfo(FrameInfo info) {
  absl::StatusOr<InnerFrameInfo> inner_info = ToInnerFrameInfo(info);
  if (!inner_info.ok()) {
    return inner_info.status();
  }
  rs::Result<InnerUserMemFrameEncoder, rs::Vec<uint8_t>> encoder =
      InnerUserMemFrameEncoder::with_frame_info(*inner_info);
  if (!encoder.has_value()) {
    return absl::InvalidArgumentError(ToStringView(encoder.err()));
  }
  return FrameEncoder(std::move(encoder).value());
}

absl::StatusOr<FrameInfo> FrameEncoder::GetFrameInfo() {
  return ToFrameInfo(encoder_.frame_info());
}

absl::StatusOr<size_t> FrameEncoder::Write(absl::Span<const char> input,
                                           absl::Span<char> output) {
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      encoder_.write(ToConstSlice(input), output.size());
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err()));
  }
  rs::Vec<uint8_t> compressed = std::move(result).value();
  if (!compressed.empty()) {
    std::memcpy(output.data(), compressed.data(), compressed.size());
  }
  return compressed.size();
}

absl::StatusOr<size_t> FrameEncoder::Finish(absl::Span<char> output) && {
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      std::move(encoder_).finish(output.size());
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err()));
  }
  rs::Vec<uint8_t> compressed = std::move(result).value();
  if (!compressed.empty()) {
    std::memcpy(output.data(), compressed.data(), compressed.size());
  }
  return compressed.size();
}

ChunkDecoder::ChunkDecoder() : decoder_(InnerChunkFrameDecoder::new_()) {}

void ChunkDecoder::AppendInput(absl::Span<const char> input) {
  decoder_.append_input(ToConstSlice(input));
}

absl::StatusOr<size_t> ChunkDecoder::Read(absl::Span<char> output) {
  // `output` may be uninitialized; `ChunkFrameDecoder::read` only writes to it
  // via `copy_from_slice` and never reads it or forwards it to APIs that assume
  // initialization (UCG#414).
  rs::Result<size_t, rs::Vec<uint8_t>> result =
      decoder_.read(ToMutSlice(output));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err()));
  }
  return std::move(result).value();
}

}  // namespace frame

}  // namespace security::lz4
