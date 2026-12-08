//! This crate provides C++ bindings for the XML parsing part of the Rust crate "quick-xml".
//! This crate defines types and methods that expose the quick-xml API
//! in a way that go/Crubit understands and is able to generate valid C++ headers from.
//!
//! WARNING: This crate should never be used from Rust, instead use quick-xml directly.

use quick_xml::{
    events::{attributes::Attributes as QuickAttributes, Event},
    name::{QName, ResolveResult},
    reader::{NsReader, Reader as PlainReader},
    Error as QuickXmlError,
};
use std::{borrow::Cow, io, ops::Deref, str};
use crate::xml_util::is_valid_ncname;
use xmlparser::XmlCharExt;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum XmlErrorCode {
    // Discriminant 0 and #[default] so default-constructed or zero-initialized FFI values fail
    // closed.
    #[default]
    Internal,
    InvalidArgument,
    FailedPrecondition,
}

#[repr(C)]
#[derive(Clone, Debug, PartialEq)]
pub struct XmlError {
    pub message: Vec<u8>,
    pub code: XmlErrorCode,
}

impl XmlError {
    fn new(message: impl Into<Vec<u8>>, code: XmlErrorCode) -> Self {
        Self { message: message.into(), code }
    }

    fn invalid_argument(message: impl Into<Vec<u8>>) -> Self {
        Self::new(message, XmlErrorCode::InvalidArgument)
    }

    fn failed_precondition(message: impl Into<Vec<u8>>) -> Self {
        Self::new(message, XmlErrorCode::FailedPrecondition)
    }

    fn internal(message: impl Into<Vec<u8>>) -> Self {
        Self::new(message, XmlErrorCode::Internal)
    }
}

/// Limit the length of tag names to prevent excessive resource consumption or potential DoS
/// attacks.
fn check_name_len(input: &str) -> Result<(), String> {
    // Match libxml2's XML_MAX_NAME_LENGTH limit.
    const XML_MAX_NAME_LENGTH: usize = 50000;

    if input.len() > XML_MAX_NAME_LENGTH {
        return Err(format!(
            "Invalid tag name length: {} exceeds the limit of {}",
            input.len(),
            XML_MAX_NAME_LENGTH
        ));
    }
    Ok(())
}

/// Normalizes the line endings in the given byte slice.
///
/// XML parsers are expected to turn all line-breaking sequences CRLF or CR into LF.
/// Quick-xml does not do this by default, to be able to keep referring to the input instead of
/// copying+modifying the data.
///
/// Always returns a freshly owned `Vec<u8>` so C++ callers have uniform per-event buffer ownership
/// regardless of whether the input contained `\r`.
pub fn normalize_line_endings(mut input: &[u8]) -> Vec<u8> {
    let mut output = Vec::with_capacity(input.len());
    while let Some(cr) = input.iter().position(|&b| b == b'\r') {
        output.extend_from_slice(&input[..cr]);
        output.push(b'\n');
        let after_cr = &input[cr + 1..];
        input = after_cr.strip_prefix(b"\n").unwrap_or(after_cr);
    }
    output.extend_from_slice(input);
    output
}

/// If `sub` lies within `source`'s backing allocation, returns the corresponding `&'a str`
/// subslice of `source`. Uses checked integer offset arithmetic and safe `str::get(offset..end)`
/// (zero `unsafe`) so any out-of-range or non-UTF-8-boundary pointer fails closed with `None`.
#[inline]
fn subslice_str<'a>(source: &'a str, sub: &str) -> Option<&'a str> {
    if sub.is_empty() {
        return Some("");
    }
    let offset = (sub.as_ptr() as usize).checked_sub(source.as_ptr() as usize)?;
    let end = offset.checked_add(sub.len())?;
    source.get(offset..end)
}

#[inline]
fn slice_from_source<'a>(source: &'a str, sub: &str) -> Result<&'a str, XmlError> {
    subslice_str(source, sub)
        .ok_or_else(|| XmlError::internal("Event payload does not borrow from source."))
}

/// Returns the `&'a str` slice in `source` for an `Event::End` tag name.
///
/// Empty end-tag names (`</>`) and expanded empty `< />` tags need no pointer-range lookup and
/// return `""` directly. Non-empty closing tags (`</foo>`) already point into `source`; when
/// `expand_empty_elements` is enabled, `quick-xml` synthesizes the closing `Event::End` from an
/// owned `String` copy of the immediately preceding self-closing tag's name, so we reuse that
/// preceding tag's `&'a str` slice after verifying exact token equality.
#[inline]
fn slice_end_tag_name<'a>(
    source: &'a str,
    last_start_qname: Option<&'a str>,
    name_str: &str,
) -> Result<&'a str, XmlError> {
    if name_str.is_empty() {
        return Ok("");
    }
    if let Some(sub) = subslice_str(source, name_str) {
        return Ok(sub);
    }
    last_start_qname
        .filter(|&qname| qname == name_str)
        .ok_or_else(|| XmlError::internal("Expanded empty end-tag span mismatch."))
}

/// Appends `input` to `out` with libxml2-compatible attribute whitespace normalization.
///
/// Turns CRLF into a single space and every other ASCII whitespace byte into a space in a single
/// pass without collapsing runs of spaces.
fn append_normalized_whitespace(out: &mut Vec<u8>, mut input: &[u8]) {
    while let Some(ws) = input.iter().position(|b| b.is_ascii_whitespace() && *b != b' ') {
        out.extend_from_slice(&input[..ws]);
        out.push(b' ');
        let rest = &input[ws + 1..];
        input = if input[ws] == b'\r' { rest.strip_prefix(b"\n").unwrap_or(rest) } else { rest };
    }
    out.extend_from_slice(input);
}

/// Fast byte-level check matching `source.chars().all(|c| c.is_xml_char())`.
///
/// Because `source` is valid UTF-8 (so surrogates cannot appear) and `0xEF` can only appear as a
/// 3-byte UTF-8 lead byte, the only illegal XML 1.0 characters are control bytes below `0x20`
/// (other than tab, LF, and CR) and the 3-byte sequences `[0xEF, 0xBF, 0xBE]` (U+FFFE) and
/// `[0xEF, 0xBF, 0xBF]` (U+FFFF).
fn is_all_xml_chars(source: &str) -> bool {
    #[inline(always)]
    fn is_safe_byte(b: u8) -> bool {
        ((b >= 0x20) & (b != 0xEF)) | (b == b'\t') | (b == b'\n') | (b == b'\r')
    }

    let bytes = source.as_bytes();
    let mut i = 0;
    while i + 32 <= bytes.len() {
        let chunk = &bytes[i..i + 32];
        if !chunk.iter().fold(true, |acc, &b| acc & is_safe_byte(b)) {
            for (j, &b) in chunk.iter().enumerate() {
                if !is_safe_byte(b)
                    && (b != 0xEF
                        || matches!(bytes.get(i + j + 1..i + j + 3), Some(&[0xBF, 0xBE | 0xBF])))
                {
                    return false;
                }
            }
        }
        i += 32;
    }
    for (j, &b) in bytes[i..].iter().enumerate() {
        if !is_safe_byte(b)
            && (b != 0xEF || matches!(bytes.get(i + j + 1..i + j + 3), Some(&[0xBF, 0xBE | 0xBF])))
        {
            return false;
        }
    }
    true
}

/// Single-pass decomposition and XML `NCName` validation of a qualified name.
#[derive(Clone, Copy, Debug)]
struct DecomposedQName<'a> {
    local_name: &'a [u8],
    prefix: &'a [u8],
    has_prefix: bool,
    local_name_valid: bool,
    prefix_valid: bool,
}

#[inline]
fn decompose_and_validate<'a>(name: QName<'a>) -> DecomposedQName<'a> {
    let (local, prefix) = name.decompose();
    let local_str = local.into_inner();
    let local_name_valid = is_valid_ncname(local_str);
    match prefix {
        Some(pref) => {
            let pref_str = pref.into_inner();
            DecomposedQName {
                local_name: local_str.as_bytes(),
                prefix: pref_str.as_bytes(),
                has_prefix: true,
                local_name_valid,
                prefix_valid: is_valid_ncname(pref_str),
            }
        }
        // An absent prefix is valid, whereas an empty prefix (`:foo`) has `has_prefix = true`
        // and `is_valid_ncname("") == false`.
        None => DecomposedQName {
            local_name: local_str.as_bytes(),
            prefix: b"",
            has_prefix: false,
            local_name_valid,
            prefix_valid: true,
        },
    }
}

#[derive(Debug, Default, PartialEq, Eq)]
pub struct Attribute {
    // Packs `[key | normalized_value]` into a single owned buffer so `key()`, `local_name()`,
    // `prefix()`, and `value()` borrow directly from `*self` with stable heap addresses across
    // moves and without re-parsing UTF-8 across FFI.
    buf: Vec<u8>,
    key_len: usize,
    prefix_len: usize,
    has_prefix: bool,
    // Captures whether the namespace and local name are valid XML Names.
    pub local_name_valid: bool,
    // Note: An absent prefix is considered valid, but an empty one is invalid.
    pub prefix_valid: bool,
}

impl Attribute {
    fn from_parts(key: &[u8], expanded_value: &[u8], decomposed: DecomposedQName<'_>) -> Self {
        let mut buf = Vec::with_capacity(key.len() + expanded_value.len());
        buf.extend_from_slice(key);
        // https://www.w3.org/TR/xml/#AVNormalize says to expand entities before normalizing
        // whitespace.
        append_normalized_whitespace(&mut buf, expanded_value);
        Self {
            buf,
            key_len: key.len(),
            prefix_len: decomposed.prefix.len(),
            has_prefix: decomposed.has_prefix,
            local_name_valid: decomposed.local_name_valid,
            prefix_valid: decomposed.prefix_valid,
        }
    }

    /// Returns the attribute's qualified key bytes.
    pub fn key(&self) -> &[u8] {
        self.buf.get(..self.key_len).unwrap_or(b"")
    }

    /// Returns the local name portion of the attribute's key as a slice into `self.key()`.
    pub fn local_name(&self) -> &[u8] {
        let key = self.key();
        if self.has_prefix {
            self.prefix_len.checked_add(1).and_then(|start| key.get(start..)).unwrap_or(key)
        } else {
            key
        }
    }

    /// Returns true if the attribute's key contains a `:` namespace prefix separator.
    pub fn has_prefix(&self) -> bool {
        self.has_prefix
    }

    /// Returns the namespace prefix bytes of `self.key()`, or an empty slice if `!has_prefix()`.
    pub fn prefix(&self) -> &[u8] {
        if self.has_prefix {
            self.key().get(..self.prefix_len).unwrap_or(b"")
        } else {
            b""
        }
    }

    /// Returns the normalized attribute value bytes.
    pub fn value(&self) -> &[u8] {
        self.buf.get(self.key_len..).unwrap_or(b"")
    }
}

/// Stack-allocated UTF-8 expansion of a single built-in or numeric XML entity (at most 4 bytes).
/// Avoids a per-event heap `Vec<u8>` allocation on `GeneralRef` events.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
struct ExpandedEntity {
    bytes: [u8; 4],
    len: u8,
}

impl ExpandedEntity {
    const EMPTY: Self = Self { bytes: [0; 4], len: 0 };

    #[inline]
    const fn from_byte(b: u8) -> Self {
        Self { bytes: [b, 0, 0, 0], len: 1 }
    }

