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
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs/enum.h"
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

absl::string_view CompressErrorMessage(
    rust::block::CompressError err) {
  if (rs::holds_alternative<
          rust::block::CompressError::OutputTooSmall>(err)) {
    return "output buffer too small";
  }
  return "compression error";
}

absl::string_view DecompressErrorMessage(
    rust::block::DecompressError err) {
  using InnerError = rust::block::DecompressError;
  if (rs::holds_alternative<InnerError::OutputTooSmall>(err)) {
    return "output buffer too small";
  }
  if (rs::holds_alternative<InnerError::LiteralOutOfBounds>(err)) {
    return "literal out of bounds";
  }
  if (rs::holds_alternative<InnerError::ExpectedAnotherByte>(err)) {
    return "expected another byte";
  }
  if (rs::holds_alternative<InnerError::OffsetZero>(err)) {
    return "offset zero";
  }
  if (rs::holds_alternative<InnerError::OffsetOutOfBounds>(err)) {
    return "offset out of bounds";
  }
  return "decompression error";
}

}  // namespace

namespace block {

PreparedDictionary::PreparedDictionary(absl::string_view dict)
    : dict_(rust::block::PreparedDictionary::new_with_dict(
          ToConstSlice(dict))) {}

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

VecU8 CompressWithDict(absl::Span<const char> buffer,
                       const PreparedDictionary& dict) {
  return VecU8(rust::block::compress_with_prepared_dict(
      ToConstSlice(buffer), dict.dict_));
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
    return absl::InvalidArgumentError(CompressErrorMessage(result.err()));
  }
  return std::move(result).value();
}

absl::StatusOr<size_t> CompressIntoWithDict(absl::Span<const char> input,
                                            absl::Span<char> output,
                                            absl::Span<const char> dict) {
  auto result = rust::block::compress_into_with_dict(
      ToConstSlice(input), ToMutSlice(output), ToConstSlice(dict));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(CompressErrorMessage(result.err()));
  }
  return std::move(result).value();
}

