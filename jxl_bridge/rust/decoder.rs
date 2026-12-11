//! JXL decoder bridge for C++ consumption via Crubit.
//!
//! Provides a simple, stateful decoder that wraps jxl-rs's `JxlDecoder`
//! into a linear workflow suitable for C++ callers.
//!
//! Each decoding stage takes a `&[u8]` input and returns a `StatusOr<JxlBridgeProcessResult>`.
//! The C++ wrapper advances the caller's span by the consumed count, enabling zero-copy streaming.

use std::fmt::{self, Debug, Formatter};

use crate::types::{
    self, JxlBridgeBasicInfo, JxlBridgeChannelLayout, JxlBridgeDataType, JxlBridgeDecoderOptions,
    JxlBridgeFeedResult, JxlBridgeFrameHeader, JxlBridgeProcessResult, JxlBridgeSampleFormat,
};
use cpp_std::vector;
use jxl::api::{Event, JxlBasicInfo, JxlDecoder, JxlOutputBuffer, JxlPixelFormat, JxlSignature};
use jxl::error::Error as JxlError;

use status::{Status, StatusError, StatusOr};

/// Maps a `JxlError` to an appropriate `StatusError`.
fn to_status(e: JxlError) -> StatusError {
    let msg = e.to_string();
    match e {
        // Malformed input data.
        JxlError::InvalidSignature
        | JxlError::InvalidBox
        | JxlError::InvalidEnum(..)
        | JxlError::InvalidBitsPerSample(..)
        | JxlError::InvalidExponent(..)
        | JxlError::InvalidMantissa(..)
        | JxlError::InvalidColorEncoding
        | JxlError::InvalidColorSpace
        | JxlError::InvalidGamma(..)
        | JxlError::InvalidRenderingIntent
        | JxlError::InvalidIntensityTarget(..)
        | JxlError::InvalidHuffman
        | JxlError::InvalidAnsHistogram
        | JxlError::InvalidContextMap(..)
        | JxlError::InvalidContextMapHole(..)
        | JxlError::InvalidIccStream
        | JxlError::IccEndOfStream
        | JxlError::IccTooLarge
        | JxlError::NonZeroPadding
        | JxlError::Lz77Disallowed
        | JxlError::UnexpectedLz77Repeat
        | JxlError::InvalidTransformId
        | JxlError::InvalidRCT(..)
        | JxlError::InvalidImageSize(..)
        | JxlError::InvalidQuantEncodingMode
        | JxlError::InvalidQuantEncoding { .. }
        | JxlError::InvalidPermutationSize { .. }
        | JxlError::InvalidPermutationLehmerCode { .. }
        | JxlError::UnexpectedCodestreamBoxEnd
        | JxlError::BlendingPreColorTransform(..)
        | JxlError::PaletteTooLarge(..)
        | JxlError::LevelLimitExceeded { .. }
        | JxlError::SectionTooShort => status::invalid_argument(msg),

        // Resource exhaustion.
        JxlError::OutOfMemory(..)
        | JxlError::ImageOutOfMemory(..)
        | JxlError::ImageDimensionTooLarge(..)
        | JxlError::SizeOverflow => status::resource_exhausted(msg),

        JxlError::ImageSizeTooLarge(..) => status::out_of_range(msg),

        // Data integrity / corruption.
        JxlError::AnsChecksumMismatch => status::data_loss(msg),

        // Caller-provided output buffer issues.
        JxlError::WrongBufferCount(..)
        | JxlError::NotGrayscale
        | JxlError::NotCmyk
        | JxlError::InvalidOutputBufferSize(..) => status::invalid_argument(msg),

        // Caller used the decoder API in the wrong order.
        JxlError::ApiUsageError(..) => status::failed_precondition(msg),

        // Everything else is an internal decoder error.
        _ => status::internal(msg),
    }
}

/// Creates a `StatusOr` with `FAILED_PRECONDITION` status code.
fn precondition_err<T>(msg: &str) -> StatusOr<T> {
    status::err(status::failed_precondition(msg))
}

/// Creates a `Status` with `FAILED_PRECONDITION` status code.
fn precondition_status(msg: &str) -> Status {
    status::err(status::failed_precondition(msg))
}

/// Formats a caught panic payload into a diagnostic message.
fn format_panic_payload(payload: Box<dyn std::any::Any + Send>) -> String {
    if let Some(msg) = payload.downcast_ref::<&str>() {
        (*msg).to_string()
    } else if let Some(msg) = payload.downcast_ref::<String>() {
        msg.clone()
    } else {
        "unknown panic payload".to_string()
    }
}

