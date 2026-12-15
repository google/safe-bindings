#include <bit>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include <gtest/gtest.h>
#include "absl/strings/string_view.h"
#include "support/rs/result.h"
#include "support/rs/str_ref.h"
#include "support/rs/vec.h"
#include "crubit/rust.h"

namespace rust {
namespace {

// Verifies that `value` matches `expected` while also flagging invalid C++
// representations of `bool` across the Rust/C++ FFI boundary (b/566272152).
//
// A valid C++ `bool` must have bits 1..7 cleared (0x00 for false, 0x01 for
// true). When the Rust/C++ `bool` return ABI bug leaves upper bits non-zero
// (e.g., 0x06 or 0x0c when bit 0 is 0), `!` and `!!` can misbehave depending
// on whether the compiler tests the full byte (`test %al, %al`) or flips only
// bit 0 (`xor $1, %al`). Checking `value`, `!value`, the `!!value` identity,
// and the raw `uint8_t` byte via `std::bit_cast` together catches malformed
// `bool` representations.
void DoubleCheckExpectBool(bool value, bool expected) {
  if (expected) {
    EXPECT_TRUE(value);
    EXPECT_FALSE(!value);
  } else {
    EXPECT_FALSE(value);
    EXPECT_TRUE(!value);
  }
  EXPECT_EQ(!!value, value);
  EXPECT_EQ(std::bit_cast<uint8_t>(!!value), std::bit_cast<uint8_t>(value));
  EXPECT_EQ(std::bit_cast<uint8_t>(value), expected ? 1 : 0);
}

TEST(SaphyrBindingsTest, Sequence) {
  rs::Result<NodeOwned, rs::Vec<uint8_t>> result = load("[1, 2, 3]");
  ASSERT_TRUE(result.has_value());

  NodeOwned docs = std::move(result).value();
  ASSERT_EQ(docs.len(), 1);

  NodeView node = *docs.get_at_index(0);

  EXPECT_EQ(*node.get_at_index(0)->as_i64(), 1);
  EXPECT_EQ(*node.get_at_index(1)->as_i64(), 2);
  EXPECT_EQ(*node.get_at_index(2)->as_i64(), 3);

  // Test editing a node
  NodeOwned owned_node = node.to_owned();
  owned_node.set_at_index(0, yaml_owned_from_i64(100));
  EXPECT_EQ(*owned_node.get_at_index(0)->as_i64(), 100);
  EXPECT_EQ(*node.get_at_index(0)->as_i64(), 1);
}

TEST(SaphyrBindingsTest, Scalars) {
  rs::Result<NodeOwned, rs::Vec<uint8_t>> result =
      load("[1, 2.5, true, 'hello']");
  ASSERT_TRUE(result.has_value());
  NodeOwned docs = std::move(result).value();
  NodeView seq = *docs.get_at_index(0);

  EXPECT_EQ(*seq.get_at_index(0)->as_i64(), 1);
  EXPECT_DOUBLE_EQ(*seq.get_at_index(1)->as_f64(), 2.5);
  EXPECT_TRUE(*seq.get_at_index(2)->as_bool());
  EXPECT_EQ(*seq.get_at_index(3)->as_str(), "hello");
}

TEST(SaphyrBindingsTest, IsScalarFalseForSequenceNodes) {
  rs::Result<NodeOwned, rs::Vec<uint8_t>> seq_result =
      load("[1, 2.5, true, 'hello', ~]");
  ASSERT_TRUE(seq_result.has_value());
  NodeOwned seq_docs = std::move(seq_result).value();
  DoubleCheckExpectBool(seq_docs.is_scalar(), false);

  NodeView seq_view = *seq_docs.get_at_index(0);
  DoubleCheckExpectBool(seq_view.is_scalar(), false);

  NodeOwned seq_owned = seq_view.to_owned();
  DoubleCheckExpectBool(seq_owned.is_scalar(), false);
}

TEST(SaphyrBindingsTest, IsScalarFalseForMappingNodes) {
  rs::Result<NodeOwned, rs::Vec<uint8_t>> map_result =
      load("{seq: [1], map: {k: v}, scalar: 42, null_val: null}");
  ASSERT_TRUE(map_result.has_value());
  NodeOwned map_docs = std::move(map_result).value();
  NodeView map_view = *map_docs.get_at_index(0);
  DoubleCheckExpectBool(map_view.is_scalar(), false);

  NodeOwned map_owned = map_view.to_owned();
  DoubleCheckExpectBool(map_owned.is_scalar(), false);

  NodeView nested_seq_view = *map_view.get_at_key("seq");
  DoubleCheckExpectBool(nested_seq_view.is_scalar(), false);

  NodeView nested_map_view = *map_view.get_at_key("map");
  DoubleCheckExpectBool(nested_map_view.is_scalar(), false);
}

TEST(SaphyrBindingsTest, IsScalarFalseForUndefinedNodes) {
  NodeOwned none_owned;
  DoubleCheckExpectBool(none_owned.is_scalar(), false);

  NodeView none_view;
  DoubleCheckExpectBool(none_view.is_scalar(), false);
}

using SaphyrBindingsScalarTest = ::testing::TestWithParam<absl::string_view>;

TEST_P(SaphyrBindingsScalarTest, IsScalarTrueForScalarNodes) {
  std::optional<rs::StrRef> input = rs::StrRef::FromUtf8(GetParam());
  ASSERT_TRUE(input.has_value());
  rs::Result<NodeOwned, rs::Vec<uint8_t>> scalar_result = load(*input);
  ASSERT_TRUE(scalar_result.has_value());
  NodeOwned scalar_docs = std::move(scalar_result).value();

  NodeView scalar_view = *scalar_docs.get_at_index(0);
  DoubleCheckExpectBool(scalar_view.is_scalar(), true);

  NodeOwned scalar_owned = scalar_view.to_owned();
  DoubleCheckExpectBool(scalar_owned.is_scalar(), true);
}

INSTANTIATE_TEST_SUITE_P(ScalarTypes, SaphyrBindingsScalarTest,
                         ::testing::Values("42", "3.14", "true", "'hello'",
                                           "null", "~"));

TEST(SaphyrBindingsTest, Mapping) {
  rs::Result<NodeOwned, rs::Vec<uint8_t>> result = load("{a: 1, b: 2}");
  ASSERT_TRUE(result.has_value());
  NodeOwned docs = std::move(result).value();

  NodeView doc = *docs.get_at_index(0);
  ASSERT_TRUE(doc.is_mapping());
  EXPECT_EQ(*doc.get_at_key("a")->as_i64(), 1);
  EXPECT_EQ(*doc.get_at_key("b")->as_i64(), 2);
}

TEST(SaphyrBindingsTest, Missing) {
  rs::Result<NodeOwned, rs::Vec<uint8_t>> result = load("[1]");
  ASSERT_TRUE(result.has_value());
  NodeOwned docs = std::move(result).value();
  NodeView seq = *docs.get_at_index(0);

  EXPECT_TRUE(seq.get_at_index(0).has_value());
  EXPECT_FALSE(seq.get_at_index(1).has_value());
  EXPECT_FALSE(NodeView().to_owned().is_defined());
}

TEST(SaphyrBindingsTest, EditMapping) {
  rs::Result<NodeOwned, rs::Vec<uint8_t>> result = load("{}");
  ASSERT_TRUE(result.has_value());
  NodeOwned docs = std::move(result).value();
  NodeView doc_view = *docs.get_at_index(0);
  NodeOwned doc = doc_view.to_owned();

  doc.set_at_key("new_key", yaml_owned_from_i64(42));
  EXPECT_EQ(*doc.get_at_key("new_key")->as_i64(), 42);

  doc.set_at_key("new_key", yaml_owned_from_i64(100));
  EXPECT_EQ(*doc.get_at_key("new_key")->as_i64(), 100);
}

TEST(SaphyrBindingsTest, EditSequenceReplacementAndAppend) {
  rs::Result<NodeOwned, rs::Vec<uint8_t>> result = load("[1, 2]");
  ASSERT_TRUE(result.has_value());
  NodeOwned docs = std::move(result).value();
  NodeView seq_view = *docs.get_at_index(0);
  NodeOwned seq = seq_view.to_owned();

  // Replacement
  seq.set_at_index(0, yaml_owned_from_i64(0));
  EXPECT_EQ(*seq.get_at_index(0)->as_i64(), 0);
  EXPECT_EQ(*seq.get_at_index(1)->as_i64(), 2);
  EXPECT_EQ(seq.len(), 2);

  // Append
  seq.set_at_index(2, yaml_owned_from_i64(3));
  EXPECT_EQ(*seq.get_at_index(2)->as_i64(), 3);
  EXPECT_EQ(seq.len(), 3);

  // Append again
  seq.set_at_index(3, yaml_owned_from_i64(4));
  EXPECT_EQ(*seq.get_at_index(3)->as_i64(), 4);
  EXPECT_EQ(seq.len(), 4);
}

}  // namespace
}  // namespace rust
