//! C++ bindings for writing XML via the Rust crate `quick-xml` (`quick_xml::writer`).
//!
//! WARNING: This crate should never be used from Rust, instead use `quick-xml` directly.

use encoding_rs::{Encoder, EncoderResult, Encoding};
use quick_xml::events::{
    BytesCData, BytesDecl, BytesEnd, BytesPI, BytesRef, BytesStart, BytesText, Event,
};
use quick_xml::writer::Writer as PlainWriter;
use std::io::{self, Write};
use std::str;

/// Maximum buffer capacity retained after draining or clearing the output buffer so that a single
/// large write does not pin excessive heap memory across subsequent writes.
const MAX_RETAINED_BUFFER_CAPACITY: usize = 64 * 1024;

// LINT.IfChange(WriterConfig)
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct QuickWriterConfig {
    pub add_space_before_slash_in_empty_elements: bool,
    pub perform_indent: bool,
    /// Must be a valid ASCII XML 1.0 character when `perform_indent` is true.
    pub indent_char: u8,
    pub indent_size: usize,
}

impl Default for QuickWriterConfig {
    fn default() -> Self {
        Self {
            add_space_before_slash_in_empty_elements: false,
            perform_indent: false,
            indent_char: b' ',
            indent_size: 2,
        }
    }
}
// LINT.ThenChange(
//     ../quick_writer.h:WriterConfig,
//     ../quick_writer.cc:WriterConfig
// )

#[repr(u8)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) enum WriterErrorCode {
    // Discriminant 0 and #[default] so default-constructed or zero-initialized values fail closed.
    #[default]
    Internal = 0,
    InvalidArgument = 1,
    FailedPrecondition = 2,
}

#[repr(C)]
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct WriterError {
    pub message: Vec<u8>,
    code: WriterErrorCode,
}

impl WriterError {
    pub(crate) fn new(message: impl Into<Vec<u8>>, code: WriterErrorCode) -> Self {
        Self { message: message.into(), code }
    }

    pub fn invalid_argument(message: impl Into<Vec<u8>>) -> Self {
        Self::new(message, WriterErrorCode::InvalidArgument)
    }

    pub fn failed_precondition(message: impl Into<Vec<u8>>) -> Self {
        Self::new(message, WriterErrorCode::FailedPrecondition)
    }

    pub fn internal(message: impl Into<Vec<u8>>) -> Self {
        Self::new(message, WriterErrorCode::Internal)
    }

    pub fn is_invalid_argument(&self) -> bool {
        self.code == WriterErrorCode::InvalidArgument
    }

