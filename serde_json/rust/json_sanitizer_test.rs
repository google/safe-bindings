// Copyright 2026 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

use googletest::prelude::*;
use crate::json_sanitizer::JsonSanitizer;
use serde::Deserialize;
use serde_json::Value;
use std::io::{self, Cursor, Read};

/// Custom reader that yields at most `chunk_size` bytes per `read` call.
struct ChunkedReader<R> {
    inner: R,
    chunk_size: usize,
}

impl<R> ChunkedReader<R> {
    fn new(inner: R, chunk_size: usize) -> Self {
        Self { inner, chunk_size }
    }
}

impl<R: Read> Read for ChunkedReader<R> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        let max_len = std::cmp::min(buf.len(), self.chunk_size);
        self.inner.read(&mut buf[..max_len])
    }
}

fn parse_via_sanitizer_with_chunk_size(input: &str, chunk_size: usize) -> io::Result<Value> {
    let chunked = ChunkedReader::new(Cursor::new(input.as_bytes()), chunk_size);
    let sanitizer = JsonSanitizer::with_capacity(chunked, 32);
    serde_json::from_reader(sanitizer).map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))
}

fn parse_via_sanitizer(input: &str) -> serde_json::Result<Value> {
    let sanitizer = JsonSanitizer::new(Cursor::new(input.as_bytes()));
    serde_json::from_reader(sanitizer)
}

#[gtest]
fn test_standard_json_unchanged() {
    let json = r#"{"a": 1, "b": [2, 3], "c": "hello"}"#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["a"], 1);
    assert_eq!(val["b"][0], 2);
    assert_eq!(val["b"][1], 3);
    assert_eq!(val["c"], "hello");
}

#[gtest]
fn test_trailing_comma_in_object() {
    let json = r#"
    {
        "key": "value",
    }
    "#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["key"], "value");
}

#[gtest]
fn test_trailing_comma_in_array() {
    let json = r#"
    [
        "one",
        "two",
        "three",
    ]
    "#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val[0], "one");
    assert_eq!(val[1], "two");
    assert_eq!(val[2], "three");
}

#[gtest]
fn test_single_element_trailing_comma() {
    let json = r#"[ 42, ]"#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val[0], 42);

    let json_obj = r#"{"num": 100,}"#;
    let val_obj = parse_via_sanitizer(json_obj).unwrap();
    assert_eq!(val_obj["num"], 100);
}

#[gtest]
fn test_nested_trailing_commas() {
    let json = r#"
    {
        "arr": [
            {
                "sub": 1,
            },
            {
                "sub": 2,
            },
        ],
        "obj": {
            "x": [ 10, 20, ],
        },
    }
    "#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["arr"][0]["sub"], 1);
    assert_eq!(val["arr"][1]["sub"], 2);
    assert_eq!(val["obj"]["x"][0], 10);
    assert_eq!(val["obj"]["x"][1], 20);
}

#[gtest]
fn test_single_line_comments() {
    let json = r#"
    {
        // First comment
        "a": 1, // Inline comment
        // Second comment
        "b": "text" // Another inline comment
    } // Trailing comment at EOF
    "#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["a"], 1);
    assert_eq!(val["b"], "text");
}

#[gtest]
fn test_single_line_comment_at_eof_no_newline() {
    let json = r#"{"a": 1} // comment without newline"#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["a"], 1);
}

#[gtest]
fn test_multi_line_comments() {
    let json = r#"
    /* Header comment
       spanning multiple lines */
    {
        /* Inline block comment */ "a": /* comment */ 1,
        "b": 2 /* comment */
    }
    /* Trailing block comment */
    "#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["a"], 1);
    assert_eq!(val["b"], 2);
}

#[gtest]
fn test_block_comment_with_multiple_asterisks() {
    let json = r#"
    /***********************************
     * Config header
     ***********************************/
    {
        "value": 123 /** inline ***/
    }
    "#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["value"], 123);
}

#[gtest]
fn test_comments_and_trailing_commas_combined() {
    let json = r#"
    {
        // List of IDs
        "ids": [
            1, // id 1
            2, /* id 2 */
            3, /* id 3
                  multiline */ // with line comment
        ], /* end ids */
    }
    "#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["ids"][0], 1);
    assert_eq!(val["ids"][1], 2);
    assert_eq!(val["ids"][2], 3);
}

