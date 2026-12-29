#!/usr/bin/env python3
# Copyright 2026 Google LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
"""Deterministically generates synthetic test fixtures for pixel_bridge.

Usage:
  python3 generate_fixtures.py          # Regenerate fixtures in this directory.
  python3 generate_fixtures.py --check  # Verify checked-in fixtures match.
"""

import argparse
from collections.abc import Iterable, Mapping, Sequence
import pathlib
import struct
import sys
import zlib

# TIFF 6.0 IFD field types.
_TIFF_TYPE_SHORT = 3
_TIFF_TYPE_LONG = 4

# TIFF 6.0 baseline tag IDs.
_TIFF_TAG_IMAGE_WIDTH = 256
_TIFF_TAG_IMAGE_LENGTH = 257
_TIFF_TAG_BITS_PER_SAMPLE = 258
_TIFF_TAG_COMPRESSION = 259
_TIFF_TAG_PHOTOMETRIC_INTERPRETATION = 262
_TIFF_TAG_FILL_ORDER = 266
_TIFF_TAG_STRIP_OFFSETS = 273
_TIFF_TAG_ORIENTATION = 274
_TIFF_TAG_SAMPLES_PER_PIXEL = 277
_TIFF_TAG_ROWS_PER_STRIP = 278
_TIFF_TAG_STRIP_BYTE_COUNTS = 279
_TIFF_TAG_PLANAR_CONFIGURATION = 284
_TIFF_TAG_INK_SET = 332
_TIFF_TAG_SAMPLE_FORMAT = 339

_TIFF_PHOTOMETRIC_RGB = 2
_TIFF_PHOTOMETRIC_SEPARATED = 5
_TIFF_INK_SET_CMYK = 1


def _pack_tiff_values(tag_type: int, values: Sequence[int]) -> bytes:
  """Packs TIFF SHORT or LONG IFD tag values in little-endian byte order."""
  fmt = "<" + ("H" if tag_type == _TIFF_TYPE_SHORT else "I") * len(values)
  return struct.pack(fmt, *values)