    pub fn is_failed_precondition(&self) -> bool {
        self.code == WriterErrorCode::FailedPrecondition
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum OutputEncoding {
    Utf8,
    UsAscii,
    Iso88591,
    /// UTF-16LE with a leading byte-order mark (0xFF, 0xFE), matching XML 1.0 §4.3.3 and libxml2.
    Utf16,
    Utf16Le,
    Utf16Be,
    /// Any other WHATWG encoding supported by `encoding_rs` whose output encoding is itself.
    EncodingRs(&'static Encoding),
}

impl OutputEncoding {
    fn from_label(label: &str) -> Result<Self, WriterError> {
        let trimmed = label.trim_matches(|c: char| matches!(c, '\t' | '\n' | '\x0C' | '\r' | ' '));
        if trimmed.is_empty() {
            return Err(WriterError::invalid_argument("Output encoding must not be empty"));
        }
        // Match US-ASCII, ISO-8859-1, and UTF-16 explicitly before consulting `encoding_rs`:
        // - WHATWG maps US-ASCII and ISO-8859-1 labels to windows-1252, which would corrupt
        //   characters like U+20AC or emit non-ASCII bytes in US-ASCII output.
        // - `encoding_rs` does not provide encoders for UTF-16LE/UTF-16BE (its output_encoding
        //   silently falls back to UTF-8).
        match trimmed.to_ascii_lowercase().as_str() {
            "us-ascii" | "ascii" | "ansi_x3.4-1968" | "ansi_x3.4-1986" | "cp367" | "ibm367"
            | "iso-ir-6" | "iso646-us" | "iso_646.irv:1991" | "us" | "csascii" => {
                return Ok(Self::UsAscii);
            }
            "iso-8859-1" | "iso_8859-1" | "iso_8859-1:1987" | "iso-ir-100" | "iso8859-1"
            | "iso88591" | "latin1" | "l1" | "ibm819" | "cp819" | "csisolatin1" => {
                return Ok(Self::Iso88591);
            }
            "utf-16" | "utf16" => return Ok(Self::Utf16),
            "utf-16le" | "utf16le" => return Ok(Self::Utf16Le),
            "utf-16be" | "utf16be" => return Ok(Self::Utf16Be),
            _ => {}
        }

        let Some(enc) = Encoding::for_label_no_replacement(trimmed.as_bytes()) else {
            return Err(WriterError::invalid_argument(format!(
                "Unsupported output encoding: {label}"
            )));
        };
        if enc == encoding_rs::UTF_8 {
            return Ok(Self::Utf8);
        }
        if enc == encoding_rs::UTF_16LE {
            return Ok(Self::Utf16Le);
        }
        if enc == encoding_rs::UTF_16BE {
            return Ok(Self::Utf16Be);
        }
        if enc == encoding_rs::X_USER_DEFINED {
            return Err(WriterError::invalid_argument(format!(
                "Unsupported output encoding: {label}"
            )));
        }
        debug_assert_eq!(enc.output_encoding(), enc);
        Ok(Self::EncodingRs(enc))
    }

    fn canonical_name(self) -> &'static str {
        match self {
            Self::Utf8 => "UTF-8",
            Self::UsAscii => "US-ASCII",
            Self::Iso88591 => "ISO-8859-1",
            Self::Utf16 => "UTF-16",
            Self::Utf16Le => "UTF-16LE",
            Self::Utf16Be => "UTF-16BE",
            Self::EncodingRs(enc) => enc.name(),
        }
    }

    /// Validates that every character in `text` is a valid XML 1.0 character (for non-UTF-8
    /// encodings).
    fn validate_xml_1_0_chars(self, text: &str, context: &str) -> Result<(), WriterError> {
        if self == Self::Utf8 {
            return Ok(());
        }
        if let Some(ch) = text.chars().find(|&c| !is_xml_1_0_char(c)) {
            return Err(WriterError::invalid_argument(format!(
                "Character U+{:04X} in {context} is not a valid XML 1.0 character",
                u32::from(ch)
            )));
        }
        Ok(())
    }

    /// Validates that every character in `text` can be directly represented in this encoding
    /// without using XML character references.
    fn validate_representable(self, text: &str, context: &str) -> Result<(), WriterError> {
        self.validate_xml_1_0_chars(text, context)?;
        match self {
            Self::Utf8 | Self::Utf16 | Self::Utf16Le | Self::Utf16Be => Ok(()),
            Self::UsAscii => {
                if let Some(ch) = text.chars().find(|c| !c.is_ascii()) {
                    return Err(unmappable_char_error(ch, context, self.canonical_name()));
                }
                Ok(())
            }
            Self::Iso88591 => {
                if let Some(ch) = text.chars().find(|&c| u32::from(c) > 0xFF) {
                    return Err(unmappable_char_error(ch, context, self.canonical_name()));
                }
                Ok(())
            }
            Self::EncodingRs(enc) => {
                if enc.is_ascii_compatible() && text.is_ascii() {
                    return Ok(());
                }
                let mut encoder = enc.new_encoder();
                let mut scratch = [0u8; 64];
                let mut rest = text;
                loop {
                    let (result, read, _) =
                        encoder.encode_from_utf8_without_replacement(rest, &mut scratch, true);
                    rest = &rest[read..];
                    match result {
                        EncoderResult::InputEmpty => return Ok(()),
                        EncoderResult::OutputFull => continue,
                        EncoderResult::Unmappable(ch) => {
                            return Err(unmappable_char_error(ch, context, enc.name()));
                        }
                    }
                }
            }
        }
    }
}

/// Returns true if `ch` is a legal XML 1.0 §2.2 `Char`.
/// Rust `char` already excludes UTF-16 surrogates (`U+D800..=U+DFFF`).
fn is_xml_1_0_char(ch: char) -> bool {
    matches!(
        ch,
        '\t' | '\n'
            | '\r'
            | '\u{0020}'..='\u{D7FF}'
            | '\u{E000}'..='\u{FFFD}'
            | '\u{10000}'..='\u{10FFFF}'
    )
}

fn unmappable_char_error(ch: char, context: &str, encoding: &str) -> WriterError {
    WriterError::invalid_argument(format!(
        "Character U+{:04X} in {context} cannot be represented in encoding {encoding}",
        u32::from(ch)
    ))
}

fn write_hex_char_ref(out: &mut Vec<u8>, ch: char) {
    debug_assert!(is_xml_1_0_char(ch));
    // Writing into a `Vec<u8>` is infallible.
    let _ = write!(out, "&#x{:X};", u32::from(ch));
}

fn io_error_to_writer_error(err: io::Error) -> WriterError {
    match err.kind() {
        io::ErrorKind::InvalidInput | io::ErrorKind::InvalidData => {
            WriterError::invalid_argument(err.to_string())
        }
        _ => WriterError::internal(err.to_string()),
    }
}

/// Output byte buffer that transcodes UTF-8 XML emitted by `quick-xml` into the configured
/// [`OutputEncoding`].
struct EncodingBuffer {
    output: Vec<u8>,
    encoding: OutputEncoding,
    encoder: Option<Encoder>,
    bom_written: bool,
    /// When true, characters unmappable in `encoding` are written as uppercase hexadecimal numeric
    /// character references (`&#x...;`), which is valid in XML text and attribute values. When
    /// false, unmappable characters return an error.
    allow_char_refs: bool,
}

impl EncodingBuffer {
    fn new(encoding: OutputEncoding) -> Self {
        let encoder = match encoding {
            OutputEncoding::EncodingRs(enc) => Some(enc.new_encoder()),
            _ => None,
        };
        Self { output: Vec::new(), encoding, encoder, bom_written: false, allow_char_refs: false }
    }

    fn as_bytes(&self) -> &[u8] {
        self.output.as_slice()
    }

    fn clear_bytes(&mut self) {
        self.output.clear();
        if self.output.capacity() > MAX_RETAINED_BUFFER_CAPACITY {
            self.output.shrink_to(MAX_RETAINED_BUFFER_CAPACITY);
        }
    }

    fn write_str_encoded(&mut self, s: &str) -> io::Result<()> {
        if s.is_empty() {
            return Ok(());
        }
        match self.encoding {
            OutputEncoding::Utf8 => {
                self.output.extend_from_slice(s.as_bytes());
                Ok(())
            }
            OutputEncoding::UsAscii => self.write_us_ascii(s),
            OutputEncoding::Iso88591 => self.write_iso_8859_1(s),
            OutputEncoding::Utf16 => {
                if !self.bom_written {
                    self.output.extend_from_slice(&[0xFF, 0xFE]);
                    self.bom_written = true;
                }
                self.write_utf16(s, /*big_endian=*/ false);
                Ok(())
            }
            OutputEncoding::Utf16Le => {
                self.write_utf16(s, /*big_endian=*/ false);
                Ok(())
            }
            OutputEncoding::Utf16Be => {
                self.write_utf16(s, /*big_endian=*/ true);
                Ok(())
            }
            OutputEncoding::EncodingRs(enc) => self.write_encoding_rs(enc, s),
        }
    }

    fn write_us_ascii(&mut self, s: &str) -> io::Result<()> {
        if s.is_ascii() {
            self.output.extend_from_slice(s.as_bytes());
            return Ok(());
        }
        self.output.reserve(s.len());
        for ch in s.chars() {
            if ch.is_ascii() {
                self.output.push(ch as u8);
            } else if self.allow_char_refs {
                write_hex_char_ref(&mut self.output, ch);
            } else {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    format!(
                        "Character U+{:04X} cannot be represented in encoding US-ASCII",
                        u32::from(ch)
                    ),
                ));
            }
        }
        Ok(())
    }