#[gtest]
fn test_string_content_preserved() {
    let json = r#"
    {
        "url": "https://google.com/path//to/file?a=1&b=2/*not-comment*/",
        "tricky": "comma, inside, string, ] } // not comment",
        "brackets": " [ 1, 2, ] ",
        "quotes": "escaped \"quote\" here",
        "trailing": true,
    }
    "#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["url"], "https://google.com/path//to/file?a=1&b=2/*not-comment*/");
    assert_eq!(val["tricky"], "comma, inside, string, ] } // not comment");
    assert_eq!(val["brackets"], " [ 1, 2, ] ");
    assert_eq!(val["quotes"], "escaped \"quote\" here");
    assert_eq!(val["trailing"], true);
}

#[gtest]
fn test_string_escapes_edge_cases() {
    // String ending with escaped backslash followed by normal characters: "foo\\"
    let json = r#"{"path": "C:\\Windows\\System32\\", "val": 1,}"#;
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["path"], "C:\\Windows\\System32\\");
    assert_eq!(val["val"], 1);

    // Multiple backslashes: 3 backslashes + quote means escaped quote: \\\"
    let json2 = r#"{"str": "test\\\"inside", "ok": true,}"#;
    let val2 = parse_via_sanitizer(json2).unwrap();
    assert_eq!(val2["str"], "test\\\"inside");
    assert_eq!(val2["ok"], true);
}

#[gtest]
fn test_crlf_line_endings() {
    let json = "{\r\n  // Line comment\r\n  \"a\": 1,\r\n}\r\n";
    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["a"], 1);
}

#[gtest]
fn test_empty_structures() {
    let json1 = "[]";
    assert_eq!(parse_via_sanitizer(json1).unwrap(), serde_json::json!([]));

    let json2 = "{}";
    assert_eq!(parse_via_sanitizer(json2).unwrap(), serde_json::json!({}));

    let json3 = "[ /* empty */ ]";
    assert_eq!(parse_via_sanitizer(json3).unwrap(), serde_json::json!([]));

    let json4 = "{ /* empty */ }";
    assert_eq!(parse_via_sanitizer(json4).unwrap(), serde_json::json!({}));
}

#[gtest]
fn test_leading_comma_rejected() {
    // Leading comma in array is a syntax error
    let json = "[, 1]";
    assert!(parse_via_sanitizer(json).is_err());

    // Leading comma in object is a syntax error
    let json_obj = "{, \"a\": 1}";
    assert!(parse_via_sanitizer(json_obj).is_err());
}

#[gtest]
fn test_double_comma_rejected() {
    let json = "[1, , 2]";
    assert!(parse_via_sanitizer(json).is_err());

    let json_obj = "{\"a\": 1, , \"b\": 2}";
    assert!(parse_via_sanitizer(json_obj).is_err());

    let json_trailing = "[1, ,]";
    assert!(parse_via_sanitizer(json_trailing).is_err());
}

#[gtest]
fn test_bare_slash_rejected() {
    let json = "[ 1 / 2 ]";
    assert!(parse_via_sanitizer(json).is_err());
}

#[gtest]
fn test_unclosed_block_comment_rejected() {
    let json = r#"{"a": 1} /* unclosed comment"#;
    let err = parse_via_sanitizer(json).unwrap_err();
    assert!(err.is_io() || err.is_syntax());
}

#[gtest]
fn test_chunk_sizes_and_streaming() {
    let json = r#"
    {
        // Line comment spanning boundaries
        "array": [
            1, /* comment */
            2, // comment
            3,
        ],
        /* Multi-line comment
           spanning across multiple reads */
        "obj": {
            "key": "value",
        },
    }
    "#;

    // Test with various chunk sizes, from 1 byte up to large sizes
    for chunk_size in [1, 2, 3, 5, 7, 11, 16, 32, 64, 128, 1024] {
        let val = parse_via_sanitizer_with_chunk_size(json, chunk_size)
            .unwrap_or_else(|e| panic!("failed with chunk size {}: {}", chunk_size, e));
        assert_eq!(val["array"][0], 1);
        assert_eq!(val["array"][1], 2);
        assert_eq!(val["array"][2], 3);
        assert_eq!(val["obj"]["key"], "value");
    }
}

