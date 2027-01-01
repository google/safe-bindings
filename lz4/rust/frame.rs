//! Crubit-friendly wrappers for the lz4_flex frame API.
//!
//! This wrapper API is intended to be used exclusively from C++. Rust users should use the
//! lz4_flex library directly.
//!
//! Refer to the lz4_flex documentation for an up-to-date description of each function.

use lz4_flex::frame::{
    BlockMode as InnerBlockMode, BlockSize as InnerBlockSize, Error as InnerError,
    FrameDecoder as InnerFrameDecoder, FrameEncoder as InnerFrameEncoder,
    FrameInfo as InnerFrameInfo,
};
use std::io::{BufRead, Cursor, Read, Write};
use std::option::Option;

// Wrappers for lz4_flex's src/frame/header.rs.

/// Predefined block sizes for compressed data. This is a repr(C) enum because it's the only
/// supported type in Crubit.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Debug, Default)]
pub enum BlockSize {
    #[default]
    Auto = 0,
    Max64KB = 4,
    Max256KB = 5,
    Max1MB = 6,
    Max4MB = 7,
    Max8MB = 8,
}

impl BlockSize {
    /// Returns the block size with the given numeric value.
    pub fn from_u32(value: u32) -> Result<BlockSize, Vec<u8>> {
        match value {
            0 => Ok(BlockSize::Auto),
            4 => Ok(BlockSize::Max64KB),
            5 => Ok(BlockSize::Max256KB),
            6 => Ok(BlockSize::Max1MB),
            7 => Ok(BlockSize::Max4MB),
            8 => Ok(BlockSize::Max8MB),
            _ => Err(format!("unknown block size {value}").into_bytes()),
        }
    }

    /// Returns the numeric value of this block size.
    pub fn to_u32(self) -> u32 {
        self as u32
    }
}

impl TryFrom<BlockSize> for InnerBlockSize {
    type Error = Vec<u8>;

    fn try_from(size: BlockSize) -> Result<InnerBlockSize, Vec<u8>> {
        match size {
            BlockSize::Auto => Ok(InnerBlockSize::Auto),
            BlockSize::Max64KB => Ok(InnerBlockSize::Max64KB),
            BlockSize::Max256KB => Ok(InnerBlockSize::Max256KB),
            BlockSize::Max1MB => Ok(InnerBlockSize::Max1MB),
            BlockSize::Max4MB => Ok(InnerBlockSize::Max4MB),
            BlockSize::Max8MB => Err(b"BlockSize::Max8MB is only valid for legacy frames".to_vec()),
        }
    }
}

impl From<InnerBlockSize> for BlockSize {
    fn from(size: InnerBlockSize) -> BlockSize {
        match size {
            InnerBlockSize::Auto => BlockSize::Auto,
            InnerBlockSize::Max64KB => BlockSize::Max64KB,
            InnerBlockSize::Max256KB => BlockSize::Max256KB,
            InnerBlockSize::Max1MB => BlockSize::Max1MB,
            InnerBlockSize::Max4MB => BlockSize::Max4MB,
            InnerBlockSize::Max8MB { .. } => BlockSize::Max8MB,
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Debug, Default)]
pub enum BlockMode {
    #[default]
    Independent,
    Linked,
}

impl BlockMode {
    /// Returns the block mode with the given numeric value.
    pub fn from_u32(value: u32) -> Result<BlockMode, Vec<u8>> {
        match value {
            0 => Ok(BlockMode::Independent),
            1 => Ok(BlockMode::Linked),
            _ => Err(format!("unknown block mode {value}").into_bytes()),
        }
    }

    /// Returns the numeric value of this block mode.
    pub fn to_u32(self) -> u32 {
        self as u32
    }
}

impl From<BlockMode> for InnerBlockMode {
    fn from(mode: BlockMode) -> InnerBlockMode {
        match mode {
            BlockMode::Independent => InnerBlockMode::Independent,
            BlockMode::Linked => InnerBlockMode::Linked,
        }
    }
}

impl From<InnerBlockMode> for BlockMode {
    fn from(mode: InnerBlockMode) -> BlockMode {
        match mode {
            InnerBlockMode::Independent => BlockMode::Independent,
            InnerBlockMode::Linked => BlockMode::Linked,
        }
    }
}

#[derive(Debug, Default, Clone)]
pub struct FrameInfo {
    pub content_size: Option<u64>,
    pub block_size: BlockSize,
    pub block_mode: BlockMode,
    pub block_checksums: bool,
    pub content_checksum: bool,
    pub legacy_frame: bool,
    pub compression_level: i32,
}

impl TryFrom<FrameInfo> for InnerFrameInfo {
    type Error = Vec<u8>;

