#ifndef SAFE_BINDINGS_TEXT_DECODER_TEXT_DECODER_H_
#define SAFE_BINDINGS_TEXT_DECODER_TEXT_DECODER_H_

#include <utility>

#include "absl/base/attributes.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "support/rs/str_ref.h"
#include "crubit/alloc.h"

namespace security {

// Wrapper around the decoding function that keeps the decoded bytes so that
// `ToUtf8` can return a `string_view` to them. Alternatively, `ToUtf8` could
// return a `std::string` and the wrapper could be dropped, but that would
// result in an extra copy from the bytes as `rs::String`, as we get them from
// Rust.
class DecodedText {
 public:
  // Decodes the given input string from the given encoding to UTF-8.
  static absl::StatusOr<DecodedText> ToUtf8(absl::string_view input,
                                            absl::string_view encoding);

  // Returns a string_view pointing to the decoded bytes.
  //
  // WARNING: The returned string_view is NOT null-terminated and may contain
  // embedded null characters (`\0`) if decoded from inputs containing null
  // bytes. Do NOT pass `.data()` to C-style APIs expecting null-terminated
  // strings (`open`, `strcmp`, `printf("%s")`). Lifetime: bound to this
  // DecodedText instance.
  //
  // ToUtf8() returns a StatusOr, so `ToUtf8(...)->decoded()` is the natural
  // way to write this. That form is safe when the view is consumed inside the
  // same full-expression, and Clang rejects it (-Werror,-Wdangling) when the
  // result is used to initialize something that outlives the statement:
  //     std::string owned(DecodedText::ToUtf8(s, e)->decoded());   // OK
  //     Handle(DecodedText::ToUtf8(s, e)->decoded());              // OK
  //     absl::string_view v = DecodedText::ToUtf8(s, e)->decoded();// error
  //
  // Three cases are NOT diagnosed and remain the caller's responsibility:
  //     absl::string_view v;
  //     v = DecodedText::ToUtf8(s, e)->decoded();   // assignment: dangles
  //     { auto d = *DecodedText::ToUtf8(s, e); v = d.decoded(); }  // scope
  //     absl::string_view u =
  //         Trim(DecodedText::ToUtf8(s, e)->decoded());  // laundered: dangles
  //
  // The third is the general shape: passing the view through any intervening
  // function that is not itself lifetime-annotated breaks the chain.
  //
  // To hold the text past the statement, name the owner:
  //     ABSL_ASSIGN_OR_RETURN(DecodedText text, DecodedText::ToUtf8(s, e));
  //     absl::string_view v = text.decoded();                      // OK
  absl::string_view decoded() const& ABSL_ATTRIBUTE_LIFETIME_BOUND {
    return decoded_.as_str().to_string_view();
  }
  absl::string_view decoded() const&& = delete;

 private:
  explicit DecodedText(rs::String decoded) : decoded_(std::move(decoded)) {}

  rs::String decoded_;
};

}  // namespace security

#endif  // SAFE_BINDINGS_TEXT_DECODER_TEXT_DECODER_H_