    fn write_iso_8859_1(&mut self, s: &str) -> io::Result<()> {
        if s.is_ascii() {
            self.output.extend_from_slice(s.as_bytes());
            return Ok(());
        }
        self.output.reserve(s.len());
        for ch in s.chars() {
            if let Ok(byte) = u8::try_from(u32::from(ch)) {
                self.output.push(byte);
            } else if self.allow_char_refs {
                write_hex_char_ref(&mut self.output, ch);
            } else {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    format!(
                        "Character U+{:04X} cannot be represented in encoding ISO-8859-1",
                        u32::from(ch)
                    ),
                ));
            }
        }
        Ok(())
    }

    fn write_utf16(&mut self, s: &str, big_endian: bool) {
        self.output.reserve(s.len().saturating_mul(2));
        for code_unit in s.encode_utf16() {
            let bytes = if big_endian { code_unit.to_be_bytes() } else { code_unit.to_le_bytes() };
            self.output.extend_from_slice(&bytes);
        }
    }

    fn write_encoding_rs(&mut self, enc: &'static Encoding, s: &str) -> io::Result<()> {
        if enc.is_ascii_compatible() && s.is_ascii() {
            self.output.extend_from_slice(s.as_bytes());
            return Ok(());
        }
        let encoder = self.encoder.get_or_insert_with(|| enc.new_encoder());
        let mut rest = s;
        let mut chunk = [0u8; 256];
        while !rest.is_empty() {
            // For stateful encodings (ISO-2022-JP), `encoding_rs` keeps `Roman` shift state
            // (`ESC ( J`) across ordinary ASCII bytes (such as `</price>` or `>`), which would
            // leave completed XML elements without the terminating `ESC ( B` shift-out. Transition
            // back to ASCII whenever pending shift state precedes an ASCII byte; the ASCII byte
            // that follows separates `ESC ( B` from any subsequent shift-in sequence.
            if !enc.is_ascii_compatible()
                && encoder.has_pending_state()
                && rest.as_bytes()[0].is_ascii()
            {
                let (_, _, esc_written) =
                    encoder.encode_from_utf8_without_replacement("", &mut chunk, true);
                self.output.extend_from_slice(&chunk[..esc_written]);
            }
            let (result, read, written) =
                encoder.encode_from_utf8_without_replacement(rest, &mut chunk, false);
            self.output.extend_from_slice(&chunk[..written]);
            rest = &rest[read..];
            match result {
                EncoderResult::InputEmpty => break,
                EncoderResult::OutputFull => continue,
                EncoderResult::Unmappable(ch) => {
                    if !self.allow_char_refs {
                        return Err(io::Error::new(
                            io::ErrorKind::InvalidInput,
                            format!(
                                "Character U+{:04X} cannot be represented in encoding {}",
                                u32::from(ch),
                                enc.name()
                            ),
                        ));
                    }
                    // `encoding_rs` transitions ISO-2022-JP back to ASCII from `Jis0208` before
                    // returning `Unmappable`, but stays in `Roman` state if `Unmappable` occurs
                    // there. Transition back to ASCII before emitting the ASCII hex char ref so
                    // the char ref bytes separate `ESC ( B` from any later shift-in.
                    if !enc.is_ascii_compatible() && encoder.has_pending_state() {
                        let (_, _, esc_written) =
                            encoder.encode_from_utf8_without_replacement("", &mut chunk, true);
                        self.output.extend_from_slice(&chunk[..esc_written]);
                    }
                    write_hex_char_ref(&mut self.output, ch);
                }
            }
        }
        Ok(())
    }
}

impl Write for EncodingBuffer {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        let s = str::from_utf8(buf).map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
        self.write_str_encoded(s)?;
        Ok(buf.len())
    }

    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

