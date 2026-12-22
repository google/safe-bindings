#include "crubit/rust.h"

#include <gtest/gtest.h>
#include "absl/strings/string_view.h"
#include "support/rs/result.h"
#include "support/rs/str_ref.h"
#include "crubit/alloc.h"

namespace {

TEST(TextDecoderTest, Decode) {
  static constexpr absl::string_view kInput = "Le Grande-All\xe9 Hotel";
  static constexpr rs::StrRef kEncoding("ISO-8859-1");
  static constexpr absl::string_view kExpectedOutput =
      "Le Grande-All\xc3\xa9 Hotel";
  rs::Result<rs::String, rs::String> result =
      rust::decode_to_utf8(kInput, kEncoding);
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result.value().as_str().to_string_view(), kExpectedOutput);
}

TEST(TextDecoderTest, DecodeEmpty) {
  static constexpr rs::StrRef kEncoding("UTF-8");
  const absl::string_view empty_default;
  ASSERT_EQ(empty_default.data(), nullptr);
  ASSERT_EQ(empty_default.size(), 0);
  rs::Result<rs::String, rs::String> result =
      rust::decode_to_utf8(empty_default, kEncoding);
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result.value().as_str().to_string_view(), "");

  static constexpr absl::string_view kEmptyLiteral = "";
  rs::Result<rs::String, rs::String> literal_result =
      rust::decode_to_utf8(kEmptyLiteral, kEncoding);
  ASSERT_TRUE(literal_result.has_value());
  EXPECT_EQ(literal_result.value().as_str().to_string_view(), "");
}

TEST(TextDecoderTest, DecodeInvalidEncoding) {
  static constexpr absl::string_view kInput = "abc";
  static constexpr rs::StrRef kEncoding("invalid-encoding");
  rs::Result<rs::String, rs::String> result =
      rust::decode_to_utf8(kInput, kEncoding);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.err().as_str().to_string_view(),
            "Unknown encoding: invalid-encoding");
}

}  // namespace
