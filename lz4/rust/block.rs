//! Crubit-friendly Rust wrappers for the lz4_flex block API.
//! Refer to the lz4_flex documentation for an up-to-date description of each function.

// Wrappers for lz4_flex's src/block/compress.rs.

#[inline]
pub const fn get_maximum_output_size(input_len: usize) -> usize {
    lz4_flex::block::get_maximum_output_size(input_len)
}

#[inline]
pub fn compress_into(input: &[u8], output: &mut [u8]) -> Result<u64, Vec<u8>> {
    match lz4_flex::block::compress_into(input, output) {
        Ok(vec) => Ok(vec as u64),
        Err(e) => Err(e.to_string().into_bytes()),
    }
}

#[inline]
pub fn compress_into_with_dict(
    input: &[u8],
    output: &mut [u8],
    dict_data: &[u8],
) -> Result<u64, Vec<u8>> {
    match lz4_flex::block::compress_into_with_dict(input, output, dict_data) {
        Ok(vec) => Ok(vec as u64),
        Err(e) => Err(e.to_string().into_bytes()),
    }
}

#[inline]
pub fn compress_prepend_size(input: &[u8]) -> Vec<u8> {
    lz4_flex::block::compress_prepend_size(input)
}

#[inline]
pub fn compress(input: &[u8]) -> Vec<u8> {
    lz4_flex::block::compress(input)
}

#[inline]
pub fn compress_with_dict(input: &[u8], ext_dict: &[u8]) -> Vec<u8> {
    lz4_flex::block::compress_with_dict(input, ext_dict)
}

#[inline]
pub fn compress_prepend_size_with_dict(input: &[u8], ext_dict: &[u8]) -> Vec<u8> {
    lz4_flex::block::compress_prepend_size_with_dict(input, ext_dict)
}

// Wrappers for lz4_flex's src/block/decompress.rs.

#[inline]
pub fn decompress_into(input: &[u8], output: &mut [u8]) -> Result<u64, Vec<u8>> {
    match lz4_flex::block::decompress_into(input, output) {
        Ok(vec) => Ok(vec as u64),
        Err(e) => Err(e.to_string().into_bytes()),
    }
}

#[inline]
pub fn decompress_into_with_dict(
    input: &[u8],
    output: &mut [u8],
    ext_dict: &[u8],
) -> Result<u64, Vec<u8>> {
    match lz4_flex::block::decompress_into_with_dict(input, output, ext_dict) {
        Ok(vec) => Ok(vec as u64),
        Err(e) => Err(e.to_string().into_bytes()),
    }
}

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

#[inline]
pub fn decompress_size_prepended(input: &[u8]) -> Result<Vec<u8>, Vec<u8>> {
    match lz4_flex::block::decompress_size_prepended(input) {
        Ok(vec) => Ok(vec),
        Err(e) => Err(e.to_string().into_bytes()),
    }
}

#[inline]
pub fn decompress(input: &[u8], min_uncompressed_size: usize) -> Result<Vec<u8>, Vec<u8>> {
    match lz4_flex::block::decompress(input, min_uncompressed_size) {
        Ok(vec) => Ok(vec),
        Err(e) => Err(e.to_string().into_bytes()),
    }
}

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
