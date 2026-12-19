#include "lz4frame.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "absl/types/span.h"
#include "support/rs/result.h"
#include "support/rs/slice_ref.h"
#include "support/rs/vec.h"
#include "crubit/rust.h"

using rust::frame::DecompressResult;
using rust::frame::FrameDecoder;

namespace {

rs::SliceRef<const uint8_t> ToConstSlice(const void* data, size_t size) {
  if (size == 0) {
    return rs::SliceRef<const uint8_t>();
  }
  return rs::SliceRef<const uint8_t>(
      absl::Span<const uint8_t>(static_cast<const uint8_t*>(data), size));
}

// Wraps a caller-provided output buffer as a mutable Rust slice. Callers may
// pass uninitialized output storage; Rust callees must only write to this slice
// and never read from it or forward it to APIs that assume initialization
// (UCG#414).
rs::SliceRef<uint8_t> ToMutSlice(void* data, size_t size) {
  if (size == 0) {
    return rs::SliceRef<uint8_t>();
  }
  return rs::SliceRef<uint8_t>(
      absl::Span<uint8_t>(static_cast<uint8_t*>(data), size));
}

// Returns true when the non-empty byte ranges [src, src + src_len) and
// [dst, dst + dst_len) overlap, without overflowing uintptr_t.
bool BuffersOverlap(const void* src, size_t src_len, const void* dst,
                    size_t dst_len) {
  if (src_len == 0 || dst_len == 0) {
    return false;
  }
  const uintptr_t src_start = reinterpret_cast<uintptr_t>(src);
  const uintptr_t dst_start = reinterpret_cast<uintptr_t>(dst);
  if (src_start <= dst_start) {
    return dst_start - src_start < src_len;
  }
  return src_start - dst_start < dst_len;
}

}  // namespace

struct LZ4F_dctx_s {
  FrameDecoder decoder = FrameDecoder::new_();
};

int LZ4F_compressionLevel_max() {
  return rust::frame::compression_level_max();
}

size_t LZ4F_compressFrameBound(size_t srcSize,
                               const LZ4F_preferences_t* /*preferencesPtr*/) {
  return rust::frame::compress_frame_bound(srcSize);
}

size_t LZ4F_compressFrame(void* dstBuffer, size_t dstCapacity,
                          const void* srcBuffer, size_t srcSize,
                          const LZ4F_preferences_t* preferencesPtr) {
  uint32_t block_size_id = 0;
  uint32_t block_mode = 0;
  bool block_cksum = false;
  bool content_cksum = false;
  if (preferencesPtr != nullptr) {
    block_size_id =
        static_cast<uint32_t>(preferencesPtr->frameInfo.blockSizeID);
    block_mode = static_cast<uint32_t>(preferencesPtr->frameInfo.blockMode);
    block_cksum =
        (preferencesPtr->frameInfo.blockChecksumFlag != LZ4F_noBlockChecksum);
    content_cksum = (preferencesPtr->frameInfo.contentChecksumFlag !=
                     LZ4F_noContentChecksum);
  }

  if (srcSize > 0 && srcBuffer == nullptr) {
    return static_cast<size_t>(-1);
  }

  rs::Result<rs::Vec<uint8_t>, rs::Vec<uint8_t>> res =
      rust::frame::compress_frame(
          ToConstSlice(srcBuffer, srcSize), dstCapacity, block_size_id,
          block_mode, block_cksum, content_cksum);
  if (!res.has_value()) {
    return static_cast<size_t>(-1);
  }
  rs::Vec<uint8_t> compressed = std::move(res).value();
  if (!compressed.empty()) {
    if (dstBuffer == nullptr) {
      return static_cast<size_t>(-1);
    }
    std::memcpy(dstBuffer, compressed.data(), compressed.size());
  }
  return compressed.size();
}

size_t LZ4F_headerSize(const void* src, size_t srcSize) {
  return rust::frame::header_size(ToConstSlice(src, srcSize));
}

unsigned LZ4F_isError(LZ4F_errorCode_t code) {
  return rust::frame::is_error(code) ? 1 : 0;
}

const char* LZ4F_getErrorName(LZ4F_errorCode_t code) {
  if (LZ4F_isError(code)) {
    return "LZ4F error";
  }
  return "No error";
}

LZ4F_errorCode_t LZ4F_createDecompressionContext(LZ4F_dctx** dctxPtr,
                                                 unsigned version) {
  if (dctxPtr == nullptr || version != LZ4F_VERSION) {
    return static_cast<size_t>(-1);
  }
  *dctxPtr = new LZ4F_dctx_s();
  return 0;
}

LZ4F_errorCode_t LZ4F_freeDecompressionContext(LZ4F_dctx* dctx) {
  delete dctx;
  return 0;
}

void LZ4F_resetDecompressionContext(LZ4F_dctx* dctx) {
  if (dctx != nullptr) {
    dctx->decoder.reset();
  }
}

size_t LZ4F_decompress(LZ4F_dctx* dctx, void* dstBuffer, size_t* dstSizePtr,
                       const void* srcBuffer, size_t* srcSizePtr,
                       const LZ4F_decompressOptions_t* /*dOptPtr*/) {
  if (dctx == nullptr || dstSizePtr == nullptr || srcSizePtr == nullptr) {
    return static_cast<size_t>(-1);
  }

  size_t src_len = *srcSizePtr;
  size_t dst_len = *dstSizePtr;

  if ((dst_len > 0 && dstBuffer == nullptr) ||
      (src_len > 0 && srcBuffer == nullptr)) {
    return static_cast<size_t>(-1);
  }

  // Copy overlapping input into a call-scoped buffer so Rust never receives
  // aliasing `&[u8]` and `&mut [u8]` slices and output writes cannot overwrite
  // unread compressed bytes (such as later blocks or the frame footer).
  std::vector<uint8_t> src_copy;
  const void* effective_src = srcBuffer;
  if (BuffersOverlap(srcBuffer, src_len, dstBuffer, dst_len)) {
    const absl::Span<const uint8_t> src_span(
        static_cast<const uint8_t*>(srcBuffer), src_len);
    src_copy.assign(src_span.begin(), src_span.end());
    effective_src = src_copy.data();
  }

  DecompressResult res = dctx->decoder.decompress(
      ToConstSlice(effective_src, src_len), ToMutSlice(dstBuffer, dst_len));
  if (rust::frame::is_error(res.ret_hint)) {
    return res.ret_hint;
  }

  *srcSizePtr = res.consumed_src;
  *dstSizePtr = res.written_dst;
  return res.ret_hint;
}