    fn try_from(info: FrameInfo) -> Result<InnerFrameInfo, Vec<u8>> {
        Ok(InnerFrameInfo::new()
            .content_size(info.content_size)
            .block_size(info.block_size.try_into()?)
            .block_mode(info.block_mode.into())
            .block_checksums(info.block_checksums)
            .content_checksum(info.content_checksum)
            .legacy_frame(info.legacy_frame))
    }
}

impl From<&InnerFrameInfo> for FrameInfo {
    fn from(info: &InnerFrameInfo) -> FrameInfo {
        FrameInfo {
            content_size: info.content_size,
            block_size: info.block_size.into(),
            block_mode: info.block_mode.into(),
            block_checksums: info.block_checksums,
            content_checksum: info.content_checksum,
            legacy_frame: info.legacy_frame,
            compression_level: 0,
        }
    }
}

// Wrappers for lz4_flex's src/frame/compress.rs.

/// A Crubit-friendly monomorphized version of FrameEncoder that compresses data into a memory
/// buffer, represented by a Vec<u8> used as an io::Write. Refer to
/// lz4_flex's src/frame/compress.rs for the API documentation.
pub struct MemFrameEncoder {
    encoder: InnerFrameEncoder<Vec<u8>>,
}

impl MemFrameEncoder {
    pub fn new() -> Self {
        Self { encoder: InnerFrameEncoder::new(Vec::<u8>::new()) }
    }

    pub fn with_frame_info(frame_info: FrameInfo) -> Result<Self, Vec<u8>> {
        let inner_info = InnerFrameInfo::try_from(frame_info)?;
        Ok(Self { encoder: InnerFrameEncoder::with_frame_info(inner_info, Vec::<u8>::new()) })
    }

    /// Flushes internal buffer, writes stream terminator, and returns the compressed data.
    /// Consumes this encoder.
    pub fn finish(self) -> Result<Vec<u8>, Vec<u8>> {
        match self.encoder.finish() {
            Ok(vec) => Ok(vec),
            Err(e) => Err(e.to_string().into_bytes()),
        }
    }

    pub fn frame_info(&mut self) -> FrameInfo {
        self.encoder.frame_info().into()
    }

    pub fn try_finish(&mut self) -> Result<(), Vec<u8>> {
        match self.encoder.try_finish() {
            Ok(()) => Ok(()),
            Err(e) => Err(e.to_string().into_bytes()),
        }
    }

    pub fn into_inner(self) -> Vec<u8> {
        self.encoder.into_inner()
    }

    pub fn get_ref(&self) -> &Vec<u8> {
        self.encoder.get_ref()
    }

    pub fn get_mut(&mut self) -> &mut Vec<u8> {
        self.encoder.get_mut()
    }

    pub fn write(&mut self, buf: &[u8]) -> Result<u64, Vec<u8>> {
        match self.encoder.write(buf) {
            Ok(n) => Ok(n as u64),
            Err(e) => Err(e.to_string().into_bytes()),
        }
    }

    pub fn flush(&mut self) -> Result<(), Vec<u8>> {
        match self.encoder.flush() {
            Ok(()) => Ok(()),
            Err(e) => Err(e.to_string().into_bytes()),
        }
    }
}

impl Default for MemFrameEncoder {
    fn default() -> Self {
        Self::new()
    }
}

// Wrappers for lz4_flex's src/frame/decompress.rs.

/// A Crubit-friendly monomorphized version of FrameDecoder that decompresses data from an owned
/// memory buffer, represented by a `Cursor<Vec<u8>>`. Refer to
/// lz4_flex's src/frame/decompress.rs for the API documentation.
pub struct MemFrameDecoder {
    decoder: InnerFrameDecoder<Cursor<Vec<u8>>>,
}

impl MemFrameDecoder {
    pub fn new(buf: &[u8]) -> Self {
        Self { decoder: InnerFrameDecoder::new(Cursor::new(buf.to_vec())) }
    }