#[gtest]
fn test_serde_deserialize_custom_struct() {
    #[derive(Debug, Deserialize, PartialEq)]
    struct ServerConfig {
        name: String,
        port: u16,
        enabled: bool,
        tags: Vec<String>,
    }

    let json = r#"
    {
        // Server identifier
        "name": "primary-node",
        "port": 8080, /* port */
        "enabled": true,
        "tags": [
            "production",
            "us-east", // trailing comma in tags:
        ], // trailing comma in root object:
    }
    "#;

    let sanitizer = JsonSanitizer::new(Cursor::new(json.as_bytes()));
    let config: ServerConfig = serde_json::from_reader(sanitizer).unwrap();

    assert_eq!(
        config,
        ServerConfig {
            name: "primary-node".to_string(),
            port: 8080,
            enabled: true,
            tags: vec!["production".to_string(), "us-east".to_string()],
        }
    );
}

#[gtest]
fn test_exact_error_line_reporting() {
    // Ensure line numbers in serde_json error messages match original line numbers
    let json = "{\n  // comment line 2\n  /* block line 3\n     block line 4 */\n  \"key\": invalid_val\n}";
    let err = parse_via_sanitizer(json).unwrap_err();
    assert_eq!(err.line(), 5, "error must be reported at line 5");
}

#[gtest]
fn test_bufread_implementation() {
    use std::io::BufRead;

    let json = "{\n  \"a\": 1,\n  // comment\n  \"b\": 2,\n}\n";
    let sanitizer = JsonSanitizer::new(Cursor::new(json.as_bytes()));
    let lines: Vec<String> = sanitizer.lines().collect::<Result<_, _>>().unwrap();

    assert_eq!(lines.len(), 5);
    assert_eq!(lines[0], "{");
    assert_eq!(lines[1], "  \"a\": 1,");
    assert_eq!(lines[2], "            "); // "// comment" replaced by spaces
    assert_eq!(lines[3], "  \"b\": 2 "); // trailing comma replaced by space
    assert_eq!(lines[4], "}");
}

#[gtest]
fn test_debug_implementation() {
    let cursor = Cursor::new(b"{}".to_vec());
    let sanitizer = JsonSanitizer::new(cursor);
    let debug_str = format!("{:?}", sanitizer);
    assert!(debug_str.contains("JsonSanitizer"));
    assert!(debug_str.contains("buffer_capacity"));
    assert!(debug_str.contains("max_capacity"));
}

#[gtest]
fn test_missing_value_after_colon_rejected() {
    // Missing value immediately before a trailing comma: {"a": ,}
    let json = "{\"a\": ,}";
    assert!(parse_via_sanitizer(json).is_err());

    let json2 = "{\"a\": 1, \"b\": ,}";
    assert!(parse_via_sanitizer(json2).is_err());
}

#[gtest]
fn test_empty_collection_with_comma_rejected() {
    // Empty array or object with only a comma is invalid JSON
    let json_arr = "[,]";
    assert!(parse_via_sanitizer(json_arr).is_err());

    let json_arr_spaced = "[ , ]";
    assert!(parse_via_sanitizer(json_arr_spaced).is_err());

    let json_obj = "{,}";
    assert!(parse_via_sanitizer(json_obj).is_err());

    let json_obj_spaced = "{ , }";
    assert!(parse_via_sanitizer(json_obj_spaced).is_err());
}

#[gtest]
fn test_utf8_in_comments_and_strings() {
    let json = r#"
    {
        // こんにちは世界 (Hello world in Japanese)
        "greeting": "こんにちは",
        /* Développeur backend
           avec des caractères accentués: é, è, ê, à */
        "dev": "François",
        "emoji": "🚀✨", // trailing comma with emoji comment: 🍕
    }
    "#;

    let val = parse_via_sanitizer(json).unwrap();
    assert_eq!(val["greeting"], "こんにちは");
    assert_eq!(val["dev"], "François");
    assert_eq!(val["emoji"], "🚀✨");
}

#[gtest]
fn test_top_level_trailing_comma_rejected() {
    // Top-level commas must NOT be stripped and must cause serde_json to fail with trailing characters error.
    let mut s = String::new();
    let mut reader = JsonSanitizer::new(Cursor::new(b"[],"));
    reader.read_to_string(&mut s).unwrap();
    assert_eq!(s, "[],");

    assert!(parse_via_sanitizer("[],").is_err());
    assert!(parse_via_sanitizer("1,").is_err());
    assert!(parse_via_sanitizer("\"hello\",").is_err());
    assert!(parse_via_sanitizer("[], // with trailing comment\n").is_err());

    // Root level: `[],]` must NOT convert the comma to space, keeping the comma intact as `[],]`.
    let mut s_mismatched = String::new();
    let mut reader_mismatched = JsonSanitizer::new(Cursor::new(b"[],]"));
    reader_mismatched.read_to_string(&mut s_mismatched).unwrap();
    assert_eq!(s_mismatched, "[],]");

    let err = parse_via_sanitizer("[],]").unwrap_err();
    assert_eq!(err.line(), 1);
    assert_eq!(err.column(), 3); // Exact column of the invalid comma!

    // Inside containers (depth > 0), trailing commas ARE converted to space:
    let mut s_nested = String::new();
    let mut reader_nested = JsonSanitizer::new(Cursor::new(b"[[],]"));
    reader_nested.read_to_string(&mut s_nested).unwrap();
    assert_eq!(s_nested, "[[] ]");

    let val: Value = parse_via_sanitizer("[[],]").unwrap();
    assert_eq!(val, serde_json::json!([[]]));
}

