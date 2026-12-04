//! Zero-allocation XML prolog and DOCTYPE pre-scanner that rejects DTD `<!ENTITY>` declarations.

use std::fmt;
use xml::common::is_whitespace_char;

/// Error returned by [`reject_entity_declarations`] when a forbidden DTD construct is found.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EntityDeclarationError {
    /// A `<!ENTITY ...>` declaration was encountered in the DOCTYPE internal subset.
    EntityDeclarationNotAllowed,
    /// A bare quoted string literal appeared directly inside the DOCTYPE internal subset.
    ///
    /// Bare string literals in an internal subset are invalid W3C XML 1.0, but `xml` v1
    /// permissively discards them while still running its lexer across their contents. Failing
    /// closed avoids emulating `xml` v1's private lexer transitions across invalid DTD strings.
    UnexpectedQuoteInInternalSubset,
}

impl fmt::Display for EntityDeclarationError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::EntityDeclarationNotAllowed => {
                f.write_str("XML entity declarations are not allowed")
            }
            Self::UnexpectedQuoteInInternalSubset => {
                f.write_str("Unexpected quote in DOCTYPE internal subset")
            }
        }
    }
}

impl std::error::Error for EntityDeclarationError {}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum PrologEncoding {
    Bytes,
    Utf16Be,
    Utf16Le,
}

/// Zero-allocation character decoder mirroring `xml::util::CharReader`'s BOM sniffing
/// and decoding behavior for prolog and DOCTYPE scanning.
struct PrologCharDecoder<'a> {
    data: &'a [u8],
    pos: usize,
    encoding: PrologEncoding,
}

impl<'a> PrologCharDecoder<'a> {
    fn new(data: &'a [u8]) -> Self {
        let (encoding, pos) = if data.starts_with(&[0xFE, 0xFF]) {
            (PrologEncoding::Utf16Be, 2)
        } else if data.starts_with(&[0xFF, 0xFE]) {
            (PrologEncoding::Utf16Le, 2)
        } else if data.starts_with(&[0xEF, 0xBB, 0xBF]) {
            (PrologEncoding::Bytes, 3)
        } else {
            (PrologEncoding::Bytes, 0)
        };
        Self { data, pos, encoding }
    }

    fn next_char(&mut self) -> Option<char> {
        match self.encoding {
            PrologEncoding::Bytes => {
                let &b = self.data.get(self.pos)?;
                self.pos += 1;
                Some(char::from(b))
            }
            PrologEncoding::Utf16Be | PrologEncoding::Utf16Le => self.next_utf16_char(),
        }
    }

    fn next_utf16_unit(&mut self) -> Option<u16> {
        let bytes: [u8; 2] = self.data.get(self.pos..self.pos + 2)?.try_into().ok()?;
        self.pos += 2;
        Some(match self.encoding {
            PrologEncoding::Utf16Be => u16::from_be_bytes(bytes),
            PrologEncoding::Utf16Le => u16::from_le_bytes(bytes),
            PrologEncoding::Bytes => unreachable!(),
        })
    }

    fn next_utf16_char(&mut self) -> Option<char> {
        let u1 = self.next_utf16_unit()?;
        match u1 {
            0xD800..=0xDBFF => {
                let u2 = self.next_utf16_unit()?;
                char::decode_utf16([u1, u2]).next()?.ok()
            }
            0xDC00..=0xDFFF => None,
            _ => char::from_u32(u32::from(u1)),
        }
    }
}

fn skip_pi(decoder: &mut PrologCharDecoder<'_>) -> bool {
    let mut saw_question = false;
    while let Some(c) = decoder.next_char() {
        if saw_question && c == '>' {
            return true;
        }
        saw_question = c == '?';
    }
    false
}

fn skip_comment(decoder: &mut PrologCharDecoder<'_>) -> bool {
    let mut dashes: u8 = 0;
    while let Some(c) = decoder.next_char() {
        match (dashes, c) {
            (0, '-') => dashes = 1,
            (1, '-') => dashes = 2,
            (2, '>') => return true,
            (2, _) => return false,
            _ => dashes = 0,
        }
    }
    false
}

fn match_exact(decoder: &mut PrologCharDecoder<'_>, expected: &str) -> bool {
    expected.chars().all(|want| decoder.next_char() == Some(want))
}

/// Skips a `SYSTEM` or `PUBLIC` quoted literal outside `[...]`.
///
/// In `xml` v1 (`State::InsideDoctype`), `<`, `>`, and `&` inside a `SystemLiteral` or
/// `PubId` always produce syntax errors, while `;` is allowed in `PubId`.
fn skip_outside_quote(decoder: &mut PrologCharDecoder<'_>, quote: char) -> bool {
    while let Some(c) = decoder.next_char() {
        if c == quote {
            return true;
        }
        if matches!(c, '<' | '>' | '&') {
            return false;
        }
    }
    false
}