    /// Decompresses available bytes into `buf` without reading `buf` or passing it to
    /// `std::io::Read::read` (C++ callers may pass uninitialized storage; UCG#414).
    pub fn read(&mut self, buf: &mut [u8]) -> Result<u64, Vec<u8>> {
        loop {
            match self.decoder.fill_buf() {
                Ok([]) => {
                    let cursor = self.decoder.get_ref();
                    if !buf.is_empty() && (cursor.position() as usize) < cursor.get_ref().len() {
                        continue;
                    }
                    return Ok(0);
                }
                Ok(available) => {
                    let read_len = available.len().min(buf.len());
                    buf[..read_len].copy_from_slice(&available[..read_len]);
                    self.decoder.consume(read_len);
                    return Ok(read_len as u64);
                }
                Err(err) => {
                    if let Some(InnerError::SkippableFrame(len)) =
                        err.get_ref().and_then(|e| e.downcast_ref::<InnerError>())
                    {
                        let cursor = self.decoder.get_mut();
                        let new_pos = cursor.position() + (*len as u64);
                        if new_pos > cursor.get_ref().len() as u64 {
                            return Err(b"Skippable frame length out of bounds".to_vec());
                        }
                        cursor.set_position(new_pos);
                        continue;
                    }
                    return Err(err.to_string().into_bytes());
                }
            }
        }
    }

    pub fn read_to_end(&mut self, dest_vec: &mut Vec<u8>) -> Result<u64, Vec<u8>> {
        let mut total_written = 0;
        loop {
            match self.decoder.read_to_end(dest_vec) {
                Ok(written) => {
                    total_written += written as u64;
                    let cursor = self.decoder.get_ref();
                    if cursor.position() as usize >= cursor.get_ref().len() {
                        return Ok(total_written);
                    }
                }
                Err(err) => {
                    if let Some(InnerError::SkippableFrame(len)) =
                        err.get_ref().and_then(|e| e.downcast_ref::<InnerError>())
                    {
                        let cursor = self.decoder.get_mut();
                        let new_pos = cursor.position() + (*len as u64);
                        if new_pos > cursor.get_ref().len() as u64 {
                            return Err(b"Skippable frame length out of bounds".to_vec());
                        }
                        cursor.set_position(new_pos);
                        let cursor_ref = self.decoder.get_ref();
                        if cursor_ref.position() as usize >= cursor_ref.get_ref().len() {
                            return Ok(total_written);
                        }
                        continue;
                    }
                    return Err(err.to_string().into_bytes());
                }
            }
        }
    }
}

pub struct UserMemFrameEncoder {
    encoder: InnerFrameEncoder<Vec<u8>>,
}

impl UserMemFrameEncoder {
    pub fn new() -> Self {
        Self { encoder: InnerFrameEncoder::new(Vec::new()) }
    }

    pub fn with_frame_info(frame_info: FrameInfo) -> Result<Self, Vec<u8>> {
        let inner_info = InnerFrameInfo::try_from(frame_info)?;
        Ok(Self { encoder: InnerFrameEncoder::with_frame_info(inner_info, Vec::new()) })
    }

    pub fn frame_info(&mut self) -> FrameInfo {
        self.encoder.frame_info().into()
    }

    /// Compresses `input` into the encoder's internal output buffer without taking an output
    /// slice. Pair with [`Self::drain_into`] so C++ callers can safely pass overlapping input and
    /// output buffers in separate FFI calls.
    pub fn write(&mut self, input: &[u8]) -> Result<(), Vec<u8>> {
        self.encoder.write_all(input).map_err(|e| e.to_string().into_bytes())
    }

