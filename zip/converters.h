#ifndef SAFE_BINDINGS_ZIP_CONVERTERS_H_
#define SAFE_BINDINGS_ZIP_CONVERTERS_H_

#include <cstddef>
#include <cstdint>
#include <utility>

#include "crubit_helpers/string_conversions.h"
#include "absl/base/attributes.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs_std/result.h"
#include "support/rs_std/unit.h"
#include "support/rs_std/vec.h"
#include "crubit/rust.h"

namespace security::zip {

// A wrapper around rs::Vec<uint8_t> that provides an interface to view the
// underlying data as an absl::string_view.
class RustVecU8Wrapper {
 public:
  RustVecU8Wrapper() = default;
  explicit RustVecU8Wrapper(rs::Vec<uint8_t> vec_u8)
      : vec_u8_(std::move(vec_u8)) {}

  // Returns a non-owning string_view over the underlying byte buffer.
  //
  // WARNING: The returned string_view is NOT null-terminated and may contain
  // embedded null characters (`\0`). Do NOT pass `.data()` to C-style APIs
  // expecting null-terminated strings (`open`, `strcmp`, `printf("%s")`).
  // Construct a `std::string` copy if an owned or null-terminated string is
  // required.
  // Lifetime: bound to this RustVecU8Wrapper instance.
  //
  // Two compile-time guards apply. The `const&&` overload is deleted, and
  // ABSL_ATTRIBUTE_LIFETIME_BOUND lets Clang reject (-Werror,-Wdangling)
  // dangling *initializations*, including ones reached through
  // `absl::StatusOr::operator->`, which absl annotates:
  //     absl::string_view v = f.GetFileData()->AsStringView();   // error
  //
  // Three cases are NOT diagnosed and remain the caller's responsibility:
  //     absl::string_view v;
  //     v = f.GetFileData()->AsStringView();       // assignment: dangles
  //     { auto w = *f.GetFileData(); v = w.AsStringView(); }     // scope exit
  //     absl::string_view u =
  //         Trim(f.GetFileData()->AsStringView());  // laundered: dangles
  //
  // The third is the general shape: passing the view through any intervening
  // function that is not itself lifetime-annotated breaks the chain.
  //
  // Consuming inside the full-expression is safe:
  //     std::string owned(f.GetFileData()->AsStringView());      // OK
  [[nodiscard]] absl::string_view AsStringView()
      const& ABSL_ATTRIBUTE_LIFETIME_BOUND {
    return security::crubit_helpers::StringViewFromVecU8(vec_u8_);
  }
  absl::string_view AsStringView() const&& = delete;

  // Returns a non-null-terminated pointer to the underlying bytes (must be
  // paired with `size()`). Same lifetime rules as `AsStringView()`; see the
  // warning above. The `const&&` overload is deleted so that the pointer cannot
  // be taken from a temporary.
  [[nodiscard]] const char* data() const& ABSL_ATTRIBUTE_LIFETIME_BOUND {
    return AsStringView().data();
  }
  const char* data() const&& = delete;

  [[nodiscard]] explicit operator absl::string_view()
      const& ABSL_ATTRIBUTE_LIFETIME_BOUND {
    return AsStringView();
  }
  explicit operator absl::string_view() const&& = delete;

  // size() and empty() return by value, so they are safe on temporaries.
  [[nodiscard]] size_t size() const { return AsStringView().size(); }

  [[nodiscard]] bool empty() const { return AsStringView().empty(); }

 private:
  rs::Vec<uint8_t> vec_u8_;
};

// Returns a non-owning byte span viewing the same bytes as `s`.
[[nodiscard]] inline absl::Span<const uint8_t> ToByteSpan(
    absl::string_view s ABSL_ATTRIBUTE_LIFETIME_BOUND) {
  static constexpr uint8_t kEmpty = 0;
  if (s.empty()) {
    // Rust slices need a non-null data pointer even when empty, and
    // `absl::string_view().data()` may be null.
    return absl::Span<const uint8_t>(&kEmpty, 0);
  }
  return absl::Span<const uint8_t>(reinterpret_cast<const uint8_t*>(s.data()),
                                   s.size());
}

absl::StatusOr<RustVecU8Wrapper> FromRustResultVecU8(
    rs_std::Result<rs::Vec<uint8_t>, rust::ZipError> result_vec_u8);
absl::Status FromRustResultUnit(
    rs_std::Result<rs_std::unit_t, rust::ZipError> result_unit);
// Converts a byte count, as returned by the reads that write into a buffer the
// caller owns rather than returning one.
absl::StatusOr<uint64_t> FromRustResultU64(
    rs_std::Result<uint64_t, rust::ZipError> result_u64);

absl::StatusOr<rust::BufferedZipArchive> FromRustBufferedZipArchive(
    rs_std::Result<rust::BufferedZipArchive, rust::ZipError>
        result_buffered_zip_archive);
absl::StatusOr<rust::FsZipArchive> FromRustFsZipArchive(
    rs_std::Result<rust::FsZipArchive, rust::ZipError>
        result_fs_zip_archive);
absl::StatusOr<rust::CallbackZipArchive> FromRustCallbackZipArchive(
    rs_std::Result<rust::CallbackZipArchive, rust::ZipError>
        result_callback_zip_archive);

absl::StatusOr<rust::BufferedZipFile> FromRustBufferedZipFile(
    rs_std::Result<rust::BufferedZipFile, rust::ZipError>
        result_buffered_zip_file);
absl::StatusOr<rust::FsZipFile> FromRustFsZipFile(
    rs_std::Result<rust::FsZipFile, rust::ZipError>
        result_fs_zip_file);
absl::StatusOr<rust::CallbackZipFile> FromRustCallbackZipFile(
    rs_std::Result<rust::CallbackZipFile, rust::ZipError>
        result_callback_zip_file);

absl::StatusOr<rust::ZipEntryMetadata> FromRustZipEntryMetadata(
    rs_std::Result<rust::ZipEntryMetadata, rust::ZipError>
        result_zip_entry_metadata);

absl::StatusOr<rust::BufferedZipWriter> FromRustBufferedZipWriter(
    rs_std::Result<rust::BufferedZipWriter, rust::ZipError>
        result_buffered_zip_writer);
absl::StatusOr<rust::FsZipWriter> FromRustFsZipWriter(
    rs_std::Result<rust::FsZipWriter, rust::ZipError>
        result_fs_zip_writer);

absl::StatusOr<rust::BufferedZipStreamReader>
FromRustBufferedZipStreamReader(
    rs_std::Result<rust::BufferedZipStreamReader, rust::ZipError>
        result_buffered_zip_stream_reader);
absl::StatusOr<rust::FsZipStreamReader> FromRustFsZipStreamReader(
    rs_std::Result<rust::FsZipStreamReader, rust::ZipError>
        result_fs_zip_stream_reader);

absl::StatusOr<rust::FsZipStreamWriter> FromRustFsZipStreamWriter(
    rs_std::Result<rust::FsZipStreamWriter, rust::ZipError>
        result_fs_zip_stream_writer);

}  // namespace security::zip

#endif  // SAFE_BINDINGS_ZIP_CONVERTERS_H_
