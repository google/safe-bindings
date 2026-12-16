// This file contains the API for a C++ wrapper around the lz4_flex Rust
// library, that implements LZ4 compression and decompression.
//
// The library exposes two separate APIs: a "block" API that deals with
// blocks of memory, and a "frame" API that uses the LZ4 frame format
// and is suitable for arbitrarily long sequentially presented data streams.
// This file defines two namespaces, `block` and `frame`, with the respective
// APIs.
//
// See https://github.com/lz4/lz4/tree/dev/doc for details about the LZ4 block
// and frame formats.
#ifndef THIRD_PARTY_SAFE_BINDINGS_LZ4_LZ4_H_
#define THIRD_PARTY_SAFE_BINDINGS_LZ4_LZ4_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "absl/base/attributes.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs/vec.h"
#include "crubit/rust.h"

namespace security::lz4 {

namespace frame {
class MemDecoder;
}  // namespace frame

// Thin wrapper over `rs::Vec<uint8_t>` preserving the `as_ptr()`/`len()` API
// for callers of `security::lz4::VecU8`.
class VecU8 {
 public:
  VecU8() = default;
  explicit VecU8(rs::Vec<uint8_t> vec) : vec_(std::move(vec)) {}

  const uint8_t* as_ptr() const { return vec_.data(); }
  uint8_t* as_mut_ptr() { return vec_.data(); }
  size_t len() const { return vec_.size(); }
  bool is_empty() const { return vec_.empty(); }

 private:
  friend class frame::MemDecoder;

  rs::Vec<uint8_t> vec_;
};

// Returns a non-owning string_view referencing the data inside `*v`.
//
// WARNING: The returned string_view is NOT null-terminated and may contain
// embedded null characters (`\0`). Do NOT pass `.data()` to C-style APIs
// expecting null-terminated strings (`open`, `strcmp`, `printf("%s")`).
// Construct a `std::string` copy if an owned or null-terminated string is
// required.
//
// Lifetime: the view is bound to `*v`. `v` must be non-null and the `VecU8` it
// points to must outlive the returned `absl::string_view`.
//
// `ABSL_ATTRIBUTE_LIFETIME_BOUND` on `v` propagates the lifetime of a temporary
// `absl::StatusOr<VecU8>` (reached via `StatusOr::operator->()`, which is also
// lifetime-bound) or a local `VecU8`, so Clang rejects dangling stores and
// returns:
//     absl::string_view sv =
//         as_string_view(block::Decompress(buf, n).operator->());
//         // error: -Wdangling
//     sv = as_string_view(block::Decompress(buf, n).operator->());
//         // error: -Wdangling-assignment-gsl
//     return as_string_view(&local_vec);
//         // error: -Wreturn-stack-address
// Consuming the view inside the same full-expression remains valid:
//     std::string s(
//         as_string_view(block::Decompress(buf, n).operator->()));  // OK
inline absl::string_view as_string_view(
    const VecU8* v ABSL_ATTRIBUTE_LIFETIME_BOUND) {
  return absl::string_view(reinterpret_cast<const char*>(v->as_ptr()),
                           v->len());
}

namespace block {

// A pre-hashed dictionary that provides O(1) dictionary setup per compressed
// block by cloning a pre-computed 16 KiB hash table.
class PreparedDictionary {
 public:
  explicit PreparedDictionary(absl::string_view dict);

  // Movable, non-copyable (to prevent accidental deep copies in user code).
  PreparedDictionary(const PreparedDictionary&) = delete;
  PreparedDictionary& operator=(const PreparedDictionary&) = delete;
  PreparedDictionary(PreparedDictionary&&) = default;
  PreparedDictionary& operator=(PreparedDictionary&&) = default;

 private:
  friend VecU8 CompressWithDict(absl::Span<const char> buffer,
                                const PreparedDictionary& dict);
  friend absl::StatusOr<size_t> CompressIntoWithDict(
      absl::Span<const char> input, absl::Span<char> output,
      const PreparedDictionary& dict);
  friend absl::StatusOr<VecU8> DecompressWithDict(
      absl::Span<const char> buffer, size_t min_uncompressed_size,
      const PreparedDictionary& dict);
  friend absl::StatusOr<size_t> DecompressIntoWithDict(
      absl::Span<const char> input, absl::Span<char> output,
      const PreparedDictionary& dict);

