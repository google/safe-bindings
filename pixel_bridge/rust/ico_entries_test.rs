use googletest::prelude::*;
use rust::reader::{Format, ImageReader};
use std::path::PathBuf;

fn get_test_file_path(filename: &str) -> PathBuf {
    // OSS `cargo test` (including CTest invocations with `--manifest-path` from
    // an out-of-tree build directory): resolve relative to `pixel_bridge/rust/`.
    if let Some(manifest_dir) = std::env::var_os("CARGO_MANIFEST_DIR") {
        PathBuf::from(manifest_dir).join("../testdata").join(filename)
    } else {
        // Direct test-binary execution from `pixel_bridge/rust/` without Cargo.
        PathBuf::from("../testdata").join(filename)
    }
}

#[gtest]
fn test_ico_too_many_entries() {
    let path = get_test_file_path("24_entries.ico");
    let data = std::fs::read(&path).expect("Test image missing");
    let mut reader = ImageReader::new_in_memory(&data);
    reader.set_format(Format::Ico);
    let Err(err) = reader.into_decoder() else {
        panic!("expected into_decoder to fail for ICO file with too many entries");
    };

    expect_that!(err.as_slice(), eq(b"ICO file has too many entries: 24 (max 16)"));
}