#[gtest]
fn test_bare_slash_handling() {
    // Bare slashes are not comments and are not valid JSON values.
    // Ensure bare slashes are preserved and commas following them are not treated as trailing commas.
    let mut s = String::new();
    let mut reader = JsonSanitizer::new(Cursor::new(b"[ /, ]"));
    reader.read_to_string(&mut s).unwrap();
    assert_eq!(s, "[ /, ]");

    let err = parse_via_sanitizer("[ /, ]");
    assert!(err.is_err());

    let err2 = parse_via_sanitizer("[ / ]");
    assert!(err2.is_err());
}

#[gtest]
fn test_trailing_comma_lookahead_capped_at_max_capacity() {
    // Construct a trailing comma followed by a 32 KiB comment before the closing bracket.
    let mut json = String::from("[\n  1,\n  /*");
    json.push_str(&"x".repeat(32 * 1024)); // 32 KiB comment
    json.push_str("*/\n]");

    // With the default 16 KiB limit, the sanitizer halts lookahead when reaching 16 KiB
    // and preserves the comma. Because standard JSON rejects trailing commas, serde_json
    // rejects it with a syntax error, preventing unbounded buffer growth.
    let sanitizer = JsonSanitizer::new(Cursor::new(json.as_bytes()));
    assert_eq!(sanitizer.max_capacity(), 16 * 1024);
    assert_eq!(sanitizer.capacity(), 16 * 1024);
    let res: Result<Value, _> = serde_json::from_reader(sanitizer);
    assert!(
        res.is_err(),
        "trailing comma must not be stripped when lookahead exceeds max_capacity"
    );

    // With with_max_capacity allowing up to 64 KiB, the buffer can expand to resolve the lookahead.
    let expanded_sanitizer =
        JsonSanitizer::with_max_capacity(Cursor::new(json.as_bytes()), 16 * 1024, 64 * 1024);
    let val: Value = serde_json::from_reader(expanded_sanitizer)
        .expect("should succeed when max_capacity is large enough to cover the lookahead");
    assert_eq!(val[0], 1);
}

#[gtest]
fn test_valid_comma_with_comment_exceeding_max_capacity() {
    // A valid comma separating two values followed by a 32 KiB comment.
    let mut json = String::from("[\n  1,\n  /*");
    json.push_str(&"x".repeat(32 * 1024)); // 32 KiB comment
    json.push_str("*/\n  2\n]");

    // Even with the default 16 KiB limit, finalizing the comma preserves valid JSON syntax,
    // allowing the document to parse successfully while keeping buffer memory capped at 16 KiB.
    let mut sanitizer = JsonSanitizer::new(Cursor::new(json.as_bytes()));
    let val: Value = serde_json::from_reader(&mut sanitizer)
        .expect("valid comma followed by large comment should parse successfully");
    assert_eq!(val[0], 1);
    assert_eq!(val[1], 2);
    assert_eq!(sanitizer.capacity(), 16 * 1024);
}

#[gtest]
fn test_small_buffer_upper_limit() {
    // Verify that a custom small max_capacity (e.g. 128 bytes) is strictly respected.
    let mut json = String::from("[\n  1,\n  /*");
    json.push_str(&"x".repeat(500));
    json.push_str("*/\n  2\n]");

    let mut sanitizer = JsonSanitizer::with_max_capacity(Cursor::new(json.as_bytes()), 64, 128);
    assert_eq!(sanitizer.max_capacity(), 128);
    let val: Value = serde_json::from_reader(&mut sanitizer).unwrap();
    assert_eq!(val[0], 1);
    assert_eq!(val[1], 2);
    assert!(
        sanitizer.capacity() <= 128,
        "buffer capacity ({}) must not exceed max_capacity (128)",
        sanitizer.capacity()
    );
}