def _build_uncompressed_tiff(
    width: int,
    height: int,
    pixels: bytes,
    rows_per_strip: int,
    photometric: int = _TIFF_PHOTOMETRIC_RGB,
    samples_per_pixel: int = 3,
    include_sample_format: bool = False,
    ink_set: int | None = None,
) -> bytes:
  """Builds a little-endian uncompressed 8-bit TIFF 6.0 file.

  Args:
    width: Image width in pixels.
    height: Image height in pixels.
    pixels: Packed 8-bit pixel bytes (`width * height * samples_per_pixel`).
    rows_per_strip: Maximum scanlines per TIFF strip.
    photometric: TIFF PhotometricInterpretation tag value.
    samples_per_pixel: Channel count per pixel (for example, 3 for RGB or 4 for
      CMYK).
    include_sample_format: Whether to emit the unsigned-int SampleFormat tag.
    ink_set: TIFF InkSet tag value, or None to omit the InkSet tag.

  Returns:
    Encoded TIFF file bytes.
  """
  assert len(pixels) == width * height * samples_per_pixel
  row_bytes = width * samples_per_pixel
  strips = []
  for y in range(0, height, rows_per_strip):
    strip_rows = min(rows_per_strip, height - y)
    start = y * row_bytes
    strips.append(pixels[start : start + strip_rows * row_bytes])

  # IFD entries must be sorted strictly by ascending tag ID per TIFF 6.0.
  raw_tags: list[tuple[int, int, tuple[int, ...]]] = [
      (_TIFF_TAG_IMAGE_WIDTH, _TIFF_TYPE_LONG, (width,)),
      (_TIFF_TAG_IMAGE_LENGTH, _TIFF_TYPE_LONG, (height,)),
      (
          _TIFF_TAG_BITS_PER_SAMPLE,
          _TIFF_TYPE_SHORT,
          (8,) * samples_per_pixel,
      ),
      (_TIFF_TAG_COMPRESSION, _TIFF_TYPE_SHORT, (1,)),  # None
      (_TIFF_TAG_PHOTOMETRIC_INTERPRETATION, _TIFF_TYPE_SHORT, (photometric,)),
      (_TIFF_TAG_FILL_ORDER, _TIFF_TYPE_SHORT, (1,)),  # MSB2LSB
      # StripOffsets placeholder; patched once strip offsets are computed.
      (_TIFF_TAG_STRIP_OFFSETS, _TIFF_TYPE_LONG, tuple(0 for _ in strips)),
      (_TIFF_TAG_ORIENTATION, _TIFF_TYPE_SHORT, (1,)),  # TopLeft
      (_TIFF_TAG_SAMPLES_PER_PIXEL, _TIFF_TYPE_SHORT, (samples_per_pixel,)),
      (_TIFF_TAG_ROWS_PER_STRIP, _TIFF_TYPE_LONG, (rows_per_strip,)),
      (
          _TIFF_TAG_STRIP_BYTE_COUNTS,
          _TIFF_TYPE_LONG,
          tuple(len(strip) for strip in strips),
      ),
      (_TIFF_TAG_PLANAR_CONFIGURATION, _TIFF_TYPE_SHORT, (1,)),  # Chunky
  ]
  if ink_set is not None:
    raw_tags.append((_TIFF_TAG_INK_SET, _TIFF_TYPE_SHORT, (ink_set,)))
  if include_sample_format:
    raw_tags.append(
        (_TIFF_TAG_SAMPLE_FORMAT, _TIFF_TYPE_SHORT, (1,) * samples_per_pixel)
    )

  # Layout: 8-byte header, IFD (2 + 12*N + 4 bytes), out-of-line tag values,
  # then strip pixel payloads.
  ifd_offset = 8
  ifd_size = 2 + 12 * len(raw_tags) + 4
  extra_offset = ifd_offset + ifd_size
  if extra_offset % 4 != 0:
    extra_offset += 4 - (extra_offset % 4)

  extra_blobs = bytearray()
  tag_extra_offsets: dict[int, int] = {}

  for tag_id, tag_type, values in raw_tags:
    packed = _pack_tiff_values(tag_type, values)
    if len(packed) > 4:
      tag_extra_offsets[tag_id] = extra_offset + len(extra_blobs)
      extra_blobs.extend(packed)
      while len(extra_blobs) % 4 != 0:
        extra_blobs.append(0)

  strip_base = extra_offset + len(extra_blobs)
  strip_offsets = []
  cursor = strip_base
  for strip in strips:
    strip_offsets.append(cursor)
    cursor += len(strip)

  # Patch StripOffsets values now that exact strip offsets are known.
  final_tags = [
      (_TIFF_TAG_STRIP_OFFSETS, _TIFF_TYPE_LONG, tuple(strip_offsets))
      if tag_id == _TIFF_TAG_STRIP_OFFSETS
      else (tag_id, tag_type, values)
      for tag_id, tag_type, values in raw_tags
  ]
  if _TIFF_TAG_STRIP_OFFSETS in tag_extra_offsets:
    rel = tag_extra_offsets[_TIFF_TAG_STRIP_OFFSETS] - extra_offset
    packed_offsets = _pack_tiff_values(_TIFF_TYPE_LONG, tuple(strip_offsets))
    extra_blobs[rel : rel + len(packed_offsets)] = packed_offsets

  out = bytearray()
  out.extend(b"II")
  out.extend(struct.pack("<HI", 42, ifd_offset))
  out.extend(struct.pack("<H", len(final_tags)))
  for tag_id, tag_type, values in final_tags:
    packed = _pack_tiff_values(tag_type, values)
    if len(packed) <= 4:
      value_field = packed.ljust(4, b"\x00")
    else:
      value_field = struct.pack("<I", tag_extra_offsets[tag_id])
    out.extend(struct.pack("<HHI", tag_id, tag_type, len(values)))
    out.extend(value_field)
  out.extend(struct.pack("<I", 0))  # Next IFD offset = 0
  while len(out) < extra_offset:
    out.append(0)
  out.extend(extra_blobs)
  for strip in strips:
    out.extend(strip)
  return bytes(out)


def _png_chunk(chunk_type: bytes, data: bytes) -> bytes:
  crc = zlib.crc32(chunk_type + data) & 0xFFFFFFFF
  return (
      struct.pack(">I", len(data))
      + chunk_type
      + data
      + struct.pack(">I", crc)
  )