  rust::block::PreparedDictionary dict_;
};

// Returns the maximum possible output size for the given input size.
size_t MaximumOutputSize(size_t input_size);

// Compresses the data in `buffer`.
VecU8 Compress(absl::Span<const char> buffer);

// Compresses the data in `buffer` and prepends the original size to the
// result. The result can be passed to `DecompressSizePrepended`.
VecU8 CompressPrependSize(absl::Span<const char> buffer);

// Compresses the data in `buffer` using an external dictionary.
VecU8 CompressWithDict(absl::Span<const char> buffer,
                       absl::Span<const char> dict);

// Compresses the data in `buffer` using a pre-hashed external dictionary.
VecU8 CompressWithDict(absl::Span<const char> buffer,
                       const PreparedDictionary& dict);

// Compresses the data in `buffer` using an external dictionary, and prepends
// the original size to the result. The result can be passed to
// `DecompressSizePrependedWithDict`.
VecU8 CompressPrependSizeWithDict(absl::Span<const char> buffer,
                                  absl::Span<const char> dict);

// Compressed the data in the `input` buffer into the `output` buffer.
// `output` must have enough capacity to hold the compressed input, see the
// MaximumOutputSize function.
absl::StatusOr<size_t> CompressInto(absl::Span<const char> input,
                                    absl::Span<char> output);

// Compressed the data in the `input` buffer into the `output` buffer using an
// external dictionary. `output` must have enough capacity to hold the
// compressed input, see the MaximumOutputSize function.
absl::StatusOr<size_t> CompressIntoWithDict(absl::Span<const char> input,
                                            absl::Span<char> output,
                                            absl::Span<const char> dict);

// Compresses the data in the `input` buffer into the `output` buffer using a
// pre-hashed external dictionary. `output` must have enough capacity to hold
// the compressed input, see the MaximumOutputSize function.
absl::StatusOr<size_t> CompressIntoWithDict(absl::Span<const char> input,
                                            absl::Span<char> output,
                                            const PreparedDictionary& dict);

// Decompresses the data in `buffer`.
absl::StatusOr<VecU8> Decompress(absl::Span<const char> buffer,
                                 size_t min_uncompressed_size);

// Decompresses a buffer of compressed data with the original size prepended, as
// produced by `CompressPrependSize`.
absl::StatusOr<VecU8> DecompressSizePrepended(absl::Span<const char> buffer);

// Decompresses the data in `buffer` using an external dictionary.
absl::StatusOr<VecU8> DecompressWithDict(absl::Span<const char> buffer,
                                         size_t min_uncompressed_size,
                                         absl::Span<const char> dict);

// Decompresses the data in `buffer` using a pre-hashed external dictionary.
absl::StatusOr<VecU8> DecompressWithDict(absl::Span<const char> buffer,
                                         size_t min_uncompressed_size,
                                         const PreparedDictionary& dict);

// Decompresses a buffer of compressed data with the original size prepended,
// as produced by `CompressPrependSizeWithDict`, using an external
// dictionary.
absl::StatusOr<VecU8> DecompressSizePrependedWithDict(
    absl::Span<const char> buffer, absl::Span<const char> dict);

// Decompresses the data in `input` into `output`
absl::StatusOr<size_t> DecompressInto(absl::Span<const char> input,
                                      absl::Span<char> output);

// Decompresses the data in `input` into `output` using an external
// dictionary.
absl::StatusOr<size_t> DecompressIntoWithDict(absl::Span<const char> input,
                                              absl::Span<char> output,
                                              absl::Span<const char> dict);

// Decompresses the data in `input` into `output` using a pre-hashed
// external dictionary.
absl::StatusOr<size_t> DecompressIntoWithDict(absl::Span<const char> input,
                                              absl::Span<char> output,
                                              const PreparedDictionary& dict);

}  // namespace block

namespace frame {

enum class BlockSize {
  kAuto = 0,
  kMax64KB = 4,
  kMax256KB = 5,
  kMax1MB = 6,
  kMax4MB = 7,
  kMax8MB = 8,
};

enum class BlockMode {
  kIndependent,
  kLinked,
};

struct FrameInfo {
  std::optional<uint64_t> content_size;
  BlockSize block_size;
  BlockMode block_mode;
  bool block_checksums;
  bool content_checksum;
  bool legacy_frame;
  int compression_level = 0;
};

// Returns the maximum possible output size for frame compression of the given
// input size and framing parameters.
size_t MaximumOutputSize(size_t input_size,
                         const FrameInfo& info = FrameInfo{});

// An encoder that compresses data to memory backed by a rust_vec_u8::VecU8.
//
// NOTE: b/457871833 - Decide if we need to expose `try_finish` and
// `into_inner`. It's more error-prone to allow the user to access an unfinished
// stream.
class MemEncoder {
 public:
  MemEncoder();

