#include "pixel_bridge.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_replace.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "test_utils/file_utils.h"

namespace security::pixel_bridge {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using ::testing::ElementsAre;
using ::testing::HasSubstr;
using ::testing::Not;
using ::testing::Optional;

constexpr absl::string_view kTestdataDir = "pixel_bridge/testdata";

std::string GetTestdataPath(absl::string_view filename) {
  return security::safe_bindings::test_utils::GetTestdataPath(kTestdataDir,
                                                              filename);
}

absl::StatusOr<std::string> ReadTestdataFile(absl::string_view filename) {
  return security::safe_bindings::test_utils::ReadTestdataFile(kTestdataDir,
                                                               filename);
}

std::string SanitizeFilenameForTestName(absl::string_view filename) {
  // GoogleTest test names may only include alphanumeric characters and
  // underscores.
  return absl::StrReplaceAll(filename, {{"-", "_"}, {".", "_"}});
}

std::string MakeSolidRgbaBytes(int pixel_count, std::array<uint8_t, 4> rgba) {
  std::string bytes;
  bytes.reserve(pixel_count * rgba.size());
  for (int i = 0; i < pixel_count; ++i) {
    for (uint8_t channel : rgba) {
      bytes.push_back(static_cast<char>(channel));
    }
  }
  return bytes;
}

struct TiffFixtureSpec {
  absl::string_view filename;
  uint64_t width;
  uint64_t height;
  ColorType color_type;
  PixelType pixel_type;
  uintptr_t channels;
};

constexpr std::array<TiffFixtureSpec, 6> kTiffFixtures = {{
    {"alpha_associated.tiff", 1, 1, ColorType::kRgba, PixelType::kUint8, 4},
    {"alpha_missing.tiff", 1, 1, ColorType::kRgba, PixelType::kUint8, 4},
    {"alpha_straight.tiff", 1, 1, ColorType::kRgba, PixelType::kUint8, 4},
    {"rgb8_17x13.tiff", 17, 13, ColorType::kRgb, PixelType::kUint8, 3},
    {"rgb8_32x24_multistrip.tiff", 32, 24, ColorType::kRgb, PixelType::kUint8,
     3},
    {"rgb8_3x3.tiff", 3, 3, ColorType::kRgb, PixelType::kUint8, 3},
}};

class PixelBridgeFileTest : public testing::TestWithParam<TiffFixtureSpec> {
 protected:
  void SetUp() override {
    filepath_ = GetTestdataPath(GetParam().filename);
    absl::StatusOr<std::string> contents =
        security::safe_bindings::test_utils::ReadFileBytes(filepath_);
    ASSERT_THAT(contents, IsOk());
    file_content_ = std::move(*contents);
  }

  std::string filepath_;
  std::string file_content_;
};

TEST_P(PixelBridgeFileTest, InstantiateReaderFile) {
  const TiffFixtureSpec& spec = GetParam();
  SCOPED_TRACE(absl::StrCat("Testing file: ", filepath_));
  absl::StatusOr<ImageReader> reader = ImageReader::NewFromFile(filepath_);
  ASSERT_THAT(reader, IsOk());
  absl::StatusOr<ImageDecoder> decoder = std::move(*reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());
  EXPECT_EQ(decoder->GetFormat(), Format::kTiff);
  EXPECT_EQ(decoder->GetWidth(), spec.width);
  EXPECT_EQ(decoder->GetHeight(), spec.height);
  EXPECT_EQ(decoder->GetColorType(), spec.color_type);
  EXPECT_EQ(decoder->GetPixelType(), spec.pixel_type);
  EXPECT_FALSE(decoder->IsAnimated());

  Strides strides = decoder->GetStrides();
  EXPECT_EQ(strides.channels, 1);
  EXPECT_EQ(strides.width, spec.channels);
  EXPECT_EQ(strides.height, spec.width * spec.channels);
}

TEST_P(PixelBridgeFileTest, InstantiateReaderBytes) {
  const TiffFixtureSpec& spec = GetParam();
  SCOPED_TRACE(absl::StrCat("Testing file: ", filepath_));
  ImageReader reader(file_content_);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());
  absl::StatusOr<ImageDecoder::Samples> samples =
      std::move(*decoder).ReadSamples();
  ASSERT_THAT(samples, IsOk());
  ASSERT_TRUE(std::holds_alternative<std::vector<uint8_t>>(*samples));
  EXPECT_EQ(std::get<std::vector<uint8_t>>(*samples).size(),
            spec.width * spec.height * spec.channels);
}

