//! Crubit-friendly Rust wrappers for the lz4_flex block API.
//! Refer to the lz4_flex documentation for an up-to-date description of each function.

/// Error codes returned by LZ4 block decompression.
#[repr(C)]
#[derive(Clone, Copy)]
pub enum DecompressError {
    OutputTooSmall,
    LiteralOutOfBounds,
    ExpectedAnotherByte,
    OffsetZero,
    OffsetOutOfBounds,
    Unknown,
}

impl DecompressError {
    /// Returns a short description of this error.
    pub fn message(self) -> &'static [u8] {
        match self {
            DecompressError::OutputTooSmall => b"output buffer too small",
            DecompressError::LiteralOutOfBounds => b"literal out of bounds",
            DecompressError::ExpectedAnotherByte => b"expected another byte",
            DecompressError::OffsetZero => b"offset zero",
            DecompressError::OffsetOutOfBounds => b"offset out of bounds",
            DecompressError::Unknown => b"decompression error",
        }
    }
}

fn map_decompress_error(err: lz4_flex::block::DecompressError) -> DecompressError {
    match err {
        lz4_flex::block::DecompressError::OutputTooSmall { .. } => DecompressError::OutputTooSmall,
        lz4_flex::block::DecompressError::LiteralOutOfBounds => DecompressError::LiteralOutOfBounds,
        lz4_flex::block::DecompressError::ExpectedAnotherByte => {
            DecompressError::ExpectedAnotherByte
        }
        lz4_flex::block::DecompressError::OffsetZero => DecompressError::OffsetZero,
        lz4_flex::block::DecompressError::OffsetOutOfBounds => DecompressError::OffsetOutOfBounds,
        _ => DecompressError::Unknown,
    }
}

/// Error codes returned by LZ4 block compression.
#[repr(C)]
#[derive(Clone, Copy)]
pub enum CompressError {
    OutputTooSmall,
    Unknown,
}

impl CompressError {
    /// Returns a short description of this error.
    pub fn message(self) -> &'static [u8] {
        match self {
            CompressError::OutputTooSmall => b"output buffer too small",
            CompressError::Unknown => b"compression error",
        }
    }
}

fn map_compress_error(err: lz4_flex::block::CompressError) -> CompressError {
    match err {
        lz4_flex::block::CompressError::OutputTooSmall => CompressError::OutputTooSmall,
        _ => CompressError::Unknown,
    }
}

// Wrappers for lz4_flex's src/block/compress.rs.

#[inline]
pub const fn get_maximum_output_size(input_len: usize) -> usize {
    lz4_flex::block::get_maximum_output_size(input_len)
}

#[inline]
pub fn compress_into(input: &[u8], output: &mut [u8]) -> Result<usize, CompressError> {
    lz4_flex::block::compress_into(input, output).map_err(map_compress_error)
}

#[inline]
pub fn compress_into_with_dict(
    input: &[u8],
    output: &mut [u8],
    dict_data: &[u8],
) -> Result<usize, CompressError> {
    lz4_flex::block::compress_into_with_dict(input, output, dict_data).map_err(map_compress_error)
}

#[cfg(feature = "std")]
#[inline]
pub fn compress_prepend_size(input: &[u8]) -> Vec<u8> {
    lz4_flex::block::compress_prepend_size(input)
}

#[cfg(feature = "std")]
#[inline]
pub fn compress(input: &[u8]) -> Vec<u8> {
    lz4_flex::block::compress(input)
}

#[cfg(feature = "std")]
#[inline]
pub fn compress_with_dict(input: &[u8], ext_dict: &[u8]) -> Vec<u8> {
    lz4_flex::block::compress_with_dict(input, ext_dict)
}

#[cfg(feature = "std")]
#[inline]
pub fn compress_prepend_size_with_dict(input: &[u8], ext_dict: &[u8]) -> Vec<u8> {
    lz4_flex::block::compress_prepend_size_with_dict(input, ext_dict)
}

// Wrappers for lz4_flex's src/block/decompress.rs.

#[inline]
pub fn decompress_into(input: &[u8], output: &mut [u8]) -> Result<usize, DecompressError> {
    lz4_flex::block::decompress_into(input, output).map_err(map_decompress_error)
}

#[inline]
pub fn decompress_into_with_dict(
    input: &[u8],
    output: &mut [u8],
    ext_dict: &[u8],
) -> Result<usize, DecompressError> {
    lz4_flex::block::decompress_into_with_dict(input, output, ext_dict)
        .map_err(map_decompress_error)
}

#[cfg(feature = "std")]
#[inline]
pub fn decompress_with_dict(
    input: &[u8],
    min_uncompressed_size: usize,
    ext_dict: &[u8],
) -> Result<Vec<u8>, Vec<u8>> {
    match lz4_flex::block::decompress_with_dict(input, min_uncompressed_size, ext_dict) {
        Ok(vec) => Ok(vec),
        Err(e) => Err(e.to_string().into_bytes()),
    }
}

#[cfg(feature = "std")]
#[inline]
pub fn decompress_size_prepended(input: &[u8]) -> Result<Vec<u8>, Vec<u8>> {
    match lz4_flex::block::decompress_size_prepended(input) {
        Ok(vec) => Ok(vec),
        Err(e) => Err(e.to_string().into_bytes()),
    }
}

#[cfg(feature = "std")]
#[inline]
pub fn decompress(input: &[u8], min_uncompressed_size: usize) -> Result<Vec<u8>, Vec<u8>> {
    match lz4_flex::block::decompress(input, min_uncompressed_size) {
        Ok(vec) => Ok(vec),
        Err(e) => Err(e.to_string().into_bytes()),
    }
}

#[cfg(feature = "std")]
#[inline]
pub fn decompress_size_prepended_with_dict(
    input: &[u8],
    ext_dict: &[u8],
) -> Result<Vec<u8>, Vec<u8>> {
    match lz4_flex::block::decompress_size_prepended_with_dict(input, ext_dict) {
        Ok(vec) => Ok(vec),
        Err(e) => Err(e.to_string().into_bytes()),
    }
}
