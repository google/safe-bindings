#include <array>
#include <cstdint>
#include <utility>

#include "crubit_helpers/string_conversions.h"
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/strings/string_view.h"
#include "support/rs_std/result.h"
#include "support/rs_std/slice_ref.h"
#include "support/rs_std/vec.h"
#include "crubit/rust.h"

namespace rust {
namespace {

using ::security::crubit_helpers::StringViewFromVecU8;

static_assert(static_cast<int>(tiff::In::PRIMARY) == 0);
static_assert(static_cast<int>(tiff::In::THUMBNAIL) == 1);

TEST(ExifBridgeTest, TagTest) {
  tag::Tag xres_tag = tag::Tag::XResolution();
  EXPECT_EQ(xres_tag.number(), 0x11a);
  EXPECT_TRUE(xres_tag.description().has_value());
}

TEST(ExifBridgeTest, ValueRationals) {
  auto rational = value::Rational::new_(1, 2);
  auto srational = value::SRational::new_(-1, 2);

  EXPECT_EQ(rational.to_f32(), 0.5f);
  EXPECT_EQ(srational.to_f64(), -0.5f);
  EXPECT_EQ(rational.num(), 1);
  EXPECT_EQ(rational.denom(), 2);
  EXPECT_EQ(srational.num(), -1);
  EXPECT_EQ(srational.denom(), 2);
}

TEST(ExifBridgeTest, ValueUInt) {
  static constexpr auto shorts = std::to_array<uint16_t>({1, 2, 3, 4});
  value::Value value_shorts = value::Value::Short(shorts);

  EXPECT_THAT(value_shorts.iter_uint(),
              testing::Optional(testing::ResultOf(
                  [](const auto& v) { return v.size(); }, testing::Eq(4))));

  EXPECT_TRUE(value_shorts.as_uint().has_value());

  EXPECT_THAT(value_shorts.get_uint(0), testing::Optional(1));
  EXPECT_THAT(value_shorts.get_uint(1), testing::Optional(2));
  EXPECT_FALSE(value_shorts.get_uint(5).has_value());
}

TEST(ExifBridgeTest, ValueNonUInt) {
  static constexpr auto floats = std::to_array<float>({1.0f, 2.0f, 3.0f, 4.0f});
  value::Value value_floats = value::Value::Float(floats);

  EXPECT_FALSE(value_floats.iter_uint().has_value());
  EXPECT_FALSE(value_floats.as_uint().has_value());
  EXPECT_FALSE(value_floats.get_uint(0).has_value());
}

TEST(ExifBridgeTest, ValueDisplayAs) {
  static constexpr auto bytes = std::to_array<uint8_t>({'0', '2', '3', '1'});
  value::Value v_undefined = value::Value::Undefined(bytes, 0);
  EXPECT_EQ(StringViewFromVecU8(
                v_undefined.display_as(tag::Tag::ExifVersion().into_inner())
                    .to_string()),
            "2.31");
  static constexpr auto shorts = std::to_array<uint16_t>({2});
  value::Value v_shorts = value::Value::Short(shorts);
  EXPECT_EQ(StringViewFromVecU8(
                v_shorts.display_as(tag::Tag::ResolutionUnit().into_inner())
                    .to_string()),
            "inch");
}

TEST(ExifBridgeTest, ParseExifOkSmokeTest) {
  static constexpr auto data = std::to_array<uint8_t>(
      {'M',  'M',  0x00, 0x2a, 0x00, 0x00, 0x00, 0x08, 0x00,
       0x01, 0x01, 0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0x01,
       0x00, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  rs_std::Result<types::TiffExifDataRs, error::Error> result =
      tiff::parse_exif(data);
  // Further tests for correctness is done in ../exif_bridge_test.cc.
  EXPECT_TRUE(result.has_value());
}

TEST(ExifBridgeTest, ParseExifError) {
  static constexpr auto data = std::to_array<uint8_t>(
      {'M',  'M',  0x00, 0x2a, 0x00, 0x00, 0x00, 0x08, 0x00,
       0x01, 0x87, 0x69, 0x00, 0x04, 0x00, 0x00, 0x00, 0x01,
       0x00, 0x00, 0x00, 0x1a, 0x00, 0x00, 0x00, 0x00, 0x00,
       0x01, 0x90, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x04,
       '0',  '2',  '3',  '1',  0x00, 0x00, 0x00, 0x08});
  rs_std::Result<types::TiffExifDataRs, error::Error> result =
      tiff::parse_exif(data);
  ASSERT_FALSE(result.has_value());
  error::Error err = std::move(result).err();
  EXPECT_EQ(err.status(), error::ErrorStatus::INVALID_FORMAT);
  EXPECT_EQ(StringViewFromVecU8(err.message()), "Unexpected next IFD");
}

TEST(ExifBridgeTest, ReaderRawSmokeTest) {
  static constexpr auto raw_exif = std::to_array<uint8_t>({
      0x49, 0x49, 0x2a, 0x00,  // Header: Little endian, 42
      0x08, 0x00, 0x00, 0x00,  // Padding: 8 bytes
      0x01, 0x00,              // Number of entries in this IFD (1)
      0x1a, 0x01,              // Tag: XResolution (0x011a)
      0x05, 0x00,              // Type: Rational (5)
      0x01, 0x00, 0x00, 0x00,  // Count: 1
      0x1a, 0x00, 0x00, 0x00,  // Value Offset: 26
      0x00, 0x00, 0x00, 0x00,  // Next IFD offset: none
      0x48, 0x00, 0x00, 0x00,  // Rational Numerator: 72
      0x01, 0x00, 0x00, 0x00   // Rational Denominator: 1
  });
  auto reader = reader::Reader::new_();
  rs_std::Result<reader::Exif, error::Error> exif = reader.read_raw(raw_exif);
  ASSERT_TRUE(exif.has_value());
  reader::Exif exif_inner = std::move(exif).value();
  EXPECT_EQ(exif_inner.buf().size(), 34);
  EXPECT_TRUE(exif_inner.little_endian());
  ASSERT_EQ(exif_inner.fields().size(), 1);
  ASSERT_TRUE(exif_inner.get_field(tag::Tag::XResolution(), tiff::In::PRIMARY)
                  .has_value());
}

TEST(ExifBridgeTest, WriterSmokeTest) {
  writer::Writer writer = writer::Writer::new_();

  // Push field
  static constexpr auto value = std::to_array<uint8_t>({'j', 'p', 'g'});
  static constexpr std::array<const rs_std::SliceRef<const uint8_t>, 1>
      ascii_values = {value};
  tiff::Field desc =
      tiff::Field::new_(tag::Tag::ImageDescription(), tiff::In::PRIMARY,
                        value::Value::Ascii(ascii_values));
  writer.push_field(&desc);

  // Set JPEG
  static constexpr auto jpeg = std::to_array<uint8_t>({'J', 'P', 'E', 'G'});
  writer.set_jpeg(jpeg, tiff::In::THUMBNAIL);

  // Set strips
  static constexpr auto strip =
      std::to_array<uint8_t>({'S', 'T', 'R', 'I', 'P'});
  static constexpr std::array<const rs_std::SliceRef<const uint8_t>, 1> strips =
      {strip};
  writer.set_strips(strips, tiff::In::THUMBNAIL);

  // Set tiles
  static constexpr auto tile = std::to_array<uint8_t>({'T', 'I', 'L', 'E'});
  static constexpr std::array<const rs_std::SliceRef<const uint8_t>, 1> tiles =
      {tile};
  writer.set_tiles(tiles, tiff::In::PRIMARY);

  rs_std::Result<rs::Vec<uint8_t>, error::Error> result = writer.write(false);
  ASSERT_TRUE(result.has_value());
}

}  // namespace
}  // namespace rust