INSTANTIATE_TEST_SUITE_P(
    PixelBridgeFileTestInstance, PixelBridgeFileTest,
    testing::ValuesIn(kTiffFixtures),
    [](const testing::TestParamInfo<PixelBridgeFileTest::ParamType>& info) {
      return SanitizeFilenameForTestName(info.param.filename);
    });

TEST(PixelBridgeTest, DecodeRgb8TiffExactSamples) {
  absl::StatusOr<std::string> file_contents = ReadTestdataFile("rgb8_3x3.tiff");
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());

  absl::StatusOr<ImageDecoder::Samples> samples =
      std::move(*decoder).ReadSamples();
  ASSERT_THAT(samples, IsOk());
  ASSERT_TRUE(std::holds_alternative<std::vector<uint8_t>>(*samples));
  EXPECT_THAT(
      std::get<std::vector<uint8_t>>(*samples),
      ElementsAre(255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0, 0, 255, 255,
                  255, 0, 255, 0, 0, 0, 128, 128, 128, 255, 255, 255));
}

TEST(PixelBridgeTest, ReadSamplesIntoRaw) {
  absl::StatusOr<std::string> file_contents =
      ReadTestdataFile("bitdepth_8_rgb.png");
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());
  ASSERT_EQ(decoder->GetWidth(), 2);
  ASSERT_EQ(decoder->GetHeight(), 2);
  ASSERT_EQ(decoder->GetColorType(), ColorType::kRgb);
  ASSERT_EQ(decoder->GetPixelType(), PixelType::kUint8);

  std::vector<uint8_t> raw_buffer(2 * 2 * 3);
  ASSERT_THAT(
      std::move(*decoder).ReadSamplesIntoRaw(absl::MakeSpan(raw_buffer)),
      IsOk());
  EXPECT_THAT(raw_buffer,
              ElementsAre(255, 0, 0, 0, 255, 0, 0, 0, 255, 10, 20, 30));
}

TEST(PixelBridgeTest, ReadSamplesIntoRawInsufficientBuffer) {
  absl::StatusOr<std::string> file_contents = ReadTestdataFile("rgb8_2x2.jpg");
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());
  ASSERT_EQ(decoder->GetWidth(), 2);
  ASSERT_EQ(decoder->GetHeight(), 2);
  ASSERT_EQ(decoder->GetColorType(), ColorType::kRgb);
  ASSERT_EQ(decoder->GetPixelType(), PixelType::kUint8);

  std::vector<uint8_t> raw_buffer(4);
  // Assert Not(HasSubstr("Rust panic caught")) so OSS kInternal mapping in
  // ToStatus (pixel_bridge.cc) cannot mask a caught Rust panic.
  EXPECT_THAT(
      std::move(*decoder).ReadSamplesIntoRaw(absl::MakeSpan(raw_buffer)),
      StatusIs(absl::StatusCode::kInternal,
               Not(HasSubstr("Rust panic caught"))));
}

TEST(PixelBridgeTest, SetBackgroundColorRgba8) {
  absl::StatusOr<std::string> file_contents =
      ReadTestdataFile("rgba8_alpha.png");
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());

  decoder->SetBackgroundColor({200, 100, 50, 255}, {0, 0, 0, 0});
  absl::StatusOr<ImageDecoder::Samples> samples =
      std::move(*decoder).ReadSamples();
  ASSERT_THAT(samples, IsOk());
  ASSERT_TRUE(std::holds_alternative<std::vector<uint8_t>>(*samples));
  // Fixture foreground pixels (3x1 RGBA8):
  //   Pixel 0: (10, 20, 30, a=0)   -> full background (200, 100, 50, 255)
  //   Pixel 1: (0, 200, 100, a=128) over (200, 100, 50, 255) with fg_a=128/255:
  //     R = 200*(127/255) = 99.6 -> 99, G = 200*(128/255)+100*(127/255) = 150,
  //     B = 100*(128/255)+50*(127/255) = 75, alpha truncates to 254 in f32 math
  //   Pixel 2: (40, 80, 120, a=255) -> unchanged foreground (40, 80, 120, 255)
  EXPECT_THAT(std::get<std::vector<uint8_t>>(*samples),
              ElementsAre(200, 100, 50, 255, 99, 150, 75, 254, 40, 80, 120,
                          255));
}