absl::StatusOr<size_t> CompressIntoWithDict(absl::Span<const char> input,
                                            absl::Span<char> output,
                                            const PreparedDictionary& dict) {
  auto result = rust::block::compress_into_with_prepared_dict(
      ToConstSlice(input), ToMutSlice(output), dict.dict_);
  if (!result.has_value()) {
    return absl::InvalidArgumentError(CompressErrorMessage(result.err()));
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

absl::StatusOr<VecU8> DecompressWithDict(absl::Span<const char> buffer,
                                         size_t min_uncompressed_size,
                                         const PreparedDictionary& dict) {
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      rust::block::decompress_with_prepared_dict(
          ToConstSlice(buffer), min_uncompressed_size, dict.dict_);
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
    return absl::InvalidArgumentError(DecompressErrorMessage(result.err()));
  }
  return std::move(result).value();
}

absl::StatusOr<size_t> DecompressIntoWithDict(absl::Span<const char> input,
                                              absl::Span<char> output,
                                              absl::Span<const char> dict) {
  auto result = rust::block::decompress_into_with_dict(
      ToConstSlice(input), ToMutSlice(output), ToConstSlice(dict));
  if (!result.has_value()) {
    return absl::InvalidArgumentError(DecompressErrorMessage(result.err()));
  }
  return std::move(result).value();
}

absl::StatusOr<size_t> DecompressIntoWithDict(absl::Span<const char> input,
                                              absl::Span<char> output,
                                              const PreparedDictionary& dict) {
  auto result = rust::block::decompress_into_with_prepared_dict(
      ToConstSlice(input), ToMutSlice(output), dict.dict_);
  if (!result.has_value()) {
    return absl::InvalidArgumentError(DecompressErrorMessage(result.err()));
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
  switch (block_size) {
    case BlockSize::kAuto:
      return InnerBlockSize::Auto::Make();
    case BlockSize::kMax64KB:
      return InnerBlockSize::Max64KB::Make();
    case BlockSize::kMax256KB:
      return InnerBlockSize::Max256KB::Make();
    case BlockSize::kMax1MB:
      return InnerBlockSize::Max1MB::Make();
    case BlockSize::kMax4MB:
      return InnerBlockSize::Max4MB::Make();
    case BlockSize::kMax8MB:
      return InnerBlockSize::Max8MB::Make();
    default:
      return absl::InvalidArgumentError(
          absl::StrCat("unknown block size ", block_size));
  }
}

// Converts a InnerBlockSize to a BlockSize.
absl::StatusOr<BlockSize> ToBlockSize(InnerBlockSize inner) {
  if (rs::holds_alternative<InnerBlockSize::Auto>(inner)) {
    return BlockSize::kAuto;
  }
  if (rs::holds_alternative<InnerBlockSize::Max64KB>(inner)) {
    return BlockSize::kMax64KB;
  }
  if (rs::holds_alternative<InnerBlockSize::Max256KB>(inner)) {
    return BlockSize::kMax256KB;
  }
  if (rs::holds_alternative<InnerBlockSize::Max1MB>(inner)) {
    return BlockSize::kMax1MB;
  }
  if (rs::holds_alternative<InnerBlockSize::Max4MB>(inner)) {
    return BlockSize::kMax4MB;
  }
  if (rs::holds_alternative<InnerBlockSize::Max8MB>(inner)) {
    return BlockSize::kMax8MB;
  }
  return absl::InvalidArgumentError("unknown block size");
}

// Converts a BlockMode to an InnerBlockMode.
absl::StatusOr<InnerBlockMode> ToInnerBlockMode(BlockMode block_mode) {
  switch (block_mode) {
    case BlockMode::kIndependent:
      return InnerBlockMode::Independent::Make();
    case BlockMode::kLinked:
      return InnerBlockMode::Linked::Make();
    default:
      return absl::InvalidArgumentError(
          absl::StrCat("unknown block mode ", block_mode));
  }
}

// Converts a InnerBlockMode to a BlockMode.
absl::StatusOr<BlockMode> ToBlockMode(InnerBlockMode inner) {
  if (rs::holds_alternative<InnerBlockMode::Independent>(inner)) {
    return BlockMode::kIndependent;
  }
  if (rs::holds_alternative<InnerBlockMode::Linked>(inner)) {
    return BlockMode::kLinked;
  }
  return absl::InvalidArgumentError("unknown block mode");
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
absl::StatusOr<FrameInfo> ToFrameInfo(InnerFrameInfo inner) {
  FrameInfo result;
  if (inner.content_size.has_value()) {
    result.content_size = std::move(inner.content_size);
  }

  auto block_size = ToBlockSize(inner.block_size);
  if (!block_size.ok()) {
    return block_size.status();
  }
  result.block_size = *block_size;

  auto block_mode = ToBlockMode(inner.block_mode);
  if (!block_mode.ok()) {
    return block_mode.status();
  }
  result.block_mode = *block_mode;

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

MemEncoder::MemEncoder(InnerFrameInfo inner_frame_info)
    : encoder_(InnerMemFrameEncoder::with_frame_info(inner_frame_info)) {}

absl::StatusOr<MemEncoder> MemEncoder::WithFrameInfo(FrameInfo info) {
  absl::StatusOr<InnerFrameInfo> inner_info = ToInnerFrameInfo(info);
  if (!inner_info.ok()) {
    return inner_info.status();
  }
  return MemEncoder(*inner_info);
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
    : data_(reinterpret_cast<const uint8_t*>(input.data()),
            // SAFETY: Legacy opt-out; safety not guaranteed. See
            // go/safe-buffers-legacy-opt-out.
            ABSL_UNSAFE_BUFFERS(reinterpret_cast<const uint8_t*>(input.data()) +
                                input.size())),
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
  return FrameEncoder(InnerUserMemFrameEncoder::with_frame_info(*inner_info));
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
  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      decoder_.read(output.size());
  if (!result.has_value()) {
    return absl::InvalidArgumentError(ToStringView(result.err()));
  }
  rs::Vec<uint8_t> decompressed = std::move(result).value();
  if (!decompressed.empty()) {
    std::memcpy(output.data(), decompressed.data(), decompressed.size());
  }
  return decompressed.size();
}

}  // namespace frame

}  // namespace security::lz4