    #[inline]
    fn from_char(c: char) -> Self {
        let mut bytes = [0u8; 4];
        let len = c.encode_utf8(&mut bytes).len() as u8;
        Self { bytes, len }
    }

    #[inline]
    fn as_slice(&self) -> &[u8] {
        &self.bytes[..self.len as usize]
    }
}

fn expand(entity: &[u8]) -> Result<ExpandedEntity, &'static str> {
    if entity.is_empty() {
        return Err("Empty entity reference");
    }
    if entity[0] == b'#' {
        if entity.len() < 2 {
            return Err("Invalid character reference");
        }
        // See https://www.w3.org/TR/REC-xml/#sec-references for valid characters in numeric
        // entities.
        let (radix, number_bytes, valid_chars_check): (u32, &[u8], fn(&u8) -> bool) =
            if entity[1] == b'x' {
                (16, &entity[2..], |b| b.is_ascii_hexdigit())
            } else {
                (10, &entity[1..], |b| b.is_ascii_digit())
            };
        if number_bytes.is_empty() || !number_bytes.iter().all(valid_chars_check) {
            return Err("Invalid character reference");
        }
        let Ok(number_str) = std::str::from_utf8(number_bytes) else {
            return Err("Invalid character reference");
        };
        let Ok(codepoint) = u32::from_str_radix(number_str, radix) else {
            return Err("Invalid character reference");
        };
        let Some(c) = std::char::from_u32(codepoint) else {
            return Err("Invalid character reference");
        };
        if !c.is_xml_char() {
            return Err("Illegal XML character reference");
        }
        Ok(ExpandedEntity::from_char(c))
    } else {
        match entity {
            b"amp" => Ok(ExpandedEntity::from_byte(b'&')),
            b"lt" => Ok(ExpandedEntity::from_byte(b'<')),
            b"gt" => Ok(ExpandedEntity::from_byte(b'>')),
            b"quot" => Ok(ExpandedEntity::from_byte(b'"')),
            b"apos" => Ok(ExpandedEntity::from_byte(b'\'')),
            _ => Ok(ExpandedEntity::EMPTY),
        }
    }
}

// Replaces all entity references in `attribute_value` using `expand` (above). If finding entities
// fails, returns the original attribute value. If the attribute value contains a '<' (signalling an
// invalid attribute value), returns an error.
fn expand_entities_in_attribute_value(
    attribute_value: &[u8],
) -> Result<Cow<'_, [u8]>, &'static str> {
    // Attribute values must not contain '<' (see https://www.w3.org/TR/xml/#NT-AttValue), so
    // parsing them as XML yields a sequence of Text and GeneralRef events only. This is exactly
    // what is needed in this function: Text are passed through, entities are expanded.
    if attribute_value.contains(&b'<') {
        return Err("Invalid attribute value: contains '<'");
    }
    // Check for early exit to avoid running a nested parser. If there is no `&` in the attribute
    // value, then there are no entities to expand.
    if !attribute_value.contains(&b'&') {
        return Ok(Cow::Borrowed(attribute_value));
    }
    let mut result = Vec::new();
    // `PlainReader` starts in `ParseState::Init`, which strips a single leading UTF-8 BOM
    // (`\u{FEFF}`) as if `attribute_value` were the start of an XML document. Preserve it here.
    let bom = "\u{FEFF}".as_bytes();
    if attribute_value.starts_with(bom) {
        result.extend_from_slice(bom);
    }
    let mut reader = PlainReader::from_reader(attribute_value);

    loop {
        match reader.read_event() {
            Ok(event) => match event {
                Event::Text(ref bytes_text) => {
                    result.extend_from_slice(bytes_text.deref().as_bytes());
                }
                Event::GeneralRef(bytes_ref) => {
                    let entity_name = bytes_ref.deref().as_bytes();
                    let expanded = expand(entity_name)?;
                    let expanded_slice = expanded.as_slice();
                    if expanded_slice.is_empty() {
                        result.push(b'&');
                        result.extend_from_slice(entity_name);
                        result.push(b';');
                    } else {
                        result.extend_from_slice(expanded_slice);
                    }
                }
                Event::Eof => break,
                _ => {}
            },
            Err(_) => return Ok(Cow::Borrowed(attribute_value)),
        }
    }
    Ok(Cow::Owned(result))
}

/// [Attributes] wraps `QuickAttributes` to allow bridging into C++.
/// See https://docs.rs/quick-xml/latest/quick_xml/events/attributes/struct.Attributes.html for the
/// wrapped type.
#[derive(Debug, Default)]
pub struct Attributes<'a> {
    inner: Option<QuickAttributes<'a>>,
    invalid_offset: bool,
    resolving_namespaces: bool,
    yield_xmlns_attributes: bool,
}

impl<'a> Attributes<'a> {
    /// Creates an attribute iterator over `raw_tag[name_len..]` lazily on demand.
    ///
    /// Validates that `name_len` is an in-bounds UTF-8 character boundary of `raw_tag` before
    /// constructing `QuickAttributes`, failing closed on the first `next_attribute()` call instead
    /// of panicking across FFI.
    pub fn create(
        raw_tag: &'a str,
        name_len: usize,
        resolving_namespaces: bool,
        yield_xmlns_attributes: bool,
    ) -> Self {
        if raw_tag.get(name_len..).is_none() {
            return Self {
                inner: None,
                invalid_offset: true,
                resolving_namespaces: false,
                yield_xmlns_attributes: false,
            };
        }
        Self {
            inner: Some(QuickAttributes::new(raw_tag, name_len)),
            invalid_offset: false,
            resolving_namespaces,
            yield_xmlns_attributes,
        }
    }

    /// Forwards `Iterator::next` so that Crubit can bridge it into C++.
    pub fn next_attribute(&mut self) -> Result<Option<Attribute>, Vec<u8>> {
        <Self as Iterator>::next(self).transpose()
    }
}

impl<'a> Iterator for Attributes<'a> {
    type Item = Result<Attribute, Vec<u8>>;

    fn next(&mut self) -> Option<Self::Item> {
        if self.invalid_offset {
            self.invalid_offset = false;
            return Some(Err(b"Invalid tag name offset.".to_vec()));
        }
        let Some(inner) = &mut self.inner else {
            return None;
        };
        loop {
            let attr_result = inner.next()?;
            match attr_result {
                Ok(attr) => {
                    let expanded = match expand_entities_in_attribute_value(attr.value.as_bytes()) {
                        Ok(expanded) => expanded,
                        Err(err) => return Some(Err(err.into())),
                    };
                    let decomposed = decompose_and_validate(attr.key);
                    if decomposed.local_name_valid
                        && self.resolving_namespaces
                        && !self.yield_xmlns_attributes
                    {
                        let is_xmlns = if decomposed.has_prefix {
                            decomposed.prefix == b"xmlns"
                        } else {
                            decomposed.local_name == b"xmlns"
                        };
                        if is_xmlns {
                            // `xmlns` are not usual attributes, and the parser already
                            // transformed that information into namespace resolution. Let's
                            // match what libxml2 was doing and not return these attributes.
                            continue;
                        }
                    }
                    return Some(Ok(Attribute::from_parts(
                        attr.key.into_inner().as_bytes(),
                        &expanded,
                        decomposed,
                    )));
                }
                Err(err) => return Some(Err(err.to_string().into())),
            }
        }
    }
}

/// [EventType] strips the payloads from `Event` to allow bridging into C++.
/// Since `repr(C)` enums require a default value, we have chosen EoF as a safe fallback.
/// NOTE: b/262737383 - Change once Rust Enum is supported by Crubit.
#[repr(C)]
#[derive(Debug, Copy, Clone, Default, PartialEq)]
pub enum EventType {
    Start,
    End,
    Empty,
    Text,
    CData,
    Comment,
    Decl,
    PI,
    DocType,
    GeneralRef,
    #[default]
    Eof,
}

/// [XmlEvent] carries zero-copy subslices and validated byte offsets of `QuickReader`'s immutable
/// input `source: &'a str` for tag names, subtree substrings, raw start-tag bytes, and raw content
/// so C++ can read them across Crubit FFI without per-tag heap allocations.
/// NOTE: b/262737383 - Change once Rust Enum is supported by Crubit.
#[derive(Clone, Copy, Debug)]
pub struct XmlEvent<'a> {
    pub event_type: EventType,
    // Captures whether the namespace and local name are valid XML Names. These are only set for
    // Start, Empty and End events.
    pub local_name_valid: bool,
    // Note: An absent prefix is considered valid, but an empty one is invalid.
    pub prefix_valid: bool,
    pub has_prefix: bool,
    pub has_substrings: bool,
    pub resolving_namespaces: bool,
    pub yield_xmlns_attributes: bool,
    pub qname: &'a [u8],
    pub local_name: &'a [u8],
    pub prefix: &'a [u8],
    pub subtree_inner_begin: usize,
    pub subtree_inner_end: usize,
    pub subtree_outer_begin: usize,
    pub subtree_outer_end: usize,
    pub raw_tag: &'a str,
    pub name_len: usize,
    pub raw_content: &'a [u8],
    expanded_entity: ExpandedEntity, // Only set for GeneralRef events.
}

/// A dummy-default implementation that should not be used from the Rust side.
/// This only exists to make the resulting C++ bindings-type `movable`. See
/// go/crubit/rust/movable_types for more.
impl<'a> Default for XmlEvent<'a> {
    fn default() -> Self {
        Self::eof()
    }
}

impl<'a> XmlEvent<'a> {
    const fn eof() -> Self {
        Self {
            event_type: EventType::Eof,
            local_name_valid: false,
            prefix_valid: false,
            has_prefix: false,
            has_substrings: false,
            resolving_namespaces: false,
            yield_xmlns_attributes: false,
            qname: b"",
            local_name: b"",
            prefix: b"",
            subtree_inner_begin: 0,
            subtree_inner_end: 0,
            subtree_outer_begin: 0,
            subtree_outer_end: 0,
            raw_tag: "",
            name_len: 0,
            raw_content: b"",
            expanded_entity: ExpandedEntity::EMPTY,
        }
    }

    const fn content_event(event_type: EventType, raw_content: &'a [u8]) -> Self {
        Self { event_type, raw_content, ..Self::eof() }
    }

    /// For `GeneralRef` events, returns the expanded UTF-8 bytes (empty for unknown named
    /// entities or non-`GeneralRef` events).
    ///
    /// Borrows inline `[u8; 4]` storage inside `XmlEvent` (unlike heap-backed `Vec<u8>` buffers),
    /// so C++ callers must copy the bytes before moving `XmlEvent` (e.g., across `crubit::MemSwap`).
    pub fn expanded_entity(&self) -> &[u8] {
        self.expanded_entity.as_slice()
    }

    #[cfg(test)]
    fn content(&self) -> Vec<u8> {
        normalize_line_endings(self.raw_content)
    }

    #[cfg(test)]
    fn attrs(&self) -> Attributes<'a> {
        match self.event_type {
            EventType::Start | EventType::Empty => Attributes::create(
                self.raw_tag,
                self.name_len,
                self.resolving_namespaces,
                self.yield_xmlns_attributes,
            ),
            _ => Attributes::default(),
        }
    }
}

