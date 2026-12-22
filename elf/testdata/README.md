# ELF Testdata

This directory contains statically generated ELF files used as "Golden Files"
(test fixtures) for the ELF parser tests.

## Why static test files?

In the past, these files were generated dynamically via a `cc_binary` rule in
`BUILD`. However, because Bazel frequently changes compilation and linking rules
depending on the requested configuration (e.g. `fastbuild`, `opt`, `dbg`), the
layout of the generated binaries fluctuated wildly, leading to intermittent and
confusing test failures. By utilizing static fixtures, the layout of the binary
is guaranteed to be fixed.

## Generating the files

If you need to generate updated versions of these files, run the `generate.sh`
script located in this folder. Do not edit the binaries manually.