fn make_plain_writer(
    config: QuickWriterConfig,
    encoding: OutputEncoding,
) -> PlainWriter<EncodingBuffer> {
    let buf = EncodingBuffer::new(encoding);
    let mut writer = if config.perform_indent {
        PlainWriter::new_with_indent(buf, config.indent_char, config.indent_size)
    } else {
        PlainWriter::new(buf)
    };
    writer.config_mut().add_space_before_slash_in_empty_elements =
        config.add_space_before_slash_in_empty_elements;
    writer
}

struct PendingStartElement {
    name: String,
    attributes: Vec<(String, String)>,
}

pub struct QuickWriter {
    writer: PlainWriter<EncodingBuffer>,
    config: QuickWriterConfig,
    encoding: OutputEncoding,
    pending_start: Option<PendingStartElement>,
}

/// A dummy-default implementation that should not be used directly from the Rust side.
/// This exists to make the resulting C++ bindings-type `movable`. See
/// go/crubit/rust/movable_types for more.
impl Default for QuickWriter {
    fn default() -> Self {
        Self::new()
    }
}

impl QuickWriter {
    pub fn new() -> Self {
        let config = QuickWriterConfig::default();
        let encoding = OutputEncoding::Utf8;
        Self { writer: make_plain_writer(config, encoding), config, encoding, pending_start: None }
    }

    pub fn try_new_with_config_and_encoding(
        config: QuickWriterConfig,
        output_encoding: &[u8],
    ) -> Result<Self, WriterError> {
        let encoding_str = str::from_utf8(output_encoding)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in output encoding"))?;
        let encoding = OutputEncoding::from_label(encoding_str)?;
        if config.perform_indent {
            // `quick_xml::writer::Indentation::current()` slices its `String` buffer by byte
            // offset (`indent_size`), which panics on odd `indent_size` and emits half as many
            // characters on even `indent_size` for multi-byte UTF-8 chars (`indent_char >= 0x80`).
            if !config.indent_char.is_ascii() {
                return Err(WriterError::invalid_argument("Indent character must be ASCII"));
            }
            let indent_char = char::from(config.indent_char);
            if !is_xml_1_0_char(indent_char) {
                return Err(WriterError::invalid_argument(format!(
                    "Indent character U+{:04X} is not a valid XML 1.0 character",
                    u32::from(indent_char)
                )));
            }
            let mut indent_buf = [0u8; 4];
            let indent_str = indent_char.encode_utf8(&mut indent_buf);
            encoding.validate_representable(indent_str, "indent character")?;
        }
        Ok(Self {
            writer: make_plain_writer(config, encoding),
            config,
            encoding,
            pending_start: None,
        })
    }

    pub fn output_encoding_name(&self) -> &str {
        self.encoding.canonical_name()
    }