    /// Copies buffered compressed bytes into `output` without reading `output` (C++ callers may
    /// pass uninitialized storage; UCG#414), clearing the internal buffer while retaining its
    /// capacity for reuse. Leaves `output` and the buffered bytes unchanged if `output` is too
    /// small.
    pub fn drain_into(&mut self, output: &mut [u8]) -> Result<usize, Vec<u8>> {
        let buf = self.encoder.get_mut();
        if buf.len() > output.len() {
            return Err(b"Output buffer too small".to_vec());
        }
        let written = buf.len();
        output[..written].copy_from_slice(buf);
        buf.clear();
        Ok(written)
    }

    /// Finishes the frame and writes remaining bytes into `output` without reading `output`
    /// (C++ callers may pass uninitialized storage; UCG#414).
    pub fn finish(self, output: &mut [u8]) -> Result<usize, Vec<u8>> {
        let buf = self.encoder.finish().map_err(|e| e.to_string().into_bytes())?;
        if buf.len() > output.len() {
            return Err(b"Output buffer too small".to_vec());
        }
        let written = buf.len();
        output[..written].copy_from_slice(&buf);
        Ok(written)
    }
}

impl Default for UserMemFrameEncoder {
    fn default() -> Self {
        Self::new()
    }
}

pub struct ChunkFrameDecoder {
    decoder: InnerFrameDecoder<Cursor<Vec<u8>>>,
    pending_buffer: Vec<u8>,
    expecting_frame_header: bool,
    content_checksum: bool,
    block_checksums: bool,
}

impl ChunkFrameDecoder {
    pub fn new() -> Self {
        Self {
            decoder: InnerFrameDecoder::new(Cursor::new(Vec::new())),
            pending_buffer: Vec::new(),
            expecting_frame_header: true,
            content_checksum: false,
            block_checksums: false,
        }
    }

    pub fn append_input(&mut self, input: &[u8]) {
        self.pending_buffer.extend_from_slice(input);
    }

    pub fn read(&mut self, max_output_len: usize) -> Result<Vec<u8>, Vec<u8>> {
        if self.expecting_frame_header && self.pending_buffer.len() >= 7 {
            if self.pending_buffer[0..4] == [0x04, 0x22, 0x4D, 0x18] {
                let flg = self.pending_buffer[4];
                let content_size_present = (flg & (1 << 3)) != 0;
                let dict_id_present = (flg & (1 << 0)) != 0;
                self.content_checksum = (flg & (1 << 2)) != 0;
                self.block_checksums = (flg & (1 << 4)) != 0;

                let mut header_size = 7;
                if content_size_present {
                    header_size += 8;
                }
                if dict_id_present {
                    header_size += 4;
                }

                if self.pending_buffer.len() >= header_size {
                    let cursor = self.decoder.get_mut();
                    cursor.get_mut().extend_from_slice(&self.pending_buffer[..header_size]);
                    self.pending_buffer.drain(..header_size);
                    self.expecting_frame_header = false;
                }
            } else {
                return Err(b"Invalid magic number".to_vec());
            }
        }

        if !self.expecting_frame_header {
            let mut pos = 0;
            while pos + 4 <= self.pending_buffer.len() {
                let block_header = u32::from_le_bytes([
                    self.pending_buffer[pos],
                    self.pending_buffer[pos + 1],
                    self.pending_buffer[pos + 2],
                    self.pending_buffer[pos + 3],
                ]);
                if block_header == 0 {
                    let mut end_pos = pos + 4;
                    if self.content_checksum {
                        if self.pending_buffer.len() < end_pos + 4 {
                            break;
                        }
                        end_pos += 4;
                    }
                    let cursor = self.decoder.get_mut();
                    cursor.get_mut().extend_from_slice(&self.pending_buffer[..end_pos]);
                    self.pending_buffer.drain(..end_pos);
                    self.expecting_frame_header = true;
                    pos = 0;
                    break;
                }
                let block_size = (block_header & 0x7FFFFFFF) as usize;
                let mut full_block_size = 4 + block_size;
                if self.block_checksums {
                    full_block_size += 4;
                }
                if pos + full_block_size > self.pending_buffer.len() {
                    break;
                }
                pos += full_block_size;
            }
            if pos > 0 {
                let cursor = self.decoder.get_mut();
                cursor.get_mut().extend_from_slice(&self.pending_buffer[..pos]);
                self.pending_buffer.drain(..pos);
            }
        }

        let cursor_len = self.decoder.get_ref().get_ref().len();
        let cursor_pos = self.decoder.get_ref().position() as usize;
        if cursor_pos >= cursor_len {
            return Ok(Vec::new());
        }

        let mut output = vec![0u8; max_output_len];
        match self.decoder.read(&mut output) {
            Ok(n) => {
                let cursor = self.decoder.get_mut();
                if cursor.position() as usize >= cursor.get_ref().len() {
                    cursor.get_mut().clear();
                    cursor.set_position(0);
                }
                output.truncate(n);
                Ok(output)
            }
            Err(e) => Err(e.to_string().into_bytes()),
        }
    }
}

impl Default for ChunkFrameDecoder {
    fn default() -> Self {
        Self::new()
    }
}

#[derive(Clone, PartialEq, Debug, Default)]
pub struct DecompressResult {
    pub consumed_src: usize,
    pub output: Vec<u8>,
    pub ret_hint: usize,
}

pub struct FrameDecoder {
    decoder: InnerFrameDecoder<Cursor<Vec<u8>>>,
}

impl FrameDecoder {
    pub fn new() -> Self {
        Self { decoder: InnerFrameDecoder::new(Cursor::new(Vec::new())) }
    }

