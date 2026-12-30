#include <array>
#include <cstdint>
#include <string>
#include <utility>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_replace.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs/result.h"
#include "support/rs/vec.h"
#include "crubit/rust.h"
#include "test_utils/file_utils.h"

namespace rust {
namespace {

using ::absl_testing::IsOk;

constexpr absl::string_view kTestdataDir = "pixel_bridge/testdata";

constexpr std::array<absl::string_view, 6> kTiffFixtures = {
    "alpha_associated.tiff",
    "alpha_missing.tiff",
    "alpha_straight.tiff",
    "rgb8_17x13.tiff",
    "rgb8_32x24_multistrip.tiff",
    "rgb8_3x3.tiff",
};

class PixelBridgeCcTest : public testing::TestWithParam<absl::string_view> {
 protected:
  void SetUp() override {
    filepath_ = security::safe_bindings::test_utils::GetTestdataPath(
        kTestdataDir, GetParam());
    absl::StatusOr<std::string> contents =
        security::safe_bindings::test_utils::ReadFileBytes(filepath_);
    ASSERT_THAT(contents, IsOk());
    file_content_ = std::move(*contents);
  }

  std::string filepath_;
  std::string file_content_;
};

TEST_P(PixelBridgeCcTest, TestReaderFile) {
  SCOPED_TRACE(absl::StrCat("Testing file: ", filepath_));
  rs::Result<reader::ImageReader, rs::Vec<uint8_t>> reader_file =
      reader::ImageReader::new_from_file(absl::Span<const uint8_t>(
          reinterpret_cast<const uint8_t*>(filepath_.data()),
          filepath_.size()));
  ASSERT_TRUE(reader_file.has_value());
  reader::ImageReader reader = std::move(reader_file).value();
  rs::Result<image::ImageDecoder, rs::Vec<uint8_t>> result_decoder =
      std::move(reader).into_decoder();
  ASSERT_TRUE(result_decoder.has_value());
}

TEST_P(PixelBridgeCcTest, TestReaderMemory) {
  SCOPED_TRACE(absl::StrCat("Testing file: ", filepath_));
  // Tests that we can construct the reader and all access to the memory on
  // Rust side is working fine.
  // NOTE: b/434188763 - Test the actually bridged methods once available.
  reader::ImageReader reader_memory =
      reader::ImageReader::new_in_memory(absl::Span<const uint8_t>(
          reinterpret_cast<const uint8_t*>(file_content_.data()),
          file_content_.size()));
  rs::Result<image::ImageDecoder, rs::Vec<uint8_t>> result_samples =
      std::move(reader_memory).into_decoder();
  ASSERT_TRUE(result_samples.has_value());
}

INSTANTIATE_TEST_SUITE_P(
    PixelBridgeCcTestInstance, PixelBridgeCcTest,
    testing::ValuesIn(kTiffFixtures),
    [](const testing::TestParamInfo<PixelBridgeCcTest::ParamType>& info) {
      std::string name(info.param);
      // The test name may only include alphanumeric characters and underscores.
      absl::StrReplaceAll({{"-", "_"}, {".", "_"}}, &name);
      return name;
    });

}  // namespace
}  // namespace rust
