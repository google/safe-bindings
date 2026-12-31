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
use std::io::{self, BufRead, Cursor, Read, Write};
use std::ops::RangeInclusive;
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

/// A Crubit-friendly monomorphized version of FrameDecoder that decompresses data from a memory
/// buffer, represented by a `Cursor<&[u8]>`. Refer to
/// lz4_flex's src/frame/decompress.rs for the API documentation.
pub struct MemFrameDecoder<'a> {
    decoder: InnerFrameDecoder<Cursor<&'a [u8]>>,
}

impl<'a> MemFrameDecoder<'a> {
    pub fn new(buf: &'a [u8]) -> Self {
        Self { decoder: InnerFrameDecoder::new(Cursor::new(buf)) }
    }

    pub fn get_ref(&self) -> &Cursor<&'a [u8]> {
        self.decoder.get_ref()
    }

    pub fn get_mut(&mut self) -> &mut Cursor<&'a [u8]> {
        self.decoder.get_mut()
    }

    pub fn into_inner(self) -> Cursor<&'a [u8]> {
        self.decoder.into_inner()
    }

    pub fn read(&mut self, buf: &mut [u8]) -> Result<u64, Vec<u8>> {
        loop {
            match self.decoder.read(buf) {
                Ok(0) => {
                    let cursor = self.decoder.get_ref();
                    if !buf.is_empty() && (cursor.position() as usize) < cursor.get_ref().len() {
                        continue;
                    }
                    return Ok(0);
                }
                Ok(n) => return Ok(n as u64),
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

    pub fn write(&mut self, input: &[u8], output_capacity: usize) -> Result<Vec<u8>, Vec<u8>> {
        if let Err(e) = self.encoder.write_all(input) {
            return Err(e.to_string().into_bytes());
        }
        let buf = self.encoder.get_mut();
        if buf.len() > output_capacity {
            return Err(b"Output buffer too small".to_vec());
        }
        Ok(std::mem::take(buf))
    }

    pub fn finish(self, output_capacity: usize) -> Result<Vec<u8>, Vec<u8>> {
        let buf = match self.encoder.finish() {
            Ok(buf) => buf,
            Err(e) => return Err(e.to_string().into_bytes()),
        };
        if buf.len() > output_capacity {
            return Err(b"Output buffer too small".to_vec());
        }
        Ok(buf)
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

const LZ4F_MAGIC_NUMBER: u32 = 0x184d_2204;
const LZ4F_SKIPPABLE_MAGIC_RANGE: RangeInclusive<u32> = 0x184d_2a50..=0x184d_2a5f;
const MIN_FRAME_HEADER_SIZE: usize = 7;
const SKIPPABLE_HEADER_SIZE: usize = 8;
const BLOCK_HEADER_SIZE: usize = 4;
const CHECKSUM_SIZE: usize = 4;
const BLOCK_SIZE_MASK: u32 = 0x7fff_ffff;
const FLG_DICT_ID: u8 = 1 << 0;
const FLG_RESERVED: u8 = 1 << 1;
const FLG_CONTENT_CHECKSUM: u8 = 1 << 2;
const FLG_CONTENT_SIZE: u8 = 1 << 3;
const FLG_BLOCK_CHECKSUMS: u8 = 1 << 4;
const FLG_VERSION_MASK: u8 = 0b1100_0000;
const FLG_SUPPORTED_VERSION: u8 = 0b0100_0000;
const BD_BLOCK_SIZE_MASK: u8 = 0b0111_0000;
const BD_BLOCK_SIZE_SHIFT: u8 = 4;
// Largest non-error return hint; values above this are treated as errors by `is_error`.
const MAX_NON_ERROR_HINT: usize = usize::MAX - 1000;
const ERROR_CODE_GENERIC: usize = usize::MAX - 1;

fn clamp_hint(remaining: u64) -> usize {
    usize::try_from(remaining).unwrap_or(MAX_NON_ERROR_HINT).clamp(1, MAX_NON_ERROR_HINT)
}

/// A single-unit in-memory reader that returns `ErrorKind::WouldBlock` once drained.
///
/// `lz4_flex::frame::FrameDecoder` treats `Ok(0)` as end-of-stream and attempts to read
/// the next block header immediately after parsing a frame header (and after zero-byte
/// blocks when looping). Returning `WouldBlock` keeps "waiting for the next framing unit"
/// distinct from end-of-stream or malformed input.
#[derive(Default)]
struct UnitReader {
    cursor: Cursor<Vec<u8>>,
}

impl UnitReader {
    fn is_drained(&self) -> bool {
        self.cursor.position() >= self.cursor.get_ref().len() as u64
    }

    fn swap_in(&mut self, staging: &mut Vec<u8>) {
        debug_assert!(self.is_drained(), "previous framing unit must be consumed before loading");
        self.cursor.get_mut().clear();
        std::mem::swap(self.cursor.get_mut(), staging);
        self.cursor.set_position(0);
    }

    fn swap_out_cleared(&mut self, staging: &mut Vec<u8>) {
        self.cursor.get_mut().clear();
        self.cursor.set_position(0);
        std::mem::swap(self.cursor.get_mut(), staging);
    }
}

impl Read for UnitReader {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        if buf.is_empty() {
            return Ok(0);
        }
        if self.is_drained() {
            return Err(io::ErrorKind::WouldBlock.into());
        }
        self.cursor.read(buf)
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum OutputSpace {
    Available,
    Full,
}

#[derive(Clone, Copy)]
struct FrameParams {
    max_block_size: usize,
    block_checksums: bool,
    content_checksum: bool,
}

#[derive(Clone, Copy)]
enum FrameState {
    ExpectHeader,
    InSkippable { remaining: u64 },
    ExpectBlockHeader(FrameParams),
    InBlock { target_len: usize, params: FrameParams },
    ExpectContentChecksum,
    Failed,
}

enum StepOutcome {
    NeedMore(usize),
    Progressed,
    FrameComplete,
}

/// Incremental LZ4 frame decoder that feeds one complete framing unit at a time into
/// `lz4_flex::frame::FrameDecoder`.
///
/// Only bytes belonging to the current framing unit are copied from the caller's input
/// slice, so `consumed_src` never exceeds `src.len()`, trailing bytes after a frame are
/// never buffered, and staged input stays bounded by a single block.
struct IncrementalFrameDecoder {
    decoder: InnerFrameDecoder<UnitReader>,
    staging: Vec<u8>,
    state: FrameState,
    has_buffered_output: bool,
}

impl IncrementalFrameDecoder {
    fn new() -> Self {
        Self {
            decoder: InnerFrameDecoder::new(UnitReader::default()),
            staging: Vec::new(),
            state: FrameState::ExpectHeader,
            has_buffered_output: false,
        }
    }

    fn reset(&mut self) {
        *self = Self::new();
    }

    fn is_failed(&self) -> bool {
        matches!(self.state, FrameState::Failed)
    }

    fn decompress(&mut self, src: &[u8], dst_capacity: usize) -> Result<DecompressResult, Vec<u8>> {
        if self.is_failed() {
            return Err(b"Decompression context is in an error state; call reset".to_vec());
        }
        match self.decompress_inner(src, dst_capacity) {
            Ok(result) => Ok(result),
            Err(err) => {
                self.reset();
                self.state = FrameState::Failed;
                Err(err)
            }
        }
    }

    fn decompress_inner(
        &mut self,
        src: &[u8],
        dst_capacity: usize,
    ) -> Result<DecompressResult, Vec<u8>> {
        let mut src_offset = 0;
        let mut output = Vec::new();
        loop {
            // Drain decoded bytes before pulling further input so callers can flush
            // with an empty `src` and so the next block or EndMark is not consumed
            // while buffered output remains.
            if self.has_buffered_output {
                if output.len() == dst_capacity {
                    return Ok(DecompressResult {
                        consumed_src: src_offset,
                        output,
                        ret_hint: self.next_hint(),
                    });
                }
                let remaining_dst = dst_capacity - output.len();
                let to_copy = {
                    let buf = self.decoder.fill_buf().map_err(|e| e.to_string().into_bytes())?;
                    let n = buf.len().min(remaining_dst);
                    self.has_buffered_output = n < buf.len();
                    output.extend_from_slice(&buf[..n]);
                    n
                };
                self.decoder.consume(to_copy);
                continue;
            }

            let output_space = if output.len() < dst_capacity {
                OutputSpace::Available
            } else {
                OutputSpace::Full
            };
            let outcome = match self.state {
                FrameState::ExpectHeader => self.step_expect_header(src, &mut src_offset)?,
                FrameState::InSkippable { remaining } => {
                    self.step_in_skippable(src, &mut src_offset, remaining)
                }
                FrameState::ExpectBlockHeader(params) => {
                    self.step_expect_block_header(src, &mut src_offset, params)?
                }
                FrameState::InBlock { target_len, params } => {
                    self.step_in_block(src, &mut src_offset, target_len, params, output_space)?
                }
                FrameState::ExpectContentChecksum => {
                    let footer_len = BLOCK_HEADER_SIZE + CHECKSUM_SIZE;
                    if !self.fill_staging(src, &mut src_offset, footer_len) {
                        StepOutcome::NeedMore(footer_len - self.staging.len())
                    } else {
                        self.finish_frame_footer()?
                    }
                }
                FrameState::Failed => {
                    return Err(b"Decompression context is in an error state; call reset".to_vec());
                }
            };

            match outcome {
                StepOutcome::Progressed => {}
                StepOutcome::NeedMore(hint) => {
                    return Ok(DecompressResult {
                        consumed_src: src_offset,
                        output,
                        ret_hint: clamp_hint(hint as u64),
                    });
                }
                StepOutcome::FrameComplete => {
                    return Ok(DecompressResult { consumed_src: src_offset, output, ret_hint: 0 });
                }
            }
        }
    }

    fn fill_staging(&mut self, src: &[u8], src_offset: &mut usize, target_len: usize) -> bool {
        if self.staging.len() < target_len {
            let needed = target_len - self.staging.len();
            let available = src.len() - *src_offset;
            let to_copy = needed.min(available);
            self.staging.extend_from_slice(&src[*src_offset..*src_offset + to_copy]);
            *src_offset += to_copy;
        }
        self.staging.len() >= target_len
    }

    fn step_expect_header(
        &mut self,
        src: &[u8],
        src_offset: &mut usize,
    ) -> Result<StepOutcome, Vec<u8>> {
        // Wait for the 7-byte minimum header before inspecting the magic number,
        // matching C `LZ4F_decompress`. Skippable headers are 8 bytes, so staging
        // 7 bytes never reads past a frame boundary.
        if !self.fill_staging(src, src_offset, MIN_FRAME_HEADER_SIZE) {
            return Ok(StepOutcome::NeedMore(MIN_FRAME_HEADER_SIZE - self.staging.len()));
        }
        let magic = u32::from_le_bytes([
            self.staging[0],
            self.staging[1],
            self.staging[2],
            self.staging[3],
        ]);
        if LZ4F_SKIPPABLE_MAGIC_RANGE.contains(&magic) {
            if !self.fill_staging(src, src_offset, SKIPPABLE_HEADER_SIZE) {
                return Ok(StepOutcome::NeedMore(SKIPPABLE_HEADER_SIZE - self.staging.len()));
            }
            let skip_len = u64::from(u32::from_le_bytes([
                self.staging[4],
                self.staging[5],
                self.staging[6],
                self.staging[7],
            ]));
            self.staging.clear();
            if skip_len == 0 {
                self.reset();
                return Ok(StepOutcome::FrameComplete);
            }
            self.state = FrameState::InSkippable { remaining: skip_len };
            return Ok(StepOutcome::Progressed);
        }
        if magic != LZ4F_MAGIC_NUMBER {
            return Err(b"Invalid magic number".to_vec());
        }

        let flags = self.staging[4];
        let block_descriptor = self.staging[5];
        if flags & FLG_VERSION_MASK != FLG_SUPPORTED_VERSION {
            return Err(b"Unsupported frame version".to_vec());
        }
        if flags & FLG_RESERVED != 0 || block_descriptor & !BD_BLOCK_SIZE_MASK != 0 {
            return Err(b"Reserved header bits set".to_vec());
        }
        let max_block_size = match (block_descriptor & BD_BLOCK_SIZE_MASK) >> BD_BLOCK_SIZE_SHIFT {
            4 => 64 * 1024,
            5 => 256 * 1024,
            6 => 1024 * 1024,
            7 => 4 * 1024 * 1024,
            _ => return Err(b"Unsupported block size".to_vec()),
        };

        let mut header_size = MIN_FRAME_HEADER_SIZE;
        if flags & FLG_CONTENT_SIZE != 0 {
            header_size += 8;
        }
        if flags & FLG_DICT_ID != 0 {
            header_size += 4;
        }
        if !self.fill_staging(src, src_offset, header_size) {
            return Ok(StepOutcome::NeedMore(header_size - self.staging.len()));
        }

        // Feed the complete header so `lz4_flex` validates the header checksum and
        // rejects unsupported dictionary IDs before any block data arrives.
        self.decoder.get_mut().swap_in(&mut self.staging);
        let fill_result = match self.decoder.fill_buf() {
            Ok(buf) => Ok(buf.is_empty()),
            Err(err) if err.kind() == io::ErrorKind::WouldBlock => Ok(true),
            Err(err) => Err(err.to_string().into_bytes()),
        };
        let drained = self.decoder.get_ref().is_drained();
        self.decoder.get_mut().swap_out_cleared(&mut self.staging);
        if !fill_result? || !drained {
            return Err(b"Incomplete frame header".to_vec());
        }

        self.state = FrameState::ExpectBlockHeader(FrameParams {
            max_block_size,
            block_checksums: flags & FLG_BLOCK_CHECKSUMS != 0,
            content_checksum: flags & FLG_CONTENT_CHECKSUM != 0,
        });
        Ok(StepOutcome::Progressed)
    }

    fn step_in_skippable(
        &mut self,
        src: &[u8],
        src_offset: &mut usize,
        remaining: u64,
    ) -> StepOutcome {
        let available = src.len() - *src_offset;
        let to_skip = usize::try_from(remaining).unwrap_or(usize::MAX).min(available);
        *src_offset += to_skip;
        let new_remaining = remaining - (to_skip as u64);
        if new_remaining == 0 {
            self.reset();
            return StepOutcome::FrameComplete;
        }
        self.state = FrameState::InSkippable { remaining: new_remaining };
        StepOutcome::NeedMore(clamp_hint(new_remaining))
    }

    fn step_expect_block_header(
        &mut self,
        src: &[u8],
        src_offset: &mut usize,
        params: FrameParams,
    ) -> Result<StepOutcome, Vec<u8>> {
        if !self.fill_staging(src, src_offset, BLOCK_HEADER_SIZE) {
            return Ok(StepOutcome::NeedMore(BLOCK_HEADER_SIZE - self.staging.len()));
        }
        let block_header = u32::from_le_bytes([
            self.staging[0],
            self.staging[1],
            self.staging[2],
            self.staging[3],
        ]);
        if block_header == 0 {
            if params.content_checksum {
                self.state = FrameState::ExpectContentChecksum;
                return Ok(StepOutcome::Progressed);
            }
            return self.finish_frame_footer();
        }
        let block_size = usize::try_from(block_header & BLOCK_SIZE_MASK)
            .map_err(|_| b"Block size exceeds frame maximum".to_vec())?;
        if block_size > params.max_block_size {
            return Err(b"Block size exceeds frame maximum".to_vec());
        }
        let checksum_len = if params.block_checksums { CHECKSUM_SIZE } else { 0 };
        let target_len = BLOCK_HEADER_SIZE
            .checked_add(block_size)
            .and_then(|len| len.checked_add(checksum_len))
            .ok_or_else(|| b"Block size exceeds frame maximum".to_vec())?;
        self.state = FrameState::InBlock { target_len, params };
        Ok(StepOutcome::Progressed)
    }

    fn step_in_block(
        &mut self,
        src: &[u8],
        src_offset: &mut usize,
        target_len: usize,
        params: FrameParams,
        output_space: OutputSpace,
    ) -> Result<StepOutcome, Vec<u8>> {
        let overhead = BLOCK_HEADER_SIZE + if params.block_checksums { CHECKSUM_SIZE } else { 0 };
        let has_payload = target_len > overhead;
        if has_payload && output_space == OutputSpace::Full {
            return Ok(StepOutcome::NeedMore(clamp_hint((target_len - self.staging.len()) as u64)));
        }
        if !self.fill_staging(src, src_offset, target_len) {
            return Ok(StepOutcome::NeedMore(clamp_hint((target_len - self.staging.len()) as u64)));
        }

        self.decoder.get_mut().swap_in(&mut self.staging);
        let fill_result = match self.decoder.fill_buf() {
            Ok(buf) => Ok(!buf.is_empty()),
            // A zero-byte block produces no output; if `lz4_flex` immediately probes
            // for the next block header, `UnitReader` returns `WouldBlock`.
            Err(err) if err.kind() == io::ErrorKind::WouldBlock => Ok(false),
            Err(err) => Err(err.to_string().into_bytes()),
        };
        let drained = self.decoder.get_ref().is_drained();
        self.decoder.get_mut().swap_out_cleared(&mut self.staging);
        let has_output = fill_result?;
        if !drained {
            return Err(b"Unexpected trailing bytes in block".to_vec());
        }
        self.has_buffered_output = has_output;
        self.state = FrameState::ExpectBlockHeader(params);
        Ok(StepOutcome::Progressed)
    }

    fn finish_frame_footer(&mut self) -> Result<StepOutcome, Vec<u8>> {
        self.decoder.get_mut().swap_in(&mut self.staging);
        let fill_result = match self.decoder.fill_buf() {
            Ok(buf) => Ok(buf.is_empty()),
            Err(err) => Err(err.to_string().into_bytes()),
        };
        let drained = self.decoder.get_ref().is_drained();
        self.decoder.get_mut().swap_out_cleared(&mut self.staging);
        if !fill_result? || !drained {
            return Err(b"Unexpected data while finishing frame".to_vec());
        }
        // Replace the inner decoder so a subsequent frame with a smaller block size
        // or different block mode starts with freshly sized internal buffers.
        self.reset();
        Ok(StepOutcome::FrameComplete)
    }

    fn next_hint(&self) -> usize {
        let remaining = match self.state {
            FrameState::ExpectHeader => {
                MIN_FRAME_HEADER_SIZE.saturating_sub(self.staging.len()) as u64
            }
            FrameState::InSkippable { remaining } => remaining,
            FrameState::ExpectBlockHeader(_) => {
                BLOCK_HEADER_SIZE.saturating_sub(self.staging.len()) as u64
            }
            FrameState::InBlock { target_len, .. } => {
                target_len.saturating_sub(self.staging.len()) as u64
            }
            FrameState::ExpectContentChecksum => {
                (BLOCK_HEADER_SIZE + CHECKSUM_SIZE).saturating_sub(self.staging.len()) as u64
            }
            FrameState::Failed => 1,
        };
        clamp_hint(remaining)
    }
}

impl Default for IncrementalFrameDecoder {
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
    inner: IncrementalFrameDecoder,
}

impl FrameDecoder {
    pub fn new() -> Self {
        Self { inner: IncrementalFrameDecoder::new() }
    }

    pub fn reset(&mut self) {
        self.inner.reset();
    }

    pub fn decompress(&mut self, src: &[u8], dst_capacity: usize) -> DecompressResult {
        match self.inner.decompress(src, dst_capacity) {
            Ok(result) => result,
            Err(_) => DecompressResult {
                consumed_src: 0,
                output: Vec::new(),
                ret_hint: ERROR_CODE_GENERIC,
            },
        }
    }
}

impl Default for FrameDecoder {
    fn default() -> Self {
        Self::new()
    }
}

pub fn compress_frame_bound(src_size: usize) -> usize {
    let block_size: usize = 64 * 1024;
    let header_size: usize = 19;
    let block_header_size: usize = 8;
    let footer_size: usize = 8;
    let nb_blocks = src_size.div_ceil(block_size) + 1;
    let overhead = header_size + nb_blocks * block_header_size + block_size + footer_size;
    src_size.saturating_add(overhead)
}

pub fn compress_frame(
    input: &[u8],
    dst_capacity: usize,
    block_size_id: u32,
    block_mode: u32,
    block_checksums: bool,
    content_checksum: bool,
) -> Result<Vec<u8>, Vec<u8>> {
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
    if let Err(e) = encoder.write_all(input) {
        return Err(e.to_string().into_bytes());
    }
    let buf = match encoder.finish() {
        Ok(buf) => buf,
        Err(e) => return Err(e.to_string().into_bytes()),
    };
    if buf.len() > dst_capacity {
        return Err(b"Output buffer too small".to_vec());
    }
    Ok(buf)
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
    code > MAX_NON_ERROR_HINT
}

pub fn compression_level_max() -> i32 {
    12
}