    pub fn reset(&mut self) {
        self.decoder = InnerFrameDecoder::new(Cursor::new(Vec::new()));
    }

    pub fn decompress(&mut self, src: &[u8], dst_capacity: usize) -> DecompressResult {
        let cur_len = self.decoder.get_ref().get_ref().len();
        let cur_pos = self.decoder.get_ref().position() as usize;
        let remaining = cur_len - cur_pos;
        if src.len() > remaining {
            self.decoder.get_mut().get_mut().extend_from_slice(&src[remaining..]);
        }

        let pos_before = self.decoder.get_ref().position() as usize;
        let mut dst = vec![0u8; dst_capacity];
        let mut total_written = 0;
        loop {
            let pos_now = self.decoder.get_ref().position() as usize;
            let buf_len = self.decoder.get_ref().get_ref().len();
            if pos_now >= buf_len {
                let consumed_src = pos_now - pos_before;
                dst.truncate(total_written);
                return DecompressResult {
                    consumed_src,
                    output: dst,
                    ret_hint: if total_written == 0 { 0 } else { 1 },
                };
            }
            if total_written >= dst.len() {
                let consumed_src = pos_now - pos_before;
                dst.truncate(total_written);
                return DecompressResult { consumed_src, output: dst, ret_hint: 1 };
            }

            match self.decoder.read(&mut dst[total_written..]) {
                Ok(0) => {
                    let pos_after = self.decoder.get_ref().position() as usize;
                    let consumed_src = pos_after - pos_before;
                    dst.truncate(total_written);
                    return DecompressResult { consumed_src, output: dst, ret_hint: 0 };
                }
                Ok(n) => {
                    total_written += n;
                }
                Err(err) => {
                    if let Some(InnerError::SkippableFrame(len)) =
                        err.get_ref().and_then(|e| e.downcast_ref::<InnerError>())
                    {
                        let cursor = self.decoder.get_mut();
                        let new_pos = cursor.position() + (*len as u64);
                        if new_pos > cursor.get_ref().len() as u64 {
                            return DecompressResult {
                                consumed_src: 0,
                                output: Vec::new(),
                                ret_hint: usize::MAX - 1,
                            };
                        }
                        cursor.set_position(new_pos);
                        continue;
                    }
                    return DecompressResult {
                        consumed_src: 0,
                        output: Vec::new(),
                        ret_hint: usize::MAX - 1,
                    };
                }
            }
        }
    }
}

impl Default for FrameDecoder {
    fn default() -> Self {
        Self::new()
    }
}

/// Returns the maximum possible output size for frame compression of `input_size` bytes with the
/// given framing parameters, saturating at `usize::MAX` on overflow.
pub fn maximum_output_size(
    input_size: usize,
    block_size: BlockSize,
    block_checksums: bool,
    content_checksum: bool,
) -> usize {
    let block_size: usize = match block_size {
        BlockSize::Auto | BlockSize::Max64KB => 64 * 1024,
        BlockSize::Max256KB => 256 * 1024,
        BlockSize::Max1MB => 1024 * 1024,
        BlockSize::Max4MB => 4 * 1024 * 1024,
        BlockSize::Max8MB => 8 * 1024 * 1024,
    };

    // Max header size: Magic (4) + FLG/BD (2) + ContentSize (8) + DictID (4) + HC (1) = 19 bytes.
    let header_size: usize = 19;

    // Every block has a 4-byte header, plus optional 4-byte checksum.
    let block_header_size: usize = 4 + if block_checksums { 4 } else { 0 };

    // Calculate worst-case overhead without intermediate `usize` wraparound.
    // In the worst case, already buffered data could be `block_size - 1`, so up to
    // `ceil(input_size / block_size)` blocks plus one full buffered block.
    let nb_blocks = input_size.div_ceil(block_size).saturating_add(1);

    // Footer: EndMark (4) + optional ContentChecksum (4).
    let footer_size: usize = 4 + if content_checksum { 4 } else { 0 };

    let overhead = header_size
        .saturating_add(nb_blocks.saturating_mul(block_header_size))
        .saturating_add(block_size)
        .saturating_add(footer_size);
    input_size.saturating_add(overhead)
}

pub fn compress_frame_bound(src_size: usize) -> usize {
    maximum_output_size(src_size, BlockSize::Max64KB, true, true)
}

/// Holds a finished compressed LZ4 frame so C++ callers can copy it into a destination buffer in a
/// separate FFI call without aliasing `src` and `dst` or moving the encoder across FFI.
pub struct CompressedFrame {
    data: Vec<u8>,
}

impl CompressedFrame {
    /// Copies the finished frame into `output` without reading `output` (C++ callers may pass
    /// uninitialized storage; UCG#414).
    pub fn copy_into(&self, output: &mut [u8]) -> Result<usize, Vec<u8>> {
        if self.data.len() > output.len() {
            return Err(b"Output buffer too small".to_vec());
        }
        let written = self.data.len();
        output[..written].copy_from_slice(&self.data);
        Ok(written)
    }
}

pub fn compress_frame(
    input: &[u8],
    block_size_id: u32,
    block_mode: u32,
    block_checksums: bool,
    content_checksum: bool,
) -> Result<CompressedFrame, Vec<u8>> {
    let block_size = match block_size_id {
        4 => BlockSize::Max64KB,
        5 => BlockSize::Max256KB,
        6 => BlockSize::Max1MB,
        7 => BlockSize::Max4MB,
        8 => return Err(b"BlockSize::Max8MB is only valid for legacy frames".to_vec()),
        _ => BlockSize::Max64KB,
    };
    // Matches `LZ4F_blockMode_t` in `lz4frame.h` (0 = linked, 1 = independent).
    let block_mode_enum = match block_mode {
        0 => BlockMode::Linked,
        1 => BlockMode::Independent,
        _ => return Err(b"Invalid block mode".to_vec()),
    };
    let info = FrameInfo {
        content_size: Option::<u64>::default(),
        block_size,
        block_mode: block_mode_enum,
        block_checksums,
        content_checksum,
        legacy_frame: false,
        compression_level: 0,
    };
    let inner_info = InnerFrameInfo::try_from(info)?;
    let mut encoder = InnerFrameEncoder::with_frame_info(inner_info, Vec::new());
    encoder.write_all(input).map_err(|e| e.to_string().into_bytes())?;
    encoder.finish().map(|data| CompressedFrame { data }).map_err(|e| e.to_string().into_bytes())
}

pub fn header_size(src: &[u8]) -> usize {
    if src.len() < 5 {
        return usize::MAX - 1;
    }
    if src[0..4] != [0x04, 0x22, 0x4D, 0x18] {
        return usize::MAX - 2;
    }
    let flg = src[4];
    let mut size = 7;
    if (flg & (1 << 3)) != 0 {
        size += 8;
    }
    if (flg & 1) != 0 {
        size += 4;
    }
    size
}

pub fn is_error(code: usize) -> bool {
    code > usize::MAX - 1000
}

pub fn compression_level_max() -> i32 {
    12
}