/// Returns the error for any call on a decoder that previously panicked. Also
/// usable as a `Status`, which is `StatusOr<()>`.
fn poisoned_err<T>() -> StatusOr<T> {
    status::err(status::internal("Decoder is poisoned after a previous panic"))
}

/// Tracks which decoding state the bridge is currently in.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum DecoderState {
    /// Initial state, waiting for header data.
    Initializing,
    /// Header has been parsed, ready to decode frames.
    HeaderDecoded,
    /// Frame header has been parsed, ready to decode pixels.
    FrameHeaderDecoded,
    /// All frames have been decoded.
    Done,
    /// The inner decoder panicked and may be in an inconsistent state.
    Poisoned,
}

/// Stateful JXL decoder handle.
///
/// # Usage from C++:
/// 1. `JxlBridgeDecoder::new_()` -> decoder
/// 2. `decoder.decode_header(data)` until `HeaderReady` -> returns bytes consumed
/// 3. `decoder.basic_info()` -> image info
/// 4. `decoder.set_pixel_layout(channel_layout, data_type)`
/// 5. Optionally `decoder.decode_frame_header(data)` -> returns bytes consumed
/// 6. `decoder.decode_frame(data, output)` -> returns bytes consumed
/// 7. For animation: repeat steps 5-6 for each frame
///
/// To also decode the extra channels, use `set_pixel_layout_with_extra_channels` in step 4 and
/// `decode_frame_with_extra_channels` in step 6.
pub struct JxlBridgeDecoder {
    decoder: Box<JxlDecoder>,
    state: DecoderState,
    /// Cached basic info after header decode.
    basic_info: Option<JxlBridgeBasicInfo>,
    /// Pixel format set by `set_pixel_layout`, used for frame decoding.
    pixel_format: Option<JxlPixelFormat>,
    /// Output channel layout set by `set_pixel_layout`.
    output_channel_layout: JxlBridgeChannelLayout,
    /// Output sample format set by `set_pixel_layout`.
    output_sample_format: JxlBridgeSampleFormat,
    /// Whether the pixel layout was set with `set_pixel_layout_with_extra_channels`, in which
    /// case frames must be decoded with `decode_frame_with_extra_channels`.
    decodes_extra_channels: bool,
    /// Cached jxl basic info (internal) for pixel buffer sizing.
    jxl_info: Option<JxlBasicInfo>,
    /// Cached frame header from `frame_header`, cleared after each frame.
    frame_header: Option<JxlBridgeFrameHeader>,
    /// Cached ICC profile of the output color profile, filled lazily by
    /// `icc_profile` and cleared whenever the pixel layout changes. Empty
    /// means "not computed yet".
    icc_profile: Vec<u8>,
    /// Whether to coalesce animation frames (use image-level dimensions).
    /// When false, per-frame dimensions from the frame header are used.
    coalescing: bool,
}

impl Default for JxlBridgeDecoder {
    fn default() -> Self {
        Self::new_with_options(JxlBridgeDecoderOptions::default())
    }
}

impl Debug for JxlBridgeDecoder {
    fn fmt(&self, f: &mut Formatter<'_>) -> fmt::Result {
        f.debug_struct("JxlBridgeDecoder").finish()
    }
}

impl JxlBridgeDecoder {
    /// Creates a new decoder instance with default options.
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    /// Creates a new decoder instance with the specified options.
    #[must_use]
    pub fn new_with_options(options: JxlBridgeDecoderOptions) -> Self {
        let coalescing = options.coalescing;
        let jxl_options = options.to_jxl_options();
        Self {
            decoder: Box::new(JxlDecoder::new(jxl_options)),
            state: DecoderState::Initializing,
            basic_info: None,
            pixel_format: None,
            output_channel_layout: JxlBridgeChannelLayout::default(),
            output_sample_format: JxlBridgeSampleFormat::default(),
            decodes_extra_channels: false,
            jxl_info: None,
            frame_header: None,
            icc_profile: Vec::new(),
            coalescing,
        }
    }