def _zlib_stored(data: bytes) -> bytes:
  """Wraps data in an uncompressed RFC 1950/1951 stored zlib stream.

  Using an uncompressed stored block avoids byte differences between zlib and
  zlib-ng encoders across platforms.

  Args:
    data: Raw uncompressed payload bytes (at most 65535 bytes).

  Returns:
    Deterministic zlib-framed stored DEFLATE stream bytes.

  Raises:
    ValueError: If data exceeds the 65535-byte stored DEFLATE block limit.
  """
  if len(data) > 0xFFFF:
    raise ValueError(f"Stored DEFLATE block exceeds 65535 bytes: {len(data)}")
  # CMF=0x78 (deflate, 32 KiB window), FLG=0x01 (FCHECK makes header % 31 == 0).
  header = b"\x78\x01"
  # Final stored DEFLATE block (BFINAL=1, BTYPE=00), LEN, bitwise-inverted NLEN.
  block = struct.pack("<BHH", 0x01, len(data), len(data) ^ 0xFFFF) + data
  adler = struct.pack(">I", zlib.adler32(data) & 0xFFFFFFFF)
  return header + block + adler


def _build_png(
    width: int,
    height: int,
    bit_depth: int,
    color_type: int,
    rows: Sequence[bytes],
    palette: bytes | None = None,
) -> bytes:
  """Builds a deterministic PNG image with filter type 0 on each scanline.

  Args:
    width: Image width in pixels.
    height: Image height in pixels.
    bit_depth: Bits per sample (1, 2, 4, 8, or 16).
    color_type: PNG color type (2=RGB, 3=indexed, 4=LA, 6=RGBA).
    rows: Raw scanline byte sequences (one per row, without filter byte).
    palette: Raw PLTE chunk RGB bytes, or None to omit the PLTE chunk.

  Returns:
    Encoded PNG file bytes.
  """
  assert len(rows) == height
  ihdr = struct.pack(
      ">IIBBBBB", width, height, bit_depth, color_type, 0, 0, 0
  )
  raw_scanlines = b"".join(b"\x00" + row for row in rows)
  idat = _zlib_stored(raw_scanlines)
  chunks = [b"\x89PNG\r\n\x1a\n", _png_chunk(b"IHDR", ihdr)]
  if palette is not None:
    chunks.append(_png_chunk(b"PLTE", palette))
  chunks.append(_png_chunk(b"IDAT", idat))
  chunks.append(_png_chunk(b"IEND", b""))
  return b"".join(chunks)


def _pack_lsb_bits(fields: Iterable[tuple[int, int]]) -> bytes:
  """Packs variable-width (value, bit_width) integer fields LSB-first."""
  out = bytearray()
  acc = 0
  bits = 0
  for value, width in fields:
    acc |= value << bits
    bits += width
    while bits >= 8:
      out.append(acc & 0xFF)
      acc >>= 8
      bits -= 8
  if bits > 0:
    out.append(acc & 0xFF)
  return bytes(out)


def _build_animated_3frame_gif() -> bytes:
  """Builds a deterministic 2x2 3-frame animated GIF89a with distinct frames."""
  out = bytearray()
  # Header + Logical Screen Descriptor: 2x2, Global Color Table (4 entries).
  # Packed byte: GCT flag=1 (0x80), color res=7 (0x70), sort=0, GCT size=1 (4).
  out.extend(b"GIF89a")
  out.extend(struct.pack("<HHBBB", 2, 2, 0xF1, 0, 0))
  # Global Color Table (4 RGB entries): Red, Green, Blue, Yellow.
  out.extend(bytes([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0]))
  # Netscape 2.0 looping application extension (infinite loop).
  out.extend(b"\x21\xff\x0bNETSCAPE2.0\x03\x01\x00\x00\x00")

  # Frames: (color_index, delay_in_10ms_units) -> 100 ms, 250 ms, 500 ms.
  # With min_code_size=2 (code width 3), Clear=4, EOI=5. Emit Clear between
  # pixels so the table never grows past 3-bit codes.
  for color_idx, delay_cs in [(0, 10), (1, 25), (2, 50)]:
    # Graphic Control Extension: disposal=0, no transparency, explicit delay.
    out.extend(struct.pack("<BBBBHBB", 0x21, 0xF9, 4, 0, delay_cs, 0, 0))
    # Image Descriptor: (0, 0, 2x2), no local color table.
    out.extend(struct.pack("<BHHHHB", 0x2C, 0, 0, 2, 2, 0))
    # Image Data: LZW minimum code size = 2.
    out.append(2)
    codes = (4, color_idx, 4, color_idx, 4, color_idx, 4, color_idx, 5)
    lzw = _pack_lsb_bits((code, 3) for code in codes)
    out.append(len(lzw))
    out.extend(lzw)
    out.append(0)  # Block terminator

  out.append(0x3B)  # Trailer
  return bytes(out)


