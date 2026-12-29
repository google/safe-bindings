use googletest::prelude::*;
use rust::image::Status;
use rust::reader::{Format, ImageReader};
use std::fmt::Debug;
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

fn status_to_result(status: Status) -> Result<(), impl Debug> {
    status
}

#[gtest]
fn test_tiff_alpha_missing() {
    let path = get_test_file_path("alpha_missing.tiff");
    let data = std::fs::read(&path).expect("Test image missing");
    let mut reader = ImageReader::new_in_memory(&data);
    reader.set_format(Format::Tiff);
    let decoder = reader.into_decoder().unwrap();

    let mut buf = vec![0u8; decoder.total_bytes() as usize];
    expect_that!(status_to_result(decoder.read_u8_slice(&mut buf)), ok(anything()));

    assert_eq!(buf, [255, 255, 255, 128]);
}

#[gtest]
fn test_tiff_alpha_associated() {
    let path = get_test_file_path("alpha_associated.tiff");
    let data = std::fs::read(&path).expect("Test image missing");
    let mut reader = ImageReader::new_in_memory(&data);
    reader.set_format(Format::Tiff);
    let decoder = reader.into_decoder().unwrap();

    let mut buf = vec![0u8; decoder.total_bytes() as usize];
    expect_that!(status_to_result(decoder.read_u8_slice(&mut buf)), ok(anything()));

    assert_eq!(buf, [255, 255, 255, 128]);
}

#[gtest]
fn test_tiff_alpha_straight() {
    let path = get_test_file_path("alpha_straight.tiff");
    let data = std::fs::read(&path).expect("Test image missing");
    let mut reader = ImageReader::new_in_memory(&data);
    reader.set_format(Format::Tiff);
    let decoder = reader.into_decoder().unwrap();

    let mut buf = vec![0u8; decoder.total_bytes() as usize];
    expect_that!(status_to_result(decoder.read_u8_slice(&mut buf)), ok(anything()));

    assert_eq!(buf, [128, 128, 128, 128]);
}
