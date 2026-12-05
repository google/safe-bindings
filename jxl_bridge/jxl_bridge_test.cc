#include "jxl_bridge.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "rust/jxl_bridge_rs.h"

namespace safe_bindings::jxl_bridge {

namespace {

using ::testing::ElementsAre;
using ::testing::HasSubstr;
using ::testing::status::IsOkAndHolds;
using ::testing::status::StatusIs;

TEST(JxlBridgeTest, HasJxlSignatureReturnsFalseForEmptyInput) {
  EXPECT_FALSE(HasJxlSignature(absl::Span<const uint8_t>()));
}

TEST(JxlBridgeTest, HasJxlSignatureReturnsFalseForNonJxl) {
  const uint8_t data[] = {0x01, 0x02, 0x03, 0x04};
  EXPECT_FALSE(HasJxlSignature(data));
}

TEST(JxlBridgeTest, HasJxlSignatureReturnsTrueForCodestream) {
  const uint8_t sig[] = {0xff, 0x0a, 0x00, 0x00};
  EXPECT_TRUE(HasJxlSignature(sig));
}

TEST(JxlBridgeTest, HasJxlSignatureReturnsTrueForContainer) {
  const uint8_t sig[] = {0x00, 0x00, 0x00, 0x0c, 'J',  'X',
                         'L',  ' ',  0x0d, 0x0a, 0x87, 0x0a};
  EXPECT_TRUE(HasJxlSignature(sig));
}

TEST(JxlBridgeTest, DecodeHeaderFailsOnInvalidData) {
  JxlDecoder decoder;
  const uint8_t bad_data[] = {0x01, 0x02, 0x03, 0x04, 0x05};
  absl::Span<const uint8_t> span(bad_data);
  EXPECT_THAT(decoder.DecodeHeader(span),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(JxlBridgeTest, DecodeFrameFailsWithoutHeader) {
  JxlDecoder decoder;
  std::vector<uint8_t> output(100);
  absl::Span<const uint8_t> empty_span;
  EXPECT_THAT(decoder.DecodeFrame(empty_span, ChannelLayout::Rgb, DataType::U8,
                                  absl::MakeSpan(output)),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}

TEST(JxlBridgeTest, NumChannelsReturnsCorrectValues) {
  EXPECT_EQ(NumChannels(ChannelLayout::Grayscale), 1);
  EXPECT_EQ(NumChannels(ChannelLayout::GrayscaleAlpha), 2);
  EXPECT_EQ(NumChannels(ChannelLayout::Rgb), 3);
  EXPECT_EQ(NumChannels(ChannelLayout::Rgba), 4);
  EXPECT_EQ(NumChannels(ChannelLayout::Cmyk), 4);
}

TEST(JxlBridgeTest, BytesPerSampleReturnsCorrectValues) {
  EXPECT_EQ(BytesPerSample(DataType::U8), 1);
  EXPECT_EQ(BytesPerSample(DataType::U16), 2);
  EXPECT_EQ(BytesPerSample(DataType::F32), 4);
  EXPECT_EQ(BytesPerSample(DataType::F16), 2);
}

TEST(JxlBridgeTest, PanicAcrossFfiIsCaughtAndPoisonsDecoder) {
  // JxlDecoder keeps its Rust decoder private, so call the Crubit binding
  // directly. Every call below goes through a generated extern "C" thunk.
  std::optional<jxl_bridge_rs::decoder::JxlBridgeDecoder> decoder(
      jxl_bridge_rs::decoder::JxlBridgeDecoder::new_());
  EXPECT_THAT(decoder->panic_for_testing(),
              StatusIs(absl::StatusCode::kInternal,
                       HasSubstr("Rust panic caught in jxl_bridge: "
                                 "panic_for_testing")));
  EXPECT_FALSE(decoder->has_more_frames());

  // The decoder is poisoned: later calls fail without re-entering jxl-rs.
  const uint8_t sig[] = {0xff, 0x0a};
  EXPECT_THAT(
      decoder->decode_header(absl::Span<const uint8_t>(sig)),
      StatusIs(absl::StatusCode::kInternal,
               HasSubstr("Decoder is poisoned after a previous panic")));
  EXPECT_THAT(
      decoder->panic_for_testing(),
      StatusIs(absl::StatusCode::kInternal,
               HasSubstr("Decoder is poisoned after a previous panic")));

  // Destroying the poisoned decoder runs the Rust drop glue through the Crubit
  // thunk, outside catch_unwind; a panic there would abort this test.
  decoder.reset();
}

}  // namespace
}  // namespace safe_bindings::jxl_bridge
