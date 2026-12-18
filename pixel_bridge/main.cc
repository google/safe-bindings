#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <utility>

#include "pixel_bridge.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"

namespace {

// Minimal valid 1x1 24-bit uncompressed BMP (14-byte file header, 40-byte
// BITMAPINFOHEADER, 4-byte padded BGR pixel) used when no image path is given.
constexpr uint8_t kOneByOneBmp[] = {
    0x42, 0x4d, 0x3a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x36, 0x00,
    0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x01, 0x00, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00,
};

absl::StatusOr<security::pixel_bridge::ImageReader> OpenImage(int argc,
                                                              char** argv) {
  if (argc >= 2) {
    return security::pixel_bridge::ImageReader::NewFromFile(argv[1]);
  }
  return security::pixel_bridge::ImageReader(absl::string_view(
      reinterpret_cast<const char*>(kOneByOneBmp), sizeof(kOneByOneBmp)));
}

}  // namespace

int main(int argc, char** argv) {
  // Read the image file, or decode an inline 1x1 BMP if no path is provided.
  absl::StatusOr<security::pixel_bridge::ImageReader> reader =
      OpenImage(argc, argv);
  if (!reader.ok()) {
    std::cerr << "Error reading image: " << reader.status() << "\n";
    return 1;
  }

  // Convert reader to decoder.
  absl::StatusOr<security::pixel_bridge::ImageDecoder> decoder =
      std::move(*reader).IntoDecoder();
  if (!decoder.ok()) {
    std::cerr << "Error decoding image: " << decoder.status() << "\n";
    return 1;
  }

  // Print some basic info.
  std::cout << "Image Dimensions: " << decoder->GetWidth() << "x"
            << decoder->GetHeight() << "\n";

  // Try to read EXIF metadata.
  absl::StatusOr<std::optional<std::string>> exif = decoder->GetExifMetadata();
  if (!exif.ok()) {
    std::cerr << "Error reading EXIF metadata: " << exif.status() << "\n";
    return 1;
  }
  if (exif->has_value()) {
    std::cout << "EXIF metadata size: " << (*exif)->size() << " bytes\n";
  } else {
    std::cout << "No EXIF metadata found.\n";
  }

  return 0;
}
