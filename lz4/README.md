# LZ4

Wrapper for the [lz4_flex](https://crates.io/crates/lz4_flex) crate.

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
