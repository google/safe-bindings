#include "text_decoder.h"

#include <optional>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "support/rs/result.h"
#include "support/rs/str_ref.h"
#include "crubit/alloc.h"
#include "crubit/rust.h"

namespace security {

absl::StatusOr<DecodedText> DecodedText::ToUtf8(absl::string_view input,
                                                absl::string_view encoding) {
  std::optional<rs::StrRef> enc_str_ref = rs::StrRef::FromUtf8(encoding);
  if (!enc_str_ref.has_value()) {
    return absl::InvalidArgumentError(
        "encoding specification is not an UTF-8 string");
  }
  rs::Result<rs::String, rs::String> result =
      rust::decode_to_utf8(input, *enc_str_ref);
  if (!result.has_value()) {
    // The only way this can fail is due invalid input, therefore we return an
    // InvalidArgumentError instead of a more generic InternalError.
    return absl::InvalidArgumentError(result.err().as_str().to_string_view());
  }
  return DecodedText(std::move(result).value());
}

}  // namespace security