    /// Runs `f` inside `catch_unwind` so a panic inside `jxl-rs` cannot unwind
    /// across the Crubit `extern "C"` FFI boundary and abort the host process.
    /// On panic, the decoder is marked `Poisoned` and `INTERNAL` is returned.
    ///
    /// This does not cover every abort: a panic raised while unwinding (for
    /// example from a `Drop` impl in `jxl-rs`), allocation failure and stack
    /// overflow still abort the process.
    fn catch_panic_status_or<T>(
        &mut self,
        f: impl FnOnce(&mut Self) -> StatusOr<T>,
    ) -> StatusOr<T> {
        if self.state == DecoderState::Poisoned {
            return poisoned_err();
        }
        match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| f(self))) {
            Ok(res) => res,
            Err(payload) => {
                self.state = DecoderState::Poisoned;
                let msg = format_panic_payload(payload);
                // This error message must start with "Rust panic caught in jxl_bridge",
                // which the C++ wrapper matches on to identify caught panics.
                status::err(status::internal(format!("Rust panic caught in jxl_bridge: {msg}")))
            }
        }
    }

    /// Panics inside the same `catch_unwind` wrapper as the decoding entry points.
    ///
    /// Test-only: this exists so that C++ tests can send a panic through the real
    /// Crubit thunk. Never call it in production code.
    #[doc(hidden)]
    pub fn panic_for_testing(&mut self) -> Status {
        self.catch_panic_status_or(|_| panic!("panic_for_testing"))
    }

    /// Returns `INTERNAL` if a previous call panicked and poisoned this decoder, and `OK`
    /// otherwise.
    ///
    /// The C++ wrapper calls this ahead of its own precondition checks, so that a poisoned
    /// decoder reports the poisoning from every call.
    pub fn check_not_poisoned(&self) -> Status {
        if self.state == DecoderState::Poisoned {
            return poisoned_err();
        }
        status::ok(())
    }

    /// Decodes the image header from the provided input data.
    ///
    /// Returns the feed state result and the number of bytes consumed. The caller should advance
    /// its input span by `bytes_consumed`.
    ///
    /// - `HeaderReady`: header parsed, call `basic_info()` and `set_pixel_layout()`.
    /// - `NeedsMoreInput`: provide more data and call again.
    pub fn decode_header(&mut self, data: &[u8]) -> StatusOr<JxlBridgeProcessResult> {
        self.catch_panic_status_or(|this| this.decode_header_inner(data))
    }

    fn decode_header_inner(&mut self, data: &[u8]) -> StatusOr<JxlBridgeProcessResult> {
        if self.state == DecoderState::HeaderDecoded {
            // Header already decoded.
            return status::ok(JxlBridgeProcessResult {
                status: JxlBridgeFeedResult::HeaderReady,
                consumed: 0,
            });
        }
        if self.state != DecoderState::Initializing {
            return precondition_err("decode_header called in invalid state");
        }

        let mut input: &[u8] = data;
        let original_len = data.len();
        let result = self.decoder.process(&mut input, None, None).map_err(to_status)?;
        let consumed = original_len - input.len();

        match result {
            Event::BasicInfo => {
                let profile = self.decoder.output_color_profile().ok_or_else(|| {
                    status::internal("Output color profile not available after header decode")
                })?;
                let info = self.decoder.basic_info().ok_or_else(|| {
                    status::internal("Basic info not available after header decode")
                })?;

                let bridge_info = JxlBridgeBasicInfo::from_jxl_info(info, profile);
                self.basic_info = Some(bridge_info);
                self.jxl_info = Some(info.clone());
                self.state = DecoderState::HeaderDecoded;
                status::ok(JxlBridgeProcessResult {
                    status: JxlBridgeFeedResult::HeaderReady,
                    consumed,
                })
            }
            Event::NeedMoreInput { .. } => status::ok(JxlBridgeProcessResult {
                status: JxlBridgeFeedResult::NeedsMoreInput,
                consumed,
            }),
            other => status::err(status::internal(format!(
                "Unexpected decoder event during header decode: {other:?}"
            ))),
        }
    }

    /// Decodes the next frame header from the provided input data.
    ///
    /// Returns the feed state result and the number of bytes consumed. The caller should advance
    /// its input span by `bytes_consumed`.
    ///
    /// Requires `set_pixel_layout()` to have been called.
    /// After success, call `frame_header()` to retrieve the header.
    ///
    /// - `NeedsMoreInput`: provide more data and call again.
    /// - `FrameHeaderReady`: frame header parsed, call `frame_header()`.
    pub fn decode_frame_header(&mut self, data: &[u8]) -> StatusOr<JxlBridgeProcessResult> {
        self.catch_panic_status_or(|this| this.decode_frame_header_inner(data))
    }

    fn decode_frame_header_inner(&mut self, data: &[u8]) -> StatusOr<JxlBridgeProcessResult> {
        if self.pixel_format.is_none() {
            return precondition_err("set_pixel_layout must be called before decode_frame_header");
        }

        if self.state == DecoderState::FrameHeaderDecoded {
            // Frame header already parsed.
            return status::ok(JxlBridgeProcessResult {
                status: JxlBridgeFeedResult::FrameHeaderReady,
                consumed: 0,
            });
        }
        if self.state != DecoderState::HeaderDecoded {
            return precondition_err(
                "decode_frame_header can only be called after header is decoded",
            );
        }

        let mut input: &[u8] = data;
        let original_len = data.len();
        let result = self.decoder.process(&mut input, None, None).map_err(to_status)?;
        let consumed = original_len - input.len();

        match result {
            Event::FrameHeader => {
                self.state = DecoderState::FrameHeaderDecoded;
                // Eagerly cache the frame header so that frame_header()
                // can be called with &self.
                let jxl_fh = self.decoder.frame_header().ok_or_else(|| {
                    status::internal("Frame header not available from inner decoder")
                })?;
                self.frame_header = Some(JxlBridgeFrameHeader::from_jxl_frame_header(&jxl_fh));
                status::ok(JxlBridgeProcessResult {
                    status: JxlBridgeFeedResult::FrameHeaderReady,
                    consumed,
                })
            }
            Event::NeedMoreInput { .. } => status::ok(JxlBridgeProcessResult {
                status: JxlBridgeFeedResult::NeedsMoreInput,
                consumed,
            }),
            other => status::err(status::internal(format!(
                "Unexpected decoder event during frame header decode: {other:?}"
            ))),
        }
    }

    /// Decodes the next frame from the provided input data into the output buffer.
    ///
    /// Returns the feed state result and the number of bytes consumed. The caller should advance
    /// its input span by `bytes_consumed`.
    ///
    /// - `NeedsMoreInput`: provide more data and call again.
    /// - `FrameReady`: frame decoded, more frames remain.
    /// - `Done`: last frame decoded.
    pub fn decode_frame(
        &mut self,
        data: &[u8],
        output: &mut [u8],
    ) -> StatusOr<JxlBridgeProcessResult> {
        // Which method decodes a frame is fixed by how the pixel layout was set, whatever the
        // image contains, so that a mismatch fails on every image and not only on those with
        // extra channels. A poisoned decoder reports that first.
        if self.state == DecoderState::Poisoned {
            return poisoned_err();
        }
        if self.pixel_format.is_some() && self.decodes_extra_channels {
            return precondition_err(
                "The pixel layout was set with set_pixel_layout_with_extra_channels; decode \
                 frames with decode_frame_with_extra_channels",
            );
        }
        self.decode_frame_impl(data, output, &mut [])
    }

    /// Decodes a frame for a pixel layout set with `set_pixel_layout_with_extra_channels`: like
    /// `decode_frame`, and additionally writes the extra channels to `extra_output`.
    ///
    /// `extra_output` holds one plane per extra channel, back to back in the order of
    /// `JxlBridgeBasicInfo::extra_channels`. Each plane is `width * height` samples in row-major
    /// order, in the sample format of the pixel layout. It is empty for an image without extra
    /// channels.
    ///
    /// Fails with `FAILED_PRECONDITION` if the pixel layout was set with `set_pixel_layout` or
    /// `set_pixel_layout_with_format`, or if `extra_output` is too small.
    pub fn decode_frame_with_extra_channels(
        &mut self,
        data: &[u8],
        output: &mut [u8],
        extra_output: &mut [u8],
    ) -> StatusOr<JxlBridgeProcessResult> {
        if self.state == DecoderState::Poisoned {
            return poisoned_err();
        }
        if self.pixel_format.is_some() && !self.decodes_extra_channels {
            return precondition_err(
                "The pixel layout was not set with set_pixel_layout_with_extra_channels; decode \
                 frames with decode_frame",
            );
        }
        self.decode_frame_impl(data, output, extra_output)
    }

    fn decode_frame_impl(
        &mut self,
        data: &[u8],
        output: &mut [u8],
        extra_output: &mut [u8],
    ) -> StatusOr<JxlBridgeProcessResult> {
        self.catch_panic_status_or(|this| this.decode_frame_inner(data, output, extra_output))
    }

    fn decode_frame_inner(
        &mut self,
        data: &[u8],
        output: &mut [u8],
        extra_output: &mut [u8],
    ) -> StatusOr<JxlBridgeProcessResult> {
        let Some(pixel_format) = self.pixel_format.as_ref() else {
            return precondition_err("set_pixel_layout must be called before decode_frame");
        };
        let Some(jxl_info) = self.jxl_info.as_ref() else {
            return precondition_err("Header has not been decoded yet");
        };
        if !matches!(self.state, DecoderState::HeaderDecoded | DecoderState::FrameHeaderDecoded) {
            return precondition_err(
                "decode_frame can only be called after header is decoded and while frames remain",
            );
        }

        // Extract what we need from the borrowed references before the
        // mutable borrows below invalidate them.
        let color_type = &pixel_format.color_type;
        let data_format = pixel_format
            .color_data_format
            .as_ref()
            .ok_or_else(|| status::internal("No color data format set"))?;
        let samples_per_pixel = color_type.samples_per_pixel();
        let bytes_per_sample = data_format.bytes_per_sample();
        let num_extra_planes =
            pixel_format.extra_channel_format.iter().filter(|format| format.is_some()).count();

        // Determine frame dimensions before consuming any input bytes so an
        // undersized buffer fails without advancing the inner decoder past the
        // caller's input span. When coalescing is enabled, output dimensions are
        // always the image-level dimensions; otherwise the frame header must be
        // decoded first via `decode_frame_header`.
        let (width, height) = if self.coalescing {
            jxl_info.size
        } else {
            let Some(fh) = self.frame_header.as_ref() else {
                return precondition_err(
                    "decode_frame_header must be called before decode_frame when coalescing is \
                     disabled",
                );
            };
            (fh.width as usize, fh.height as usize)
        };
        let row_bytes = width
            .checked_mul(samples_per_pixel)
            .and_then(|v| v.checked_mul(bytes_per_sample))
            .ok_or_else(|| {
                status::internal(format!(
                    "Integer overflow: width({width}) * samples({samples_per_pixel}) \
                     * bps({bytes_per_sample})"
                ))
            })?;

        let required_bytes = height.checked_mul(row_bytes).ok_or_else(|| {
            status::internal(format!("Integer overflow: height({height}) * row_bytes({row_bytes})"))
        })?;
        if output.len() < required_bytes {
            return status::err(status::failed_precondition(format!(
                "Output buffer too small: need {required_bytes} bytes \
                 ({width}x{height}, {samples_per_pixel} samples, \
                 {bytes_per_sample} bytes/sample), got {}",
                output.len()
            )));
        }

        // Sizes cannot overflow: each is at most `required_bytes`.
        let plane_row_bytes = width * bytes_per_sample;
        let plane_bytes = height * plane_row_bytes;
        let required_extra_bytes = num_extra_planes.checked_mul(plane_bytes).ok_or_else(|| {
            status::internal(format!(
                "Integer overflow: extra channels({num_extra_planes}) * plane_bytes({plane_bytes})"
            ))
        })?;
        if extra_output.len() < required_extra_bytes {
            return status::err(status::failed_precondition(format!(
                "Extra channel buffer too small: the pixel layout requests {num_extra_planes} \
                 extra channel plane(s) of {width}x{height} at {bytes_per_sample} bytes/sample; \
                 need {required_extra_bytes} bytes, got {}",
                extra_output.len()
            )));
        }

        // Drive through frame header if needed, then decode the frame.
        let header_result = self.decode_frame_header_inner(data)?;
        let header_consumed = header_result.consumed;
        if header_result.status == JxlBridgeFeedResult::NeedsMoreInput {
            return status::ok(header_result);
        }

        let mut output_bufs = Vec::with_capacity(1 + num_extra_planes);
        output_bufs.push(JxlOutputBuffer::new(output, height, row_bytes));
        if required_extra_bytes > 0 {
            output_bufs.extend(
                extra_output[..required_extra_bytes]
                    .chunks_exact_mut(plane_bytes)
                    .map(|plane| JxlOutputBuffer::new(plane, height, plane_row_bytes)),
            );
        }

        // Use the remaining data after header consumption.
        let remaining_data = &data[header_consumed..];
        let mut input: &[u8] = remaining_data;

        let result =
            self.decoder.process(&mut input, Some(&mut output_bufs), None).map_err(to_status)?;

        let frame_consumed = remaining_data.len() - input.len();
        let total_consumed = header_consumed + frame_consumed;

        match result {
            Event::FrameComplete { has_more_frames } => {
                // Clear cached frame header from this frame.
                self.frame_header = None;
                self.state =
                    if has_more_frames { DecoderState::HeaderDecoded } else { DecoderState::Done };
                if has_more_frames {
                    status::ok(JxlBridgeProcessResult {
                        status: JxlBridgeFeedResult::FrameReady,
                        consumed: total_consumed,
                    })
                } else {
                    status::ok(JxlBridgeProcessResult {
                        status: JxlBridgeFeedResult::Done,
                        consumed: total_consumed,
                    })
                }
            }
            Event::NeedMoreInput { .. } => status::ok(JxlBridgeProcessResult {
                status: JxlBridgeFeedResult::NeedsMoreInput,
                consumed: total_consumed,
            }),
            other => status::err(status::internal(format!(
                "Unexpected decoder event during frame decode: {other:?}"
            ))),
        }
    }

    /// Returns basic image information such as dimensions and animation metadata.
    ///
    /// Must be called after `decode_header` has successfully parsed the image header
    /// (`HeaderReady`).
    pub fn basic_info(&self) -> StatusOr<JxlBridgeBasicInfo> {
        if self.state == DecoderState::Poisoned {
            return poisoned_err();
        }
        match &self.basic_info {
            Some(info) => status::ok(info.clone()),
            None => precondition_err("Header has not been decoded yet; call decode_header first"),
        }
    }

    /// Returns the ICC profile describing the color space of the decoded pixels.
    ///
    /// Must be called after `decode_header` has successfully parsed the image header
    /// (`HeaderReady`). Since `set_pixel_layout` can change the output color profile, call this
    /// after the pixel layout has been set to obtain the profile the decoded pixels will actually
    /// be in.
    ///
    /// Returns an empty profile if the output color encoding has no ICC representation. The result
    /// is cached until the pixel layout changes.
    pub fn icc_profile(&mut self) -> StatusOr<vector<u8>> {
        self.catch_panic_status_or(|this| this.icc_profile_inner())
    }

    fn icc_profile_inner(&mut self) -> StatusOr<vector<u8>> {
        if self.icc_profile.is_empty() {
            let profile = self.decoder.output_color_profile().ok_or_else(|| {
                status::failed_precondition(
                    "Header has not been decoded yet; call decode_header first",
                )
            })?;
            self.icc_profile = profile.try_as_icc().map(|icc| icc.into_owned()).unwrap_or_default();
        }
        status::ok(vector::from(self.icc_profile.as_slice()))
    }

    /// Sets how decoded pixels are written into the output buffer: which channels are interleaved
    /// (`channel_layout`) and how each sample is stored (`data_type`).
    ///
    /// Samples use the full range of `data_type` and the host byte order. Use
    /// `set_pixel_layout_with_format` to control either.
    ///
    /// This only describes the caller's buffer. In particular the channel layout does not convert
    /// between color spaces. The color channels are always emitted in the image's own color space,
    /// which `icc_profile` reports.
    ///
    /// Must be called after the header is parsed (`HeaderReady`) and before decoding frames.
    pub fn set_pixel_layout(
        &mut self,
        channel_layout: JxlBridgeChannelLayout,
        data_type: JxlBridgeDataType,
    ) -> Status {
        self.set_pixel_layout_with_format(channel_layout, JxlBridgeSampleFormat::new(data_type))
    }

    /// Like `set_pixel_layout`, but `sample_format` also carries the bit depth the decoded samples
    /// are scaled to and the byte order multi-byte samples are written in.
    pub fn set_pixel_layout_with_format(
        &mut self,
        channel_layout: JxlBridgeChannelLayout,
        sample_format: JxlBridgeSampleFormat,
    ) -> Status {
        self.set_pixel_layout_impl(channel_layout, sample_format, false)
    }

    /// Like `set_pixel_layout_with_format`, but frames are decoded with
    /// `decode_frame_with_extra_channels`, which also writes every extra channel of the image
    /// (see `JxlBridgeBasicInfo::extra_channels`) to a plane of its own, in `sample_format`.
    ///
    /// `decode_frame` then fails, whether or not the image has extra channels.
    ///
    /// This is independent of `channel_layout`: an alpha or black channel that the layout
    /// interleaves with the color channels is written to its plane as well.
    pub fn set_pixel_layout_with_extra_channels(
        &mut self,
        channel_layout: JxlBridgeChannelLayout,
        sample_format: JxlBridgeSampleFormat,
    ) -> Status {
        self.set_pixel_layout_impl(channel_layout, sample_format, true)
    }

    fn set_pixel_layout_impl(
        &mut self,
        channel_layout: JxlBridgeChannelLayout,
        sample_format: JxlBridgeSampleFormat,
        decode_extra_channels: bool,
    ) -> Status {
        self.catch_panic_status_or(|this| {
            this.set_pixel_layout_inner(channel_layout, sample_format, decode_extra_channels)
        })
    }

    fn set_pixel_layout_inner(
        &mut self,
        channel_layout: JxlBridgeChannelLayout,
        sample_format: JxlBridgeSampleFormat,
        decode_extra_channels: bool,
    ) -> Status {
        if let Err(msg) = sample_format.validate() {
            return status::err(status::invalid_argument(msg));
        }

        let Some(jxl_info) = self.jxl_info.as_ref() else {
            return precondition_status(
                "Header has not been decoded yet; call decode_header until HeaderReady",
            );
        };

        if self.state != DecoderState::HeaderDecoded {
            return precondition_status("set_pixel_layout can only be called after HeaderReady");
        }

        let num_extra = jxl_info.extra_channels.len();
        let pixel_format = types::build_pixel_format(
            &channel_layout,
            &sample_format,
            num_extra,
            decode_extra_channels,
        );

        self.decoder.set_pixel_format(pixel_format).map_err(to_status)?;
        // Re-read from the decoder to capture any adjustments.
        self.pixel_format = self.decoder.current_pixel_format().cloned();
        self.output_channel_layout = channel_layout;
        self.output_sample_format = sample_format;
        self.decodes_extra_channels = decode_extra_channels;
        // The pixel format can change the output color profile.
        self.icc_profile.clear();
        status::ok(())
    }

    /// Returns true if `set_pixel_layout` has been called successfully.
    #[must_use]
    pub fn has_pixel_layout(&self) -> bool {
        self.pixel_format.is_some()
    }

    /// Returns the output channel layout, or the default if not yet set.
    #[must_use]
    pub fn output_channel_layout(&self) -> JxlBridgeChannelLayout {
        self.output_channel_layout
    }

    /// Returns the output data type, or the default if not yet set.
    #[must_use]
    pub fn output_data_type(&self) -> JxlBridgeDataType {
        self.output_sample_format.data_type
    }

    /// Returns the output sample format, or the default if not yet set.
    #[must_use]
    pub fn output_sample_format(&self) -> JxlBridgeSampleFormat {
        self.output_sample_format.clone()
    }

    /// Returns `true` if there are more frames left to decode in the image.
    #[must_use]
    pub fn has_more_frames(&self) -> bool {
        !matches!(self.state, DecoderState::Done | DecoderState::Poisoned)
    }

    /// Returns the frame header for the next frame to be decoded.
    ///
    /// Must be called after `decode_frame_header()` has successfully parsed a
    /// frame header (i.e. the decoder is in
    /// [`DecoderState::FrameHeaderDecoded`] state).
    /// The returned header is cached; calling this multiple times returns
    /// the same result.
    pub fn frame_header(&self) -> StatusOr<JxlBridgeFrameHeader> {
        if self.state == DecoderState::Poisoned {
            return poisoned_err();
        }
        match &self.frame_header {
            Some(fh) => status::ok(fh.clone()),
            None => precondition_err(
                "frame_header can only be called after decode_frame_header \
                 has successfully parsed a frame header",
            ),
        }
    }
}