def _riff_chunk(fourcc: bytes, payload: bytes) -> bytes:
  """Wraps payload in a RIFF chunk with an even-byte padding byte if needed."""
  pad = b"\x00" if len(payload) % 2 else b""
  return fourcc + struct.pack("<I", len(payload)) + payload + pad


def _build_solid_vp8l(
    width: int, height: int, rgba: tuple[int, int, int, int]
) -> bytes:
  """Builds a lossless WebP (VP8L) bitstream filled with a single RGBA color.

  Uses five simple 1-symbol Huffman prefix codes (green, red, blue, alpha,
  distance) so every pixel consumes zero entropy bits while remaining a valid
  VP8L stream per the WebP Lossless Bitstream Specification.

  Args:
    width: Image width in pixels.
    height: Image height in pixels.
    rgba: Solid pixel color as an (R, G, B, A) 8-bit channel tuple.

  Returns:
    Encoded VP8L bitstream payload bytes.
  """
  red, green, blue, alpha = rgba
  fields: list[tuple[int, int]] = [
      (0x2F, 8),  # VP8L signature
      (width - 1, 14),
      (height - 1, 14),
      (1, 1),  # alpha_is_used = true
      (0, 3),  # version_number = 0
      (0, 1),  # transform_present = false
      (0, 1),  # use_color_cache = false
      (0, 1),  # use_meta_huffman = false
  ]
  for symbol in (green, red, blue, alpha, 0):
    # Simple 1-symbol 8-bit Huffman code: simple=1, num_symbols-1=0, 8bit=1.
    fields.extend([(1, 1), (0, 1), (1, 1), (symbol, 8)])
  return _pack_lsb_bits(fields)


def _build_animated_3frame_webp() -> bytes:
  """Builds a deterministic 2x2 3-frame animated lossless WebP fixture."""
  width, height = 2, 2
  # VP8X: flags = alpha (0x10) | animation (0x02), 3 reserved bytes,
  # 24-bit (width - 1) and (height - 1).
  vp8x_payload = (
      bytes([0x12, 0, 0, 0])
      + struct.pack("<I", width - 1)[:3]
      + struct.pack("<I", height - 1)[:3]
  )
  # ANIM: 4-byte BGRA background color hint + 2-byte loop count (0 = infinite).
  anim_payload = b"\x00\x00\x00\x00\x00\x00"

  frames: list[bytes] = []
  # Distinct solid RGBA frames with delays 100 ms, 250 ms, 500 ms.
  frame_specs = [
      ((255, 0, 0, 255), 100),
      ((0, 255, 0, 255), 250),
      ((0, 0, 255, 255), 500),
  ]
  for rgba, delay_ms in frame_specs:
    vp8l_chunk = _riff_chunk(b"VP8L", _build_solid_vp8l(width, height, rgba))
    # ANMF header (16 bytes): x/2, y/2, w-1, h-1, duration_ms (each 24-bit LE),
    # flags=0x02 (do not alpha-blend; overwrite canvas, no disposal).
    anmf_header = (
        b"\x00\x00\x00"
        + b"\x00\x00\x00"
        + struct.pack("<I", width - 1)[:3]
        + struct.pack("<I", height - 1)[:3]
        + struct.pack("<I", delay_ms)[:3]
        + bytes([0x02])
    )
    frames.append(_riff_chunk(b"ANMF", anmf_header + vp8l_chunk))

  body = (
      _riff_chunk(b"VP8X", vp8x_payload)
      + _riff_chunk(b"ANIM", anim_payload)
      + b"".join(frames)
  )
  return b"RIFF" + struct.pack("<I", 4 + len(body)) + b"WEBP" + body


