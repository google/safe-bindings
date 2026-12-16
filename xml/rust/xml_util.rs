use xml::common::{is_name_char, is_name_start_char};

// ASCII subsets of valid W3C XML `NameStartChar` and `NameChar` bytes excluding `':'`
// (https://www.w3.org/TR/xml-names/#NT-NCName).
#[inline]
fn is_valid_ascii_ncname_start(b: u8) -> bool {
    b.is_ascii_alphabetic() || b == b'_'
}

#[inline]
fn is_valid_ascii_ncname_char(b: u8) -> bool {
    b.is_ascii_alphanumeric() || b == b'_' || b == b'-' || b == b'.'
}

/// Checks whether `name` is a valid W3C XML `Name` (https://www.w3.org/TR/xml/#NT-Name), meaning it
/// is non-empty, starts with a `NameStartChar`, and all subsequent characters are `NameChar`.
/// Unlike an `NCName`, it may contain any number of ':' anywhere.
pub fn is_valid_name(name: &str) -> bool {
    let mut chars = name.chars();
    let Some(first) = chars.next() else {
        return false;
    };
    is_name_start_char(first) && chars.all(is_name_char)
}

/// Checks whether `name` is a valid W3C XML `NCName` (`Name - (Char* ':' Char*)`), meaning it is
/// non-empty, starts with a `NameStartChar` (other than `':'`), and all subsequent characters are
/// `NameChar` (other than `':'`).
///
/// Fast-paths pure ASCII names at the byte level and falls back to `xml::common` for any
/// non-ASCII scalar value, preserving bit-for-bit equivalence across all Unicode scalar values.
///
/// See https://www.w3.org/TR/xml-names/#ns-qualnames and https://www.w3.org/TR/xml-names/#ns-decl.
pub fn is_valid_ncname(name: &str) -> bool {
    let Some((&first, rest)) = name.as_bytes().split_first() else {
        return false;
    };
    if first.is_ascii() {
        if !is_valid_ascii_ncname_start(first) {
            return false;
        }
        if let Some(pos) = rest.iter().position(|&b| !is_valid_ascii_ncname_char(b)) {
            if rest[pos].is_ascii() {
                return false;
            }
            // `first` (1 byte) and `rest[..pos]` (`pos` bytes) are all ASCII, and `rest[pos]` is
            // non-ASCII, so `1 + pos` is guaranteed to lie on a UTF-8 char boundary.
            let (_, non_ascii_tail) = name.split_at(1 + pos);
            let mut chars = non_ascii_tail.chars();
            return chars.next().is_some_and(is_name_char)
                && chars.all(|c| c != ':' && is_name_char(c));
        }
        true
    } else {
        let mut chars = name.chars();
        chars.next().is_some_and(is_name_start_char) && chars.all(|c| c != ':' && is_name_char(c))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;

    #[gtest]
    fn test_is_valid_name() {
        expect_true!(is_valid_name("foo"));
        expect_true!(is_valid_name("_bar"));
        expect_true!(is_valid_name("a1-b.c"));
        expect_true!(is_valid_name("dům"));
        expect_true!(is_valid_name("你好"));
        expect_true!(is_valid_name("foo:bar"));
        expect_true!(is_valid_name(":"));
        expect_true!(is_valid_name(":foo"));
        expect_true!(is_valid_name("foo:"));
        expect_true!(is_valid_name("a::b:c"));

        expect_false!(is_valid_name(""));
        expect_false!(is_valid_name("1foo"));
        expect_false!(is_valid_name("-bar"));
        expect_false!(is_valid_name(".baz"));
        expect_false!(is_valid_name("a b"));
        expect_false!(is_valid_name("#10"));
    }

    #[gtest]
    fn test_is_valid_ncname() {
        expect_true!(is_valid_ncname("foo"));
        expect_true!(is_valid_ncname("_bar"));
        expect_true!(is_valid_ncname("a1-b.c"));
        expect_true!(is_valid_ncname("dům"));
        expect_true!(is_valid_ncname("aůb"));
        expect_true!(is_valid_ncname("abc\u{00C0}"));
        expect_true!(is_valid_ncname("你好"));

        expect_false!(is_valid_ncname(""));
        expect_false!(is_valid_ncname(":"));
        expect_false!(is_valid_ncname("a:"));
        expect_false!(is_valid_ncname("1foo"));
        expect_false!(is_valid_ncname("-bar"));
        expect_false!(is_valid_ncname(".baz"));
        expect_false!(is_valid_ncname("foo:bar"));
        expect_false!(is_valid_ncname("dům:bar"));
        expect_false!(is_valid_ncname("你好:bar"));
        expect_false!(is_valid_ncname("abc\u{0080}"));
    }
}