TEST(PixelBridgeTest, SetBackgroundColorLa8UsesGreenChannel) {
  absl::StatusOr<std::string> file_contents = ReadTestdataFile("la8_alpha.png");
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());

  // Distinct R/G/B values verify that grayscale background substitution uses
  // the green channel (100) rather than red (200) or blue (50).
  decoder->SetBackgroundColor({200, 100, 50, 255}, {0, 0, 0, 0});
  absl::StatusOr<ImageDecoder::Samples> samples =
      std::move(*decoder).ReadSamples();
  ASSERT_THAT(samples, IsOk());
  ASSERT_TRUE(std::holds_alternative<std::vector<uint8_t>>(*samples));
  // Fixture foreground pixels (3x1 LA8):
  //   Pixel 0: (L=50, a=0)    -> green background (100, 255)
  //   Pixel 1: (L=200, a=128) -> 200*(128/255)+100*(127/255) = 150, alpha 254
  //   Pixel 2: (L=90, a=255)  -> unchanged foreground (90, 255)
  EXPECT_THAT(std::get<std::vector<uint8_t>>(*samples),
              ElementsAre(100, 255, 150, 254, 90, 255));
}

TEST(PixelBridgeTest, SetBackgroundColorRgba16) {
  absl::StatusOr<std::string> file_contents =
      ReadTestdataFile("bitdepth_16_rgba.png");
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());

  decoder->SetBackgroundColor({0, 0, 0, 0}, {0xAABB, 0xCCDD, 0xEEFF, 0xFFFF});
  absl::StatusOr<ImageDecoder::Samples> samples =
      std::move(*decoder).ReadSamples();
  ASSERT_THAT(samples, IsOk());
  ASSERT_TRUE(std::holds_alternative<std::vector<uint16_t>>(*samples));
  // Fixture foreground pixels (3x1 RGBA16):
  //   Pixel 0: (0x1111, 0x2222, 0x3333, a=0) -> bg (0xAABB, 0xCCDD, 0xEEFF,
  //     0xFFFF)
  //   Pixel 1: (0, 0xFFFF, 0, a=0x8000) blended over (43707, 52445, 61183):
  //     R = 43707*(32767/65535) = 21853,
  //     G = 65535*(32768/65535)+52445*(32767/65535) = 58990,
  //     B = 61183*(32767/65535) = 30591, A = 0xFFFF
  //   Pixel 2: (0x1234, 0x5678, 0x9ABC, a=0xFFFF) -> unchanged foreground
  EXPECT_THAT(std::get<std::vector<uint16_t>>(*samples),
              ElementsAre(0xAABB, 0xCCDD, 0xEEFF, 0xFFFF, 21853, 58990, 30591,
                          0xFFFF, 0x1234, 0x5678, 0x9ABC, 0xFFFF));
}

struct FormatTestCase {
  absl::string_view filename;
  Format expected_format;
};

class PixelBridgeFormatTest : public testing::TestWithParam<FormatTestCase> {};

TEST_P(PixelBridgeFormatTest, GetFormat) {
  const FormatTestCase& test = GetParam();
  SCOPED_TRACE(test.filename);
  absl::StatusOr<std::string> file_contents = ReadTestdataFile(test.filename);
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());
  EXPECT_EQ(decoder->GetFormat(), test.expected_format);
}

