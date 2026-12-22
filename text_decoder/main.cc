#include <cstdlib>
#include <iostream>

#include "text_decoder.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"

int main() {
  static constexpr absl::string_view kInput = "Le Grande-All\xe9 Hotel";
  static constexpr absl::string_view kEncoding = "ISO-8859-1";
  absl::StatusOr<security::DecodedText> decoded =
      security::DecodedText::ToUtf8(kInput, kEncoding);
  if (!decoded.ok()) {
    std::cerr << "Error decoding text: " << decoded.status() << "\n";
    return EXIT_FAILURE;
  }
  std::cout << decoded->decoded() << "\n";
  return EXIT_SUCCESS;
}
