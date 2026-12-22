#ifndef SAFE_BINDINGS_REGEX_REGEX_INTERNAL_H_
#define SAFE_BINDINGS_REGEX_REGEX_INTERNAL_H_

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

#include "absl/log/absl_check.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs_std/slice_ref.h"
#include "support/rs_std/vec.h"
#include "crubit/regex_cpp_bindings.h"

namespace security::regex {

class Match;

namespace internal {

inline rs_std::SliceRef<const std::uint8_t> AsSlice(absl::string_view s) {
  return rs_std::SliceRef<const std::uint8_t>(absl::Span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t*>(s.data()), s.size()));
}

inline absl::string_view AsStringView(rs_std::SliceRef<const std::uint8_t> s) {
  if (s.data() == nullptr) return {};
  return absl::string_view(reinterpret_cast<const char*>(s.data()), s.size());
}

inline absl::string_view AsStr(const rs_std::Vec<uint8_t>& v) {
  if (v.data() == nullptr) return {};
  return absl::string_view(reinterpret_cast<const char*>(v.data()), v.size());
}

inline std::string AsString(const rs_std::Vec<uint8_t>& v) {
  if (v.data() == nullptr) return {};
  return std::string(reinterpret_cast<const char*>(v.data()), v.size());
}

template <typename Wrapper, typename Inner>
std::optional<Wrapper> MapOptional(std::optional<Inner> opt);

// C++ does not allow partial specialization of function templates. To allow
// specializing MapOptional for std::optional<T>, we delegate to this helper
// struct which can be partially specialized.
//
// Maps an optional<Inner> into an optional<Wrapper> by calling the Wrapper
// constructor on the inner object.
template <typename Wrapper, typename Inner>
struct MapOptionalHelper {
  static std::optional<Wrapper> Map(std::optional<Inner> opt) {
    if (opt.has_value()) {
      return Wrapper(std::move(opt.value()));
    } else {
      return std::nullopt;
    }
  }
};

// Partial specialization for when Wrapper is itself a std::optional.
// This is needed when mapping nested optionals where the inner conversion
// might be explicit (like Match from regex_cpp_bindings::Match).
template <typename T, typename Inner>
struct MapOptionalHelper<std::optional<T>, Inner> {
  static std::optional<std::optional<T>> Map(std::optional<Inner> opt) {
    if (opt.has_value()) {
      // Recursively call MapOptional for the inner type.
      return MapOptional<T>(std::move(opt.value()));
    } else {
      return std::nullopt;
    }
  }
};

template <>
struct MapOptionalHelper<absl::string_view,
                         rs_std::SliceRef<const std::uint8_t>> {
  static std::optional<absl::string_view> Map(
      std::optional<rs_std::SliceRef<const std::uint8_t>> opt) {
    if (opt.has_value()) {
      return AsStringView(*opt);
    } else {
      return std::nullopt;
    }
  }
};

template <>
struct MapOptionalHelper<std::string, rs_std::Vec<uint8_t>> {
  static std::optional<std::string> Map(
      std::optional<rs_std::Vec<uint8_t>> opt) {
    if (opt.has_value()) {
      return AsString(*opt);
    } else {
      return std::nullopt;
    }
  }
};

template <typename Wrapper, typename Inner>
std::optional<Wrapper> MapOptional(std::optional<Inner> opt) {
  return MapOptionalHelper<Wrapper, Inner>::Map(std::move(opt));
}

template <typename T>
struct is_optional : std::false_type {};
template <typename T>
struct is_optional<std::optional<T>> : std::true_type {};

template <typename T>
inline constexpr bool kAlwaysFalse = false;

template <typename T>
inline constexpr bool is_standard_integer_v =
    std::is_same_v<T, signed char> || std::is_same_v<T, unsigned char> ||
    std::is_same_v<T, short> || std::is_same_v<T, unsigned short> ||
    std::is_same_v<T, int> || std::is_same_v<T, unsigned int> ||
    std::is_same_v<T, long> || std::is_same_v<T, unsigned long> ||
    std::is_same_v<T, long long> || std::is_same_v<T, unsigned long long>;

template <typename T>
inline constexpr bool is_supported_capture_value_v =
    std::is_same_v<T, std::string> || std::is_same_v<T, absl::string_view> ||
    is_standard_integer_v<T> || std::is_same_v<T, float> ||
    std::is_same_v<T, double>;

template <typename T>
struct is_supported_capture
    : std::bool_constant<is_supported_capture_value_v<T>> {};
template <typename T>
struct is_supported_capture<std::optional<T>>
    : std::bool_constant<is_supported_capture_value_v<T>> {};
template <typename T>
inline constexpr bool is_supported_capture_v = is_supported_capture<T>::value;

template <typename T>
struct is_supported_radix_target
    : std::bool_constant<is_standard_integer_v<T>> {};
template <typename T>
struct is_supported_radix_target<std::optional<T>>
    : std::bool_constant<is_standard_integer_v<T>> {};
template <typename T>
inline constexpr bool is_supported_radix_target_v =
    is_supported_radix_target<T>::value;

// Represents a sequence of items produced by a Rust-style iterator, with a
// `next` method that returns `std::optional<ValueType>`. Each element is
// generated on the fly by `next()` so this range can only be iterated once.
template <typename RI, typename WrapperType>
class RustIteratorRange {
 public:
  using value_type = WrapperType;

  explicit RustIteratorRange(RI rust_it)
      : inner_it_(std::make_unique<RI>(std::move(rust_it))), consumed_(false) {}

  // Move only.
  RustIteratorRange(const RustIteratorRange&) = delete;
  RustIteratorRange(RustIteratorRange&&) = default;

  struct Iterator {
    using iterator_concept = std::input_iterator_tag;
    using difference_type = std::ptrdiff_t;
    using value_type = WrapperType;

    RI* ptr;
    std::optional<WrapperType> current;

    Iterator& operator++() {
      current = MapOptional<WrapperType>(ptr->next());
      return *this;
    }

    const value_type& operator*() const { return *current; }

    // Allow comparison with `end()`.
    bool operator==(std::default_sentinel_t) const {
      return !current.has_value();
    }
  };

  auto begin() {
    ABSL_CHECK(!consumed_) << "Range can only be iterated once.";
    consumed_ = true;
    return Iterator{inner_it_.get(),
                    MapOptional<WrapperType>(inner_it_->next())};
  }
  auto end() const { return std::default_sentinel; }

 private:
  // The Iterator class keeps a pointer to inner_it_, but RustIteratorRange is
  // movable. Adding a level of indirection here keeps the pointer (and
  // iterators) valid if the range itself is moved.
  std::unique_ptr<RI> inner_it_;
  bool consumed_;
};

template <int Radix, typename T>
bool ParseNumeric(const Match& m, T* dest);

}  // namespace internal
}  // namespace security::regex

#endif  // SAFE_BINDINGS_REGEX_REGEX_INTERNAL_H_