  // Constructs a MemEncoder with the given FrameInfo. It may fail if `info`
  // contains unexpected values.
  static absl::StatusOr<MemEncoder> WithFrameInfo(FrameInfo info);

  // Returns the FrameInfo used by this encoder. It may fail if there's an
  // unexpected value coming from the underlying Rust compression library.
  absl::StatusOr<FrameInfo> GetFrameInfo();

  // Writes the data in `buf`.
  void Write(absl::Span<const char> buf);

  // Flushes the compressed data stream, returns a VecU8 with all the compressed
  // data, and consumes this `MemEncoder` object.
  absl::StatusOr<VecU8> Finish() &&;

 private:
  // Constructs an encoder from a FrameInfo as used by the crubit-generated
  // wrapper.
  explicit MemEncoder(rust::frame::FrameInfo inner_frame_info);

  rust::frame::MemFrameEncoder encoder_;
};

// A decoder that decompresses data from a memory buffer.
class MemDecoder {
 public:
  // Constructs a decoder that holds a copy of the `input` data and allows
  // incremental reading of decompressed data.
  explicit MemDecoder(absl::Span<const char> input);

  // Reads decompressed data into `output`. Returns the number of bytes read.
  absl::StatusOr<size_t> Read(absl::Span<char> output);

  // Reads decompressed data until the end of the stream and appends it to
  // `output`, resizing it as needed. Returns the number of bytes read.
  absl::StatusOr<size_t> ReadToEnd(VecU8& output);

 private:
  // The inner MemFrameDecoder borrows a byte slice that must live for as long
  // as the decoder does. This class copies the input data to an owned buffer so
  // that users don't have to worry about lifetimes. If performance turns out to
  // be a problem, we can make the decoder use a read-only view of memory owned
  // by some other object, at the expense of being less ergonomic.
  std::vector<uint8_t> data_;

  rust::frame::MemFrameDecoder decoder_;
};

// An encoder that compresses data into a user-provided output buffer.
class FrameEncoder {
 public:
  FrameEncoder();
  static absl::StatusOr<FrameEncoder> WithFrameInfo(FrameInfo info);
  absl::StatusOr<FrameInfo> GetFrameInfo();

  // Compresses `input` into `output`. Returns the number of compressed bytes
  // written to `output`. `output` must be large enough to hold the compressed
  // chunk.
  absl::StatusOr<size_t> Write(absl::Span<const char> input,
                               absl::Span<char> output);

  // Flushes any remaining buffered data and the frame footer into `output`.
  // Returns the number of compressed bytes written to `output`.
  absl::StatusOr<size_t> Finish(absl::Span<char> output) &&;

 private:
  explicit FrameEncoder(rust::frame::UserMemFrameEncoder encoder);

  rust::frame::UserMemFrameEncoder encoder_;
};

// A decoder that supports streaming / chunked decompression of LZ4 frames.
class ChunkDecoder {
 public:
  ChunkDecoder();

  // Appends a chunk of compressed data to the internal pending buffer.
  void AppendInput(absl::Span<const char> input);

  // Reads decompressed data into `output`. Returns the number of bytes read.
  absl::StatusOr<size_t> Read(absl::Span<char> output);

 private:
  rust::frame::ChunkFrameDecoder decoder_;
};

}  // namespace frame

}  // namespace security::lz4

#endif  // THIRD_PARTY_SAFE_BINDINGS_LZ4_LZ4_H_