/// Checks if the given data starts with a valid JXL signature.
/// Returns true for both bare codestream and container formats.
#[must_use]
pub fn has_jxl_signature(data: &[u8]) -> bool {
    // A panic in the signature check is deliberately mapped to `false` without logging: it means
    // the data is not a usable JXL stream, which is what `false` reports, and there is no decoder
    // to poison.
    std::panic::catch_unwind(|| {
        matches!(
            jxl::api::check_signature(data),
            JxlSignature::Codestream | JxlSignature::Container
        )
    })
    .unwrap_or(false)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn catch_panic_status_or_maps_str_panic_to_internal_and_poisons_decoder() {
        let mut decoder = JxlBridgeDecoder::new();
        let err = decoder
            .catch_panic_status_or::<JxlBridgeProcessResult>(|_| panic!("boom str"))
            .unwrap_err();
        assert_eq!(err.code(), status::StatusCode::INTERNAL);
        assert!(err.message().contains("Rust panic caught in jxl_bridge: boom str"));
        assert!(!decoder.has_more_frames());

        // Subsequent calls on the poisoned decoder must fail cleanly with INTERNAL.
        assert_eq!(decoder.decode_header(&[]).unwrap_err().code(), status::StatusCode::INTERNAL);
        assert_eq!(
            decoder.decode_frame_header(&[]).unwrap_err().code(),
            status::StatusCode::INTERNAL
        );
        assert_eq!(
            decoder.decode_frame(&[], &mut []).unwrap_err().code(),
            status::StatusCode::INTERNAL
        );
        assert_eq!(
            decoder
                .set_pixel_layout(JxlBridgeChannelLayout::Rgb, JxlBridgeDataType::U8)
                .unwrap_err()
                .code(),
            status::StatusCode::INTERNAL
        );
        assert_eq!(decoder.icc_profile().unwrap_err().code(), status::StatusCode::INTERNAL);
        assert_eq!(decoder.basic_info().unwrap_err().code(), status::StatusCode::INTERNAL);
        assert_eq!(decoder.frame_header().unwrap_err().code(), status::StatusCode::INTERNAL);
    }

    #[test]
    fn catch_panic_status_or_maps_formatted_string_panic_to_internal_and_poisons_decoder() {
        let mut decoder = JxlBridgeDecoder::new();
        let err = decoder.catch_panic_status_or::<()>(|_| panic!("boom {}", 42)).unwrap_err();
        assert_eq!(err.code(), status::StatusCode::INTERNAL);
        assert!(err.message().contains("Rust panic caught in jxl_bridge: boom 42"));
        assert!(!decoder.has_more_frames());
    }

    #[test]
    fn catch_panic_status_or_reports_non_string_payload() {
        let mut decoder = JxlBridgeDecoder::new();
        let err =
            decoder.catch_panic_status_or::<()>(|_| std::panic::panic_any(42_i32)).unwrap_err();
        assert_eq!(err.code(), status::StatusCode::INTERNAL);
        assert!(err.message().contains("Rust panic caught in jxl_bridge: unknown panic payload"));
        assert!(!decoder.has_more_frames());
    }

    #[test]
    fn panic_for_testing_poisons_decoder() {
        let mut decoder = JxlBridgeDecoder::new();
        assert!(decoder.check_not_poisoned().is_ok());
        let err = decoder.panic_for_testing().unwrap_err();
        assert_eq!(err.code(), status::StatusCode::INTERNAL);
        assert!(err.message().contains("Rust panic caught in jxl_bridge: panic_for_testing"));
        let err = decoder.panic_for_testing().unwrap_err();
        assert_eq!(err.code(), status::StatusCode::INTERNAL);
        assert!(err.message().contains("Decoder is poisoned after a previous panic"));
        let err = decoder.check_not_poisoned().unwrap_err();
        assert_eq!(err.code(), status::StatusCode::INTERNAL);
        assert!(err.message().contains("Decoder is poisoned after a previous panic"));
    }

    #[test]
    fn poisoned_check_precedes_extra_channels_precondition() {
        for decodes_extra_channels in [false, true] {
            let mut decoder = JxlBridgeDecoder::new();
            decoder.pixel_format = Some(types::build_pixel_format(
                &JxlBridgeChannelLayout::Rgb,
                &JxlBridgeSampleFormat::new(JxlBridgeDataType::U8),
                0,
                decodes_extra_channels,
            ));
            decoder.decodes_extra_channels = decodes_extra_channels;
            let _ = decoder.panic_for_testing();
            let err = decoder.decode_frame(&[], &mut []).unwrap_err();
            assert_eq!(err.code(), status::StatusCode::INTERNAL);
            assert!(err.message().contains("Decoder is poisoned after a previous panic"));
            let err = decoder.decode_frame_with_extra_channels(&[], &mut [], &mut []).unwrap_err();
            assert_eq!(err.code(), status::StatusCode::INTERNAL);
            assert!(err.message().contains("Decoder is poisoned after a previous panic"));
        }
    }

    fn test_jxl_basic_info() -> JxlBasicInfo {
        JxlBasicInfo {
            size: (4, 4),
            bit_depth: jxl::api::JxlBitDepth::Int { bits_per_sample: 8 },
            orientation: jxl::api::Orientation::Identity,
            extra_channels: Vec::new(),
            animation: None,
            uses_original_profile: true,
            tone_mapping: jxl::api::ToneMapping {
                intensity_target: 255.0,
                min_nits: 0.0,
                relative_to_max_display: false,
                linear_below: 0.0,
            },
            preview_size: None,
        }
    }

    #[test]
    fn decode_frame_rejects_done_state_before_buffer_checks() {
        let mut decoder = JxlBridgeDecoder::new();
        decoder.state = DecoderState::Done;
        decoder.pixel_format = Some(types::build_pixel_format(
            &JxlBridgeChannelLayout::Rgb,
            &JxlBridgeSampleFormat::new(JxlBridgeDataType::U8),
            0,
            false,
        ));
        decoder.jxl_info = Some(test_jxl_basic_info());

        let err = decoder.decode_frame(&[], &mut []).unwrap_err();
        assert_eq!(err.code(), status::StatusCode::FAILED_PRECONDITION);
        assert!(!err.message().contains("Output buffer too small"), "unexpected error: {err}");
    }

    #[test]
    fn decode_frame_without_coalescing_requires_frame_header_first() {
        let mut decoder = JxlBridgeDecoder::new();
        decoder.coalescing = false;
        decoder.state = DecoderState::HeaderDecoded;
        decoder.pixel_format = Some(types::build_pixel_format(
            &JxlBridgeChannelLayout::Rgb,
            &JxlBridgeSampleFormat::new(JxlBridgeDataType::U8),
            0,
            false,
        ));
        decoder.jxl_info = Some(test_jxl_basic_info());
        decoder.frame_header = None;

        let err = decoder.decode_frame(&[], &mut []).unwrap_err();
        assert_eq!(err.code(), status::StatusCode::FAILED_PRECONDITION);
        assert!(err.message().contains("decode_frame_header"), "unexpected error: {err}");
    }
}
