#!/bin/bash
# This script documents how the static golden files in this directory are generated.
# Because the build outputs of cc_binary targets vary heavily across different build
# configurations (e.g. fastbuild vs dbg) and environments, we check in static ELFs
# to ensure reproducible testing.

set -e

# Change to the directory containing test_elf.cc
cd "$(dirname "$0")/.."

# 1. Generate elf_cc.elf (Standard 64-bit ELF with GNU hash style and compressed debug info)
g++ -g -O0 -fdebug-prefix-map="$(pwd)"=. test_elf.cc -Wl,--export-dynamic -Wl,--compress-debug-sections=zstd -Wl,--hash-style=gnu -Wl,--version-script=testdata/version.map -o testdata/elf_cc.elf

# 2. Generate elf_cc_sysv.elf (Standard 64-bit ELF with SysV hash style and compressed debug info)
g++ -g -O0 -fdebug-prefix-map="$(pwd)"=. test_elf.cc -Wl,--export-dynamic -Wl,--compress-debug-sections=zstd -Wl,--hash-style=sysv -Wl,--version-script=testdata/version.map -o testdata/elf_cc_sysv.elf

# 3. Generate elf_cc_32.elf (32-bit ELF object file, uncompressed)
g++ -m32 -c test_elf.cc -o testdata/elf_cc_32.elf

echo "Successfully regenerated testdata golden ELFs."