INSTANTIATE_TEST_SUITE_P(
    PixelBridgeFormatTestInstance, PixelBridgeFormatTest,
    testing::ValuesIn(std::to_array<FormatTestCase>({
        {"bitdepth_8_rgb.png", Format::kPng},
        {"rgb8_2x2.jpg", Format::kJpeg},
        {"rgb8_3x3.tiff", Format::kTiff},
        {"animated_3frames.gif", Format::kGif},
        {"animated_3frames.webp", Format::kWebP},
    })),
    [](const testing::TestParamInfo<PixelBridgeFormatTest::ParamType>& info) {
      return SanitizeFilenameForTestName(info.param.filename);
    });

class PixelBridgeAnimatedFramesTest
    : public testing::TestWithParam<FormatTestCase> {};

TEST_P(PixelBridgeAnimatedFramesTest, DecodesFramesAndDelays) {
  const FormatTestCase& test = GetParam();
  SCOPED_TRACE(test.filename);
  absl::StatusOr<std::string> file_contents = ReadTestdataFile(test.filename);
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());
  EXPECT_EQ(decoder->GetFormat(), test.expected_format);
  EXPECT_TRUE(decoder->IsAnimated());

  absl::StatusOr<Frames> frames = std::move(*decoder).GetAllFrames();
  ASSERT_THAT(frames, IsOk());

  static constexpr std::array<uint64_t, 3> kExpectedDelaysMs = {100, 250, 500};
  static constexpr std::array<std::array<uint8_t, 4>, 3> kExpectedRgba = {{
      {255, 0, 0, 255},
      {0, 255, 0, 255},
      {0, 0, 255, 255},
  }};
  static_assert(kExpectedDelaysMs.size() == kExpectedRgba.size());

  size_t frame_count = 0;
  while (std::optional<Frame> frame = frames->GetCurrentFrameAndAdvance()) {
    SCOPED_TRACE(frame_count);
    ASSERT_LT(frame_count, kExpectedDelaysMs.size());
    EXPECT_EQ(frame->GetDelayMs(), kExpectedDelaysMs[frame_count]);
    std::string expected_bytes =
        MakeSolidRgbaBytes(/*pixel_count=*/4, kExpectedRgba[frame_count]);
    EXPECT_EQ(frame->GetImageRef(), expected_bytes);
    EXPECT_EQ(frame->GetImage(), expected_bytes);
    ++frame_count;
  }
  EXPECT_EQ(frame_count, kExpectedDelaysMs.size());
}

INSTANTIATE_TEST_SUITE_P(
    PixelBridgeAnimatedFramesTestInstance, PixelBridgeAnimatedFramesTest,
    testing::ValuesIn(std::to_array<FormatTestCase>({
        {"animated_3frames.gif", Format::kGif},
        {"animated_3frames.webp", Format::kWebP},
    })),
    [](const testing::TestParamInfo<PixelBridgeAnimatedFramesTest::ParamType>&
           info) {
      return SanitizeFilenameForTestName(info.param.filename);
    });

TEST(PixelBridgeTest, SetFormatEnforcement) {
  absl::StatusOr<std::string> file_contents = ReadTestdataFile("rgb8_3x3.tiff");
  ASSERT_THAT(file_contents, IsOk());

  // Case 1: Set incorrect format (e.g. PNG) for a TIFF file.
  {
    ImageReader reader(*file_contents);
    reader.SetFormat(Format::kPng);
    EXPECT_THAT(std::move(reader).IntoDecoder(),
                StatusIs(absl::StatusCode::kInvalidArgument));
  }

  // Case 2: Set correct format (TIFF) for a TIFF file.
  {
    ImageReader reader(*file_contents);
    reader.SetFormat(Format::kTiff);
    EXPECT_THAT(std::move(reader).IntoDecoder(), IsOk());
  }
}

struct BitDepthTestCase {
  absl::string_view filename;
  uint8_t expected_bit_depth = 0;
};

class PixelBridgeBitDepthTest
    : public testing::TestWithParam<BitDepthTestCase> {};

TEST_P(PixelBridgeBitDepthTest, TestGetInputBitDepth) {
  const BitDepthTestCase& test = GetParam();
  SCOPED_TRACE(test.filename);
  absl::StatusOr<std::string> file_contents = ReadTestdataFile(test.filename);
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());

  EXPECT_THAT(decoder->GetInputBitDepth(), Optional(test.expected_bit_depth));
}

