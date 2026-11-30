#include "proto_parser.h"

#include <cstdint>
#include <string>
#include <utility>

#include "crubit_helpers/string_conversions.h"
#include "rust/yaml_to_json.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs_std/result.h"
#include "support/rs_std/slice_ref.h"
#include "support/rs_std/vec.h"

namespace security::yaml {

using ::security::crubit_helpers::StringViewFromVecU8;

absl::StatusOr<std::string> ConvertYamlToJson(absl::string_view yaml_text,
                                              const ParseOptions& options) {
  auto bytes_slice = rs_std::SliceRef<const uint8_t>(absl::Span<const uint8_t>(
      reinterpret_cast<const uint8_t*>(yaml_text.data()), yaml_text.size()));
  rs_std::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> result =
      yaml_to_json::convert_yaml_to_json(bytes_slice,
                                         options.recursion_depth_limit);

  if (!result.has_value()) {
    rs::Vec<uint8_t> err = std::move(result).err();
    return absl::InvalidArgumentError(StringViewFromVecU8(err));
  }
  rs::Vec<uint8_t> val = std::move(result).value();
  return std::string(StringViewFromVecU8(val));
}

}  // namespace security::yaml