def _build_minimal_rgb8_jpeg() -> bytes:
  """Builds a minimal 2x2 baseline RGB JPEG (all pixels neutral gray 128)."""
  # Quantization table 0: all 64 coefficients set to 1.
  dqt = b"\xff\xdb\x00\x43\x00" + bytes([1] * 64)
  # Baseline DCT SOF0: 8-bit, 2x2, 3 components (Y/Cb/Cr) with 1x1 sampling.
  sof0 = (
      b"\xff\xc0\x00\x11\x08\x00\x02\x00\x02\x03"
      b"\x01\x11\x00\x02\x11\x00\x03\x11\x00"
  )
  # Single-symbol Huffman tables: 1-bit code `0` -> DC diff 0 / AC EOB.
  dht_dc = b"\xff\xc4\x00\x14\x00\x01" + bytes(15) + b"\x00"
  dht_ac = b"\xff\xc4\x00\x14\x10\x01" + bytes(15) + b"\x00"
  # Scan header + 1 MCU (6 zero bits for 3 DC+EOB blocks, padded with 1-bits).
  sos = b"\xff\xda\x00\x0c\x03\x01\x00\x02\x00\x03\x00\x00\x3f\x00\x03"
  return b"\xff\xd8" + dqt + sof0 + dht_dc + dht_ac + sos + b"\xff\xd9"


def generate_all() -> Mapping[str, bytes]:
  """Returns the mapping of fixture filename to deterministic file bytes."""
  fixtures: dict[str, bytes] = {}

  # 1. Clean synthetic uncompressed RGB8 TIFFs.
  rgb8_3x3_pixels = bytes([
      255, 0, 0, 0, 255, 0, 0, 0, 255,
      255, 255, 0, 0, 255, 255, 255, 0, 255,
      0, 0, 0, 128, 128, 128, 255, 255, 255,
  ])
  fixtures["rgb8_3x3.tiff"] = _build_uncompressed_tiff(
      width=3,
      height=3,
      pixels=rgb8_3x3_pixels,
      rows_per_strip=3,
      include_sample_format=True,
  )

  rgb8_17x13_pixels = bytearray()
  for y in range(13):
    for x in range(17):
      rgb8_17x13_pixels.extend(
          ((x * 15) % 256, (y * 20) % 256, ((x + y) * 9) % 256)
      )
  fixtures["rgb8_17x13.tiff"] = _build_uncompressed_tiff(
      width=17,
      height=13,
      pixels=bytes(rgb8_17x13_pixels),
      rows_per_strip=13,
  )

  rgb8_32x24_pixels = bytearray()
  for y in range(24):
    for x in range(32):
      rgb8_32x24_pixels.extend(
          ((x * 8) % 256, (y * 10) % 256, ((x ^ y) * 7) % 256)
      )
  fixtures["rgb8_32x24_multistrip.tiff"] = _build_uncompressed_tiff(
      width=32,
      height=24,
      pixels=bytes(rgb8_32x24_pixels),
      rows_per_strip=8,
  )

  # 2x2 uncompressed 8-bit CMYK TIFF using pure 0/255 values (white, black,
  # cyan, magenta) so integer and floating-point CMYK->RGB conversions match.
  # Uses `.tif` so it stays distinct from the `*.tiff` RGB/RGBA fixture glob.
  cmyk8_2x2_pixels = bytes([
      0, 0, 0, 0,        # white -> RGB (255, 255, 255)
      0, 0, 0, 255,      # black -> RGB (0, 0, 0)
      255, 0, 0, 0,      # cyan  -> RGB (0, 255, 255)
      0, 255, 0, 0,      # magenta -> RGB (255, 0, 255)
  ])
  fixtures["cmyk8_2x2.tif"] = _build_uncompressed_tiff(
      width=2,
      height=2,
      pixels=cmyk8_2x2_pixels,
      rows_per_strip=2,
      photometric=_TIFF_PHOTOMETRIC_SEPARATED,
      samples_per_pixel=4,
      ink_set=_TIFF_INK_SET_CMYK,
  )

  # 2. Compact synthetic PNG fixtures for bit depth, palette, and blending.
  palette_2 = bytes([255, 0, 0, 0, 0, 255])
  palette_4 = bytes([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0])
  fixtures["bitdepth_1_palette.png"] = _build_png(
      width=2, height=1, bit_depth=1, color_type=3,
      rows=[bytes([0x40])], palette=palette_2,
  )
  fixtures["bitdepth_2_palette.png"] = _build_png(
      width=2, height=1, bit_depth=2, color_type=3,
      rows=[bytes([0x10])], palette=palette_4,
  )
  fixtures["bitdepth_4_palette.png"] = _build_png(
      width=2, height=1, bit_depth=4, color_type=3,
      rows=[bytes([0x01])], palette=palette_4,
  )
  fixtures["bitdepth_8_palette.png"] = _build_png(
      width=2, height=1, bit_depth=8, color_type=3,
      rows=[bytes([0, 1])], palette=palette_2,
  )
  fixtures["bitdepth_8_rgb.png"] = _build_png(
      width=2, height=2, bit_depth=8, color_type=2,
      rows=[
          bytes([255, 0, 0, 0, 255, 0]),
          bytes([0, 0, 255, 10, 20, 30]),
      ],
  )
  # 3x1 16-bit RGBA: transparent, semi-transparent, and opaque pixels.
  rgba16_row = struct.pack(
      ">12H",
      0x1111, 0x2222, 0x3333, 0x0000,
      0x0000, 0xFFFF, 0x0000, 0x8000,
      0x1234, 0x5678, 0x9ABC, 0xFFFF,
  )
  fixtures["bitdepth_16_rgba.png"] = _build_png(
      width=3, height=1, bit_depth=16, color_type=6,
      rows=[rgba16_row],
  )
  # 3x1 8-bit RGBA: transparent (a=0), semi-transparent (a=128), opaque (a=255).
  fixtures["rgba8_alpha.png"] = _build_png(
      width=3, height=1, bit_depth=8, color_type=6,
      rows=[bytes([10, 20, 30, 0, 0, 200, 100, 128, 40, 80, 120, 255])],
  )
  # 3x1 8-bit Grayscale+Alpha: transparent (a=0), semi-transparent (a=128),
  # and opaque (a=255).
  fixtures["la8_alpha.png"] = _build_png(
      width=3, height=1, bit_depth=8, color_type=4,
      rows=[bytes([50, 0, 200, 128, 90, 255])],
  )

  # 3. Compact 3-frame animated GIF89a and animated lossless WebP fixtures.
  fixtures["animated_3frames.gif"] = _build_animated_3frame_gif()
  fixtures["animated_3frames.webp"] = _build_animated_3frame_webp()

  # 4. Minimal 2x2 baseline JPEG fixture for JPEG format and raw buffer checks.
  fixtures["rgb8_2x2.jpg"] = _build_minimal_rgb8_jpeg()

  return fixtures


