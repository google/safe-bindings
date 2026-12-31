#include "lz4frame.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

#include "absl/types/span.h"
#include "support/rs/result.h"
#include "support/rs/slice_ref.h"
#include "support/rs/vec.h"
#include "crubit/rust.h"

using rust::frame::DecompressResult;
using rust::frame::FrameDecoder;

namespace {

rs::SliceRef<const uint8_t> ToConstSlice(const void* data, size_t size) {
  return rs::SliceRef<const uint8_t>(
      absl::Span<const uint8_t>(static_cast<const uint8_t*>(data), size));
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

  // Pass a non-null address when `src_len == 0` so callers can drain buffered
  // output with a null `srcBuffer` without forming a null Rust slice.
  static constexpr uint8_t kEmpty = 0;
  const void* safe_src = srcBuffer;
  if (src_len == 0) {
    safe_src = &kEmpty;
  }

  DecompressResult res =
      dctx->decoder.decompress(ToConstSlice(safe_src, src_len), dst_len);
  if (rust::frame::is_error(res.ret_hint)) {
    return res.ret_hint;
  }

  if (!res.output.empty()) {
    std::memcpy(dstBuffer, res.output.data(), res.output.size());
  }
  *srcSizePtr = res.consumed_src;
  *dstSizePtr = res.output.size();
  return res.ret_hint;
}
