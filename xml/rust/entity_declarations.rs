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

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;

    fn encode_utf16le_with_bom(xml: &str) -> Vec<u8> {
        let mut bytes = vec![0xFF, 0xFE];
        for unit in xml.encode_utf16() {
            bytes.extend_from_slice(&unit.to_le_bytes());
        }
        bytes
    }

    fn encode_utf16be_with_bom(xml: &str) -> Vec<u8> {
        let mut bytes = vec![0xFE, 0xFF];
        for unit in xml.encode_utf16() {
            bytes.extend_from_slice(&unit.to_be_bytes());
        }
        bytes
    }

    macro_rules! parameterized_scanner_tests {
        ($($name:ident: ($xml:expr, $expected:expr),)*) => {
            $(
                #[gtest]
                fn $name() {
                    let xml = $xml;
                    expect_eq!(reject_entity_declarations(xml.as_ref()), $expected);
                }
            )*
        };
    }

    parameterized_scanner_tests! {
        // Rejected <!ENTITY> declarations across encodings and DTD structures.
        test_rejects_simple_internal_entity: (
            b"<!DOCTYPE r [<!ENTITY e \"hello\">]><r>&e;</r>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_external_system_entity: (
            b"<!DOCTYPE r [<!ENTITY e SYSTEM \"file:///etc/passwd\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_external_public_entity: (
            b"<!DOCTYPE r [<!ENTITY e PUBLIC \"-//id//\" \"http://example.com\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_parameter_entity: (
            b"<!DOCTYPE r [<!ENTITY % pe \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_utf8_bom_entity: (
            b"\xEF\xBB\xBF<!DOCTYPE r [<!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_utf16le_bom_entity: (
            encode_utf16le_with_bom("<!DOCTYPE r [<!ENTITY e \"x\">]><r/>"),
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_utf16be_bom_entity: (
            encode_utf16be_with_bom("<!DOCTYPE r [<!ENTITY e \"x\">]><r/>"),
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_utf16le_surrogate_comment_before_entity: (
            encode_utf16le_with_bom("<!-- \u{1F600} --><!DOCTYPE r [<!ENTITY e \"x\">]><r/>"),
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_latin1_non_utf8_prolog_comment_entity: (
            b"<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><!-- caf\xE9 --><!DOCTYPE r [<!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_doctype_without_space_after_keyword: (
            b"<!DOCTYPEroot [<!ENTITY e \"x\">]><root/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_doctype_repeated_internal_subsets: (
            b"<!DOCTYPE r [][<!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_doctype_system_literal_with_bracket: (
            b"<!DOCTYPE r SYSTEM \"a[b\" [<!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_doctype_public_with_semicolon_and_mixed_quotes: (
            b"<!DOCTYPE r PUBLIC \"a;'b\" 'c\"[d' [<!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_doctype_attlist_quoted_gt_double_before_entity: (
            b"<!DOCTYPE r [<!ATTLIST r a CDATA \">'\"> <!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_doctype_attlist_quoted_gt_single_before_entity: (
            b"<!DOCTYPE r [<!ATTLIST r a CDATA '>\"'> <!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_doctype_element_and_notation_before_entity: (
            b"<!DOCTYPE r [<!ELEMENT r EMPTY><!NOTATION n SYSTEM \"x\"><!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_doctype_tab_after_entity_keyword: (
            b"<!DOCTYPE r [<!ENTITY\te \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_doctype_pi_containing_gt_and_double_question_before_entity: (
            b"<!DOCTYPE r [ <?pi > ??> <!ENTITY e \"x\"> ]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_doctype_comment_with_single_dash_before_entity: (
            b"<!DOCTYPE r [ <!-- - --> <!ENTITY e \"x\"> ]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),
        test_rejects_prolog_pi_with_double_question_and_comment_with_dash: (
            b"  <?pi ??><!-- - --><!DOCTYPE r [<!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::EntityDeclarationNotAllowed)
        ),

        // Bare quotes directly inside internal subset fail closed without lexer emulation.
        test_rejects_bare_double_quote_in_internal_subset: (
            b"<!DOCTYPE r [\"a]b\" <!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::UnexpectedQuoteInInternalSubset)
        ),
        test_rejects_bare_single_quote_in_internal_subset: (
            b"<!DOCTYPE r ['a]b' <!ENTITY e \"x\">]><r/>",
            Err(EntityDeclarationError::UnexpectedQuoteInInternalSubset)
        ),
        test_rejects_bare_quote_comment_masking: (
            b"<!DOCTYPE r [ \"<!-- \" -->\" <!ENTITY e \"x\"> ]><r/>",
            Err(EntityDeclarationError::UnexpectedQuoteInInternalSubset)
        ),
        test_rejects_bare_quote_cdata_masking: (
            b"<!DOCTYPE r [ \"<![CDATA[\" \"]]>\" <!ENTITY e \"x\"> ]><r/>",
            Err(EntityDeclarationError::UnexpectedQuoteInInternalSubset)
        ),
        test_rejects_bare_quote_markup_decl_masking: (
            b"<!DOCTYPE r [ \"<!A '\"' >\" <!ENTITY e \"x\"> ]><r/>",
            Err(EntityDeclarationError::UnexpectedQuoteInInternalSubset)
        ),
        test_rejects_bare_quote_gt_doctype_restore_masking: (
            b"<!DOCTYPE r [ \">\" \"<!DOCTYPE\" <!ENTITY e \"x\"> ]><r/>",
            Err(EntityDeclarationError::UnexpectedQuoteInInternalSubset)
        ),

        // Accepted entity-free inputs and malformed syntax deferred to `xml` v1.
        test_accepts_plain_element: (b"<root/>", Ok(())),
        test_accepts_empty_input: (b"", Ok(())),
        test_accepts_non_tag_start: (b"text", Ok(())),
        test_accepts_simple_doctype: (b"<!DOCTYPE html><html/>", Ok(())),
        test_accepts_entity_free_internal_subset: (
            b"<?xml version=\"1.0\"?>\
              <!-- <!ENTITY fake \"x\"> -->\
              <?pi <!ENTITY fake \"x\"> ?>\
              <!DOCTYPE r SYSTEM \"http://example.com/a[ENTITY]\" [\
                <!-- <!ENTITY commented \"x\"> -->\
                <?pi <!ENTITY pi \"x\"> ?>\
                <!ELEMENT r (#PCDATA)>\
                <!ATTLIST r a CDATA \"<!ENTITY fake 'x'>]\">\
                <!NOTATION n SYSTEM \"http://example.com/n\">\
              ]><r/>",
            Ok(())
        ),
        test_defers_unclosed_prolog_pi: (b"<?pi <!DOCTYPE r [<!ENTITY e \"x\">]>", Ok(())),
        test_defers_malformed_prolog_comment_double_dash: (
            b"<!-- -- --><!DOCTYPE r [<!ENTITY e \"x\">]><r/>",
            Ok(())
        ),
        test_defers_malformed_prolog_bang_dash: (
            b"<!- --><!DOCTYPE r [<!ENTITY e \"x\">]><r/>",
            Ok(())
        ),
        test_defers_malformed_prolog_doctype_typo: (
            b"<!DOCTYPX r [<!ENTITY e \"x\">]><r/>",
            Ok(())
        ),
        test_defers_malformed_prolog_unknown_bang: (b"<!FOO>", Ok(())),
        test_defers_malformed_outside_quote_with_lt: (
            b"<!DOCTYPE r SYSTEM \"a<b\" [<!ENTITY e \"x\">]><r/>",
            Ok(())
        ),
        test_defers_malformed_outside_quote_with_gt: (
            b"<!DOCTYPE r SYSTEM \"a>b\" [<!ENTITY e \"x\">]><r/>",
            Ok(())
        ),
        test_defers_malformed_outside_quote_with_amp: (
            b"<!DOCTYPE r SYSTEM \"a&b\" [<!ENTITY e \"x\">]><r/>",
            Ok(())
        ),
        test_defers_unclosed_outside_quote: (b"<!DOCTYPE r SYSTEM \"unclosed", Ok(())),
        test_defers_malformed_outside_lt_amp_semi: (
            b"<!DOCTYPE r < [<!ENTITY e \"x\">]><r/>",
            Ok(())
        ),
        test_defers_malformed_outside_amp: (
            b"<!DOCTYPE r & [<!ENTITY e \"x\">]><r/>",
            Ok(())
        ),
        test_defers_malformed_outside_semi: (
            b"<!DOCTYPE r ; [<!ENTITY e \"x\">]><r/>",
            Ok(())
        ),
        test_defers_unclosed_doctype: (b"<!DOCTYPE r", Ok(())),
        test_defers_malformed_internal_subset_unclosed_pi: (
            b"<!DOCTYPE r [ <?pi <!ENTITY e \"x\"> ]><r/>",
            Ok(())
        ),
        test_defers_malformed_internal_subset_comment_double_dash: (
            b"<!DOCTYPE r [ <!-- -- --> <!ENTITY e \"x\"> ]><r/>",
            Ok(())
        ),
        test_defers_malformed_internal_subset_unknown_bang: (
            b"<!DOCTYPE r [ <!FOO> <!ENTITY e \"x\"> ]><r/>",
            Ok(())
        ),
        test_defers_malformed_internal_subset_unknown_tag: (
            b"<!DOCTYPE r [ <foo> <!ENTITY e \"x\"> ]><r/>",
            Ok(())
        ),
        test_defers_malformed_internal_subset_pe_ref: (
            b"<!DOCTYPE r [ %pe; <!ENTITY e \"x\"> ]><r/>",
            Ok(())
        ),
        test_defers_malformed_markup_decl_too_long: (
            b"<!DOCTYPE r [ <!ABCDEFGHI x> <!ENTITY e \"x\"> ]><r/>",
            Ok(())
        ),
        test_defers_malformed_markup_decl_unknown_name: (
            b"<!DOCTYPE r [ <!EFOO x> <!ENTITY e \"x\"> ]><r/>",
            Ok(())
        ),
        test_defers_malformed_markup_decl_no_space: (
            b"<!DOCTYPE r [ <!ENTITY> <!ENTITY e \"x\"> ]><r/>",
            Ok(())
        ),
        test_defers_malformed_markup_decl_lt_outside_quotes: (
            b"<!DOCTYPE r [ <!ATTLIST r < > <!ENTITY e \"x\"> ]><r/>",
            Ok(())
        ),
        test_defers_unclosed_markup_decl: (b"<!DOCTYPE r [ <!ATTLIST r", Ok(())),
        test_defers_unclosed_markup_decl_name: (b"<!DOCTYPE r [ <!ENT", Ok(())),
        test_defers_unclosed_internal_subset: (b"<!DOCTYPE r [ ", Ok(())),
        test_defers_utf16le_unpaired_low_surrogate: (
            vec![0xFF, 0xFE, 0x00, 0xDC, b'<', 0x00],
            Ok(())
        ),
        test_defers_utf16be_truncated_unit: (vec![0xFE, 0xFF, 0x00], Ok(())),
    }

    #[gtest]
    fn test_error_display_messages() {
        expect_eq!(
            EntityDeclarationError::EntityDeclarationNotAllowed.to_string(),
            "XML entity declarations are not allowed"
        );
        expect_eq!(
            EntityDeclarationError::UnexpectedQuoteInInternalSubset.to_string(),
            "Unexpected quote in DOCTYPE internal subset"
        );
    }
}