INSTANTIATE_TEST_SUITE_P(
    PixelBridgeBitDepthTestInstance, PixelBridgeBitDepthTest,
    testing::ValuesIn(std::to_array<BitDepthTestCase>({
        {"bitdepth_8_rgb.png", 8},
        {"bitdepth_16_rgba.png", 16},
    })),
    [](const testing::TestParamInfo<PixelBridgeBitDepthTest::ParamType>& info) {
      return SanitizeFilenameForTestName(info.param.filename);
    });

struct PaletteTestCase {
  absl::string_view filename;
  bool has_palette = false;
};

class PixelBridgePaletteTest : public testing::TestWithParam<PaletteTestCase> {
};

TEST_P(PixelBridgePaletteTest, TestHasPalette) {
  const PaletteTestCase& test = GetParam();
  SCOPED_TRACE(test.filename);
  absl::StatusOr<std::string> file_contents = ReadTestdataFile(test.filename);
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());

  EXPECT_EQ(decoder->HasPalette(), test.has_palette);
}

INSTANTIATE_TEST_SUITE_P(
    PixelBridgePaletteTestInstance, PixelBridgePaletteTest,
    testing::ValuesIn(std::to_array<PaletteTestCase>({
        {"bitdepth_8_rgb.png", false},
        {"bitdepth_16_rgba.png", false},
        {"rgb8_2x2.jpg", false},
        {"rgb8_3x3.tiff", false},
        {"animated_3frames.gif", false},
        {"animated_3frames.webp", false},
    })),
    [](const testing::TestParamInfo<PixelBridgePaletteTest::ParamType>& info) {
      return SanitizeFilenameForTestName(info.param.filename);
    });

struct CmykTestCase {
  absl::string_view filename;
  bool is_cmyk = false;
};

class PixelBridgeCmykTest : public testing::TestWithParam<CmykTestCase> {};

TEST_P(PixelBridgeCmykTest, TestIsCmyk) {
  const CmykTestCase& test = GetParam();
  SCOPED_TRACE(test.filename);
  absl::StatusOr<std::string> file_contents = ReadTestdataFile(test.filename);
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());

  EXPECT_EQ(decoder->IsCmyk(), test.is_cmyk);
}

INSTANTIATE_TEST_SUITE_P(
    PixelBridgeCmykTestInstance, PixelBridgeCmykTest,
    testing::ValuesIn(std::to_array<CmykTestCase>({
        {"cmyk8_2x2.tif", true},
        {"rgb8_3x3.tiff", false},
        {"rgb8_2x2.jpg", false},
        {"bitdepth_8_rgb.png", false},
        {"animated_3frames.webp", false},
    })),
    [](const testing::TestParamInfo<PixelBridgeCmykTest::ParamType>& info) {
      return SanitizeFilenameForTestName(info.param.filename);
    });

TEST(PixelBridgeTest, DecodeCmyk8TiffConvertsToRgb) {
  absl::StatusOr<std::string> file_contents = ReadTestdataFile("cmyk8_2x2.tif");
  ASSERT_THAT(file_contents, IsOk());
  ImageReader reader(*file_contents);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());
  EXPECT_EQ(decoder->GetFormat(), Format::kTiff);
  EXPECT_TRUE(decoder->IsCmyk());
  EXPECT_EQ(decoder->GetWidth(), 2);
  EXPECT_EQ(decoder->GetHeight(), 2);
  EXPECT_EQ(decoder->GetColorType(), ColorType::kRgb);
  EXPECT_EQ(decoder->GetPixelType(), PixelType::kUint8);

  absl::StatusOr<ImageDecoder::Samples> samples =
      std::move(*decoder).ReadSamples();
  ASSERT_THAT(samples, IsOk());
  ASSERT_TRUE(std::holds_alternative<std::vector<uint8_t>>(*samples));
  EXPECT_THAT(
      std::get<std::vector<uint8_t>>(*samples),
      ElementsAre(255, 255, 255, 0, 0, 0, 0, 255, 255, 255, 0, 255));
}

