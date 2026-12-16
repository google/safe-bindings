#ifndef THIRD_PARTY_SAFE_BINDINGS_LZ4_LZ4FRAME_H_
#define THIRD_PARTY_SAFE_BINDINGS_LZ4_LZ4FRAME_H_

#include <stddef.h>
#include <stdint.h>

#define LZ4F_VERSION 100

typedef enum {
  LZ4F_default = 0,
  LZ4F_max64KB = 4,
  LZ4F_max256KB = 5,
  LZ4F_max1MB = 6,
  LZ4F_max4MB = 7
} LZ4F_blockSizeID_t;

typedef enum { LZ4F_blockLinked = 0, LZ4F_blockIndependent } LZ4F_blockMode_t;

typedef enum {
  LZ4F_noContentChecksum = 0,
  LZ4F_contentChecksumEnabled
} LZ4F_contentChecksum_t;

typedef enum { LZ4F_frame = 0, LZ4F_skippableFrame } LZ4F_frameType_t;

typedef enum {
  LZ4F_noBlockChecksum = 0,
  LZ4F_blockChecksumEnabled
} LZ4F_blockChecksum_t;

// NOLINTBEGIN(google3-readability-class-member-naming)
typedef struct {
  LZ4F_blockSizeID_t blockSizeID;
  LZ4F_blockMode_t blockMode;
  LZ4F_contentChecksum_t contentChecksumFlag;
  LZ4F_frameType_t frameType;
  uint64_t contentSize;
  unsigned dictID;
  LZ4F_blockChecksum_t blockChecksumFlag;
} LZ4F_frameInfo_t;

#define LZ4F_INIT_FRAMEINFO   \
  {                           \
      LZ4F_max64KB,           \
      LZ4F_blockLinked,       \
      LZ4F_noContentChecksum, \
      LZ4F_frame,             \
      0ULL,                   \
      0U,                     \
      LZ4F_noBlockChecksum}

typedef struct {
  LZ4F_frameInfo_t frameInfo;
  int compressionLevel;
  unsigned autoFlush;
  unsigned favorDecSpeed;
  unsigned reserved[3];
} LZ4F_preferences_t;

#define LZ4F_INIT_PREFERENCES {LZ4F_INIT_FRAMEINFO, 0, 0u, 0u, {0u, 0u, 0u}}

typedef struct {
  unsigned stableDst;
  unsigned skipChecksums;
  unsigned reserved1;
  unsigned reserved0;
} LZ4F_decompressOptions_t;
// NOLINTEND(google3-readability-class-member-naming)

typedef size_t LZ4F_errorCode_t;

typedef struct LZ4F_dctx_s LZ4F_dctx;

int LZ4F_compressionLevel_max();

size_t LZ4F_compressFrameBound(size_t srcSize,
                               const LZ4F_preferences_t* preferencesPtr);

size_t LZ4F_compressFrame(void* dstBuffer, size_t dstCapacity,
                          const void* srcBuffer, size_t srcSize,
                          const LZ4F_preferences_t* preferencesPtr);

size_t LZ4F_headerSize(const void* src, size_t srcSize);

unsigned LZ4F_isError(LZ4F_errorCode_t code);
const char* LZ4F_getErrorName(LZ4F_errorCode_t code);

LZ4F_errorCode_t LZ4F_createDecompressionContext(LZ4F_dctx** dctxPtr,
                                                 unsigned version);

LZ4F_errorCode_t LZ4F_freeDecompressionContext(LZ4F_dctx* dctx);

void LZ4F_resetDecompressionContext(LZ4F_dctx* dctx);

size_t LZ4F_decompress(LZ4F_dctx* dctx, void* dstBuffer, size_t* dstSizePtr,
                       const void* srcBuffer, size_t* srcSizePtr,
                       const LZ4F_decompressOptions_t* dOptPtr);

#endif  // THIRD_PARTY_SAFE_BINDINGS_LZ4_LZ4FRAME_H_