    fn write_event_with_char_refs<'a>(
        &mut self,
        event: Event<'a>,
        allow_char_refs: bool,
    ) -> Result<bool, WriterError> {
        self.writer.get_mut().allow_char_refs = allow_char_refs;
        let result = self.writer.write_event(event);
        self.writer.get_mut().allow_char_refs = false;
        result.map(|_| true).map_err(io_error_to_writer_error)
    }

    fn flush_pending_start(&mut self) -> Result<bool, WriterError> {
        if let Some(pending) = self.pending_start.take() {
            let mut elem = BytesStart::new(pending.name.as_str());
            for (attr_name, attr_val) in &pending.attributes {
                elem.push_attribute((attr_name.as_str(), attr_val.as_str()));
            }
            // Tag name and attribute names were already validated as directly representable;
            // allowing character references here applies only to attribute values.
            self.write_event_with_char_refs(Event::Start(elem), /*allow_char_refs=*/ true)?;
        }
        Ok(true)
    }

    pub fn write_start_document(&mut self) -> Result<bool, WriterError> {
        self.flush_pending_start()?;
        let decl = BytesDecl::new("1.0", Some(self.encoding.canonical_name()), None);
        self.write_event_with_char_refs(Event::Decl(decl), /*allow_char_refs=*/ false)
    }

    pub fn write_start_element(&mut self, name: &[u8]) -> Result<bool, WriterError> {
        let name_str = str::from_utf8(name)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in tag name"))?;
        self.encoding.validate_representable(name_str, "tag name")?;
        self.flush_pending_start()?;
        self.pending_start =
            Some(PendingStartElement { name: name_str.to_string(), attributes: Vec::new() });
        Ok(true)
    }

    pub fn write_attribute(&mut self, name: &[u8], value: &[u8]) -> Result<bool, WriterError> {
        let name_str = str::from_utf8(name)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in attribute name"))?;
        let value_str = str::from_utf8(value)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in attribute value"))?;
        self.encoding.validate_representable(name_str, "attribute name")?;
        self.encoding.validate_xml_1_0_chars(value_str, "attribute value")?;
        let Some(pending) = self.pending_start.as_mut() else {
            return Err(WriterError::failed_precondition(
                "Cannot add attribute when no element is open",
            ));
        };
        pending.attributes.push((name_str.to_string(), value_str.to_string()));
        Ok(true)
    }

    pub fn write_end_element(&mut self, name: &[u8]) -> Result<bool, WriterError> {
        if name.is_empty() {
            return Err(WriterError::invalid_argument("End element name required"));
        }
        let name_str = str::from_utf8(name)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in tag name"))?;
        self.encoding.validate_representable(name_str, "tag name")?;
        self.flush_pending_start()?;
        self.write_event_with_char_refs(
            Event::End(BytesEnd::new(name_str)),
            /*allow_char_refs=*/ false,
        )
    }

    pub fn write_empty_element(&mut self, name: &[u8]) -> Result<bool, WriterError> {
        let name_str = str::from_utf8(name)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in tag name"))?;
        self.encoding.validate_representable(name_str, "tag name")?;
        self.flush_pending_start()?;
        self.write_event_with_char_refs(
            Event::Empty(BytesStart::new(name_str)),
            /*allow_char_refs=*/ false,
        )
    }

    pub fn write_characters(&mut self, text: &[u8]) -> Result<bool, WriterError> {
        let text_str = str::from_utf8(text)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in characters"))?;
        self.encoding.validate_xml_1_0_chars(text_str, "characters")?;
        self.flush_pending_start()?;
        self.write_event_with_char_refs(
            Event::Text(BytesText::new(text_str)),
            /*allow_char_refs=*/ true,
        )
    }

    pub fn write_cdata(&mut self, text: &[u8]) -> Result<bool, WriterError> {
        let text_str = str::from_utf8(text)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in CDATA"))?;
        self.encoding.validate_representable(text_str, "CDATA")?;
        self.flush_pending_start()?;
        self.write_event_with_char_refs(
            Event::CData(BytesCData::new(text_str)),
            /*allow_char_refs=*/ false,
        )
    }

    pub fn write_comment(&mut self, text: &[u8]) -> Result<bool, WriterError> {
        let text_str = str::from_utf8(text)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in comment"))?;
        self.encoding.validate_representable(text_str, "comment")?;
        self.flush_pending_start()?;
        self.write_event_with_char_refs(
            Event::Comment(BytesText::from_escaped(text_str)),
            /*allow_char_refs=*/ false,
        )
    }

    pub fn write_processing_instruction(&mut self, content: &[u8]) -> Result<bool, WriterError> {
        let content_str = str::from_utf8(content)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in PI"))?;
        self.encoding.validate_representable(content_str, "processing instruction")?;
        self.flush_pending_start()?;
        self.write_event_with_char_refs(
            Event::PI(BytesPI::new(content_str)),
            /*allow_char_refs=*/ false,
        )
    }

    pub fn write_general_reference(&mut self, name: &[u8]) -> Result<bool, WriterError> {
        let name_str = str::from_utf8(name)
            .map_err(|_| WriterError::invalid_argument("Invalid UTF-8 in general reference"))?;
        self.encoding.validate_representable(name_str, "general reference")?;
        self.flush_pending_start()?;
        self.write_event_with_char_refs(
            Event::GeneralRef(BytesRef::new(name_str)),
            /*allow_char_refs=*/ false,
        )
    }

    pub fn content(&mut self) -> Result<&[u8], WriterError> {
        self.flush_pending_start()?;
        Ok(self.writer.get_ref().as_bytes())
    }

    /// Returns the number of serialized bytes currently buffered without flushing a pending start
    /// element or encoder shift state.
    pub fn buffered_len(&self) -> usize {
        self.writer.get_ref().as_bytes().len()
    }

    /// Returns the serialized bytes currently buffered without flushing a pending start element or
    /// encoder shift state.
    pub fn buffered_bytes(&self) -> &[u8] {
        self.writer.get_ref().as_bytes()
    }

    /// Clears the buffered output bytes while preserving any pending start element, indentation
    /// state, BOM state, and encoder state.
    pub fn clear_buffered_bytes(&mut self) {
        self.writer.get_mut().clear_bytes();
    }

    /// Resets all per-document state (pending start element, indentation depth, buffered bytes,
    /// BOM state, and encoder state) while keeping the configured options and output encoding.
    pub fn reset(&mut self) {
        self.writer = make_plain_writer(self.config, self.encoding);
        self.pending_start = None;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;

    #[gtest]
    fn test_basic_write() {
        let mut writer = QuickWriter::new();
        expect_true!(writer.write_start_document().is_ok());
        expect_true!(writer.write_start_element(b"root").is_ok());
        expect_true!(writer.write_attribute(b"id", b"123").is_ok());
        expect_true!(writer.write_characters(b"hello").is_ok());
        expect_true!(writer.write_end_element(b"root").is_ok());

        let out = writer.content().expect("content failed");
        expect_that!(
            std::str::from_utf8(out).expect("utf8"),
            eq(r#"<?xml version="1.0" encoding="UTF-8"?><root id="123">hello</root>"#)
        );
    }

    #[gtest]
    fn test_config_options() {
        let config = QuickWriterConfig {
            add_space_before_slash_in_empty_elements: true,
            perform_indent: true,
            indent_char: b' ',
            indent_size: 2,
        };
        let mut writer =
            QuickWriter::try_new_with_config_and_encoding(config, b"UTF-8").expect("valid config");
        expect_true!(writer.write_start_element(b"root").is_ok());
        expect_true!(writer.write_empty_element(b"child").is_ok());
        expect_true!(writer.write_end_element(b"root").is_ok());

        let out = writer.content().expect("content failed");
        expect_that!(std::str::from_utf8(out).expect("utf8"), eq("<root>\n  <child />\n</root>"));
    }

    #[gtest]
    fn test_iso_8859_1_encoding_and_char_refs() {
        let mut writer =
            QuickWriter::try_new_with_config_and_encoding(QuickWriterConfig::default(), b"latin1")
                .expect("valid encoding");
        expect_eq!(writer.output_encoding_name(), "ISO-8859-1");
        expect_true!(writer.write_start_document().is_ok());
        expect_true!(writer.write_start_element(b"root").is_ok());
        expect_true!(writer.write_attribute(b"name", "Hölzle €".as_bytes()).is_ok());
        expect_true!(writer.write_characters("café & € 😀".as_bytes()).is_ok());
        expect_true!(writer.write_end_element(b"root").is_ok());

        let out = writer.content().expect("content failed");
        let mut expected = Vec::new();
        expected.extend_from_slice(br#"<?xml version="1.0" encoding="ISO-8859-1"?><root name="H"#);
        expected.push(0xF6); // ö in ISO-8859-1
        expected.extend_from_slice(br#"lzle &#x20AC;">caf"#);
        expected.push(0xE9); // é in ISO-8859-1
        expected.extend_from_slice(b" &amp; &#x20AC; &#x1F600;</root>");
        expect_eq!(out, expected.as_slice());
    }

    #[gtest]
    fn test_us_ascii_escapes_all_non_ascii() {
        let mut writer = QuickWriter::try_new_with_config_and_encoding(
            QuickWriterConfig::default(),
            b"US-ASCII",
        )
        .expect("valid encoding");
        expect_eq!(writer.output_encoding_name(), "US-ASCII");
        expect_true!(writer.write_start_document().is_ok());
        expect_true!(writer.write_start_element(b"root").is_ok());
        expect_true!(writer.write_attribute(b"a", "é".as_bytes()).is_ok());
        expect_true!(writer.write_characters("café".as_bytes()).is_ok());
        expect_true!(writer.write_end_element(b"root").is_ok());

        let out = writer.content().expect("content failed");
        expect_that!(
            std::str::from_utf8(out).expect("ascii"),
            eq(r#"<?xml version="1.0" encoding="US-ASCII"?><root a="&#xE9;">caf&#xE9;</root>"#)
        );
    }

    #[gtest]
    fn test_windows_1252_encodes_euro_directly() {
        let mut writer = QuickWriter::try_new_with_config_and_encoding(
            QuickWriterConfig::default(),
            b"windows-1252",
        )
        .expect("valid encoding");
        expect_eq!(writer.output_encoding_name(), "windows-1252");
        expect_true!(writer.write_start_document().is_ok());
        expect_true!(writer.write_start_element(b"price").is_ok());
        expect_true!(writer.write_characters("€5 😀".as_bytes()).is_ok());
        expect_true!(writer.write_end_element(b"price").is_ok());

        let out = writer.content().expect("content failed");
        let mut expected = Vec::new();
        expected.extend_from_slice(br#"<?xml version="1.0" encoding="windows-1252"?><price>"#);
        expected.push(0x80); // € in windows-1252
        expected.extend_from_slice(b"5 &#x1F600;</price>");
        expect_eq!(out, expected.as_slice());
    }

    #[gtest]
    fn test_utf16_with_bom_and_reset() {
        let mut writer =
            QuickWriter::try_new_with_config_and_encoding(QuickWriterConfig::default(), b"UTF-16")
                .expect("valid encoding");
        expect_eq!(writer.output_encoding_name(), "UTF-16");
        expect_true!(writer.write_start_document().is_ok());
        expect_true!(writer.write_start_element(b"a").is_ok());
        expect_true!(writer.write_characters("😀".as_bytes()).is_ok());
        expect_true!(writer.write_end_element(b"a").is_ok());

        let first = writer.content().expect("content failed").to_vec();
        expect_true!(first.starts_with(&[0xFF, 0xFE]));
        let (decoded, enc, had_errors) = encoding_rs::UTF_16LE.decode(&first);
        expect_eq!(enc, encoding_rs::UTF_16LE);
        expect_false!(had_errors);
        expect_eq!(decoded, r#"<?xml version="1.0" encoding="UTF-16"?><a>😀</a>"#);

        // Draining mid-document must not re-emit the BOM, while reset() must emit a fresh BOM.
        writer.reset();
        expect_true!(writer.write_start_element(b"b").is_ok());
        let chunk1 = writer.content().expect("chunk1").to_vec();
        writer.clear_buffered_bytes();
        expect_true!(writer.write_end_element(b"b").is_ok());
        let chunk2 = writer.content().expect("chunk2").to_vec();
        expect_true!(chunk1.starts_with(&[0xFF, 0xFE]));
        expect_false!(chunk2.starts_with(&[0xFF, 0xFE]));
        let mut combined = chunk1;
        combined.extend_from_slice(&chunk2);
        let (decoded2, _, had_errors2) = encoding_rs::UTF_16LE.decode(&combined);
        expect_false!(had_errors2);
        expect_eq!(decoded2, "<b></b>");
    }

    #[gtest]
    fn test_utf16le_and_utf16be_no_bom() {
        for (label, expected_name, enc) in [
            (&b"UTF-16LE"[..], "UTF-16LE", encoding_rs::UTF_16LE),
            (&b"UTF-16BE"[..], "UTF-16BE", encoding_rs::UTF_16BE),
        ] {
            let mut writer =
                QuickWriter::try_new_with_config_and_encoding(QuickWriterConfig::default(), label)
                    .expect("valid encoding");
            expect_eq!(writer.output_encoding_name(), expected_name);
            expect_true!(writer.write_start_document().is_ok());
            expect_true!(writer.write_start_element(b"x").is_ok());
            expect_true!(writer.write_characters("日本語😀".as_bytes()).is_ok());
            expect_true!(writer.write_end_element(b"x").is_ok());

            let out = writer.content().expect("content failed");
            let (decoded, had_errors) = enc.decode_without_bom_handling(out);
            expect_false!(had_errors);
            expect_eq!(
                decoded,
                format!(r#"<?xml version="1.0" encoding="{expected_name}"?><x>日本語😀</x>"#)
            );
        }
    }

    #[gtest]
    fn test_shift_jis_and_iso_2022_jp_roundtrip() {
        for (label, enc) in [
            (&b"Shift_JIS"[..], encoding_rs::SHIFT_JIS),
            (&b"ISO-2022-JP"[..], encoding_rs::ISO_2022_JP),
        ] {
            let mut writer =
                QuickWriter::try_new_with_config_and_encoding(QuickWriterConfig::default(), label)
                    .expect("valid encoding");
            expect_true!(writer.write_start_document().is_ok());
            expect_true!(writer.write_start_element(b"msg").is_ok());
            expect_true!(writer.write_characters("日本語".as_bytes()).is_ok());
            // Drain mid-text to verify ISO-2022-JP preserves shift state across consecutive
            // text writes (avoiding malformed `ESC ( B ESC $ B`) and returns to ASCII on `</msg>`.
            let chunk1 = writer.content().expect("chunk1").to_vec();
            writer.clear_buffered_bytes();
            expect_true!(writer.write_characters("東京😀".as_bytes()).is_ok());
            expect_true!(writer.write_end_element(b"msg").is_ok());
            let chunk2 = writer.content().expect("chunk2").to_vec();
            expect_true!(writer
                .writer
                .get_ref()
                .encoder
                .as_ref()
                .is_none_or(|e| !e.has_pending_state()));

            let mut combined = chunk1;
            combined.extend_from_slice(&chunk2);
            let (decoded, had_errors) = enc.decode_without_bom_handling(&combined);
            expect_false!(had_errors);
            expect_eq!(
                decoded,
                format!(
                    r#"<?xml version="1.0" encoding="{}"?><msg>日本語東京&#x1F600;</msg>"#,
                    enc.name()
                )
            );
        }
    }

    #[gtest]
    fn test_iso_2022_jp_roman_state_returns_to_ascii_before_closing_markup() {
        let mut writer = QuickWriter::try_new_with_config_and_encoding(
            QuickWriterConfig::default(),
            b"ISO-2022-JP",
        )
        .expect("valid encoding");
        expect_true!(writer.write_start_document().is_ok());
        expect_true!(writer.write_start_element(b"price").is_ok());
        expect_true!(writer.write_attribute(b"sym", "¥".as_bytes()).is_ok());
        expect_true!(writer.write_characters("¥100‾😀¥200".as_bytes()).is_ok());
        expect_true!(writer.write_end_element(b"price").is_ok());

        let out = writer.content().expect("content failed").to_vec();
        expect_true!(writer
            .writer
            .get_ref()
            .encoder
            .as_ref()
            .is_none_or(|e| !e.has_pending_state()));
        expect_true!(out.ends_with(b"\x1B(B</price>"));

        let (decoded, had_errors) = encoding_rs::ISO_2022_JP.decode_without_bom_handling(&out);
        expect_false!(had_errors);
        expect_eq!(
            decoded,
            r#"<?xml version="1.0" encoding="ISO-2022-JP"?><price sym="¥">¥100‾&#x1F600;¥200</price>"#
        );
    }

    #[gtest]
    fn test_illegal_xml_1_0_chars_rejected_in_non_utf8_encodings() {
        for label in [&b"US-ASCII"[..], &b"ISO-8859-1"[..], &b"UTF-16"[..], &b"ISO-2022-JP"[..]] {
            let mut writer =
                QuickWriter::try_new_with_config_and_encoding(QuickWriterConfig::default(), label)
                    .expect("valid encoding");
            expect_true!(writer.write_start_element(b"root").is_ok());
            for bad in [
                &b"\x00"[..],
                &b"\x0E"[..],
                &b"\x0F"[..],
                &b"\x1B"[..],
                "\u{FFFE}".as_bytes(),
                "\u{FFFF}".as_bytes(),
            ] {
                let err = writer.write_characters(bad).unwrap_err();
                expect_eq!(err.code, WriterErrorCode::InvalidArgument);
                let err = writer.write_attribute(b"a", bad).unwrap_err();
                expect_eq!(err.code, WriterErrorCode::InvalidArgument);
            }
            expect_true!(writer.write_end_element(b"root").is_ok());
            let out = writer.content().expect("content failed");
            expect_false!(out.is_empty());
        }
    }

    #[gtest]
    fn test_unmappable_markup_rejected_without_partial_writes() {
        let mut writer = QuickWriter::try_new_with_config_and_encoding(
            QuickWriterConfig::default(),
            b"US-ASCII",
        )
        .expect("valid encoding");
        expect_true!(writer.write_start_element(b"root").is_ok());

        let err = writer.write_attribute("é".as_bytes(), b"v").unwrap_err();
        expect_eq!(err.code, WriterErrorCode::InvalidArgument);

        let err = writer.write_start_element("é".as_bytes()).unwrap_err();
        expect_eq!(err.code, WriterErrorCode::InvalidArgument);

        let err = writer.write_empty_element("é".as_bytes()).unwrap_err();
        expect_eq!(err.code, WriterErrorCode::InvalidArgument);

        let err = writer.write_comment("café".as_bytes()).unwrap_err();
        expect_eq!(err.code, WriterErrorCode::InvalidArgument);

        let err = writer.write_cdata("café".as_bytes()).unwrap_err();
        expect_eq!(err.code, WriterErrorCode::InvalidArgument);

        let err = writer.write_processing_instruction("pi é".as_bytes()).unwrap_err();
        expect_eq!(err.code, WriterErrorCode::InvalidArgument);

        let err = writer.write_general_reference("é".as_bytes()).unwrap_err();
        expect_eq!(err.code, WriterErrorCode::InvalidArgument);

        let err = writer.write_end_element("é".as_bytes()).unwrap_err();
        expect_eq!(err.code, WriterErrorCode::InvalidArgument);

        // None of the rejected writes above should have polluted the output or closed `<root>`.
        expect_true!(writer.write_attribute(b"ok", b"1").is_ok());
        expect_true!(writer.write_end_element(b"root").is_ok());
        let out = writer.content().expect("content failed");
        expect_eq!(std::str::from_utf8(out).expect("ascii"), r#"<root ok="1"></root>"#);
    }

    #[gtest]
    fn test_invalid_encodings_and_indent_char_rejected() {
        for bad in [&b""[..], &b"   "[..], &b"NO-SUCH-ENCODING"[..], &b"ISO-2022-KR"[..], &[0xFF]] {
            let err =
                QuickWriter::try_new_with_config_and_encoding(QuickWriterConfig::default(), bad)
                    .err()
                    .expect("should reject bad encoding");
            expect_eq!(err.code, WriterErrorCode::InvalidArgument);
        }

        for (indent_char, indent_size, label) in [
            (0xE9, 1, &b"UTF-8"[..]),
            (0xE9, 1, &b"ISO-8859-1"[..]),
            (0xE9, 2, &b"US-ASCII"[..]),
            (0x00, 2, &b"UTF-8"[..]),
            (0x1B, 2, &b"ISO-2022-JP"[..]),
        ] {
            let bad_indent = QuickWriterConfig {
                add_space_before_slash_in_empty_elements: false,
                perform_indent: true,
                indent_char,
                indent_size,
            };
            let err = QuickWriter::try_new_with_config_and_encoding(bad_indent, label)
                .err()
                .expect("should reject non-ASCII or illegal XML 1.0 indent char");
            expect_eq!(err.code, WriterErrorCode::InvalidArgument);
        }
    }

    #[gtest]
    fn test_buffered_bytes_does_not_flush_pending_start() {
        let mut writer = QuickWriter::new();
        expect_true!(writer.write_start_element(b"root").is_ok());
        expect_eq!(writer.buffered_len(), 0);
        expect_true!(writer.buffered_bytes().is_empty());

        expect_true!(writer.write_attribute(b"a", b"1").is_ok());
        expect_eq!(writer.buffered_len(), 0);

        expect_true!(writer.write_start_element(b"child").is_ok());
        expect_eq!(writer.buffered_bytes(), br#"<root a="1">"#);
        writer.clear_buffered_bytes();
        expect_eq!(writer.buffered_len(), 0);

        // Pending `<child>` is still open for attributes after draining buffered bytes.
        expect_true!(writer.write_attribute(b"b", b"2").is_ok());
        expect_true!(writer.write_end_element(b"child").is_ok());
        expect_true!(writer.write_end_element(b"root").is_ok());
        expect_eq!(writer.content().expect("content"), br#"<child b="2"></child></root>"#);
    }

    #[gtest]
    fn test_encoding_buffer_defensive_error_paths_and_flush() {
        // Verify fail-closed errors when `allow_char_refs` is false directly on `EncodingBuffer`.
        for (enc, input) in [
            (OutputEncoding::UsAscii, "é"),
            (OutputEncoding::Iso88591, "€"),
            (OutputEncoding::EncodingRs(encoding_rs::SHIFT_JIS), "😀"),
        ] {
            let mut buf = EncodingBuffer::new(enc);
            let err = buf.write_str_encoded(input).unwrap_err();
            expect_eq!(err.kind(), io::ErrorKind::InvalidInput);
            expect_eq!(io_error_to_writer_error(err).code, WriterErrorCode::InvalidArgument);
            expect_true!(buf.flush().is_ok());
        }

        // Invalid UTF-8 bytes passed to `Write::write` fail with InvalidData -> InvalidArgument.
        let mut buf = EncodingBuffer::new(OutputEncoding::Utf8);
        let err = buf.write(&[0xFF]).unwrap_err();
        expect_eq!(err.kind(), io::ErrorKind::InvalidData);
        expect_eq!(io_error_to_writer_error(err).code, WriterErrorCode::InvalidArgument);

        // Empty write is a no-op and must not emit a UTF-16 BOM.
        let mut utf16_buf = EncodingBuffer::new(OutputEncoding::Utf16);
        expect_true!(utf16_buf.write_str_encoded("").is_ok());
        expect_true!(utf16_buf.as_bytes().is_empty());

        // Non-InvalidInput/InvalidData IO errors map to Internal.
        let internal = io_error_to_writer_error(io::Error::other("unexpected"));
        expect_eq!(internal.code, WriterErrorCode::Internal);
        expect_false!(internal.is_invalid_argument());
        expect_false!(internal.is_failed_precondition());
    }
}
