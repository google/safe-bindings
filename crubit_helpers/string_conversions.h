#ifndef SECURITY_ISE_MEMORY_SAFETY_CRUBIT_HELPERS_STRING_CONVERSIONS_H_
#define SECURITY_ISE_MEMORY_SAFETY_CRUBIT_HELPERS_STRING_CONVERSIONS_H_

#include <concepts>
#include <cstddef>
#include <cstdint>

#include "absl/base/attributes.h"
#include "absl/strings/string_view.h"

namespace security::crubit_helpers {

namespace internal {
// Matches the VecU8 wrapper from `//base/rust:rust_vec_u8`
// before Crubit's native `Vec<u8>` support.
template <typename T>
concept HasAsPtrReturningUint8Ptr = requires(T t) {
  { t.as_ptr() } -> std::same_as<const uint8_t*>;
};

// Matches Crubit's native `rs_std::Vec<uint8_t>`, which exposes `data()`/
// `size()`.
template <typename T>
concept HasDataReturningUint8Ptr = requires(const T t) {
  { t.data() } -> std::same_as<const uint8_t*>;
  { t.size() } -> std::convertible_to<size_t>;
};

// Use `""` rather than default-constructing `absl::string_view()` so
// `data()` is non-null (pointing to valid static storage) for callers
// forwarding `(data(), size())` to `memcpy`/`memmove`/`memcmp`.
inline constexpr absl::string_view kEmptyStringView("");
}  // namespace internal

// Returns a non-owning view over `vec`'s bytes (covering both the legacy
// `as_ptr()`/`len()` and Crubit `data()`/`size()` overloads below).
//
// Empty zero-capacity Rust `Vec<u8>` buffers hold a non-null dangling pointer
// (`NonNull::dangling()`, i.e. `0x1`), which violates C++ pointer-arithmetic
// and C memory-function preconditions even at length 0. Empty vectors
// therefore return `internal::kEmptyStringView` so `.data()` is always valid
// and non-null.
template <typename T>
  requires internal::HasAsPtrReturningUint8Ptr<T>
absl::string_view StringViewFromVecU8(
    const T& vec ABSL_ATTRIBUTE_LIFETIME_BOUND) {
  static_assert(sizeof(const char) == sizeof(const uint8_t),
                "Alignment check failed");
  static_assert(alignof(const char) <= alignof(const uint8_t),
                "We need to keep the pointer to `vec`'s data aligned after the "
                "conversion to char.");
  const size_t len = vec.len();
  if (len == 0) {
    return internal::kEmptyStringView;
  }
  return absl::string_view(reinterpret_cast<const char*>(vec.as_ptr()), len);
}

template <typename T>
  requires internal::HasDataReturningUint8Ptr<T>
absl::string_view StringViewFromVecU8(
    const T& vec ABSL_ATTRIBUTE_LIFETIME_BOUND) {
  static_assert(sizeof(const char) == sizeof(const uint8_t),
                "Alignment check failed");
  static_assert(alignof(const char) <= alignof(const uint8_t),
                "We need to keep the pointer to `vec`'s data aligned after the "
                "conversion to char.");
  const size_t size = vec.size();
  if (size == 0) {
    return internal::kEmptyStringView;
  }
  return absl::string_view(reinterpret_cast<const char*>(vec.data()), size);
}

}  // namespace security::crubit_helpers

#endif  // SECURITY_ISE_MEMORY_SAFETY_CRUBIT_HELPERS_STRING_CONVERSIONS_H_
