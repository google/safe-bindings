#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "node.h"

namespace security::yaml {
namespace {
using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::AllOf;
using ::testing::HasSubstr;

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

TEST(YamlWrapperTest, ParseSequence) {
  absl::StatusOr<Node> node = Load("- 1\n- 2");
  ASSERT_THAT(node, IsOk());
  EXPECT_TRUE(node->IsSequence());
  EXPECT_FALSE(node->IsMap());
  EXPECT_EQ((*node)[0].as_optional<int64_t>(), 1);
  EXPECT_EQ((*node)[1].as_optional<int64_t>(), 2);
}

TEST(YamlWrapperTest, ParseMap) {
  absl::StatusOr<Node> node = Load("key1: value1\nkey2: 2");
  ASSERT_THAT(node, IsOk());
  EXPECT_FALSE(node->IsSequence());
  ASSERT_TRUE(node->IsMap());
  EXPECT_EQ((*node)["key2"].as_optional<int64_t>(), 2);
}

TEST(YamlWrapperTest, LoadFailsWithInvalidYaml) {
  EXPECT_THAT(Load("key: value: invalid"),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(YamlWrapperTest, LoadFailsWithInvalidUtf8) {
  for (absl::string_view invalid_utf8 : {
           absl::string_view("key: \xff\xff"),
           absl::string_view("\xe0\x80\x80"),
           absl::string_view("\xed\xa0\x80"),
           absl::string_view("a\x80"),
           absl::string_view("key: a\0\xff", 8),
       }) {
    EXPECT_THAT(Load(invalid_utf8), StatusIs(absl::StatusCode::kInvalidArgument,
                                             HasSubstr("UTF-8")));
  }

  for (const char* invalid_cstr : {
           "key: \xff\xff",
           "\xe0\x80\x80",
           "\xed\xa0\x80",
           "a\x80",
       }) {
    EXPECT_THAT(Load(invalid_cstr), StatusIs(absl::StatusCode::kInvalidArgument,
                                             HasSubstr("UTF-8")));
  }
}

TEST(YamlWrapperTest, LoadFailsWithNullInput) {
  EXPECT_THAT(Load(static_cast<const char*>(nullptr)),
              StatusIs(absl::StatusCode::kInvalidArgument, HasSubstr("null")));
}

TEST(YamlWrapperTest, LookupWithInvalidUtf8OrNullKeyReturnsUndefined) {
  absl::StatusOr<Node> node = Load("key1: value1\nkey2: 2");
  ASSERT_THAT(node, IsOk());
  NodeView view = node->as_view();

  for (absl::string_view invalid_key : {
           absl::string_view("\xff\xff"),
           absl::string_view("\xe0\x80\x80"),
           absl::string_view("\xed\xa0\x80"),
           absl::string_view("a\x80"),
           absl::string_view("key1\0\xff", 6),
       }) {
    EXPECT_FALSE((*node)[invalid_key].IsDefined());
    EXPECT_FALSE(view[invalid_key].IsDefined());
  }

  for (const char* invalid_cstr : {
           "\xff\xff",
           "\xe0\x80\x80",
           "\xed\xa0\x80",
           "a\x80",
           static_cast<const char*>(nullptr),
       }) {
    EXPECT_FALSE((*node)[invalid_cstr].IsDefined());
    EXPECT_FALSE(view[invalid_cstr].IsDefined());
  }
}

TEST(YamlWrapperTest, ValidMultibyteUtf8AcrossLoadLookupAndToYaml) {
  constexpr absl::string_view kUtf8Yaml = "clé: café\n日本語: 値";
  absl::StatusOr<Node> from_sv = Load(kUtf8Yaml);
  ASSERT_THAT(from_sv, IsOk());
  NodeView view = from_sv->as_view();

  EXPECT_EQ((*from_sv)["clé"].as_optional<absl::string_view>(), "café");
  EXPECT_EQ(
      (*from_sv)[absl::string_view("clé")].as_optional<absl::string_view>(),
      "café");
  EXPECT_EQ(
      (*from_sv)[absl::string_view("日本語")].as_optional<absl::string_view>(),
      "値");
  EXPECT_EQ(view["clé"].as_optional<absl::string_view>(), "café");
  EXPECT_EQ(view[absl::string_view("clé")].as_optional<absl::string_view>(),
            "café");
  EXPECT_EQ(view[absl::string_view("日本語")].as_optional<absl::string_view>(),
            "値");

  absl::StatusOr<Node> from_cstr = Load("clé: café\n日本語: 値");
  ASSERT_THAT(from_cstr, IsOk());
  EXPECT_EQ((*from_cstr)["clé"].as_optional<absl::string_view>(), "café");
  EXPECT_EQ((*from_cstr)["日本語"].as_optional<absl::string_view>(), "値");

  absl::StatusOr<Node> seq = Load("- placeholder");
  ASSERT_THAT(seq, IsOk());
  seq->SetAtIndex(0, ToYaml("café 🎉"));
  EXPECT_EQ((*seq)[0].as_optional<absl::string_view>(), "café 🎉");
}

TEST(YamlWrapperTest, AddingNodesWithDifferentScalarTypes) {
  absl::StatusOr<Node> node = Load("- 1\n- 2");
  ASSERT_THAT(node, IsOk());
  node->SetAtIndex(0, ToYaml(100));
  node->SetAtIndex(1, ToYaml(5.2));
  node->SetAtIndex(2, ToYaml(true));
  node->SetAtIndex(3, ToYaml("hello"));
  EXPECT_EQ((*node)[0].as_optional<int64_t>(), 100);
  EXPECT_EQ((*node)[1].as_optional<double>(), 5.2);
  EXPECT_EQ((*node)[2].as_optional<bool>(), true);
  EXPECT_EQ((*node)[3].as_optional<std::string_view>(), "hello");
}

TEST(YamlWrapperTest, ToYamlNullDies) {
  EXPECT_DEATH(ToYaml(nullptr), "Must be non-null");
}

TEST(YamlWrapperTest, ToYamlInvalidUtf8Dies) {
  EXPECT_DEATH(ToYaml("bad\xff"), "valid UTF-8");
}

TEST(YamlWrapperTest, ParseScalars) {
  absl::StatusOr<Node> node = Load("- true\n- 'hello'");
  ASSERT_THAT(node, IsOk());
  EXPECT_TRUE((*node)[0].as_optional<bool>());
  EXPECT_EQ((*node)[0].as_optional<std::string>(), std::nullopt);
  EXPECT_EQ((*node)[1].as_optional<std::string_view>(), "hello");
  EXPECT_EQ((*node)[1].as_optional<std::string>(), "hello");

  absl::StatusOr<Node> str_node = Load("'hello'");
  ASSERT_THAT(str_node, IsOk());
  EXPECT_EQ(str_node->as_optional<std::string_view>(), "hello");
  EXPECT_EQ(str_node->as_optional<std::string>(), "hello");
  EXPECT_EQ(str_node->as_optional<int64_t>(), std::nullopt);

  absl::StatusOr<Node> int_node = Load("42");
  ASSERT_THAT(int_node, IsOk());
  EXPECT_EQ(int_node->as_optional<int64_t>(), 42);
  EXPECT_EQ(int_node->as_optional<int>(), 42);
  EXPECT_EQ(int_node->as_optional<size_t>(), 42);
  EXPECT_EQ(int_node->as_optional<std::string>(), std::nullopt);
}

TEST(YamlWrapperTest, IsScalarFalseForSequenceNodes) {
  absl::StatusOr<Node> seq_node =
      Load("- 1\n- 2.5\n- true\n- 'hello'\n- ~");
  ASSERT_THAT(seq_node, IsOk());
  DoubleCheckExpectBool(seq_node->IsScalar(), false);

  NodeView seq_view = seq_node->as_view();
  DoubleCheckExpectBool(seq_view.IsScalar(), false);
}

TEST(YamlWrapperTest, IsScalarFalseForMappingNodes) {
  absl::StatusOr<Node> map_node =
      Load("seq:\n  - 1\nmap:\n  k: v\nscalar: 42\nnull_val: null");
  ASSERT_THAT(map_node, IsOk());
  DoubleCheckExpectBool(map_node->IsScalar(), false);

  NodeView map_view = map_node->as_view();
  DoubleCheckExpectBool(map_view.IsScalar(), false);

  NodeView nested_seq_view = (*map_node)["seq"];
  DoubleCheckExpectBool(nested_seq_view.IsScalar(), false);

  NodeView nested_map_view = (*map_node)["map"];
  DoubleCheckExpectBool(nested_map_view.IsScalar(), false);
}

TEST(YamlWrapperTest, IsScalarFalseForUndefinedNodes) {
  Node undefined_node;
  DoubleCheckExpectBool(undefined_node.IsScalar(), false);

  NodeView undefined_view;
  DoubleCheckExpectBool(undefined_view.IsScalar(), false);

  absl::StatusOr<Node> map_node = Load("k: v");
  ASSERT_THAT(map_node, IsOk());
  NodeView missing_key_view = (*map_node)["non_existent_key"];
  DoubleCheckExpectBool(missing_key_view.IsScalar(), false);

  absl::StatusOr<Node> seq_node = Load("- 1");
  ASSERT_THAT(seq_node, IsOk());
  NodeView out_of_bounds_view = (*seq_node)[99];
  DoubleCheckExpectBool(out_of_bounds_view.IsScalar(), false);
}

using YamlWrapperScalarTest = ::testing::TestWithParam<std::string_view>;

TEST_P(YamlWrapperScalarTest, IsScalarTrueForScalarNodes) {
  absl::StatusOr<Node> scalar_node = Load(GetParam());
  ASSERT_THAT(scalar_node, IsOk());
  DoubleCheckExpectBool(scalar_node->IsScalar(), true);

  NodeView scalar_view = scalar_node->as_view();
  DoubleCheckExpectBool(scalar_view.IsScalar(), true);
}

INSTANTIATE_TEST_SUITE_P(ScalarTypes, YamlWrapperScalarTest,
                         ::testing::Values("42", "3.14", "true", "'hello'",
                                           "null", "~"));

TEST(YamlWrapperTest, Optional) {
  absl::StatusOr<Node> node = Load("- 1\n- 2");
  ASSERT_THAT(node, IsOk());
  EXPECT_EQ((*node)[0].as_optional<int64_t>(), 1);
  EXPECT_EQ((*node)[1].as_optional<int64_t>(), 2);

  // Verify failure case (strict type checking)
  auto bad_cast = (*node)[0].as_optional<bool>();
  EXPECT_FALSE(bad_cast.has_value());
}

TEST(YamlWrapperTest, SafeGetAccess) {
  absl::StatusOr<Node> node = Load("key1: value1\nkey2:\n  - 1\n  - 2");
  ASSERT_THAT(node, IsOk());

  // Node tests (map)
  std::optional<NodeView> key1_opt = node->Get("key1");
  ASSERT_TRUE(key1_opt.has_value());
  EXPECT_EQ(key1_opt->as_optional<std::string_view>(), "value1");

  std::optional<NodeView> missing_key_opt = node->Get("non_existent_key");
  EXPECT_FALSE(missing_key_opt.has_value());

  // NodeView tests (sequence within a map)
  NodeView seq_view = (*node)["key2"];
  ASSERT_TRUE(seq_view.IsSequence());

  std::optional<NodeView> index_0_opt = seq_view.Get(0);
  ASSERT_TRUE(index_0_opt.has_value());
  EXPECT_EQ(index_0_opt->as_optional<int64_t>(), 1);

  std::optional<NodeView> out_of_bounds_opt = seq_view.Get(100);
  EXPECT_FALSE(out_of_bounds_opt.has_value());

  // Node tests (sequence - trying to get from map node should safely fail)
  std::optional<NodeView> invalid_index_on_map = node->Get(0);
  EXPECT_FALSE(invalid_index_on_map.has_value());
}

TEST(YamlWrapperTest, SequenceIteration) {
  absl::StatusOr<Node> node = Load("seq: [1, 2, 3]");
  ASSERT_THAT(node, IsOk());
  NodeView seq = (*node)["seq"];

  int64_t expected = 1;
  for (NodeView elem : seq) {
    EXPECT_EQ(elem.as_optional<int64_t>(), expected);
    expected++;
  }
  EXPECT_EQ(expected, 4);
}

TEST(YamlWrapperTest, MapIteration) {
  absl::StatusOr<Node> node = Load("map:\n  a: 1\n  b: 2");
  ASSERT_THAT(node, IsOk());
  NodeView map = (*node)["map"];

  int count = 0;
  for (auto it = map.begin(); it != map.end(); ++it) {
    auto key = it->first.as_optional<std::string_view>();
    auto value = it->second.as_optional<int64_t>();
    ASSERT_TRUE(key.has_value());
    ASSERT_TRUE(value.has_value());
    if (*key == "a") {
      EXPECT_EQ(*value, 1);
    } else if (*key == "b") {
      EXPECT_EQ(*value, 2);
    } else {
      FAIL() << "Unexpected key: " << *key;
    }
    count++;
  }
  EXPECT_EQ(count, 2);
}

TEST(YamlWrapperTest, IteratorCopiesAreIndependent) {
  absl::StatusOr<Node> node = Load("seq: [1, 2, 3]");
  ASSERT_THAT(node, IsOk());
  NodeView view = (*node)["seq"];

  auto it1 = view.begin();
  ASSERT_TRUE(it1 != view.end());
  EXPECT_EQ((*it1).first.as_optional<int64_t>(), 1);

  auto it2 = it1;  // copy the iterator

  // Advance it1
  ++it1;
  ASSERT_TRUE(it1 != view.end());
  EXPECT_EQ((*it1).first.as_optional<int64_t>(), 2);

  // it2 should remain at the first element
  ASSERT_TRUE(it2 != view.end());
  EXPECT_EQ((*it2).first.as_optional<int64_t>(), 1);

  // Advance it2
  ++it2;
  ASSERT_TRUE(it2 != view.end());
  EXPECT_EQ((*it2).first.as_optional<int64_t>(), 2);
}

TEST(NodeEmitTest, ScalarEmission) {
  absl::StatusOr<Node> node = Load("42");
  ASSERT_THAT(node, IsOk());
  EXPECT_THAT(Dump(*node), IsOkAndHolds(HasSubstr("42")));
}

TEST(NodeEmitTest, SequenceEmission) {
  absl::StatusOr<Node> node = Load("[1, 2, 3]");
  ASSERT_THAT(node, IsOk());
  EXPECT_THAT(Dump(*node), IsOkAndHolds(AllOf(HasSubstr("1"), HasSubstr("2"),
                                              HasSubstr("3"))));
}

TEST(NodeEmitTest, MapEmission) {
  absl::StatusOr<Node> node = Load("{a: 1, b: 2}");
  ASSERT_THAT(node, IsOk());
  EXPECT_THAT(Dump(*node),
              IsOkAndHolds(AllOf(HasSubstr("a: 1"), HasSubstr("b: 2"))));
}

TEST(NodeEmitTest, OperatorOutputStream) {
  absl::StatusOr<Node> node = Load("hello");
  ASSERT_THAT(node, IsOk());
  std::stringstream ss;
  ss << *node;
  EXPECT_THAT(ss.str(), HasSubstr("hello"));
}

TEST(NodeEmitTest, NodeViewMethod) {
  absl::StatusOr<Node> node = Load("hello");
  ASSERT_THAT(node, IsOk());
  NodeView view = node->as_view();
  EXPECT_THAT(view.Dump(), IsOkAndHolds(HasSubstr("hello")));
}

TEST(YamlWrapperTest, NodeMoves) {
  absl::StatusOr<Node> loaded_first = Load("- 1\n- 2");
  ASSERT_THAT(loaded_first, IsOk());
  auto node = std::make_unique<Node>(std::move(*loaded_first));
  NodeView seq = node->as_view();

  Node dest = std::move(*node);
  absl::StatusOr<Node> loaded_second = Load("- 3\n- 4");
  ASSERT_THAT(loaded_second, IsOk());
  node = std::make_unique<Node>(std::move(*loaded_second));

  ASSERT_EQ(seq.size(), 2);
  auto val = seq[0].as_optional<int64_t>();
  ASSERT_TRUE(val.has_value());
  EXPECT_EQ(val, 1);
}

TEST(YamlWrapperTest, NodeMovesInPlace) {
  absl::StatusOr<Node> loaded_first = Load("- 1\n- 2");
  ASSERT_THAT(loaded_first, IsOk());
  std::optional<Node> node = std::move(*loaded_first);
  NodeView seq = node->as_view();

  Node dest = std::move(*node);
  absl::StatusOr<Node> loaded_second = Load("- 3\n- 4");
  ASSERT_THAT(loaded_second, IsOk());
  node = std::move(*loaded_second);

  ASSERT_EQ(seq.size(), 2);
  auto val = seq[0].as_optional<int64_t>();
  ASSERT_TRUE(val.has_value());
  EXPECT_EQ(val, 1);
}

TEST(YamlWrapperTest, DISABLED_NodeGrows) {
  absl::StatusOr<Node> node = Load("- 1\n- 2");
  ASSERT_THAT(node, IsOk());
  ASSERT_EQ(node->size(), 2);
  NodeView first = (*node)[0];

  for (int i = 0; i < 1000; ++i) {
    node->SetAtIndex(node->size(), security::yaml::ToYaml(i));
  }

  ASSERT_EQ(node->size(), 1002);
  // `node` is still alive, so `first` should still be valid, right?
  auto val = first.as_optional<int64_t>();
  ASSERT_TRUE(val.has_value());  // BOOM -- dangling after internal storage was
                                 // reallocated to accommodate growing.
  EXPECT_EQ(val, 1);
}

}  // namespace
}  // namespace security::yaml