/// Configuration for the `QuickReader`. The default settings provide the full feature set, but can
/// be switched off to improve performance.
// LINT.IfChange(ReaderConfig)
#[derive(Debug, Clone, Copy)]
pub struct ReaderConfig {
    /// If true, the `QuickReader` will be able to provide substrings of the XML string for each
    /// start-tag event. Default = true.
    pub xml_substrings: bool,
    /// If true, the `QuickReader` will ignore namespaces in the XML string (see the difference
    /// between `Reader` and `NsReader` in the `quick_xml` crate). Default = false.
    pub ignore_namespaces: bool,
    // If true, the `QuickReader` will expand self-closing tags to emit a start
    // and a end event. Default = false.
    pub expand_empty_elements: bool,
    /// If true, the `QuickReader` will always yield `xmlns` declarations as attributes. This
    /// happens anyway if `ignore_namespaces` is `true`. Default = false.
    pub yield_xmlns_attributes: bool,
}
// LINT.ThenChange(
//     ../quick_reader.h:ReaderConfig,
//     ../quick_reader.cc:ReaderConfig
// )

impl Default for ReaderConfig {
    fn default() -> Self {
        Self {
            xml_substrings: true,
            ignore_namespaces: false,
            expand_empty_elements: false,
            yield_xmlns_attributes: false,
        }
    }
}

#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
struct Range {
    outer_begin: usize,
    inner_begin: usize,
    inner_end: usize,
    outer_end: usize,
}

/// Byte offsets `[begin, end)` into the input.
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct Span {
    pub begin: usize,
    pub end: usize,
}

#[derive(Debug, Default, PartialEq)]
pub struct ResolvedName {
    pub namespace_uri: Vec<u8>,
    pub local_name: Vec<u8>,
}

enum Reader<'a> {
    Plain(PlainReader<&'a [u8]>),
    Ns(NsReader<&'a [u8]>),
}

impl<'a> Reader<'a> {
    fn read_event(&mut self) -> quick_xml::errors::Result<Event<'a>> {
        match self {
            Reader::Plain(reader) => reader.read_event(),
            Reader::Ns(reader) => reader.read_event(),
        }
    }

    fn buffer_position(&self) -> u64 {
        match self {
            Reader::Plain(reader) => reader.buffer_position(),
            Reader::Ns(reader) => reader.buffer_position(),
        }
    }

    fn error_position(&self) -> u64 {
        match self {
            Reader::Plain(reader) => reader.error_position(),
            Reader::Ns(reader) => reader.error_position(),
        }
    }
}

/// A Crubit-understandable wrapper around the two readers from
/// https://docs.rs/quick-xml/latest/quick_xml/reader/index.html.
///
/// # FFI Lifetime and Aliasing Invariant
///
/// `QuickReader<'a>` and any [`XmlEvent<'a>`](XmlEvent) or [`Attributes<'a>`](Attributes) derived
/// from it borrow the input slice `source: &'a str` passed to [`Self::create_with_config`].
/// Because Crubit does not enforce Rust borrow lifetimes across the C++ FFI boundary, C++ callers
/// must guarantee that the backing memory of `source` stays valid, unmoved (including no
/// small-string-optimization relocation), and unmutated (no mutable aliasing) for the entire
/// lifetime of the returned `QuickReader<'a>` and any derived events or attribute iterators.
///
/// The C++ wrapper (`security::xml::QuickReader`) enforces this automatically for
/// `CreateOwning*` by sharing a heap-allocated `std::shared_ptr<const std::string>` across the
/// reader and any derived handles that borrow from `source`, and via explicit caller preconditions
/// for `CreateBorrowing*`.
///
/// NOTE: b/259749095 - Use the `quick_xml` type directly, once generics is supported by Crubit.
pub struct QuickReader<'a> {
    source: &'a str,
    reader: Reader<'a>,
    expand_empty_elements: bool,
    ranges: Option<Result<Vec<Range>, String>>, // empty if the XML substrings feature is disabled
    start_event_count: usize,                   /* how many start and empty events have been
                                                 * parsed so far */
    last_start_qname: Option<&'a str>,
    yield_xmlns_attributes: bool,
    // quick-xml skips a leading byte order mark without counting it in its positions, so this is
    // added to them to get offsets into the input.
    bom_len: usize,
    last_event_span: Span,
    last_error_position: usize,
}

/// A dummy-default implementation that should not be used from the Rust side.
/// This only exists to make the resulting C++ bindings-type `movable`. See
/// go/crubit/rust/movable_types for more.
impl<'a> Default for QuickReader<'a> {
    fn default() -> Self {
        Self {
            source: "",
            reader: Reader::Plain(quick_xml::reader::Reader::<&'a [u8]>::from_str("")),
            expand_empty_elements: false,
            ranges: None,
            start_event_count: 0,
            last_start_qname: None,
            yield_xmlns_attributes: false,
            bom_len: 0,
            last_event_span: Span::default(),
            last_error_position: 0,
        }
    }
}

impl<'a> QuickReader<'a> {
    /// Parses the input and computes the ranges of all the start tags.
    fn collect_ranges(input: &'a str, bom_len: usize) -> Result<Vec<Range>, String> {
        let mut reader = PlainReader::<&'a [u8]>::from_str(input);

        // Pre-size using a bounded heuristic so typical documents avoid repeated Vec growth
        // while untrusted large inputs cannot trigger huge upfront allocations.
        let mut tag_ranges = Vec::<Range>::with_capacity((input.len() / 64).min(16_384));
        // Stack of the indices of start tag events.
        let mut start_tag_idxs = Vec::<usize>::with_capacity(32);

        let mut start_index = reader.buffer_position() as usize + bom_len;
        let mut start_event_count: usize = 0;
        loop {
            let event = reader.read_event().map_err(|e| e.to_string())?;
            let end_index = reader.buffer_position() as usize + bom_len;
            match event {
                Event::Start(ref b) => {
                    check_name_len(b.name().as_ref())?;
                    tag_ranges.push(Range {
                        outer_begin: start_index,
                        inner_begin: end_index,
                        inner_end: 0,
                        outer_end: 0,
                    });
                    start_tag_idxs.push(start_event_count);
                    start_event_count += 1;
                }
                Event::End(ref b) => {
                    check_name_len(b.name().as_ref())?;
                    let Some(start_tag_idx) = start_tag_idxs.pop() else {
                        return Err(String::from("Missing start tag."));
                    };
                    let Some(range) = tag_ranges.get_mut(start_tag_idx) else {
                        return Err(String::from("Error in range tracking algorithm."));
                    };
                    range.inner_end = start_index;
                    range.outer_end = end_index;
                }
                Event::Empty(ref b) => {
                    check_name_len(b.name().as_ref())?;
                    tag_ranges.push(Range {
                        outer_begin: start_index,
                        inner_begin: end_index,
                        inner_end: end_index,
                        outer_end: end_index,
                    });
                    start_event_count += 1;
                }
                Event::Eof => {
                    if !start_tag_idxs.is_empty() {
                        return Err(String::from("Missing end tag."));
                    }
                    return Ok(tag_ranges);
                }
                _ => {}
            }
            start_index = end_index;
        }
    }

    /// Creates a new, explicitly configured, reader borrowing from `source`.
    ///
    /// Across C++ FFI, the caller must ensure the backing memory of `source` stays valid, unmoved
    /// (including no small-string-optimization relocation), and unmutated (no mutable aliasing)
    /// for the entire lifetime of the returned `QuickReader<'a>` and any `XmlEvent<'a>` /
    /// `Attributes<'a>` derived from it.
    pub fn create_with_config(source: &'a str, config: ReaderConfig) -> Result<Self, XmlError> {
        if !is_all_xml_chars(source) {
            return Err(XmlError::invalid_argument("Illegal XML character"));
        }
        let bom_len = if source.starts_with('\u{FEFF}') { '\u{FEFF}'.len_utf8() } else { 0 };
        let ranges =
            if config.xml_substrings { Some(Self::collect_ranges(source, bom_len)) } else { None };
        let reader = if config.ignore_namespaces {
            let mut plain_reader = PlainReader::from_str(source);
            plain_reader.config_mut().expand_empty_elements = config.expand_empty_elements;
            Reader::Plain(plain_reader)
        } else {
            let mut ns_reader = NsReader::from_str(source);
            ns_reader.config_mut().expand_empty_elements = config.expand_empty_elements;
            Reader::Ns(ns_reader)
        };
        Ok(Self {
            source,
            reader,
            expand_empty_elements: config.expand_empty_elements,
            ranges,
            start_event_count: 0,
            last_start_qname: None,
            yield_xmlns_attributes: config.yield_xmlns_attributes,
            bom_len,
            last_event_span: Span::default(),
            last_error_position: 0,
        })
    }

    #[cfg(test)]
    fn create(source: &'a str) -> Result<Self, XmlError> {
        Self::create_with_config(source, ReaderConfig::default())
    }

    /// Converts a quick-xml position into an offset into the input.
    fn input_offset(&self, position: u64) -> usize {
        position as usize + self.bom_len
    }

    /// Recovers start-tag tracking (`start_event_count` and `last_start_qname`) when `NsReader`
    /// rejects a syntactically well-formed start or empty tag with `QuickXmlError::Namespace`.
    fn recover_start_from_span(&mut self, begin: usize, end: usize) {
        let Some(span_slice) = self.source.get(begin..end) else {
            self.last_start_qname = None;
            return;
        };
        let mut plain = PlainReader::from_str(span_slice);
        plain.config_mut().expand_empty_elements = self.expand_empty_elements;
        match plain.read_event() {
            Ok(Event::Start(bytes_start)) => {
                self.start_event_count += 1;
                self.last_start_qname = subslice_str(self.source, bytes_start.name().into_inner());
            }
            Ok(Event::Empty(_)) => {
                self.start_event_count += 1;
                self.last_start_qname = None;
            }
            _ => {
                self.last_start_qname = None;
            }
        }
    }

    /// Returns the validated subtree byte range for the start/empty tag just counted in
    /// `self.start_event_count`.
    fn current_subtree_range(&self) -> Result<Option<Range>, XmlError> {
        let Some(ranges) = &self.ranges else {
            return Ok(None);
        };
        let ranges = match ranges {
            Ok(ranges) => ranges,
            Err(err) => return Err(XmlError::invalid_argument(format!("Range is not ok: {err}"))),
        };
        if self.start_event_count == 0 {
            return Err(XmlError::failed_precondition(
                "Range is not ok: Have not read a start tag (yet).",
            ));
        }
        let Some(&range) = ranges.get(self.start_event_count - 1) else {
            return Err(XmlError::internal(
                "Range is not ok: Missing data, undercounted start tags.",
            ));
        };
        let len = self.source.len();
        if range.outer_begin >= len
            || range.outer_end > len
            || range.outer_begin > range.inner_begin
            || range.inner_begin > range.inner_end
            || range.inner_end > range.outer_end
        {
            return Err(XmlError::failed_precondition("Range is not ok: Out-of-bounds tag range."));
        }
        if self.source.get(range.outer_begin..range.outer_end).is_none()
            || self.source.get(range.inner_begin..range.inner_end).is_none()
        {
            return Err(XmlError::failed_precondition(
                "Range is not ok: Non-UTF-8 boundary in tag range.",
            ));
        }
        Ok(Some(range))
    }

