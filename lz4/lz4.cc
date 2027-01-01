#include "lz4.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>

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

// Wraps a caller-provided output buffer as a mutable Rust slice.
// Callers may pass uninitialized output storage; Rust methods receiving this
// slice must only write to it and never read uninitialized bytes (relying on
// Rust t-opsem consensus UCG#414).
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

absl::string_view ErrorMessage(const rs::Vec<uint8_t>& err) {
  return ToStringView(err);
}

template <typename Err>
absl::string_view ErrorMessage(const Err& err) {
  return ToStringView(err.message());
}

template <typename In, typename Err>
absl::Status ToStatus(
    const rs::Result<In, Err>& result,
    absl::StatusCode error_code = absl::StatusCode::kInvalidArgument) {
  if (!result.has_value()) {
    return absl::Status(error_code, ErrorMessage(result.err()));
  }
  return absl::OkStatus();
}

template <typename Out, typename In, typename Err>
absl::StatusOr<Out> ToStatusOr(
    rs::Result<In, Err> result,
    absl::StatusCode error_code = absl::StatusCode::kInvalidArgument) {
  if (!result.has_value()) {
    return absl::Status(error_code, ErrorMessage(result.err()));
  }
  return Out(std::move(result).value());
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
  return ToStatusOr<size_t>(rust::block::compress_into(
      ToConstSlice(input), ToMutSlice(output)));
}

absl::StatusOr<size_t> CompressIntoWithDict(absl::Span<const char> input,
                                            absl::Span<char> output,
                                            absl::Span<const char> dict) {
  return ToStatusOr<size_t>(rust::block::compress_into_with_dict(
      ToConstSlice(input), ToMutSlice(output), ToConstSlice(dict)));
}

absl::StatusOr<VecU8> Decompress(absl::Span<const char> buffer,
                                 size_t min_uncompressed_size) {
  return ToStatusOr<VecU8>(rust::block::decompress(
      ToConstSlice(buffer), min_uncompressed_size));
}

absl::StatusOr<VecU8> DecompressSizePrepended(absl::Span<const char> buffer) {
  return ToStatusOr<VecU8>(
      rust::block::decompress_size_prepended(ToConstSlice(buffer)));
}

absl::StatusOr<VecU8> DecompressWithDict(absl::Span<const char> buffer,
                                         size_t min_uncompressed_size,
                                         absl::Span<const char> dict) {
  return ToStatusOr<VecU8>(rust::block::decompress_with_dict(
      ToConstSlice(buffer), min_uncompressed_size, ToConstSlice(dict)));
}

absl::StatusOr<VecU8> DecompressSizePrependedWithDict(
    absl::Span<const char> buffer, absl::Span<const char> dict) {
  return ToStatusOr<VecU8>(
      rust::block::decompress_size_prepended_with_dict(
          ToConstSlice(buffer), ToConstSlice(dict)));
}

absl::StatusOr<size_t> DecompressInto(absl::Span<const char> input,
                                      absl::Span<char> output) {
  return ToStatusOr<size_t>(rust::block::decompress_into(
      ToConstSlice(input), ToMutSlice(output)));
}

absl::StatusOr<size_t> DecompressIntoWithDict(absl::Span<const char> input,
                                              absl::Span<char> output,
                                              absl::Span<const char> dict) {
  return ToStatusOr<size_t>(rust::block::decompress_into_with_dict(
      ToConstSlice(input), ToMutSlice(output), ToConstSlice(dict)));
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
  // Convert via `from_u32` directly rather than `ToInnerBlockSize` so
  // `BlockSize::kMax8MB` stays distinct instead of falling back to 64 KiB, and
  // default-construct on invalid values instead of using `Variant::Make()` for
  // OSS Crubit compatibility.
  rs::Result<InnerBlockSize, rs::Vec<uint8_t>> parsed =
      InnerBlockSize::from_u32(static_cast<uint32_t>(info.block_size));
  InnerBlockSize block_size =
      parsed.has_value() ? std::move(parsed).value() : InnerBlockSize();
  return rust::frame::maximum_output_size(
      input_size, block_size, info.block_checksums, info.content_checksum);
}

MemEncoder::MemEncoder() : encoder_(InnerMemFrameEncoder::new_()) {}

MemEncoder::MemEncoder(InnerMemFrameEncoder encoder)
    : encoder_(std::move(encoder)) {}

absl::StatusOr<MemEncoder> MemEncoder::WithFrameInfo(FrameInfo info) {
  absl::StatusOr<InnerFrameInfo> inner_info = ToInnerFrameInfo(info);
  if (!inner_info.ok()) {
    return inner_info.status();
  }
  absl::StatusOr<InnerMemFrameEncoder> encoder =
      ToStatusOr<InnerMemFrameEncoder>(
          InnerMemFrameEncoder::with_frame_info(*inner_info));
  if (!encoder.ok()) {
    return encoder.status();
  }
  return MemEncoder(*std::move(encoder));
}

absl::StatusOr<FrameInfo> MemEncoder::GetFrameInfo() {
  return ToFrameInfo(encoder_.frame_info());
}

void MemEncoder::Write(absl::Span<const char> buf) {
  encoder_.write(ToConstSlice(buf));
}

absl::StatusOr<VecU8> MemEncoder::Finish() && {
  return ToStatusOr<VecU8>(std::move(encoder_).finish(),
                           absl::StatusCode::kUnknown);
}

MemDecoder::MemDecoder(absl::Span<const char> input)
    : decoder_(InnerMemFrameDecoder::new_(ToConstSlice(input))) {}

absl::StatusOr<size_t> MemDecoder::Read(absl::Span<char> output) {
  return ToStatusOr<size_t>(decoder_.read(ToMutSlice(output)));
}

absl::StatusOr<size_t> MemDecoder::ReadToEnd(VecU8& output) {
  return ToStatusOr<size_t>(decoder_.read_to_end(output.vec_));
}

FrameEncoder::FrameEncoder() : encoder_(InnerUserMemFrameEncoder::new_()) {}

FrameEncoder::FrameEncoder(InnerUserMemFrameEncoder encoder)
    : encoder_(std::move(encoder)) {}

absl::StatusOr<FrameEncoder> FrameEncoder::WithFrameInfo(FrameInfo info) {
  absl::StatusOr<InnerFrameInfo> inner_info = ToInnerFrameInfo(info);
  if (!inner_info.ok()) {
    return inner_info.status();
  }
  absl::StatusOr<InnerUserMemFrameEncoder> encoder =
      ToStatusOr<InnerUserMemFrameEncoder>(
          InnerUserMemFrameEncoder::with_frame_info(*inner_info));
  if (!encoder.ok()) {
    return encoder.status();
  }
  return FrameEncoder(*std::move(encoder));
}

absl::StatusOr<FrameInfo> FrameEncoder::GetFrameInfo() {
  return ToFrameInfo(encoder_.frame_info());
}

absl::StatusOr<size_t> FrameEncoder::Write(absl::Span<const char> input,
                                           absl::Span<char> output) {
  // Two-step Rust calls avoid passing overlapping `&[u8]` and `&mut [u8]`
  // slices across FFI when `input` and `output` alias.
  if (absl::Status status = ToStatus(encoder_.write(ToConstSlice(input)));
      !status.ok()) {
    return status;
  }
  return ToStatusOr<size_t>(encoder_.drain_into(ToMutSlice(output)));
}

absl::StatusOr<size_t> FrameEncoder::Finish(absl::Span<char> output) && {
  return ToStatusOr<size_t>(std::move(encoder_).finish(ToMutSlice(output)));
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
