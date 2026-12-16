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

fn map_compress_error(err: lz4_flex::block::CompressError) -> CompressError {
    match err {
        lz4_flex::block::CompressError::OutputTooSmall => CompressError::OutputTooSmall,
        _ => CompressError::Unknown,
    }
}

#[cfg(feature = "std")]
#[derive(Default)]
pub struct PreparedDictionary {
    inner: lz4_flex::block::PreparedDictionary,
}

#[cfg(feature = "std")]
impl PreparedDictionary {
    #[inline]
    pub fn new_with_dict(dict_data: &[u8]) -> Self {
        Self { inner: lz4_flex::block::PreparedDictionary::new(dict_data) }
    }
}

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
pub fn compress_into_with_prepared_dict(
    input: &[u8],
    output: &mut [u8],
    ext_dict: &PreparedDictionary,
) -> Result<usize, CompressError> {
    lz4_flex::block::compress_into_with_prepared_dict(input, output, &ext_dict.inner)
        .map_err(map_compress_error)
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
pub fn compress_with_prepared_dict(input: &[u8], ext_dict: &PreparedDictionary) -> Vec<u8> {
    lz4_flex::block::compress_with_prepared_dict(input, &ext_dict.inner)
}

#[cfg(feature = "std")]
#[inline]
pub fn compress_prepend_size_with_dict(input: &[u8], ext_dict: &[u8]) -> Vec<u8> {
    lz4_flex::block::compress_prepend_size_with_dict(input, ext_dict)
}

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
pub fn decompress_into_with_prepared_dict(
    input: &[u8],
    output: &mut [u8],
    ext_dict: &PreparedDictionary,
) -> Result<usize, DecompressError> {
    lz4_flex::block::decompress_into_with_dict(input, output, ext_dict.inner.as_slice())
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
pub fn decompress_with_prepared_dict(
    input: &[u8],
    min_uncompressed_size: usize,
    ext_dict: &PreparedDictionary,
) -> Result<Vec<u8>, Vec<u8>> {
    match lz4_flex::block::decompress_with_dict(
        input,
        min_uncompressed_size,
        ext_dict.inner.as_slice(),
    ) {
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