    /// Parses and returns the next event.
    pub fn next_event(&mut self) -> Result<XmlEvent<'a>, XmlError> {
        let begin = self.input_offset(self.reader.buffer_position());
        match self.reader.read_event() {
            Ok(event) => {
                self.last_event_span =
                    Span { begin, end: self.input_offset(self.reader.buffer_position()) };
                let resolving_namespaces = matches!(self.reader, Reader::Ns(_));
                let yield_xmlns_attributes = self.yield_xmlns_attributes;
                match event {
                    Event::Start(bytes_start) => {
                        self.start_event_count += 1;
                        let raw_tag = slice_from_source(self.source, bytes_start.deref())?;
                        let name_len = bytes_start.name().as_ref().len();
                        let Some(qname_str) = raw_tag.get(..name_len) else {
                            return Err(XmlError::internal("Invalid tag name span."));
                        };
                        self.last_start_qname = Some(qname_str);
                        if let Err(e) = check_name_len(qname_str) {
                            self.last_error_position = begin;
                            return Err(XmlError::invalid_argument(e));
                        }
                        let range = self.current_subtree_range()?;
                        let decomposed = decompose_and_validate(QName(qname_str));
                        let (
                            has_substrings,
                            subtree_inner_begin,
                            subtree_inner_end,
                            subtree_outer_begin,
                            subtree_outer_end,
                        ) = match range {
                            Some(r) => {
                                (true, r.inner_begin, r.inner_end, r.outer_begin, r.outer_end)
                            }
                            None => (false, 0, 0, 0, 0),
                        };
                        Ok(XmlEvent {
                            event_type: EventType::Start,
                            local_name_valid: decomposed.local_name_valid,
                            prefix_valid: decomposed.prefix_valid,
                            has_prefix: decomposed.has_prefix,
                            has_substrings,
                            resolving_namespaces,
                            yield_xmlns_attributes,
                            qname: qname_str.as_bytes(),
                            local_name: decomposed.local_name,
                            prefix: decomposed.prefix,
                            subtree_inner_begin,
                            subtree_inner_end,
                            subtree_outer_begin,
                            subtree_outer_end,
                            raw_tag,
                            name_len,
                            ..XmlEvent::eof()
                        })
                    }
                    Event::Empty(bytes_start) => {
                        self.start_event_count += 1;
                        self.last_start_qname = None;
                        let raw_tag = slice_from_source(self.source, bytes_start.deref())?;
                        let name_len = bytes_start.name().as_ref().len();
                        let Some(qname_str) = raw_tag.get(..name_len) else {
                            return Err(XmlError::internal("Invalid tag name span."));
                        };
                        if let Err(e) = check_name_len(qname_str) {
                            self.last_error_position = begin;
                            return Err(XmlError::invalid_argument(e));
                        }
                        let range = self.current_subtree_range()?;
                        let decomposed = decompose_and_validate(QName(qname_str));
                        let (
                            has_substrings,
                            subtree_inner_begin,
                            subtree_inner_end,
                            subtree_outer_begin,
                            subtree_outer_end,
                        ) = match range {
                            Some(r) => {
                                (true, r.inner_begin, r.inner_end, r.outer_begin, r.outer_end)
                            }
                            None => (false, 0, 0, 0, 0),
                        };
                        Ok(XmlEvent {
                            event_type: EventType::Empty,
                            local_name_valid: decomposed.local_name_valid,
                            prefix_valid: decomposed.prefix_valid,
                            has_prefix: decomposed.has_prefix,
                            has_substrings,
                            resolving_namespaces,
                            yield_xmlns_attributes,
                            qname: qname_str.as_bytes(),
                            local_name: decomposed.local_name,
                            prefix: decomposed.prefix,
                            subtree_inner_begin,
                            subtree_inner_end,
                            subtree_outer_begin,
                            subtree_outer_end,
                            raw_tag,
                            name_len,
                            ..XmlEvent::eof()
                        })
                    }
                    Event::End(bytes_end) => {
                        let prev_start_qname = self.last_start_qname.take();
                        let name_str = bytes_end.name().into_inner();
                        if let Err(e) = check_name_len(name_str) {
                            self.last_error_position = begin;
                            return Err(XmlError::invalid_argument(e));
                        }
                        let qname_str =
                            slice_end_tag_name(self.source, prev_start_qname, name_str)?;
                        let decomposed = decompose_and_validate(QName(qname_str));
                        Ok(XmlEvent {
                            event_type: EventType::End,
                            local_name_valid: decomposed.local_name_valid,
                            prefix_valid: decomposed.prefix_valid,
                            has_prefix: decomposed.has_prefix,
                            resolving_namespaces,
                            yield_xmlns_attributes,
                            qname: qname_str.as_bytes(),
                            local_name: decomposed.local_name,
                            prefix: decomposed.prefix,
                            ..XmlEvent::eof()
                        })
                    }
                    Event::Text(b) => Ok(XmlEvent::content_event(
                        EventType::Text,
                        slice_from_source(self.source, b.deref())?.as_bytes(),
                    )),
                    Event::CData(b) => Ok(XmlEvent::content_event(
                        EventType::CData,
                        slice_from_source(self.source, b.deref())?.as_bytes(),
                    )),
                    Event::Comment(b) => Ok(XmlEvent::content_event(
                        EventType::Comment,
                        slice_from_source(self.source, b.deref())?.as_bytes(),
                    )),
                    Event::Decl(b) => Ok(XmlEvent::content_event(
                        EventType::Decl,
                        slice_from_source(self.source, b.deref())?.as_bytes(),
                    )),
                    Event::PI(b) => Ok(XmlEvent::content_event(
                        EventType::PI,
                        slice_from_source(self.source, b.deref())?.as_bytes(),
                    )),
                    Event::DocType(b) => Ok(XmlEvent::content_event(
                        EventType::DocType,
                        slice_from_source(self.source, b.deref())?.as_bytes(),
                    )),
                    Event::GeneralRef(bytes_ref) => {
                        let raw_ref = slice_from_source(self.source, bytes_ref.deref())?.as_bytes();
                        let expanded_entity = match expand(raw_ref) {
                            Ok(expanded) => expanded,
                            Err(e) => {
                                self.last_error_position = begin;
                                return Err(XmlError::invalid_argument(e));
                            }
                        };
                        Ok(XmlEvent {
                            event_type: EventType::GeneralRef,
                            raw_content: raw_ref,
                            expanded_entity,
                            ..XmlEvent::eof()
                        })
                    }
                    Event::Eof => {
                        self.last_start_qname = None;
                        Ok(XmlEvent::eof())
                    }
                }
            }
            Err(err) => {
                let end = self.input_offset(self.reader.buffer_position());
                match err {
                    QuickXmlError::Namespace(_) => {
                        self.recover_start_from_span(begin, end);
                        self.last_error_position = begin;
                    }
                    _ => {
                        self.last_start_qname = None;
                        self.last_error_position = self.input_offset(self.reader.error_position());
                    }
                }
                let code = match err {
                    QuickXmlError::Io(_) => XmlErrorCode::Internal,
                    _ => XmlErrorCode::InvalidArgument,
                };
                Err(XmlError::new(err.to_string(), code))
            }
        }
    }

    /// Returns where the event last returned by `next_event` is in the input.
    pub fn last_event_span(&self) -> Span {
        self.last_event_span
    }

    /// Returns the offset into the input where the last error returned by `next_event` was found,
    /// e.g. the `<` of a malformed tag. 0 if there was no error.
    pub fn last_error_position(&self) -> usize {
        self.last_error_position
    }

    /// Resolves the given qualified name to a namespace URI + the local name.
    /// Handling differs for attributes and tag names.
    fn resolve(&self, qname_data: &[u8], is_attribute: bool) -> Result<ResolvedName, XmlError> {
        let Reader::Ns(ns_reader) = &self.reader else {
            return Err(XmlError::failed_precondition("Namespace resolution disabled."));
        };
        let Ok(qname_str) = str::from_utf8(qname_data) else {
            return Err(XmlError::invalid_argument("Invalid UTF-8 in name."));
        };
        let qname = QName(qname_str);
        let (resolve_result, local) = ns_reader.resolver().resolve(qname, !is_attribute);
        match resolve_result {
            ResolveResult::Unbound => Err(XmlError::invalid_argument("Unbound name.")),
            ResolveResult::Unknown(_) => Err(XmlError::invalid_argument("Unknown name.")),
            ResolveResult::Bound(ns) => Ok(ResolvedName {
                namespace_uri: ns.0.into(),
                local_name: local.into_inner().into(),
            }),
        }
    }

    /// Resolves the given attribute name to a namespace URI + the local name.
    pub fn resolve_attribute(&self, qname_data: &[u8]) -> Result<ResolvedName, XmlError> {
        self.resolve(qname_data, true)
    }

    /// Resolves the given tag name to a namespace URI + the local name.
    pub fn resolve_tag(&self, qname_data: &[u8]) -> Result<ResolvedName, XmlError> {
        self.resolve(qname_data, false)
    }
}

/// A reader that wraps a byte slice and replaces any byte with a value > 127
/// with a space (ASCII 32).
struct AsciiSanitizingReader<'a> {
    inner: &'a [u8],
    pos: usize,
}

impl<'a> AsciiSanitizingReader<'a> {
    fn new(bytes: &'a [u8]) -> Self {
        AsciiSanitizingReader { inner: bytes, pos: 0 }
    }
}

impl<'a> io::Read for AsciiSanitizingReader<'a> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        // Don't read past the end of the inner slice
        let bytes_to_process = std::cmp::min(buf.len(), self.inner.len() - self.pos);

        if bytes_to_process == 0 {
            return Ok(0);
        }

        let source_slice = &self.inner[self.pos..self.pos + bytes_to_process];

        for (i, &byte) in source_slice.iter().enumerate() {
            buf[i] = if byte > 127 { b' ' } else { byte };
        }

        self.pos += bytes_to_process;
        Ok(bytes_to_process)
    }
}

