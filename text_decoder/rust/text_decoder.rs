//! This crate provides C++ bindings for the text decoding Rust crate "encoding_rs".
//! This crate defines types and methods that expose part of the encoding API
//! in a way that Crubit understands and is able to generate valid C++ headers from.
//!
//! WARNING: This crate should never be used from Rust, instead use encoding_rs directly.

use encoding_rs::Encoding;

/// Decodes a byte slice from a specified encoding into a UTF-8 `String`.
///
/// # Arguments
/// * `input` - A byte slice (`&[u8]`) that needs to be decoded.
/// * `encoding_name` - A string slice (`&str`) representing the name of the encoding (e.g.,
///   `"GBK"`, `"EUC-KR"`, `"windows-1252"`).
///
/// # Returns
/// A `Result<String, String>`:
/// * `Ok(String)` if the decoding is successful, containing the UTF-8 string.
/// * `Err(String)` if the encoding name is not recognized or an error occurs during decoding.
pub fn decode_to_utf8(input: &[u8], encoding_name: &str) -> Result<String, String> {
    // Attempt to get the Encoding object for the given encoding name.
    // The for_label_no_replacement function is used to avoid fallback to UTF-8
    // when an unknown label is encountered, allowing us to return an explicit error.
    let encoding = Encoding::for_label_no_replacement(encoding_name.as_bytes())
        .ok_or_else(|| format!("Unknown encoding: {encoding_name}"))?;

    let (decoded_cow_str, _, had_malformed_sequences) = encoding.decode(input);

    if had_malformed_sequences {
        return Err(format!("Input had malformed sequences for encoding {encoding_name}."));
    }

    Ok(decoded_cow_str.into_owned())
}

#[cfg(test)]
mod tests {
        use super::*;
    use googletest::prelude::*;

    #[gtest]
    fn test_encoding() {
        let input = b"Le Grande-All\xe9 Hotel";
        let encoding_name = "ISO-8859-1";
        let expected_output = "Le Grande-All\u{e9} Hotel";
        let result = decode_to_utf8(input, encoding_name);
        expect_true!(result.is_ok());
        expect_eq!(result.unwrap(), expected_output);
    }

    #[gtest]
    fn test_encoding_utf16() {
        let utf16_with_bom_le = b"\xFF\xFEH\x00e\x00l\x00l\x00o\x00";
        let utf16_with_bom_be = b"\xFE\xFF\x00H\x00e\x00l\x00l\x00o";
        for input in [utf16_with_bom_le, utf16_with_bom_be] {
            let encoding_name = "UTF-16";
            let expected_output = "Hello";
            let result = decode_to_utf8(input, encoding_name);
            expect_true!(result.is_ok());
            expect_eq!(result.unwrap(), expected_output);
        }
    }
}
