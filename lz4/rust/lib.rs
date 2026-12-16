//! This crate provides C++ bindings for the lz4_flex crate.
//!
//! It exposes the lz4_flex API in a way that works around the limitations of
//! crubit, so that C++ bindings can be automatically generated.
//!
//! WARNING: This crate should never be used from Rust. Use lz4_flex directly.

#![cfg_attr(not(feature = "std"), no_std)]

pub mod block;
#[cfg(feature = "std")]
pub mod frame;
