# Text Decoder

Wrapper for the [encoding_rs](https://crates.io/crates/encoding_rs) crate.

## Usage

Requires installation of clang and a nightly version of Rust.

```sh
rustup default nightly
rustup component add rust-src rustc-dev llvm-tools-preview

cd text_decoder
cmake -B build
cmake --build build --parallel

build/text_decoder_example
```