/// Extracts the declared encoding from an XML string
///
/// This function parses the provided XML data and looks for the XML declaration
/// (e.g., `<?xml version="1.0" encoding="UTF-8"?>`). This assumes that the input is in some
/// ASCII-compatible encoding. It won't work, e.g., for UTF-16.
///
/// To handle potentially non-UTF8 input for `quick_xml::Reader::from_str`, non-ASCII bytes
/// (values > 127) in `input` are replaced with spaces (' ') before parsing. This allows
/// `quick-xml` to parse the ASCII-based XML declaration, which typically contains the encoding
/// information.
///
/// Returns the encoding value bytes (e.g., `b"UTF-8"`), or `None` if there is no XML declaration
/// or no encoding attribute.
pub fn get_xml_encoding(input: &[u8]) -> Option<Vec<u8>> {
    let sanitizing_reader = AsciiSanitizingReader::new(input);
    let mut reader = PlainReader::from_reader(io::BufReader::new(sanitizing_reader));
    let mut buf = Vec::new();
    loop {
        match reader.read_event_into(&mut buf) {
            Err(_) => {
                return None;
            }
            Ok(Event::Decl(e)) => {
                return e.encoding().and_then(Result::ok).map(|cow| cow.into_owned().into_bytes());
            }
            // The XML declaration must appear before the root element.
            // If we find a start tag or EOF, we can stop.
            Ok(Event::Start(_)) | Ok(Event::Empty(_)) | Ok(Event::Eof) => return None,
            _ => {}
        }
        buf.clear();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;

    fn attr_prefix(attr: &Attribute) -> Option<&[u8]> {
        attr.has_prefix().then(|| attr.prefix())
    }

    fn expected_attribute(
        key: &[u8],
        value: &[u8],
        local_name_valid: bool,
        prefix_valid: bool,
    ) -> Attribute {
        let (has_prefix, prefix_len) = match key.iter().position(|&b| b == b':') {
            Some(pos) => (true, pos),
            None => (false, 0),
        };
        let mut buf = Vec::with_capacity(key.len() + value.len());
        buf.extend_from_slice(key);
        buf.extend_from_slice(value);
        Attribute {
            buf,
            key_len: key.len(),
            prefix_len,
            has_prefix,
            local_name_valid,
            prefix_valid,
        }
    }

    #[gtest]
    fn test_fail_closed_xml_error_code_default() {
        expect_eq!(XmlErrorCode::default(), XmlErrorCode::Internal);
    }

    #[gtest]
    fn test_expand() {
        expect_eq!(expand(b"amp").unwrap().as_slice(), b"&");
        expect_eq!(expand(b"lt").unwrap().as_slice(), b"<");
        expect_eq!(expand(b"gt").unwrap().as_slice(), b">");
        expect_eq!(expand(b"quot").unwrap().as_slice(), b"\"");
        expect_eq!(expand(b"apos").unwrap().as_slice(), b"'");
        expect_eq!(expand(b"user-defined-entity").unwrap().as_slice(), b""); // User defined
                                                                             // entities are
                                                                             // ignored.
        expect_eq!(expand(b"a").unwrap().as_slice(), b"");
        expect_eq!(expand(b"#60").unwrap().as_slice(), b"<");
        expect_eq!(expand(b"#x3c").unwrap().as_slice(), b"<");
        // Legal whitespace characters (#x9, #xA, #xD).
        expect_eq!(expand(b"#9").unwrap().as_slice(), b"\t");
        expect_eq!(expand(b"#x9").unwrap().as_slice(), b"\t");
        expect_eq!(expand(b"#10").unwrap().as_slice(), b"\n");
        expect_eq!(expand(b"#xa").unwrap().as_slice(), b"\n");
        expect_eq!(expand(b"#13").unwrap().as_slice(), b"\r");
        expect_eq!(expand(b"#xd").unwrap().as_slice(), b"\r");
        // high codepoint
        expect_eq!(expand(b"#129408").unwrap().as_slice(), "🦀".as_bytes()); // 0x1F980
        expect_eq!(expand(b"#x1f980").unwrap().as_slice(), "🦀".as_bytes());

        // Malformed and out-of-range character references.
        expect_true!(expand(b"#X3c").is_err()); // The 'x' prefix for hex entities must be
                                                // lowercase.
        expect_true!(expand(b"#").is_err());
        expect_true!(expand(b"#x").is_err());
        expect_true!(expand(b"").is_err());
        expect_true!(expand(b"#x110000").is_err()); // out of range
        expect_true!(expand(b"#xD800").is_err()); // surrogate
        expect_true!(expand(b"#+0").is_err()); // invalid syntax with signs
        expect_true!(expand(b"#-0").is_err());

        // Illegal XML 1.0 character references.
        expect_true!(expand(b"#0").is_err());
        expect_true!(expand(b"#x0").is_err());
        expect_true!(expand(b"#1").is_err());
        expect_true!(expand(b"#x8").is_err());
        expect_true!(expand(b"#xb").is_err());
        expect_true!(expand(b"#xc").is_err());
        expect_true!(expand(b"#xe").is_err());
        expect_true!(expand(b"#x1f").is_err());
        expect_true!(expand(b"#xfffe").is_err());
        expect_true!(expand(b"#xffff").is_err());
    }

    #[gtest]
    fn test_normalize_whitespace() -> Result<()> {
        let xml = "<a empty='' whitespace='  \t\n\r' separated='\tx  y\n\r\nz \r'/>";
        let mut reader = QuickReader::create(xml).unwrap();

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Empty)?;
        let mut attrs = event.attrs();
        for value in ["", "     ", " x  y  z  "] {
            let opt_attribute = attrs.next();
            verify_true!(opt_attribute.is_some())?;
            let attribute = opt_attribute.unwrap();
            verify_true!(attribute.is_ok())?;
            expect_eq!(attribute.unwrap().value(), value.as_bytes());
        }
        verify_true!(attrs.next().is_none())?;
        Ok(())
    }

    #[gtest]
    fn test_tag_name_valid() -> Result<()> {
        let xml = "<nejnezdevětadevadesáteroroznásobovávatelnější:dům><ušomic-žlababa/></nejnezdevětadevadesáteroroznásobovávatelnější:dům>";
        let mut reader = QuickReader::create(xml).unwrap();

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Start)?;
        expect_eq!(event.local_name, "dům".as_bytes());
        expect_true!(event.local_name_valid);
        expect_true!(event.prefix_valid);

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Empty)?;
        expect_eq!(event.local_name, "ušomic-žlababa".as_bytes());
        expect_true!(event.local_name_valid);
        expect_true!(event.prefix_valid);

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::End)?;
        expect_eq!(event.local_name, "dům".as_bytes());
        expect_true!(event.local_name_valid);
        expect_true!(event.prefix_valid);
        Ok(())
    }

    #[gtest]
    fn test_tag_name_invalid() -> Result<()> {
        let xml = "<1foo:-bar><:-/></1foo:-bar>";
        let mut reader = QuickReader::create(xml).unwrap();

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Start)?;
        expect_eq!(event.local_name, "-bar".as_bytes());
        expect_false!(event.local_name_valid);
        expect_false!(event.prefix_valid);

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Empty)?;
        expect_eq!(event.local_name, "-".as_bytes());
        expect_false!(event.local_name_valid);
        expect_false!(event.prefix_valid);

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::End)?;
        expect_eq!(event.local_name, "-bar".as_bytes());
        expect_false!(event.local_name_valid);
        expect_false!(event.prefix_valid);
        Ok(())
    }

    #[gtest]
    fn test_attribute_name_valid() -> Result<()> {
        let xml = "<a foo='' _bar='' âge:你好=''/>";
        let mut reader = QuickReader::create(xml).unwrap();

        // <test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Empty)?;
        let mut attrs = event.attrs();
        for (prefix, local) in [(None, "foo"), (None, "_bar"), (Some("âge"), "你好")] {
            let opt_attribute = attrs.next();
            verify_true!(opt_attribute.is_some())?;
            let attribute = opt_attribute.unwrap();
            verify_true!(attribute.is_ok())?;
            let attribute = attribute.unwrap();
            match prefix {
                None => expect_false!(attr_prefix(&attribute).is_some()),
                Some(prefix) => {
                    expect_eq!(attr_prefix(&attribute).unwrap(), prefix.as_bytes())
                }
            }
            expect_eq!(attribute.local_name(), local.as_bytes());
            expect_true!(attribute.local_name_valid);
            expect_true!(attribute.prefix_valid);
        }
        verify_true!(attrs.next().is_none())?;
        Ok(())
    }

    #[gtest]
    fn test_attribute_local_name_invalid() -> Result<()> {
        let xml = "<a 1foo='' -bar='' blah::='' xml::='' foo:bar:baz=''/>";
        let mut reader = QuickReader::create(xml).unwrap();

        // <test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Empty)?;
        let mut attrs = event.attrs();
        for (prefix, local) in [
            (None, "1foo"),
            (None, "-bar"),
            (Some("blah"), ":"),
            (Some("xml"), ":"),
            (Some("foo"), "bar:baz"),
        ] {
            let opt_attribute = attrs.next();
            verify_true!(opt_attribute.is_some())?;
            let attribute = opt_attribute.unwrap();
            verify_true!(attribute.is_ok())?;
            let attribute = attribute.unwrap();
            match prefix {
                None => verify_false!(attr_prefix(&attribute).is_some())?,
                Some(prefix) => {
                    expect_eq!(attr_prefix(&attribute).unwrap(), prefix.as_bytes())
                }
            }
            expect_eq!(attribute.local_name(), local.as_bytes());
            expect_false!(attribute.local_name_valid);
            expect_eq!(attribute.prefix_valid, true);
        }
        verify_true!(attrs.next().is_none())?;
        Ok(())
    }

    #[gtest]
    fn test_attribute_name_prefix_invalid() -> Result<()> {
        let xml = "<a :-=''/>";
        let mut reader = QuickReader::create(xml).unwrap();

        // <test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Empty)?;
        let mut attrs = event.attrs();
        let prefix = "";
        let local = "-";
        let opt_attribute = attrs.next();
        verify_true!(opt_attribute.is_some())?;
        let attribute = opt_attribute.unwrap();
        verify_true!(attribute.is_ok())?;
        let attribute = attribute.unwrap();
        verify_true!(attr_prefix(&attribute).is_some())?;
        expect_eq!(attr_prefix(&attribute).unwrap(), prefix.as_bytes());
        expect_eq!(attribute.local_name(), local.as_bytes());
        expect_false!(attribute.local_name_valid);
        expect_eq!(attribute.prefix_valid, false);
        verify_true!(attrs.next().is_none())?;
        Ok(())
    }

    /// Reads all events of `xml` and returns the span of each one, including `Eof`.
    fn event_spans(xml: &str, config: ReaderConfig) -> Result<Vec<(EventType, Span)>> {
        let mut reader = QuickReader::create_with_config(xml, config).unwrap();
        let mut spans = Vec::new();
        loop {
            let event = reader.next_event();
            verify_true!(event.is_ok())?;
            let event_type = event.unwrap().event_type;
            spans.push((event_type, reader.last_event_span()));
            if event_type == EventType::Eof {
                return Ok(spans);
            }
        }
    }

    #[gtest]
    fn test_last_event_span() -> Result<()> {
        expect_eq!(
            event_spans("<a x='1'>t&amp;<b/></a>", ReaderConfig::default())?,
            vec![
                (EventType::Start, Span { begin: 0, end: 9 }),
                (EventType::Text, Span { begin: 9, end: 10 }),
                (EventType::GeneralRef, Span { begin: 10, end: 15 }),
                (EventType::Empty, Span { begin: 15, end: 19 }),
                (EventType::End, Span { begin: 19, end: 23 }),
                (EventType::Eof, Span { begin: 23, end: 23 }),
            ]
        );
        Ok(())
    }

    #[gtest]
    fn test_last_event_span_counts_byte_order_mark() -> Result<()> {
        expect_eq!(
            event_spans("\u{FEFF}<a/>", ReaderConfig::default())?,
            vec![
                (EventType::Empty, Span { begin: 3, end: 7 }),
                (EventType::Eof, Span { begin: 7, end: 7 }),
            ]
        );
        Ok(())
    }

    #[gtest]
    fn test_last_error_position() -> Result<()> {
        let long_tag = format!("<a><{}/></a>", "b".repeat(50001));
        for (xml, position) in [
            ("<a>\n<b", 4),
            ("\u{FEFF}<a>\n<b", 7),
            (long_tag.as_str(), 3),
            ("<a>\n&#0;</a>", 4),
            ("<a>\n<b xmlns:xmlns='x'/></a>", 4),
        ] {
            let mut reader = QuickReader::create_with_config(
                xml,
                ReaderConfig { xml_substrings: false, ..Default::default() },
            )
            .unwrap();
            expect_eq!(reader.last_error_position(), 0);
            let error = loop {
                match reader.next_event() {
                    Ok(event) => verify_ne!(event.event_type, EventType::Eof)?,
                    Err(error) => break error,
                }
            };
            expect_eq!(error.code, XmlErrorCode::InvalidArgument);
            expect_eq!(reader.last_error_position(), position, "{xml:?}");
        }
        Ok(())
    }

    #[gtest]
    fn test_smoke() -> Result<()> {
        let xml = "<test b='c'>inner</test>";
        let mut reader = QuickReader::create(xml).unwrap();

        // <test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Start)?;
        expect_eq!(event.local_name, b"test".as_slice());
        expect_true!(event.local_name_valid);
        expect_true!(event.prefix_valid);
        let mut attrs = event.attrs();
        let opt_attribute = attrs.next();
        verify_true!(opt_attribute.is_some())?;
        let attribute = opt_attribute.unwrap();
        verify_true!(attribute.is_ok())?;
        expect_eq!(attribute.unwrap(), expected_attribute(b"b", b"c", true, true));
        let opt_attribute = attrs.next();
        expect_true!(opt_attribute.is_none());

        // inner
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Text)?;
        expect_eq!(event.content().as_slice(), b"inner".as_slice());

        // </test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::End)?;
        expect_eq!(event.local_name, b"test".as_slice());
        expect_true!(event.local_name_valid);
        expect_true!(event.prefix_valid);

        // EOF
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::Eof);

        Ok(())
    }

    #[gtest]
    fn test_entities_in_attributes() -> Result<()> {
        let xml = "<test valid='&lt;+&#60;+&#x3c;' missingsemicolon='blah&lt' unsupported='&userdefined;' bom='\u{FEFF}&lt;&lt;' doublebom='\u{FEFF}\u{FEFF}&amp;'/>";
        let mut reader = QuickReader::create(xml).unwrap();

        // <test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Empty)?;
        expect_eq!(event.local_name, b"test".as_slice());
        let mut attrs = event.attrs();

        for (expected_key, expected_value) in [
            ("valid", "<+<+<"),
            ("missingsemicolon", "blah&lt"),
            ("unsupported", "&userdefined;"),
            ("bom", "\u{FEFF}<<"),
            ("doublebom", "\u{FEFF}\u{FEFF}&"),
        ] {
            let opt_attribute = attrs.next();
            verify_true!(opt_attribute.is_some())?;
            let attribute = opt_attribute.unwrap();
            verify_true!(attribute.is_ok())?;
            let attribute = attribute.unwrap();
            expect_eq!(attribute.key(), expected_key.as_bytes());
            expect_eq!(attribute.value(), expected_value.as_bytes());
        }

        let opt_attribute = attrs.next();
        expect_true!(opt_attribute.is_none());
        Ok(())
    }

    #[gtest]
    fn test_namespace() -> Result<()> {
        let xml = "<some:test other:b='c' xmlns:some='http://some.org' xmlns:other='http://other.com' xmlns='example' xmlns:-='invalid'>inner</some:test>";
        let mut reader = QuickReader::create(xml).unwrap();

        // <some:test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Start)?;
        expect_eq!(event.local_name, b"test".as_slice());
        verify_true!(event.has_prefix)?;
        expect_eq!(event.prefix, b"some".as_slice());
        let attr_pairs: Vec<Result<Attribute, Vec<u8>>> = event.attrs().collect();
        let resolved_tag = reader.resolve_tag(event.qname);
        verify_true!(resolved_tag.is_ok())?;
        let resolved_tag = resolved_tag.unwrap();
        expect_eq!(
            resolved_tag,
            ResolvedName {
                namespace_uri: Vec::<u8>::from(b"http://some.org".as_slice()),
                local_name: Vec::<u8>::from(b"test".as_slice()),
            }
        );

        // Attributes
        let mut attr_iter = attr_pairs.into_iter();
        let Some(attribute) = attr_iter.next() else { return fail!("No attributes found.") };
        verify_true!(attribute.is_ok())?;
        let attribute = attribute.unwrap();
        expect_eq!(attribute.local_name(), b"b".as_slice());
        verify_true!(attr_prefix(&attribute).is_some())?;
        expect_eq!(attr_prefix(&attribute).unwrap(), b"other".as_slice());
        let resolved_attr = reader.resolve_attribute(attribute.key());
        verify_true!(resolved_attr.is_ok())?;
        let resolved_attr = resolved_attr.unwrap();
        expect_eq!(
            resolved_attr,
            ResolvedName {
                namespace_uri: Vec::<u8>::from(b"http://other.com".as_slice()),
                local_name: Vec::<u8>::from(b"b".as_slice()),
            }
        );
        expect_eq!(attribute.value(), b"c".as_slice());
        let Some(attribute) = attr_iter.next() else { return fail!("No attributes found.") };
        verify_true!(attribute.is_ok())?;
        let attribute = attribute.unwrap();
        // The `xmlns:-` attribute's local name is invalid, so it is not part of namespace
        // resolution and thus returned among the other attributes.
        expect_eq!(attribute.local_name(), b"-".as_slice());
        expect_true!(attr_iter.next().is_none());

        // inner
        let event = match reader.next_event() {
            Ok(event) => event,
            Err(err) => {
                return fail!(
                    "Failed to read next event: {}",
                    String::from_utf8_lossy(err.message.as_slice())
                );
            }
        };
        verify_eq!(event.event_type, EventType::Text)?;

        // </some:test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::End)?;
        expect_eq!(event.local_name, b"test".as_slice());
        verify_true!(event.has_prefix)?;
        expect_eq!(event.prefix, b"some".as_slice());
        let resolved_tag = reader.resolve_tag(event.qname);
        verify_true!(resolved_tag.is_ok())?;
        let resolved_tag = resolved_tag.unwrap();
        expect_eq!(
            resolved_tag,
            ResolvedName {
                namespace_uri: Vec::<u8>::from(b"http://some.org".as_slice()),
                local_name: Vec::<u8>::from(b"test".as_slice()),
            }
        );

        Ok(())
    }

    #[gtest]
    fn test_namespace_ignored() -> Result<()> {
        let xml = "<some:test other:b='c' xmlns:some='http://some.org' xmlns:other='http://other.com' xmlns='example' xmlns:-='invalid'>inner</some:test>";
        let mut reader = QuickReader::create_with_config(
            xml,
            ReaderConfig { ignore_namespaces: true, ..Default::default() },
        )
        .unwrap();

        // <some:test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Start)?;
        expect_eq!(event.local_name, b"test".as_slice());
        verify_true!(event.has_prefix)?;
        expect_eq!(event.prefix, b"some".as_slice());
        let attr_pairs: Vec<Result<Attribute, Vec<u8>>> = event.attrs().collect();
        let resolved_tag = reader.resolve_tag(event.qname);
        expect_false!(resolved_tag.is_ok());

        // Attributes
        let mut attr_iter = attr_pairs.into_iter();
        let Some(attribute) = attr_iter.next() else { return fail!("No attributes found.") };
        verify_true!(attribute.is_ok())?;
        let attribute = attribute.unwrap();
        expect_eq!(attribute.local_name(), b"b".as_slice());
        verify_true!(attr_prefix(&attribute).is_some())?;
        expect_eq!(attr_prefix(&attribute).unwrap(), b"other".as_slice());
        let resolved_attr = reader.resolve_attribute(attribute.key());
        expect_false!(resolved_attr.is_ok());
        expect_eq!(attribute.value(), b"c".as_slice());
        for (key, value, prefix_valid, local_name_valid) in [
            (b"xmlns:some".as_slice(), b"http://some.org".as_slice(), true, true),
            (b"xmlns:other", b"http://other.com", true, true),
            (b"xmlns", b"example", true, true),
            (b"xmlns:-", b"invalid", true, false),
        ] {
            let Some(attribute) = attr_iter.next() else {
                return fail!("No more attributes found.");
            };
            verify_true!(attribute.is_ok())?;
            expect_eq!(
                attribute.unwrap(),
                expected_attribute(key, value, local_name_valid, prefix_valid)
            );
        }
        expect_true!(attr_iter.next().is_none());
        Ok(())
    }

    #[gtest]
    fn test_namespace_yield_xmlns_attributes() -> Result<()> {
        let xml = "<some:test other:b='c' xmlns:some='http://some.org' xmlns:other='http://other.com' xmlns='example' xmlns:-='invalid'>inner</some:test>";
        let mut reader = QuickReader::create_with_config(
            xml,
            ReaderConfig { yield_xmlns_attributes: true, ..Default::default() },
        )
        .unwrap();

        // <some:test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Start)?;
        expect_eq!(event.local_name, b"test".as_slice());
        verify_true!(event.has_prefix)?;
        expect_eq!(event.prefix, b"some".as_slice());
        let attr_pairs: Vec<Result<Attribute, Vec<u8>>> = event.attrs().collect();
        let resolved_tag = reader.resolve_tag(event.qname);
        verify_true!(resolved_tag.is_ok())?;
        let resolved_tag = resolved_tag.unwrap();
        expect_eq!(
            resolved_tag,
            ResolvedName {
                namespace_uri: Vec::<u8>::from(b"http://some.org".as_slice()),
                local_name: Vec::<u8>::from(b"test".as_slice()),
            }
        );

        // Attributes
        let mut attr_iter = attr_pairs.into_iter();
        let Some(attribute) = attr_iter.next() else { return fail!("No attributes found.") };
        verify_true!(attribute.is_ok())?;
        let attribute = attribute.unwrap();
        expect_eq!(attribute.local_name(), b"b".as_slice());
        verify_true!(attr_prefix(&attribute).is_some())?;
        expect_eq!(attr_prefix(&attribute).unwrap(), b"other".as_slice());
        let resolved_attr = reader.resolve_attribute(attribute.key());
        verify_true!(resolved_attr.is_ok())?;
        let resolved_attr = resolved_attr.unwrap();
        expect_eq!(
            resolved_attr,
            ResolvedName {
                namespace_uri: Vec::<u8>::from(b"http://other.com".as_slice()),
                local_name: Vec::<u8>::from(b"b".as_slice()),
            }
        );
        expect_eq!(attribute.value(), b"c".as_slice());
        for (key, value, prefix_valid, local_name_valid) in [
            (b"xmlns:some".as_slice(), b"http://some.org".as_slice(), true, true),
            (b"xmlns:other", b"http://other.com", true, true),
            (b"xmlns", b"example", true, true),
            (b"xmlns:-", b"invalid", true, false),
        ] {
            let Some(attribute) = attr_iter.next() else {
                return fail!("No more attributes found.");
            };
            verify_true!(attribute.is_ok())?;
            expect_eq!(
                attribute.unwrap(),
                expected_attribute(key, value, local_name_valid, prefix_valid)
            );
        }
        expect_true!(attr_iter.next().is_none());

        // inner
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Text)?;

        // </some:test>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::End)?;
        expect_eq!(event.local_name, b"test".as_slice());
        verify_true!(event.has_prefix)?;
        expect_eq!(event.prefix, b"some".as_slice());
        let resolved_tag = reader.resolve_tag(event.qname);
        verify_true!(resolved_tag.is_ok())?;
        let resolved_tag = resolved_tag.unwrap();
        expect_eq!(
            resolved_tag,
            ResolvedName {
                namespace_uri: Vec::<u8>::from(b"http://some.org".as_slice()),
                local_name: Vec::<u8>::from(b"test".as_slice()),
            }
        );
        Ok(())
    }

    #[gtest]
    fn test_range() -> Result<()> {
        for (prefix, offset) in [("", 0), ("\u{FEFF}", 3)] {
            let xml =
                format!("{prefix}<outer><middle><inner>X</inner></middle><empty/><a>A</a></outer>");
            let mut reader =
                QuickReader::create_with_config(&xml, ReaderConfig::default()).unwrap();

            // <outer>
            let event = reader.next_event();
            verify_true!(event.is_ok())?;
            let event = event.unwrap();
            expect_eq!(event.event_type, EventType::Start);
            expect_eq!(event.local_name, b"outer".as_slice());
            verify_true!(event.has_substrings)?;
            expect_eq!(
                (
                    event.subtree_outer_begin,
                    event.subtree_inner_begin,
                    event.subtree_inner_end,
                    event.subtree_outer_end,
                ),
                (offset, 7 + offset, 56 + offset, 64 + offset)
            );
            expect_eq!(
                &xml[event.subtree_outer_begin..event.subtree_outer_end],
                "<outer><middle><inner>X</inner></middle><empty/><a>A</a></outer>"
            );
            expect_eq!(
                &xml[event.subtree_inner_begin..event.subtree_inner_end],
                "<middle><inner>X</inner></middle><empty/><a>A</a>"
            );

            // <middle>
            let event = reader.next_event();
            verify_true!(event.is_ok())?;
            let event = event.unwrap();
            expect_eq!(event.event_type, EventType::Start);
            expect_eq!(event.local_name, b"middle".as_slice());
            verify_true!(event.has_substrings)?;
            expect_eq!(
                (
                    event.subtree_outer_begin,
                    event.subtree_inner_begin,
                    event.subtree_inner_end,
                    event.subtree_outer_end,
                ),
                (7 + offset, 15 + offset, 31 + offset, 40 + offset)
            );
            expect_eq!(
                &xml[event.subtree_outer_begin..event.subtree_outer_end],
                "<middle><inner>X</inner></middle>"
            );
            expect_eq!(
                &xml[event.subtree_inner_begin..event.subtree_inner_end],
                "<inner>X</inner>"
            );

            // <inner>
            let event = reader.next_event();
            verify_true!(event.is_ok())?;
            let event = event.unwrap();
            expect_eq!(event.event_type, EventType::Start);
            expect_eq!(event.local_name, b"inner".as_slice());
            verify_true!(event.has_substrings)?;
            expect_eq!(
                (
                    event.subtree_outer_begin,
                    event.subtree_inner_begin,
                    event.subtree_inner_end,
                    event.subtree_outer_end,
                ),
                (15 + offset, 22 + offset, 23 + offset, 31 + offset)
            );
            expect_eq!(
                &xml[event.subtree_outer_begin..event.subtree_outer_end],
                "<inner>X</inner>"
            );
            expect_eq!(&xml[event.subtree_inner_begin..event.subtree_inner_end], "X");

            // X
            let event = reader.next_event();
            verify_true!(event.is_ok())?;
            let event = event.unwrap();
            expect_eq!(event.event_type, EventType::Text);
            expect_eq!(event.content().as_slice(), b"X".as_slice());

            // </inner></middle>
            let names: &[&[u8]] = &[b"inner", b"middle"];
            for &name in names {
                let event = reader.next_event();
                verify_true!(event.is_ok())?;
                let event = event.unwrap();
                expect_eq!(event.event_type, EventType::End);
                expect_eq!(event.local_name, name);
            }

            // <empty/>
            let event = reader.next_event();
            verify_true!(event.is_ok())?;
            let event = event.unwrap();
            expect_eq!(event.event_type, EventType::Empty);
            expect_eq!(event.local_name, b"empty".as_slice());
            verify_true!(event.has_substrings)?;
            expect_eq!(
                (
                    event.subtree_outer_begin,
                    event.subtree_inner_begin,
                    event.subtree_inner_end,
                    event.subtree_outer_end,
                ),
                (40 + offset, 48 + offset, 48 + offset, 48 + offset)
            );
            expect_eq!(&xml[event.subtree_outer_begin..event.subtree_outer_end], "<empty/>");
            expect_eq!(&xml[event.subtree_inner_begin..event.subtree_inner_end], "");

            // <a>
            let event = reader.next_event();
            verify_true!(event.is_ok())?;
            let event = event.unwrap();
            expect_eq!(event.event_type, EventType::Start);
            expect_eq!(event.local_name, b"a".as_slice());
            verify_true!(event.has_substrings)?;
            expect_eq!(
                (
                    event.subtree_outer_begin,
                    event.subtree_inner_begin,
                    event.subtree_inner_end,
                    event.subtree_outer_end,
                ),
                (48 + offset, 51 + offset, 52 + offset, 56 + offset)
            );
            expect_eq!(&xml[event.subtree_outer_begin..event.subtree_outer_end], "<a>A</a>");
            expect_eq!(&xml[event.subtree_inner_begin..event.subtree_inner_end], "A");

            // A
            let event = reader.next_event();
            verify_true!(event.is_ok())?;
            let event = event.unwrap();
            expect_eq!(event.event_type, EventType::Text);
            expect_eq!(event.content().as_slice(), b"A".as_slice());

            // </a>
            let event = reader.next_event();
            verify_true!(event.is_ok())?;
            let event = event.unwrap();
            expect_eq!(event.event_type, EventType::End);
            expect_eq!(event.local_name, b"a".as_slice());
        }

        Ok(())
    }

    #[gtest]
    fn test_range_off() -> Result<()> {
        let xml = "<outer><middle><inner>X</inner></middle><empty/></outer>";
        let mut reader = QuickReader::create_with_config(
            xml,
            ReaderConfig { xml_substrings: false, ..Default::default() },
        )
        .unwrap();

        // <outer>
        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::Start);
        expect_eq!(event.local_name, b"outer".as_slice());
        expect_false!(event.has_substrings);
        Ok(())
    }

    #[gtest]
    fn test_range_invalid() -> Result<()> {
        let xml = "<a>";
        let mut reader = QuickReader::create(xml).unwrap();

        let event = reader.next_event();
        expect_true!(event.is_err());
        expect_eq!(reader.last_error_position(), 0);
        Ok(())
    }

    #[gtest]
    fn test_range_counts_byte_order_mark_and_utf8() -> Result<()> {
        let xml = "\u{FEFF}<é>x</é>";
        let mut reader = QuickReader::create(xml).unwrap();

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        verify_eq!(event.event_type, EventType::Start)?;
        verify_true!(event.has_substrings)?;
        expect_eq!(&xml[event.subtree_outer_begin..event.subtree_outer_end], "<é>x</é>");
        expect_eq!(&xml[event.subtree_inner_begin..event.subtree_inner_end], "x");
        Ok(())
    }

    #[gtest]
    fn test_attributes_create_invalid_offset_fails_closed() -> Result<()> {
        // Byte offset 2 lands inside the 2-byte UTF-8 sequence of 'ů' in "dům".
        let mut mid_utf8 = Attributes::create("dům a='1'", 2, true, false);
        let first = mid_utf8.next_attribute();
        expect_true!(first.is_err());
        let second = mid_utf8.next_attribute();
        verify_true!(second.is_ok())?;
        expect_true!(second.unwrap().is_none());

        // Out-of-bounds offset also fails closed without panicking.
        let mut oob = Attributes::create("a b='1'", 999, true, false);
        expect_true!(oob.next_attribute().is_err());
        let oob_eof = oob.next_attribute();
        verify_true!(oob_eof.is_ok())?;
        expect_true!(oob_eof.unwrap().is_none());
        Ok(())
    }

    #[gtest]
    fn test_range_with_utf8_bom_empty_tag() -> Result<()> {
        let xml = "\u{FEFF}<a/>";
        let mut reader = QuickReader::create(xml).unwrap();

        let event = reader.next_event().unwrap();
        verify_eq!(event.event_type, EventType::Empty)?;
        verify_true!(event.has_substrings)?;
        expect_eq!(
            (
                event.subtree_outer_begin,
                event.subtree_inner_begin,
                event.subtree_inner_end,
                event.subtree_outer_end,
            ),
            (3, 7, 7, 7)
        );
        expect_eq!(&xml[event.subtree_outer_begin..event.subtree_outer_end], "<a/>");
        expect_eq!(&xml[event.subtree_inner_begin..event.subtree_inner_end], "");
        Ok(())
    }

    #[gtest]
    fn test_range_with_utf8_bom_multibyte_utf8() -> Result<()> {
        let xml = "\u{FEFF}<é attr='café'>Ω</é>";
        let mut reader = QuickReader::create(xml).unwrap();

        let event = reader.next_event().unwrap();
        verify_eq!(event.event_type, EventType::Start)?;
        verify_true!(event.has_substrings)?;
        expect_eq!(
            (
                event.subtree_outer_begin,
                event.subtree_inner_begin,
                event.subtree_inner_end,
                event.subtree_outer_end,
            ),
            (3, 20, 22, 27)
        );
        expect_eq!(
            &xml[event.subtree_outer_begin..event.subtree_outer_end],
            "<é attr='café'>Ω</é>"
        );
        expect_eq!(&xml[event.subtree_inner_begin..event.subtree_inner_end], "Ω");
        Ok(())
    }

    #[gtest]
    fn test_range_with_utf8_bom_leading_prolog() -> Result<()> {
        let xml = "\u{FEFF}<?xml version='1.0'?><!-- c --> <a/>";
        let mut reader = QuickReader::create(xml).unwrap();

        verify_eq!(reader.next_event().unwrap().event_type, EventType::Decl)?;
        verify_eq!(reader.next_event().unwrap().event_type, EventType::Comment)?;
        verify_eq!(reader.next_event().unwrap().event_type, EventType::Text)?;

        let event = reader.next_event().unwrap();
        verify_eq!(event.event_type, EventType::Empty)?;
        verify_true!(event.has_substrings)?;
        expect_eq!(
            (
                event.subtree_outer_begin,
                event.subtree_inner_begin,
                event.subtree_inner_end,
                event.subtree_outer_end,
            ),
            (35, 39, 39, 39)
        );
        expect_eq!(&xml[event.subtree_outer_begin..event.subtree_outer_end], "<a/>");
        expect_eq!(&xml[event.subtree_inner_begin..event.subtree_inner_end], "");
        Ok(())
    }

    #[gtest]
    fn test_range_with_double_utf8_bom() -> Result<()> {
        let xml = "\u{FEFF}\u{FEFF}<a>x</a>";
        let mut reader = QuickReader::create(xml).unwrap();

        let text = reader.next_event().unwrap();
        verify_eq!(text.event_type, EventType::Text)?;
        expect_eq!(text.content().as_slice(), "\u{FEFF}".as_bytes());

        let event = reader.next_event().unwrap();
        verify_eq!(event.event_type, EventType::Start)?;
        verify_true!(event.has_substrings)?;
        expect_eq!(
            (
                event.subtree_outer_begin,
                event.subtree_inner_begin,
                event.subtree_inner_end,
                event.subtree_outer_end,
            ),
            (6, 9, 10, 14)
        );
        expect_eq!(&xml[event.subtree_outer_begin..event.subtree_outer_end], "<a>x</a>");
        expect_eq!(&xml[event.subtree_inner_begin..event.subtree_inner_end], "x");
        Ok(())
    }

    #[gtest]
    fn test_range_with_utf8_bom_expand_empty_elements() -> Result<()> {
        let xml = "\u{FEFF}<a/>";
        let mut reader = QuickReader::create_with_config(
            xml,
            ReaderConfig { expand_empty_elements: true, ..Default::default() },
        )
        .unwrap();

        let event = reader.next_event().unwrap();
        verify_eq!(event.event_type, EventType::Start)?;
        verify_true!(event.has_substrings)?;
        expect_eq!(
            (
                event.subtree_outer_begin,
                event.subtree_inner_begin,
                event.subtree_inner_end,
                event.subtree_outer_end,
            ),
            (3, 7, 7, 7)
        );
        expect_eq!(&xml[event.subtree_outer_begin..event.subtree_outer_end], "<a/>");
        expect_eq!(&xml[event.subtree_inner_begin..event.subtree_inner_end], "");

        verify_eq!(reader.next_event().unwrap().event_type, EventType::End)?;
        verify_eq!(reader.next_event().unwrap().event_type, EventType::Eof)?;
        Ok(())
    }

    #[gtest]
    fn test_content() -> Result<()> {
        let xml = "<?xml version = '1.0' ?><a><![CDATA[ CDATA section ]]>text\r\ntext\rthree<?processing instruction >:-<~ ?><!-- comment -->&myentity;</a>";
        let mut reader = QuickReader::create(xml).unwrap();

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::Decl);
        expect_eq!(event.content().as_slice(), b"xml version = '1.0' ".as_slice());

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::Start);

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::CData);
        expect_eq!(event.content().as_slice(), b" CDATA section ".as_slice());

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::Text);
        expect_eq!(event.content().as_slice(), b"text\ntext\nthree".as_slice());

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::PI);
        expect_eq!(event.content().as_slice(), b"processing instruction >:-<~ ".as_slice());

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::Comment);
        expect_eq!(event.content().as_slice(), b" comment ".as_slice());

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::GeneralRef);
        expect_eq!(event.content().as_slice(), b"myentity".as_slice());

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::End);

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::Eof);

        Ok(())
    }

    #[gtest]
    fn test_expanded() -> Result<()> {
        let xml = "<root>&amp;&unsupported;&#60;&#x3c;</root>";
        let mut reader = QuickReader::create(xml).unwrap();

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::Start);
        expect_eq!(event.expanded_entity().len(), 0);

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::GeneralRef);
        expect_eq!(event.expanded_entity(), b"&".as_slice());

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::GeneralRef);
        expect_eq!(event.expanded_entity().len(), 0);

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::GeneralRef);
        expect_eq!(event.expanded_entity(), b"<".as_slice());

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::GeneralRef);
        expect_eq!(event.expanded_entity(), b"<".as_slice());
        Ok(())
    }

    #[gtest]
    fn test_get_encoding() {
        let xml_with_utf8 =
            b"<?xml version=\"1.0\" encoding=\"UTF-8\"?><data><item>Hello</item></data>";
        expect_eq!(get_xml_encoding(xml_with_utf8), Some(b"UTF-8".into()));
        let xml_with_iso = b"<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><doc/>";
        expect_eq!(get_xml_encoding(xml_with_iso), Some(b"ISO-8859-1".into()));
        let xml_no_encoding = b"<?xml version=\"1.0\"?><root/>";
        expect_eq!(get_xml_encoding(xml_no_encoding), None);
        let xml_no_decl = b"<my_document><content>Some text</content></my_document>";
        expect_eq!(get_xml_encoding(xml_no_decl), None);
        let xml_invalid_decl_valid = b"<?xml version=\"1.0\" encoding=\"UTF-8\"?><root";
        expect_eq!(get_xml_encoding(xml_invalid_decl_valid), Some(b"UTF-8".into()));
        let xml_decl_invalid = b"<?xml version=\"1.0\" encoding=\"UTF-8\"";
        expect_eq!(get_xml_encoding(xml_decl_invalid), None);
        let xml_with_non_ascii_byte = b"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\xC0<root/>";
        // Note: The string is not valid UTF-8, but the task is to extract the encoding, not to
        // validate the string.
        expect_eq!(get_xml_encoding(xml_with_non_ascii_byte), Some(b"UTF-8".into()));
    }

    #[gtest]
    fn test_invalid_comment() -> Result<()> {
        // The below comment is invalid, because it contains two hyphens. That's
        // disallowed in XML: https://www.w3.org/TR/REC-xml/#sec-comments.
        let xml = "<a><!----blahblah...--></a>";
        let mut reader = QuickReader::create(xml).unwrap();

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::Start);

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::Comment);
        // However, quick-xml does not care and just tries its best to get the content.
        expect_eq!(event.content().as_slice(), b"--blahblah...".as_slice());

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        let event = event.unwrap();
        expect_eq!(event.event_type, EventType::End);

        let event = reader.next_event();
        verify_true!(event.is_ok())?;
        expect_eq!(event.unwrap().event_type, EventType::Eof);
        Ok(())
    }

    #[gtest]
    fn test_long_empty_tag() -> Result<()> {
        let long_name = "a".repeat(50001);
        let xml = format!("<{}/>", long_name);
        let mut reader = QuickReader::create(&xml).unwrap();
        let event = reader.next_event();
        expect_true!(event.is_err());
        Ok(())
    }

    #[gtest]
    fn test_long_start_tag() -> Result<()> {
        let long_name = "a".repeat(50001);
        let xml = format!("<{}>content", long_name);
        let mut reader = QuickReader::create(&xml).unwrap();
        let event = reader.next_event();
        expect_true!(event.is_err());
        Ok(())
    }

    #[gtest]
    fn test_long_end_tag() -> Result<()> {
        let long_name = "a".repeat(50001);
        let xml = format!("<{long_name}>content</{long_name}>");
        let mut reader = QuickReader::create_with_config(
            &xml,
            ReaderConfig { xml_substrings: false, ..Default::default() },
        )
        .unwrap();
        let _ = reader.next_event(); // Start <...>
        let _ = reader.next_event(); // Text
        let event = reader.next_event(); // End </...>
        expect_true!(event.is_err());
        expect_eq!(reader.last_error_position(), 50010);
        Ok(())
    }

    #[gtest]
    fn test_illegal_char_ref_rejected() -> Result<()> {
        for xml in [
            "<a>&#0;</a>",
            "<a>&#x0;</a>",
            "<a>&#1;</a>",
            "<a>&#x1F;</a>",
            "<a>&#xFFFE;</a>",
            "<a>&#xFFFF;</a>",
        ] {
            let mut reader = QuickReader::create(xml).unwrap();
            verify_true!(reader.next_event().is_ok())?; // <a>
            expect_true!(reader.next_event().is_err()); // illegal char ref
        }

        for xml in [
            "<a href=\"https://good.example/&#0;@evil.example\"/>",
            "<a xmlns=\"&#0;\"/>",
            "<p:a xmlns:p=\"https://good.example/&#0;@evil.example\"/>",
            "<a x=\"&#x0;\"/>",
            "<a x=\"&#1;\"/>",
            "<a x=\"&#x1F;\"/>",
            "<a x=\"&#xD800;\"/>",
            "<a x=\"&#xFFFE;\"/>",
            "<a x=\"&#xFFFF;\"/>",
            "<a x=\"&#;\"/>",
            "<a x=\"&#x;\"/>",
            "<a x=\"&;\"/>",
            "<a x=\"<\"/>",
            "<yvy r='\u{FEFF}<<'/>",
        ] {
            let mut reader = QuickReader::create(xml).unwrap();
            let event = reader.next_event().unwrap();
            let mut attrs = event.attrs();
            let attr = attrs.next();
            verify_true!(attr.is_some())?;
            expect_true!(attr.unwrap().is_err());
        }
        Ok(())
    }

    #[gtest]
    fn test_raw_illegal_xml_chars_rejected() {
        let configs = [
            ReaderConfig::default(),
            ReaderConfig {
                ignore_namespaces: true,
                expand_empty_elements: true,
                ..Default::default()
            },
        ];
        for xml in [
            "<a\x00b/>",
            "<a x=\"1\x002\"/>",
            "<a x\x00y=\"1\"/>",
            "<p:a xmlns:p=\"http://good.example/\x00@evil.example\"/>",
            "<a>t\x00u</a>",
            "<a>t\x01u</a>",
            "<a><![CDATA[t\x00u]]></a>",
            "<a><!--\x00--></a>",
            "<!DOCTYPE a [\x00]><a/>",
            "<?xml version=\"1.0\" \x00?><a/>",
            "<a><?pi \x00?></a>",
            "<a>\u{FFFE}</a>",
            "<a>\u{FFFF}</a>",
            "<a>&x\x00y;</a>",
            "<a>&x\x01y;</a>",
            "<a>&x\u{FFFE}y;</a>",
            "<a>&x\u{FFFF}y;</a>",
            "<a>&\u{FFFE};</a>",
            "<a>&\u{FFFF};</a>",
        ] {
            expect_true!(QuickReader::create(xml).is_err());
            for config in configs {
                expect_true!(QuickReader::create_with_config(xml, config).is_err());
            }
        }
    }

    #[gtest]
    fn test_is_all_xml_chars_matches_xmlparser() {
        expect_true!(is_all_xml_chars(""));
        let mut buf = String::with_capacity(24);
        for ch in '\0'..=char::MAX {
            let expected = ch.is_xml_char();
            buf.clear();
            buf.push(ch);
            expect_eq!(is_all_xml_chars(&buf), expected, "standalone U+{:04X}", ch as u32);
            buf.clear();
            buf.push_str("ascii_");
            buf.push(ch);
            buf.push_str("_tail");
            expect_eq!(is_all_xml_chars(&buf), expected, "surrounded U+{:04X}", ch as u32);
        }
        // Valid 2-, 3- (including 0xEF-lead), and 4-byte UTF-8 chars followed by illegal chars.
        for valid_ch in ['\u{00E9}', '\u{20AC}', '\u{FEFF}', '\u{FFFD}', '\u{1F600}'] {
            for illegal_ch in ['\x00', '\x0B', '\x1F', '\u{FFFE}', '\u{FFFF}'] {
                buf.clear();
                buf.push_str("ascii_");
                buf.push(valid_ch);
                buf.push(illegal_ch);
                expect_false!(
                    is_all_xml_chars(&buf),
                    "valid U+{:04X} followed by illegal U+{:04X}",
                    valid_ch as u32,
                    illegal_ch as u32
                );
            }
        }
        // Check 32-byte chunk boundaries with valid/illegal 0xEF-lead 3-byte sequences.
        for prefix_len in 29..=34 {
            for ch in ['\x00', '\t', '\n', '\r', '\u{FEFF}', '\u{FFFD}', '\u{FFFE}', '\u{FFFF}'] {
                buf.clear();
                for _ in 0..prefix_len {
                    buf.push('a');
                }
                buf.push(ch);
                buf.push_str("_tail");
                expect_eq!(
                    is_all_xml_chars(&buf),
                    ch.is_xml_char(),
                    "chunk boundary prefix_len={} U+{:04X}",
                    prefix_len,
                    ch as u32
                );
            }
        }
    }
}
