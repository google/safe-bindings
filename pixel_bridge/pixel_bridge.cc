#include "pixel_bridge.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "crubit_helpers/string_conversions.h"
#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs/enum.h"
#include "support/rs_std/option.h"
#include "support/rs_std/result.h"
#include "support/rs_std/vec.h"
#include "crubit/rust.h"

namespace security::pixel_bridge {

namespace {

using ::security::crubit_helpers::StringViewFromVecU8;

rust::reader::Format ToRustFormat(Format format) {
  switch (format) {
    case Format::kPng:
      return rust::reader::Format::Png::Make();
    case Format::kJpeg:
      return rust::reader::Format::Jpeg::Make();
    case Format::kGif:
      return rust::reader::Format::Gif::Make();
    case Format::kWebP:
      return rust::reader::Format::WebP::Make();
    case Format::kTiff:
      return rust::reader::Format::Tiff::Make();
    case Format::kBmp:
      return rust::reader::Format::Bmp::Make();
    case Format::kIco:
      return rust::reader::Format::Ico::Make();
    case Format::kJxl:
      return rust::reader::Format::Jxl::Make();
  }
}

Format FromRustFormat(rust::reader::Format format) {
  if (rs::holds_alternative<rust::reader::Format::Png>(format)) {
    return Format::kPng;
  }
  if (rs::holds_alternative<rust::reader::Format::Jpeg>(format)) {
    return Format::kJpeg;
  }
  if (rs::holds_alternative<rust::reader::Format::Gif>(format)) {
    return Format::kGif;
  }
  if (rs::holds_alternative<rust::reader::Format::WebP>(format)) {
    return Format::kWebP;
  }
  if (rs::holds_alternative<rust::reader::Format::Tiff>(format)) {
    return Format::kTiff;
  }
  if (rs::holds_alternative<rust::reader::Format::Bmp>(format)) {
    return Format::kBmp;
  }
  if (rs::holds_alternative<rust::reader::Format::Ico>(format)) {
    return Format::kIco;
  }
  if (rs::holds_alternative<rust::reader::Format::Jxl>(format)) {
    return Format::kJxl;
  }
  LOG(FATAL) << "Unknown rust::reader::Format";
}

absl::string_view StringViewFromSpanU8(absl::Span<const uint8_t> data) {
  static_assert(sizeof(const char) == sizeof(const uint8_t),
                "If the size of char and uint8_t differ, then the size of the "
                "uint8_t array is not the number of chars we should copy, as "
                "we do a few lines below.");
  // The standard should actually guarantee that the alignment of `char` is the
  // lowest possible alignment value, 1. But let's double-check that we and the
  // compiler are on the same page.
  static_assert(alignof(const char) <= alignof(const uint8_t),
                "We need to keep the pointer to `vec`'s data aligned after the "
                "conversion to char.");
  return absl::string_view(reinterpret_cast<const char*>(data.data()),
                           data.size());
}

absl::StatusOr<std::optional<std::string>> GetMetadata(
    rs_std::Result<rs_std::Option<rs::Vec<uint8_t>>, rs::Vec<uint8_t>>
        result_stat) {
  if (!result_stat.has_value()) {
    // NOTE: b/351976355 - Find a better error code for this Rust error.
    return absl::InternalError(
        StringViewFromVecU8(std::move(result_stat).err()));
  }
  std::optional<rs::Vec<uint8_t>> result_opt = std::move(result_stat).value();
  if (!result_opt.has_value()) {
    return std::nullopt;
  }
  return std::string(StringViewFromVecU8(std::move(result_opt).value()));
}

std::string FormatToString(Format format) {
  switch (format) {
    case Format::kPng:
      return "png";
    case Format::kJpeg:
      return "jpeg";
    case Format::kGif:
      return "gif";
    case Format::kWebP:
      return "webp";
    case Format::kTiff:
      return "tiff";
    case Format::kBmp:
      return "bmp";
    case Format::kIco:
      return "ico";
    case Format::kJxl:
      return "jxl";
  }
}

inline absl::Status ToStatus(rust::image::Status status) {
  if (status.has_value()) {
    return absl::OkStatus();
  }
  return absl::InternalError(StringViewFromVecU8(std::move(status).err()));
}

}  // namespace

Frame::Frame(rust::image::Frame frame) : frame_(std::move(frame)) {}

uint64_t Frame::GetDelayMs() const { return frame_.curr_delay_ms(); }

std::string Frame::GetImage() { return std::string(GetImageRef()); }

absl::string_view Frame::GetImageRef() {
  absl::Span<const uint8_t> image_data = frame_.image_ref();
  return StringViewFromSpanU8(image_data);
}

Frames::Frames(rust::image::Frames frames)
    : frames_(std::move(frames)) {}

std::optional<Frame> Frames::GetCurrentFrameAndAdvance() {
  std::optional<rust::image::Frame> result =
      frames_.curr_frame_and_advance();
  if (!result.has_value()) {
    return std::nullopt;
  }
  return Frame(std::move(result).value());
}

ImageDecoder::ImageDecoder(rust::image::ImageDecoder decoder)
    : decoder_(std::move(decoder)) {}

uint64_t ImageDecoder::GetWidth() { return decoder_.width(); }

uint64_t ImageDecoder::GetHeight() { return decoder_.height(); }

absl::StatusOr<ImageDecoder::Samples> ImageDecoder::ReadSamples() && {
  absl::Status status;
  const rust::image::PixelType pixel_type = decoder_.pixel_type();
  if (rs::holds_alternative<rust::image::PixelType::U8>(
          pixel_type)) {
    std::vector<uint8_t> result(decoder_.total_bytes());
    status = std::move(*this).ReadSamplesInto(absl::MakeSpan(result));
    if (!status.ok()) {
      return status;
    }
    return result;
  }
  if (rs::holds_alternative<rust::image::PixelType::U16>(
          pixel_type)) {
    // This is a uint16_t vector, respect that when calculating the size.
    std::vector<uint16_t> result(decoder_.total_bytes() / sizeof(uint16_t));
    status = std::move(*this).ReadSamplesInto(absl::MakeSpan(result));
    if (!status.ok()) {
      return status;
    }
    return result;
  }
  if (rs::holds_alternative<rust::image::PixelType::F32>(
          pixel_type)) {
    // This is a float vector, respect that when calculating the size.
    std::vector<float> result(decoder_.total_bytes() / sizeof(float));
    status = std::move(*this).ReadSamplesInto(absl::MakeSpan(result));
    if (!status.ok()) {
      return status;
    }
    return result;
  }
  LOG(FATAL) << "Unknown rust::image::PixelType";
}

absl::Status ImageDecoder::ReadSamplesIntoRaw(absl::Span<uint8_t> buffer) && {
  Format format = GetFormat();
  absl::Status status = ToStatus(std::move(decoder_).read_u8_slice(buffer));
  return status;
}

absl::Status ImageDecoder::ReadSamplesInto(absl::Span<uint8_t> buffer) && {
  CHECK(rs::holds_alternative<rust::image::PixelType::U8>(
      decoder_.pixel_type()));
  Format format = GetFormat();
  absl::Status status = ToStatus(std::move(decoder_).read_u8_slice(buffer));
  return status;
}
absl::Status ImageDecoder::ReadSamplesInto(absl::Span<uint16_t> buffer) && {
  CHECK(rs::holds_alternative<rust::image::PixelType::U16>(
      decoder_.pixel_type()));
  Format format = GetFormat();
  absl::Status status = ToStatus(std::move(decoder_).read_u16_slice(buffer));
  return status;
}
absl::Status ImageDecoder::ReadSamplesInto(absl::Span<float> buffer) && {
  CHECK(rs::holds_alternative<rust::image::PixelType::F32>(
      decoder_.pixel_type()));
  Format format = GetFormat();
  absl::Status status = ToStatus(std::move(decoder_).read_f32_slice(buffer));
  return status;
}

void ImageDecoder::SetBackgroundColor(std::array<uint8_t, 4> color_8bit,
                                      std::array<uint16_t, 4> color_16bit) {
  uint32_t color_8_bit = (static_cast<uint32_t>(color_8bit[3]) << 24) |
                         (static_cast<uint32_t>(color_8bit[2]) << 16) |
                         (static_cast<uint32_t>(color_8bit[1]) << 8) |
                         (static_cast<uint32_t>(color_8bit[0]));
  uint64_t color_16_bit = (static_cast<uint64_t>(color_16bit[3]) << 48) |
                          (static_cast<uint64_t>(color_16bit[2]) << 32) |
                          (static_cast<uint64_t>(color_16bit[1]) << 16) |
                          (static_cast<uint64_t>(color_16bit[0]));

  decoder_.set_background_sustitution(color_8_bit, color_16_bit);
}

void ImageDecoder::SetLimits(uint64_t max_alloc) {
  static_cast<void>(decoder_.set_limits(max_alloc));
}

bool ImageDecoder::IsAnimated() const { return decoder_.is_animated(); }

absl::StatusOr<Frames> ImageDecoder::GetAllFrames() && {
  Format format = GetFormat();
  rs_std::Result<rust::image::Frames, rs::Vec<uint8_t>> result =
      std::move(decoder_).all_frames();
  if (!result.has_value()) {
    rs::Vec<uint8_t> err_msg_vec = std::move(result).err();
    absl::string_view err_msg = StringViewFromVecU8(err_msg_vec);
    return absl::InternalError(err_msg);
  }

  return Frames(std::move(result).value());
}

PixelType ImageDecoder::GetPixelType() {
  const rust::image::PixelType pixel_type = decoder_.pixel_type();
  if (rs::holds_alternative<rust::image::PixelType::U8>(
          pixel_type)) {
    return PixelType::kUint8;
  }
  if (rs::holds_alternative<rust::image::PixelType::U16>(
          pixel_type)) {
    return PixelType::kUint16;
  }
  if (rs::holds_alternative<rust::image::PixelType::F32>(
          pixel_type)) {
    return PixelType::kFloat32;
  }
  LOG(FATAL) << "Unknown rust::image::PixelType";
}

ColorType ImageDecoder::GetColorType() {
  const rust::image::ColorType color_type = decoder_.color_type();
  if (rs::holds_alternative<rust::image::ColorType::L>(color_type)) {
    return ColorType::kL;
  }
  if (rs::holds_alternative<rust::image::ColorType::La>(
          color_type)) {
    return ColorType::kLa;
  }
  if (rs::holds_alternative<rust::image::ColorType::Rgb>(
          color_type)) {
    return ColorType::kRgb;
  }
  if (rs::holds_alternative<rust::image::ColorType::Rgba>(
          color_type)) {
    return ColorType::kRgba;
  }
  LOG(FATAL) << "Unknown rust::image::ColorType";
}

Strides ImageDecoder::GetStrides() {
  rust::image::Strides strides = decoder_.strides();
  return Strides{
      .width = strides.width,
      .height = strides.height,
      .channels = strides.channels,
  };
}

Format ImageDecoder::GetFormat() const {
  return FromRustFormat(decoder_.format());
}

bool ImageDecoder::IsCmyk() const { return decoder_.is_cmyk(); }

bool ImageDecoder::HasPalette() const { return decoder_.has_palette(); }

std::optional<uint8_t> ImageDecoder::GetInputBitDepth() const {
  return decoder_.bit_depth();
}

absl::StatusOr<std::optional<std::string>> ImageDecoder::GetIccProfile() {
  return GetMetadata(decoder_.icc_profile());
}

absl::StatusOr<std::optional<std::string>> ImageDecoder::GetExifMetadata() {
  return GetMetadata(decoder_.exif_metadata());
}

absl::StatusOr<std::optional<std::string>> ImageDecoder::GetXmpMetadata() {
  return GetMetadata(decoder_.xmp_metadata());
}

absl::StatusOr<std::optional<std::string>> ImageDecoder::GetIptcMetadata() {
  return GetMetadata(decoder_.iptc_metadata());
}

absl::StatusOr<ImageReader> ImageReader::NewFromFile(
    absl::string_view filepath) {
  rs_std::Result<rust::reader::ImageReader, rs::Vec<uint8_t>>
      reader = rust::reader::ImageReader::new_from_file(
          absl::Span<const uint8_t>(
              reinterpret_cast<const uint8_t*>(filepath.data()),
              filepath.size()));
  if (!reader.has_value()) {
    // NOTE: b/351976355 - Find a better error code for this Rust error.
    return absl::InternalError(StringViewFromVecU8(std::move(reader).err()));
  }
  return ImageReader(std::move(reader).value());
}

ImageReader::ImageReader(absl::string_view input) {
  // The standard should actually guarantee that the alignment of `char` is the
  // lowest possible alignment value, 1. But let's double-check that we and the
  // compiler are on the same page.
  static_assert(alignof(const char) <= alignof(const uint8_t),
                "We need to keep the pointer to `vec`'s data aligned after the "
                "conversion to char.");
  reader_ = rust::reader::ImageReader::new_in_memory(
      absl::Span<const uint8_t>(reinterpret_cast<const uint8_t*>(input.data()),
                                input.size()));
}

ImageReader::ImageReader(rust::reader::ImageReader reader)
    : reader_(std::move(reader)) {}

void ImageReader::SetFormat(Format format) {
  reader_.set_format(ToRustFormat(format));
}

absl::StatusOr<ImageDecoder> ImageReader::IntoDecoder() && {
  rs_std::Result<rust::image::ImageDecoder, rs::Vec<uint8_t>>
      decoder = std::move(reader_).into_decoder();
  if (!decoder.has_value()) {
    return absl::InvalidArgumentError(
        StringViewFromVecU8(std::move(decoder).err()));
  }
  return ImageDecoder(std::move(decoder).value());
}

}  // namespace security::pixel_bridge