def find_mismatched_fixtures(
    out_dir: pathlib.Path, fixtures: Mapping[str, bytes]
) -> list[str]:
  """Returns sorted fixture names under out_dir that are missing or differ.

  Args:
    out_dir: Directory containing checked-in fixture files.
    fixtures: Mapping of fixture filenames to expected byte contents.

  Returns:
    Sorted list of fixture filenames whose on-disk contents do not match.
  """
  return [
      name
      for name, expected in sorted(fixtures.items())
      if not (out_dir / name).exists()
      or (out_dir / name).read_bytes() != expected
  ]


def write_fixtures(
    out_dir: pathlib.Path, fixtures: Mapping[str, bytes]
) -> None:
  """Writes all generated fixture files into out_dir.

  Args:
    out_dir: Destination directory for generated fixture files.
    fixtures: Mapping of fixture filenames to file bytes.
  """
  for name, content in sorted(fixtures.items()):
    (out_dir / name).write_bytes(content)


def main(argv: Sequence[str] | None = None) -> int:
  """Parses CLI flags and regenerates or verifies synthetic fixtures.

  Args:
    argv: Command-line arguments to parse, or None to use sys.argv[1:].

  Returns:
    Process exit code (0 on success, 1 on fixture mismatch in --check mode).
  """
  parser = argparse.ArgumentParser(description=__doc__)
  parser.add_argument(
      "--check",
      action="store_true",
      help="Verify that checked-in fixtures match generated bytes.",
  )
  args = parser.parse_args(argv)
  out_dir = pathlib.Path(__file__).resolve().parent
  fixtures = generate_all()
  if args.check:
    mismatches = find_mismatched_fixtures(out_dir, fixtures)
    if mismatches:
      print(
          f"Fixture mismatch for: {', '.join(mismatches)}",
          file=sys.stderr,
      )
      return 1
    print(f"All {len(fixtures)} synthetic fixtures verified up to date.")
    return 0
  write_fixtures(out_dir, fixtures)
  print(f"Generated {len(fixtures)} synthetic fixtures in {out_dir.name}/.")
  return 0


if __name__ == "__main__":
  sys.exit(main())
