#include "text_decoder.h"

#include <utility>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"

namespace security {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using ::testing::Eq;

TEST(TextDecoderTest, Decode) {
  static constexpr absl::string_view kInput = "Le Grande-All\xe9 Hotel";
  static constexpr absl::string_view kEncoding("ISO-8859-1");
  absl::StatusOr<DecodedText> decoded_text =
      DecodedText::ToUtf8(kInput, kEncoding);
  ASSERT_THAT(decoded_text, IsOk());
  EXPECT_THAT(decoded_text->decoded(), Eq("Le Grande-All\xc3\xa9 Hotel"));
}

TEST(TextDecoderTest, InvalidEncodingStr) {
  static constexpr absl::string_view kInput = "abc";
  // The string in `kEncoding` is not a valid UTF-8 string.
  static constexpr absl::string_view kEncoding("\x80");
  EXPECT_THAT(DecodedText::ToUtf8(kInput, kEncoding),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(TextDecoderTest, InvalidEncoding) {
  static constexpr absl::string_view kInput = "abc";
  static constexpr absl::string_view kInvalidEncoding("čtyřlístek na výletě");
  EXPECT_THAT(DecodedText::ToUtf8(kInput, kInvalidEncoding),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(TextDecoderTest, Utf8) {
  static constexpr absl::string_view kTashiDelek = "བཀྲ་ཤིས་བདེ་ལེགས";
  static constexpr absl::string_view kEncoding("UTF-8");
  absl::StatusOr<DecodedText> decoded_text =
      DecodedText::ToUtf8(kTashiDelek, kEncoding);
  ASSERT_THAT(decoded_text, IsOk());
  EXPECT_THAT(decoded_text->decoded(), Eq(kTashiDelek));
}

TEST(TextDecoderTest, Utf16) {
  static constexpr absl::string_view kHello("\xFF\xFEH\0i\0", 6);
  static constexpr absl::string_view kEncoding("UTF-16");
  absl::StatusOr<DecodedText> decoded_text =
      DecodedText::ToUtf8(kHello, kEncoding);
  ASSERT_THAT(decoded_text, IsOk());
  EXPECT_THAT(decoded_text->decoded(), Eq("Hi"));
}

template <typename T>
concept CanCallDecoded = requires(T x) { std::forward<T>(x).decoded(); };

static_assert(CanCallDecoded<const DecodedText&>);
static_assert(CanCallDecoded<DecodedText&>);
static_assert(!CanCallDecoded<DecodedText&&>);
static_assert(!CanCallDecoded<const DecodedText&&>);

}  // namespace
}  // namespace security