/// Scans a `<!...>` markup declaration inside the DOCTYPE internal subset after `<!` and
/// its initial `'E' | 'A' | 'N'` character.
///
/// Returns `Ok(true)` when a non-entity declaration (`ELEMENT`, `ATTLIST`, `NOTATION`) ends
/// cleanly at `>`, `Ok(false)` on malformed syntax that `xml` v1 will reject, or `Err` on
/// `<!ENTITY`.
fn scan_markup_declaration(
    decoder: &mut PrologCharDecoder<'_>,
    first: char,
) -> Result<bool, EntityDeclarationError> {
    let mut buf = [0u8; 8];
    buf[0] = first as u8;
    let mut len = 1;

    loop {
        let Some(c) = decoder.next_char() else {
            return Ok(false);
        };
        match c {
            'A'..='Z' => {
                if len >= buf.len() {
                    return Ok(false);
                }
                buf[len] = c as u8;
                len += 1;
            }
            c if is_whitespace_char(c) => match &buf[..len] {
                b"ENTITY" => return Err(EntityDeclarationError::EntityDeclarationNotAllowed),
                b"ELEMENT" | b"ATTLIST" | b"NOTATION" => break,
                _ => return Ok(false),
            },
            _ => return Ok(false),
        }
    }

    // Mirror `xml` v1's `InsideMarkupDeclaration` / `InsideMarkupDeclarationQuotedString`.
    let mut quote: Option<char> = None;
    while let Some(c) = decoder.next_char() {
        match quote {
            Some(q) => {
                if c == q {
                    quote = None;
                }
            }
            None => match c {
                '>' => return Ok(true),
                '<' => return Ok(false),
                '"' | '\'' => quote = Some(c),
                _ => {}
            },
        }
    }
    Ok(false)
}

fn scan_internal_subset(
    decoder: &mut PrologCharDecoder<'_>,
) -> Result<bool, EntityDeclarationError> {
    while let Some(c) = decoder.next_char() {
        match c {
            ']' => return Ok(true),
            c if is_whitespace_char(c) => {}
            '"' | '\'' => return Err(EntityDeclarationError::UnexpectedQuoteInInternalSubset),
            '<' => match decoder.next_char() {
                Some('?') => {
                    if !skip_pi(decoder) {
                        return Ok(false);
                    }
                }
                Some('!') => match decoder.next_char() {
                    Some('-') => {
                        if decoder.next_char() != Some('-') || !skip_comment(decoder) {
                            return Ok(false);
                        }
                    }
                    Some(first @ ('E' | 'A' | 'N')) => {
                        if !scan_markup_declaration(decoder, first)? {
                            return Ok(false);
                        }
                    }
                    _ => return Ok(false),
                },
                _ => return Ok(false),
            },
            _ => return Ok(false),
        }
    }
    Ok(false)
}

fn scan_doctype_for_entity(
    decoder: &mut PrologCharDecoder<'_>,
) -> Result<(), EntityDeclarationError> {
    while let Some(c) = decoder.next_char() {
        match c {
            '>' => return Ok(()),
            '[' => {
                if !scan_internal_subset(decoder)? {
                    return Ok(());
                }
            }
            '"' | '\'' => {
                if !skip_outside_quote(decoder, c) {
                    return Ok(());
                }
            }
            '<' | '&' | ';' => return Ok(()),
            _ => {}
        }
    }
    Ok(())
}

/// Scans the XML prolog and any `<!DOCTYPE>` internal subset before invoking `xml` v1,
/// rejecting all `<!ENTITY ...>` declarations (and invalid bare quotes inside the internal
/// subset) while continuing to allow entity-free `<!DOCTYPE>` declarations, predefined XML
/// entities, and numeric character references.
pub fn reject_entity_declarations(data: &[u8]) -> Result<(), EntityDeclarationError> {
    let mut decoder = PrologCharDecoder::new(data);

    loop {
        let Some(c) = decoder.next_char() else {
            return Ok(());
        };
        if is_whitespace_char(c) {
            continue;
        }
        if c != '<' {
            return Ok(());
        }
        match decoder.next_char() {
            Some('?') => {
                if !skip_pi(&mut decoder) {
                    return Ok(());
                }
            }
            Some('!') => match decoder.next_char() {
                Some('-') => {
                    if decoder.next_char() != Some('-') || !skip_comment(&mut decoder) {
                        return Ok(());
                    }
                }
                Some('D') => {
                    if !match_exact(&mut decoder, "OCTYPE") {
                        return Ok(());
                    }
                    return scan_doctype_for_entity(&mut decoder);
                }
                _ => return Ok(()),
            },
            _ => return Ok(()),
        }
    }
}
