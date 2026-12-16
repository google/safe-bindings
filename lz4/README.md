# LZ4

Wrapper for the [lz4_flex](https://crates.io/crates/lz4_flex) crate.

## Modes

The Rust wrapper in `rust/` builds in two ways:

*   **Default (`std` feature on).** Block and frame compression, with the C++
    API in `lz4.h` and `lz4frame.h` on top. This needs Rust `std`, a heap, and
    Abseil, and is what the CMake build below produces.
*   **`no_std` (`--no-default-features`).** Block compression and decompression
    only, into caller-provided buffers, with no heap allocation. It is meant
    for embedded and bare-metal code. There is no CMake target or C++ wrapper
    for this mode: generate Crubit bindings for the crate from your own build
    and call the functions in `block.rs` directly. The Crubit support library
    you link must itself build without an allocator.

## Usage

Requires installation of clang and a nightly version of Rust.

```
rustup default nightly
rustup component add rust-src rustc-dev llvm-tools-preview

cd lz4
cmake -B build
cmake --build build --parallel

build/lz4_example
```
