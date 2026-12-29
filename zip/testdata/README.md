# ZIP Testdata

This directory contains static test fixtures for the `zip` C++ unit tests.

## Fixtures

*   `binary`, `text`, `test_zip.zip`, `notinzip`: Self-authored deterministic
    fixtures. `test_zip.zip` contains Deflate-compressed entries `"binary"`
    (4,096 bytes) and `"text"` (2,080 bytes) with fixed DOS timestamp
    `2024-01-01 12:30:00`, Unix mode `0100644`, and a synthetic Info-ZIP New
    Unix Extra Field (`0x7875`, UID `0`, GID `0`). `notinzip` is a plain text
    file used to test invalid-archive rejection.
*   `lzma_large_entry.zip`: Single LZMA-compressed entry (`"lzma_large.txt"`,
    96 KiB of deterministic hex text compressing to ~50 KiB) used by
    `ReaderFailureKeepsTheReadersOwnStatusForLzma` in `tests.cc`, since `zip-rs`
    cannot write LZMA entries.

## Regenerating `binary`, `text`, `test_zip.zip`, and `notinzip`

Run the following command from this `testdata/` directory. If the host zlib
version produces different compressed byte counts, update
`kTestZipBinaryCompressedSize` and `kTestZipTextCompressedSize` in `tests.cc`
accordingly.

```bash
python3 - <<'EOF'
import random, zipfile

rng = random.Random(20240101)
block = bytes(rng.randrange(256) for _ in range(256))
binary = bytes(range(256)) + block + bytes(
    block[i % len(block)] for i in range(4096 - 512)
)
text = "".join(
    f"Line {i:03d}: Deterministic test fixture text for safe_bindings/zip.\n"
    for i in range(32)
).encode("ascii")
notinzip = b"This file is intentionally not a valid ZIP archive.\n"

extra = b"\x75\x78\x0b\x00\x01\x04\x00\x00\x00\x00\x04\x00\x00\x00\x00"
date_time = (2024, 1, 1, 12, 30, 0)

for name, payload in [("binary", binary), ("text", text), ("notinzip", notinzip)]:
  with open(name, "wb") as f:
    f.write(payload)

with zipfile.ZipFile("test_zip.zip", "w") as zf:
  for name, payload in [("binary", binary), ("text", text)]:
    zi = zipfile.ZipInfo(filename=name, date_time=date_time)
    zi.create_system = 3  # Unix
    zi.external_attr = 0o100644 << 16
    zi.extra = extra
    zf.writestr(zi, payload, compress_type=zipfile.ZIP_DEFLATED, compresslevel=6)
EOF
```

## Regenerating `lzma_large_entry.zip`

Run the following command from this `testdata/` directory:

```bash
python3 - <<'EOF'
import random, zipfile

rng = random.Random(553659636)
content = "".join(
    f"{rng.getrandbits(32):08x}" for _ in range(96 * 1024 // 8)
).encode()
with zipfile.ZipFile(
    "lzma_large_entry.zip", "w", compression=zipfile.ZIP_LZMA
) as z:
  z.writestr("lzma_large.txt", content)
EOF
```
