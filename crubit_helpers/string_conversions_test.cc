#include "crubit_helpers/string_conversions.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>
#include "absl/strings/string_view.h"
#include "crubit/std.h"

namespace security::crubit_helpers {
namespace {

struct FakeAsPtrVec {
  const uint8_t* as_ptr() const { return data.data(); }
  size_t len() const { return data.size(); }

  std::vector<uint8_t> data;
};

struct RawAsPtrVec {
  const uint8_t* ptr;
  size_t length;

  const uint8_t* as_ptr() const { return ptr; }
  size_t len() const { return length; }
};

struct RawDataVec {
  const uint8_t* ptr;
  size_t length;

  const uint8_t* data() const { return ptr; }
  size_t size() const { return length; }
};

TEST(CrubitHelpersTest, StringViewFromEmptyAsPtrVec) {
  const FakeAsPtrVec empty_vec;

  const absl::string_view empty_sv = StringViewFromVecU8(empty_vec);
  EXPECT_EQ(empty_sv, "");
}

TEST(CrubitHelpersTest, StringViewFromAsPtrVec) {
  static constexpr std::string_view example_str = "example_str";
  const FakeAsPtrVec vec{
      .data = std::vector<uint8_t>(example_str.begin(), example_str.end()),
  };

  const absl::string_view sv = StringViewFromVecU8(vec);
  EXPECT_EQ(sv, example_str);
}

TEST(CrubitHelpersTest, StringViewFromEmptyDataVec) {
  const std::vector<uint8_t> empty_vec;

  const absl::string_view empty_sv = StringViewFromVecU8(empty_vec);
  EXPECT_EQ(empty_sv, "");
}

TEST(CrubitHelpersTest, StringViewFromDataVec) {
  static constexpr std::string_view example_str = "example_str";
  const std::vector<uint8_t> vec(example_str.begin(), example_str.end());

  const absl::string_view sv = StringViewFromVecU8(vec);
  EXPECT_EQ(sv, example_str);
}

TEST(CrubitHelpersTest, StringViewFromEmptyRsVec) {
  const rs::Vec<uint8_t> empty_vec;

  const absl::string_view empty_sv = StringViewFromVecU8(empty_vec);
  EXPECT_TRUE(empty_sv.empty());
  EXPECT_EQ(empty_sv, "");
  ASSERT_NE(empty_sv.data(), nullptr);
  EXPECT_NE(reinterpret_cast<uintptr_t>(empty_sv.data()), alignof(uint8_t));
  EXPECT_EQ(empty_sv.begin(), empty_sv.end());
  EXPECT_EQ(std::string(empty_sv), "");

  char dst = 'x';
  std::memcpy(&dst, empty_sv.data(), empty_sv.size());
  EXPECT_EQ(dst, 'x');
  EXPECT_EQ(std::memcmp(empty_sv.data(), "", empty_sv.size()), 0);
}

TEST(CrubitHelpersTest, StringViewFromClearedRsVec) {
  rs::Vec<uint8_t> vec;
  vec.push_back('a');
  vec.clear();

  const absl::string_view empty_sv = StringViewFromVecU8(vec);
  EXPECT_TRUE(empty_sv.empty());
  EXPECT_EQ(empty_sv, "");
  ASSERT_NE(empty_sv.data(), nullptr);
  EXPECT_EQ(std::string(empty_sv), "");
}

TEST(CrubitHelpersTest, StringViewFromRsVec) {
  constexpr absl::string_view kExampleStr = "example_str";
  rs::Vec<uint8_t> vec;
  for (const char c : kExampleStr) {
    vec.push_back(static_cast<uint8_t>(c));
  }

  const absl::string_view sv = StringViewFromVecU8(vec);
  EXPECT_EQ(sv, kExampleStr);
  EXPECT_EQ(sv.data(), reinterpret_cast<const char*>(vec.data()));
}

TEST(CrubitHelpersTest, EmptyVecIgnoresDanglingAndNullPointers) {
  const uint8_t* dangling_ptr =
      reinterpret_cast<const uint8_t*>(alignof(uint8_t));

  const RawAsPtrVec dangling_as_ptr{.ptr = dangling_ptr, .length = 0};
  const absl::string_view from_dangling_as_ptr =
      StringViewFromVecU8(dangling_as_ptr);
  EXPECT_TRUE(from_dangling_as_ptr.empty());
  EXPECT_NE(from_dangling_as_ptr.data(), nullptr);
  EXPECT_NE(from_dangling_as_ptr.data(),
            reinterpret_cast<const char*>(dangling_ptr));

  const RawAsPtrVec null_as_ptr{.ptr = nullptr, .length = 0};
  const absl::string_view from_null_as_ptr = StringViewFromVecU8(null_as_ptr);
  EXPECT_TRUE(from_null_as_ptr.empty());
  EXPECT_NE(from_null_as_ptr.data(), nullptr);

  const RawDataVec dangling_data{.ptr = dangling_ptr, .length = 0};
  const absl::string_view from_dangling_data =
      StringViewFromVecU8(dangling_data);
  EXPECT_TRUE(from_dangling_data.empty());
  EXPECT_NE(from_dangling_data.data(), nullptr);
  EXPECT_NE(from_dangling_data.data(),
            reinterpret_cast<const char*>(dangling_ptr));

  const RawDataVec null_data{.ptr = nullptr, .length = 0};
  const absl::string_view from_null_data = StringViewFromVecU8(null_data);
  EXPECT_TRUE(from_null_data.empty());
  EXPECT_NE(from_null_data.data(), nullptr);
}

}  // namespace
}  // namespace security::crubit_helpers