constexpr absl::string_view kJxlCodestreamRgb8File = "rgb8_3x3_lossless.jxl";

#ifdef PIXEL_BRIDGE_ENABLE_JXL
constexpr absl::string_view kJxlContainerRgb16File = "rgb16_2x1_container.jxl";
TEST(PixelBridgeJxlTest, DecodeJxlCodestreamRgb8) {
  absl::StatusOr<std::string> jxl_bytes =
      ReadTestdataFile(kJxlCodestreamRgb8File);
  ASSERT_THAT(jxl_bytes, IsOk());
  ImageReader reader(*jxl_bytes);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());
  EXPECT_EQ(decoder->GetFormat(), Format::kJxl);
  EXPECT_EQ(decoder->GetWidth(), 3);
  EXPECT_EQ(decoder->GetHeight(), 3);
  EXPECT_EQ(decoder->GetColorType(), ColorType::kRgb);
  EXPECT_EQ(decoder->GetPixelType(), PixelType::kUint8);
  EXPECT_THAT(decoder->GetInputBitDepth(), Optional(8));

  absl::StatusOr<ImageDecoder::Samples> samples =
      std::move(*decoder).ReadSamples();
  ASSERT_THAT(samples, IsOk());
  ASSERT_TRUE(std::holds_alternative<std::vector<uint8_t>>(*samples));
  EXPECT_THAT(
      std::get<std::vector<uint8_t>>(*samples),
      ElementsAre(255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0, 0, 255, 255,
                  255, 0, 255, 0, 0, 0, 128, 128, 128, 255, 255, 255));
}

TEST(PixelBridgeJxlTest, DecodeJxlContainerRgb16) {
  absl::StatusOr<std::string> jxl_bytes =
      ReadTestdataFile(kJxlContainerRgb16File);
  ASSERT_THAT(jxl_bytes, IsOk());
  ImageReader reader(*jxl_bytes);
  absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
  ASSERT_THAT(decoder, IsOk());
  EXPECT_EQ(decoder->GetFormat(), Format::kJxl);
  EXPECT_EQ(decoder->GetWidth(), 2);
  EXPECT_EQ(decoder->GetHeight(), 1);
  EXPECT_EQ(decoder->GetColorType(), ColorType::kRgb);
  EXPECT_EQ(decoder->GetPixelType(), PixelType::kUint16);
  EXPECT_THAT(decoder->GetInputBitDepth(), Optional(16));

  absl::StatusOr<ImageDecoder::Samples> samples =
      std::move(*decoder).ReadSamples();
  ASSERT_THAT(samples, IsOk());
  ASSERT_TRUE(std::holds_alternative<std::vector<uint16_t>>(*samples));
  EXPECT_THAT(std::get<std::vector<uint16_t>>(*samples),
              ElementsAre(65535, 0, 0, 0, 32768, 65535));
}

TEST(PixelBridgeJxlTest, SetFormatJxlEnforcement) {
  absl::StatusOr<std::string> jxl_bytes =
      ReadTestdataFile(kJxlCodestreamRgb8File);
  ASSERT_THAT(jxl_bytes, IsOk());

  {
    ImageReader reader(*jxl_bytes);
    reader.SetFormat(Format::kPng);
    EXPECT_THAT(std::move(reader).IntoDecoder(),
                StatusIs(absl::StatusCode::kInvalidArgument));
  }

  {
    ImageReader reader(*jxl_bytes);
    reader.SetFormat(Format::kJxl);
    absl::StatusOr<ImageDecoder> decoder = std::move(reader).IntoDecoder();
    ASSERT_THAT(decoder, IsOk());
    EXPECT_EQ(decoder->GetFormat(), Format::kJxl);
  }
}
#else
TEST(PixelBridgeJxlTest, JxlDisabledReturnsError) {
  absl::StatusOr<std::string> jxl_bytes =
      ReadTestdataFile(kJxlCodestreamRgb8File);
  ASSERT_THAT(jxl_bytes, IsOk());
  ImageReader reader(*jxl_bytes);
  EXPECT_THAT(std::move(reader).IntoDecoder(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}
#endif

}  // namespace
}  // namespace security::pixel_bridge
