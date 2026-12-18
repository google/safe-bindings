#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs_std/option.h"
#include "support/rs_std/result.h"
#include "crubit/alloc.h"
#include "support/rs_std/slice_ref.h"
#include "support/rs_std/str_ref.h"
#include "crubit/rust.h"

namespace security::xml {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::rs::alloc::string::String;
using ::rs_std::Option;
using ::rs_std::Result;
using ::rs_std::SliceRef;
using ::rs_std::StrRef;
using ::testing::_;
using ::testing::Eq;
using ::testing::Field;
using ::testing::HasSubstr;
using ::testing::Optional;
using ::testing::SizeIs;
using ::testing::TestParamInfo;
using ::testing::TestWithParam;
using ::testing::Values;
using ::rust::xmltree_bindings::Attribute;
using ::rust::xmltree_bindings::DEFAULT_MAX_DEPTH;
using ::rust::xmltree_bindings::NodeId;
using ::rust::xmltree_bindings::NodeType;
using ::rust::xmltree_bindings::ParseError;
using ::rust::xmltree_bindings::TreeError;
using ::rust::xmltree_bindings::XmlDocument;

// Converts a generic `Result<T, E>` into a StatusOr<T> so we can use status
// matchers on the result.
template <typename T, typename E>
absl::StatusOr<T> ToStatusOr(Result<T, E> result) {
  if (result.has_value()) {
    return *std::move(result);
  } else {
    return absl::UnknownError(absl::StrCat(result.err()));
  }
}

absl::StatusOr<XmlDocument> ToStatusOr(Result<XmlDocument, ParseError> result) {
  if (result.has_value()) {
    return *std::move(result);
  } else {
    return absl::UnknownError(absl::StrCat(result.err()));
  }
}

// Specialization so that rust String values are correctly printed in case of
// failure.
template <typename E>
absl::StatusOr<std::string> ToStatusOr(Result<String, E> result) {
  if (result.has_value()) {
    return absl::StrCat(*result);
  } else {
    return absl::UnknownError(absl::StrCat(result.err()));
  }
}

// Specialization to convert an inner Option<T> to std::optional.
template <typename T, typename E>
absl::StatusOr<std::optional<T>> ToStatusOr(Result<Option<T>, E> result) {
  if (!result.has_value()) {
    return absl::UnknownError(absl::StrCat(result.err()));
  }
  return std::move(*result);
}

template <typename E>
absl::StatusOr<std::string> ToStatusOr(Result<StrRef, E> result) {
  if (result.has_value()) {
    return std::string(result->to_string_view());
  } else {
    return absl::UnknownError(absl::StrCat(result.err()));
  }
}

template <typename E>
absl::StatusOr<std::optional<std::string>> ToStatusOr(
    Result<Option<StrRef>, E> result) {
  if (!result.has_value()) {
    return absl::UnknownError(absl::StrCat(result.err()));
  }
  if (!result->has_value()) {
    return std::nullopt;
  }
  return std::string((*result)->to_string_view());
}

// Specialization for inner Option<String> that correctly handles the String
// conversion.
template <typename E>
absl::StatusOr<std::optional<std::string>> ToStatusOr(
    Result<Option<String>, E> result) {
  if (!result.has_value()) {
    return absl::UnknownError(absl::StrCat(result.err()));
  }
  if (!result->has_value()) {
    return std::nullopt;
  }
  return absl::StrCat(**result);
}

TEST(XmlTreeBindingsTest, ParseAndTraverseDocument) {
  static constexpr absl::string_view kXmlData = R"xml(
    <p:root xmlns:p="http://ns">
      <p:child1 attr="val">text content</p:child1>
      <!-- comment node -->
      <p:child2>more text</p:child2>
    </p:root>
  )xml";

  Result<XmlDocument, ParseError> doc = rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXmlData.data()),
                     kXmlData.size()),
      DEFAULT_MAX_DEPTH);
  ASSERT_TRUE(doc.has_value()) << doc.err();

  Option<NodeId> root_id = doc->root();
  // There should always be a root after a successful parse.
  ASSERT_TRUE(root_id.has_value());

  EXPECT_THAT(ToStatusOr(doc->node_name(*root_id)), IsOkAndHolds(Eq("root")));
  EXPECT_THAT(ToStatusOr(doc->node_prefix(*root_id)),
              IsOkAndHolds(Optional(Eq("p"))));
  EXPECT_THAT(ToStatusOr(doc->node_namespace(*root_id)),
              IsOkAndHolds(Optional(Eq("http://ns"))));

  // Children: child1, comment, child2
  absl::StatusOr<SliceRef<const NodeId>> children_or =
      ToStatusOr(doc->node_children(*root_id));
  ASSERT_THAT(children_or, IsOk());
  SliceRef<const NodeId> children = *children_or;
  EXPECT_THAT(children, SizeIs(7));

  // child1 lookup via helper
  Result<Option<NodeId>, TreeError> child1_result =
      doc->find_child_by_name(*root_id, "child1");
  ASSERT_TRUE(child1_result.has_value());
  ASSERT_TRUE(child1_result->has_value());
  NodeId child1_id = **child1_result;
  EXPECT_THAT(ToStatusOr(doc->node_name(child1_id)),
              IsOkAndHolds(Eq("child1")));
  EXPECT_THAT(ToStatusOr(doc->node_text(child1_id)),
              IsOkAndHolds(Eq("text content")));

  // Check parent pointer of child1
  Result<Option<NodeId>, TreeError> parent_result = doc->node_parent(child1_id);
  ASSERT_THAT(ToStatusOr(parent_result), IsOk());
  Option<NodeId> parent_id = *std::move(parent_result);
  ASSERT_TRUE(parent_id.has_value());
  EXPECT_EQ(*parent_id, *root_id);

  // Attributes of child1
  absl::StatusOr<SliceRef<const Attribute>> attrs_or =
      ToStatusOr(doc->node_attributes(child1_id));
  ASSERT_THAT(attrs_or, IsOk());
  SliceRef<const Attribute> attrs = *attrs_or;
  ASSERT_THAT(attrs, SizeIs(1));
  EXPECT_EQ(attrs.data()[0].key.as_str(), "attr");
  EXPECT_EQ(attrs.data()[0].value.as_str(), "val");

  // Comment node check
  NodeId comment_id = children.data()[3];
  // We've just obtained the child id from a children vector so these operations
  // should never ever fail, but we check anyway.
  Result<NodeType, TreeError> comment_type = doc->node_type(comment_id);
  ASSERT_THAT(ToStatusOr(comment_type), IsOk());
  EXPECT_EQ(comment_type->tag, NodeType::Tag::Comment);

  EXPECT_THAT(ToStatusOr(doc->node_text(comment_id)),
              IsOkAndHolds(Eq(" comment node ")));

  EXPECT_THAT(ToStatusOr(doc->node_children(comment_id)),
              StatusIs(_, HasSubstr("type")));
}

TEST(XmlTreeBindingsTest, SingleParentConstraintEnforcement) {
  static constexpr absl::string_view kXmlData = R"xml(
    <root>
      <child1>c1</child1>
      <child2>c2</child2>
    </root>
  )xml";

  Result<XmlDocument, ParseError> doc = rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXmlData.data()),
                     kXmlData.size()),
      DEFAULT_MAX_DEPTH);
  ASSERT_TRUE(doc.has_value()) << doc.err();

  Option<NodeId> root_id = doc->root();
  // There should always be a root after a successful parse.
  ASSERT_TRUE(root_id.has_value());

  Result<Option<NodeId>, TreeError> child1_result =
      doc->find_child_by_name(*root_id, "child1");
  ASSERT_TRUE(child1_result.has_value());
  ASSERT_TRUE(child1_result->has_value());
  NodeId child1_id = **child1_result;

  Result<Option<NodeId>, TreeError> child2_result =
      doc->find_child_by_name(*root_id, "child2");
  ASSERT_TRUE(child2_result.has_value());
  ASSERT_TRUE(child2_result->has_value());
  NodeId child2_id = **child2_result;

  // Attempt to add child1 as a child of child2 while child1 already has parent
  // (root)
  EXPECT_THAT(ToStatusOr(doc->add_child(child2_id, child1_id)),
              StatusIs(_, HasSubstr("parent")));
}

TEST(XmlTreeBindingsTest, CyclePreventionEnforcement) {
  static constexpr absl::string_view kXml1Data =
      "<root><parent><child></child></parent></root>";
  Result<XmlDocument, ParseError> doc = rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml1Data.data()),
                     kXml1Data.size()),
      DEFAULT_MAX_DEPTH);
  ASSERT_TRUE(doc.has_value()) << doc.err();

  Option<NodeId> root_id = doc->root();
  // There should always be a root after a successful parse.
  ASSERT_TRUE(root_id.has_value());

  Result<Option<NodeId>, TreeError> parent_result =
      doc->find_child_by_name(*root_id, "parent");
  ASSERT_TRUE(parent_result.has_value());
  ASSERT_TRUE(parent_result->has_value());
  NodeId parent_id = **parent_result;

  Result<Option<NodeId>, TreeError> child_result =
      doc->find_child_by_name(parent_id, "child");
  ASSERT_TRUE(child_result.has_value());
  ASSERT_TRUE(child_result->has_value());
  NodeId child_id = **child_result;

  // Detach parent_node_id so it has no parent and is not root, but is still
  // an ancestor of child_node_id.
  ASSERT_THAT(ToStatusOr(doc->detach_node(parent_id)), IsOk());

  // Attempt to add parent_node_id (ancestor) as child of child_node_id
  // (creating a cycle)
  EXPECT_THAT(ToStatusOr(doc->add_child(child_id, parent_id)),
              StatusIs(_, HasSubstr("cycle")));
}

TEST(XmlTreeBindingsTest, DocumentBoundaryEnforcement) {
  static constexpr absl::string_view kXml1 = "<root1><elem1/></root1>";
  static constexpr absl::string_view kXml2 = "<root2><elem2/></root2>";

  Result<XmlDocument, ParseError> doc1 = rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml1.data()),
                     kXml1.size()),
      DEFAULT_MAX_DEPTH);
  ASSERT_TRUE(doc1.has_value()) << doc1.err();
  Result<XmlDocument, ParseError> doc2 = rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml2.data()),
                     kXml2.size()),
      DEFAULT_MAX_DEPTH);
  ASSERT_TRUE(doc2.has_value()) << doc2.err();

  Option<NodeId> root1_id = doc1->root();
  // There should always be a root after a successful parse.
  ASSERT_TRUE(root1_id.has_value());

  Option<NodeId> root2_id = doc2->root();
  // There should always be a root after a successful parse.
  ASSERT_TRUE(root2_id.has_value());

  Result<Option<NodeId>, TreeError> elem2_result =
      doc2->find_child_by_name(*root2_id, "elem2");
  ASSERT_TRUE(elem2_result.has_value());
  ASSERT_TRUE(elem2_result->has_value());
  NodeId elem2_id = **elem2_result;

  // Attempt to add elem2 (from doc2) into doc1
  EXPECT_THAT(ToStatusOr(doc1->add_child(*root1_id, elem2_id)),
              StatusIs(_, HasSubstr("document")));
}

TEST(XmlTreeBindingsTest, DeleteNodeTest) {
  static constexpr absl::string_view kXml = "<root><c1><gc1/></c1><c2/></root>";
  Result<XmlDocument, ParseError> doc = rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml.data()),
                     kXml.size()),
      DEFAULT_MAX_DEPTH);
  ASSERT_TRUE(doc.has_value()) << doc.err();

  Option<NodeId> root_id = doc->root();
  // There should always be a root after a successful parse.
  ASSERT_TRUE(root_id.has_value());

  Result<Option<NodeId>, TreeError> c1_result =
      doc->find_child_by_name(*root_id, "c1");
  ASSERT_TRUE(c1_result.has_value());
  ASSERT_TRUE(c1_result->has_value());
  NodeId c1_id = **c1_result;
  Result<Option<NodeId>, TreeError> gc1_result =
      doc->find_child_by_name(c1_id, "gc1");
  ASSERT_TRUE(gc1_result.has_value());
  ASSERT_TRUE(gc1_result->has_value());
  NodeId gc1_id = **gc1_result;

  // Delete c1 (and its child gc1)
  ASSERT_THAT(ToStatusOr(doc->delete_node(c1_id)), IsOk());

  // Verify c1 and gc1 are no longer valid
  EXPECT_THAT(ToStatusOr(doc->node_name(c1_id)),
              StatusIs(_, HasSubstr("not found")));
  EXPECT_THAT(ToStatusOr(doc->node_name(gc1_id)),
              StatusIs(_, HasSubstr("not found")));

  // Verify root's children count decreased to 1
  ASSERT_THAT(ToStatusOr(doc->node_children(*root_id)),
              IsOkAndHolds(SizeIs(1)));
}

TEST(XmlTreeBindingsTest, DetachAndMoveChildNode) {
  static constexpr absl::string_view kXml = "<root><p1><c1/></p1><p2/></root>";
  Result<XmlDocument, ParseError> doc = rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml.data()),
                     kXml.size()),
      DEFAULT_MAX_DEPTH);
  ASSERT_TRUE(doc.has_value()) << doc.err();

  Option<NodeId> root_id = doc->root();
  // There should always be a root after a successful parse.
  ASSERT_TRUE(root_id.has_value());

  Result<Option<NodeId>, TreeError> p1_result =
      doc->find_child_by_name(*root_id, "p1");
  ASSERT_TRUE(p1_result.has_value());
  ASSERT_TRUE(p1_result->has_value());
  NodeId p1_id = **p1_result;
  Result<Option<NodeId>, TreeError> p2_result =
      doc->find_child_by_name(*root_id, "p2");
  ASSERT_TRUE(p2_result.has_value());
  ASSERT_TRUE(p2_result->has_value());
  NodeId p2_id = **p2_result;
  Result<Option<NodeId>, TreeError> c1_result =
      doc->find_child_by_name(p1_id, "c1");
  ASSERT_TRUE(c1_result.has_value());
  ASSERT_TRUE(c1_result->has_value());
  NodeId c1_id = **c1_result;

  // Detach c1 from p1
  ASSERT_THAT(ToStatusOr(doc->detach_node(c1_id)), IsOk());

  // c1 has no parent now
  ASSERT_THAT(ToStatusOr(doc->node_parent(c1_id)),
              IsOkAndHolds(Eq(std::nullopt)));

  // Add c1 to p2
  ASSERT_THAT(ToStatusOr(doc->add_child(p2_id, c1_id)), IsOk());

  // c1 parent is now p2
  EXPECT_THAT(ToStatusOr(doc->node_parent(c1_id)),
              IsOkAndHolds(Optional(Eq(p2_id))));

  // p1 now has 0 children
  EXPECT_THAT(ToStatusOr(doc->node_children(p1_id)), IsOkAndHolds(SizeIs(0)));

  // p2 now has 1 child (c1)
  absl::StatusOr<SliceRef<const NodeId>> p2_children_or =
      ToStatusOr(doc->node_children(p2_id));
  ASSERT_THAT(p2_children_or, IsOk());
  SliceRef<const NodeId> p2_children = *p2_children_or;
  ASSERT_THAT(p2_children, SizeIs(1));
  EXPECT_EQ(p2_children.data()[0], c1_id);
}

TEST(XmlTreeBindingsTest, SetRootTest) {
  static constexpr absl::string_view kXml = "<root><c1/><c2/></root>";
  Result<XmlDocument, ParseError> doc = rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml.data()),
                     kXml.size()),
      DEFAULT_MAX_DEPTH);
  ASSERT_TRUE(doc.has_value()) << doc.err();

  Option<NodeId> root_id = doc->root();
  // There should always be a root after a successful parse.
  ASSERT_TRUE(root_id.has_value());

  Result<Option<NodeId>, TreeError> c1_result =
      doc->find_child_by_name(*root_id, "c1");
  ASSERT_TRUE(c1_result.has_value());
  ASSERT_TRUE(c1_result->has_value());
  NodeId c1_id = **c1_result;

  // 1. set_root on a non-detached node (c1 still has parent root_id) fails.
  EXPECT_THAT(ToStatusOr(doc->set_root(c1_id)),
              StatusIs(_, HasSubstr("detached")));

  // root remains unchanged after failure.
  ASSERT_TRUE(doc->root().has_value());
  EXPECT_EQ(*doc->root(), *root_id);

  // 2. Detach c1, then set_root succeeds.
  ASSERT_THAT(ToStatusOr(doc->detach_node(c1_id)), IsOk());
  ASSERT_THAT(ToStatusOr(doc->set_root(c1_id)), IsOk());
  ASSERT_TRUE(doc->root().has_value());
  EXPECT_EQ(*doc->root(), c1_id);

  // 3. The old root (root_id) is still in the document and is now detached
  //    (it still doesn't have a parent).
  EXPECT_THAT(ToStatusOr(doc->node_name(*root_id)), IsOkAndHolds(Eq("root")));
  EXPECT_THAT(ToStatusOr(doc->node_parent(*root_id)),
              IsOkAndHolds(Eq(std::nullopt)));

  // 4. Detaching the current root (c1_id) sets doc->root() to None.
  ASSERT_THAT(ToStatusOr(doc->detach_node(c1_id)), IsOk());
  EXPECT_FALSE(doc->root().has_value());

  // 5. Calling set_root when doc->root() is None sets the new root.
  ASSERT_THAT(ToStatusOr(doc->set_root(*root_id)), IsOk());
  ASSERT_TRUE(doc->root().has_value());
  EXPECT_EQ(*doc->root(), *root_id);
}

TEST(XmlTreeBindingsTest, GetTextRecursiveTest) {
  static constexpr absl::string_view kXml =
      "<root>hello <child1>world <gc>here</gc></child1> <!-- comment --> "
      "<child2>again</child2>!</root>";
  Result<XmlDocument, ParseError> doc = rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml.data()),
                     kXml.size()),
      DEFAULT_MAX_DEPTH);
  ASSERT_TRUE(doc.has_value()) << doc.err();

  Option<NodeId> root_id = doc->root();
  // There should always be a root after a successful parse.
  ASSERT_TRUE(root_id.has_value());

  EXPECT_THAT(ToStatusOr(doc->node_text(*root_id)),
              IsOkAndHolds("hello world here  again!"));
}

TEST(XmlTreeBindingsTest, ProcessingInstructionGetTextTest) {
  static constexpr absl::string_view kXml =
      "<root><?target some pi data?><?empty_pi?></root>";
  Result<XmlDocument, ParseError> doc = rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml.data()),
                     kXml.size()),
      DEFAULT_MAX_DEPTH);
  ASSERT_TRUE(doc.has_value()) << doc.err();

  Option<NodeId> root_id = doc->root();
  // There should always be a root after a successful parse.
  ASSERT_TRUE(root_id.has_value());

  // Root element should not include PIs in its recursive node_text
  EXPECT_THAT(ToStatusOr(doc->node_text(*root_id)), IsOkAndHolds(Eq("")));

  absl::StatusOr<SliceRef<const NodeId>> children_or =
      ToStatusOr(doc->node_children(*root_id));
  ASSERT_THAT(children_or, IsOk());
  SliceRef<const NodeId> children = *children_or;
  ASSERT_THAT(children, SizeIs(2));

  // First child is PI with data
  NodeId child0_id = children.data()[0];
  EXPECT_THAT(ToStatusOr(doc->node_type(child0_id)),
              IsOkAndHolds(
                  Field(&NodeType::tag, NodeType::Tag::ProcessingInstruction)));
  EXPECT_THAT(ToStatusOr(doc->node_name(child0_id)),
              IsOkAndHolds(Eq("target")));
  EXPECT_THAT(ToStatusOr(doc->node_text(child0_id)),
              IsOkAndHolds(Eq("some pi data")));

  // Second child is PI without data
  NodeId child1_id = children.data()[1];
  EXPECT_THAT(ToStatusOr(doc->node_type(child1_id)),
              IsOkAndHolds(
                  Field(&NodeType::tag, NodeType::Tag::ProcessingInstruction)));
  EXPECT_THAT(ToStatusOr(doc->node_name(child1_id)),
              IsOkAndHolds(Eq("empty_pi")));
  EXPECT_THAT(ToStatusOr(doc->node_text(child1_id)), IsOkAndHolds(Eq("")));
}

TEST(XmlTreeBindingsTest, NodeCreationTest) {
  absl::StatusOr<XmlDocument> doc_or = ToStatusOr(rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>("<root/>"), 7),
      DEFAULT_MAX_DEPTH));
  ASSERT_THAT(doc_or, IsOk());
  XmlDocument doc = *std::move(doc_or);

  Option<NodeId> root_id = doc.root();
  ASSERT_TRUE(root_id.has_value());

  // Create Element
  NodeId elem_id = doc.create_element("new_elem");
  EXPECT_THAT(ToStatusOr(doc.node_name(elem_id)), IsOkAndHolds("new_elem"));
  EXPECT_THAT(ToStatusOr(doc.node_parent(elem_id)),
              IsOkAndHolds(Eq(std::nullopt)));

  // Create Text Node
  NodeId text_id = doc.create_text_node("new_text");
  Result<NodeType, TreeError> text_type = doc.node_type(text_id);
  ASSERT_THAT(ToStatusOr(text_type), IsOk());
  EXPECT_EQ(text_type->tag, NodeType::Tag::Text);
  EXPECT_THAT(ToStatusOr(doc.node_text(text_id)), IsOkAndHolds("new_text"));
  EXPECT_THAT(ToStatusOr(doc.node_parent(text_id)),
              IsOkAndHolds(Eq(std::nullopt)));
}

TEST(XmlTreeBindingsTest, AttributeMutationTest) {
  absl::StatusOr<XmlDocument> doc_or = ToStatusOr(rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>("<root/>"), 7),
      DEFAULT_MAX_DEPTH));
  ASSERT_THAT(doc_or, IsOk());
  XmlDocument doc = *std::move(doc_or);

  NodeId elem_id = doc.create_element("new_elem");

  // Add attributes
  ASSERT_THAT(ToStatusOr(doc.set_attribute(elem_id, "key1", "val1")), IsOk());
  ASSERT_THAT(ToStatusOr(doc.set_attribute(elem_id, "key2", "val2")), IsOk());

  // Update attribute
  ASSERT_THAT(ToStatusOr(doc.set_attribute(elem_id, "key1", "new_val1")),
              IsOk());

  absl::StatusOr<SliceRef<const Attribute>> attrs_or =
      ToStatusOr(doc.node_attributes(elem_id));
  ASSERT_THAT(attrs_or, IsOk());
  SliceRef<const Attribute> attrs = *attrs_or;
  ASSERT_THAT(attrs, SizeIs(2));
  EXPECT_THAT(attrs.data()[0].key.as_str(), Eq("key1"));
  EXPECT_THAT(attrs.data()[0].value.as_str(), Eq("new_val1"));
  EXPECT_THAT(attrs.data()[1].key.as_str(), Eq("key2"));
  EXPECT_THAT(attrs.data()[1].value.as_str(), Eq("val2"));
}

TEST(XmlTreeBindingsTest, TreeConstructionTest) {
  absl::StatusOr<XmlDocument> doc_or = ToStatusOr(rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>("<root/>"), 7),
      DEFAULT_MAX_DEPTH));
  ASSERT_THAT(doc_or, IsOk());
  XmlDocument doc = *std::move(doc_or);

  Option<NodeId> root_id = doc.root();
  ASSERT_TRUE(root_id.has_value());

  NodeId elem_id = doc.create_element("new_elem");
  NodeId text_id = doc.create_text_node("new_text");

  // Construct tree
  ASSERT_THAT(ToStatusOr(doc.add_child(elem_id, text_id)), IsOk());
  ASSERT_THAT(ToStatusOr(doc.add_child(*root_id, elem_id)), IsOk());

  EXPECT_THAT(ToStatusOr(doc.node_parent(elem_id)), IsOkAndHolds(Eq(*root_id)));
  EXPECT_THAT(ToStatusOr(doc.node_parent(text_id)), IsOkAndHolds(Eq(elem_id)));

  absl::StatusOr<SliceRef<const NodeId>> children_or =
      ToStatusOr(doc.node_children(*root_id));
  ASSERT_THAT(children_or, IsOk());
  SliceRef<const NodeId> children = *children_or;
  ASSERT_THAT(children, SizeIs(1));
  EXPECT_THAT(children.data()[0].index, Eq(elem_id.index));
}

TEST(XmlTreeBindingsTest, CloneAndSerializeTest) {
  static constexpr absl::string_view kXml =
      "<root><child attr=\"val\">text</child></root>";
  absl::StatusOr<XmlDocument> doc_or = ToStatusOr(rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml.data()),
                     kXml.size()),
      DEFAULT_MAX_DEPTH));
  ASSERT_THAT(doc_or, IsOk());
  XmlDocument doc = *std::move(doc_or);

  Option<NodeId> root_id = doc.root();
  ASSERT_TRUE(root_id.has_value());

  Result<Option<NodeId>, TreeError> child_result =
      doc.find_child_by_name(*root_id, "child");
  ASSERT_TRUE(child_result.has_value() && child_result->has_value());
  NodeId child_id = **child_result;

  // Clone node
  Result<NodeId, TreeError> clone_res = doc.clone_node(child_id);
  ASSERT_THAT(ToStatusOr(clone_res), IsOk());
  NodeId clone_id = *clone_res;

  EXPECT_THAT(ToStatusOr(doc.node_parent(clone_id)),
              IsOkAndHolds(Eq(std::nullopt)));

  // Add cloned node to root
  ASSERT_THAT(ToStatusOr(doc.add_child(*root_id, clone_id)), IsOk());

  // Serialize Document
  EXPECT_THAT(
      ToStatusOr(doc.serialize_document()),
      IsOkAndHolds(Eq("<?xml version=\"1.0\" encoding=\"UTF-8\"?><root><child "
                      "attr=\"val\">text</child>"
                      "<child attr=\"val\">text</child></root>")));

  // Serialize Node
  EXPECT_THAT(ToStatusOr(doc.serialize_node(clone_id)),
              IsOkAndHolds(Eq("<child attr=\"val\">text</child>")));
}

TEST(XmlTreeBindingsTest, AttributeNamespacesAndPrefixes) {
  static constexpr absl::string_view kXml = R"xml(
    <node xmlns:ext="http://dbus.extensions.com/schemas/dbus-extensions-v1.0">
      <member type="i" ext:type="[ExtendedType]" name="extendedType"/>
    </node>
  )xml";

  absl::StatusOr<XmlDocument> doc_or = ToStatusOr(rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml.data()),
                     kXml.size()),
      DEFAULT_MAX_DEPTH));
  ASSERT_THAT(doc_or, IsOk());
  XmlDocument doc = *std::move(doc_or);

  Option<NodeId> root_id = doc.root();
  ASSERT_TRUE(root_id.has_value());

  Result<Option<NodeId>, TreeError> member_res =
      doc.find_child_by_name(*root_id, "member");
  ASSERT_TRUE(member_res.has_value() && member_res->has_value());
  NodeId member_id = **member_res;

  absl::StatusOr<SliceRef<const Attribute>> attrs_or =
      ToStatusOr(doc.node_attributes(member_id));
  ASSERT_THAT(attrs_or, IsOk());
  SliceRef<const Attribute> attrs = *attrs_or;
  ASSERT_THAT(attrs, SizeIs(3));

  // Find attributes by name and namespace
  StrRef type_str = *StrRef::FromUtf8("type");
  StrRef name_str = *StrRef::FromUtf8("name");
  StrRef ext_ns = *StrRef::FromUtf8(
      "http://dbus.extensions.com/schemas/dbus-extensions-v1.0");
  StrRef wrong_ns = *StrRef::FromUtf8("http://wrong.namespace.com");

  EXPECT_THAT(ToStatusOr(doc.find_attribute_by_name_and_namespace(
                  member_id, type_str, std::nullopt)),
              IsOkAndHolds(Optional(Eq("i"))));
  EXPECT_THAT(ToStatusOr(doc.find_attribute_by_name_and_namespace(
                  member_id, type_str, ext_ns)),
              IsOkAndHolds(Optional(Eq("[ExtendedType]"))));
  EXPECT_THAT(ToStatusOr(doc.find_attribute_by_name_and_namespace(
                  member_id, type_str, wrong_ns)),
              IsOkAndHolds(Eq(std::nullopt)));
  EXPECT_THAT(ToStatusOr(doc.find_attribute_by_name_and_namespace(
                  member_id, name_str, std::nullopt)),
              IsOkAndHolds(Optional(Eq("extendedType"))));
}

TEST(XmlTreeBindingsTest, SetAttributeWithNamespace) {
  XmlDocument doc = XmlDocument::new_();
  StrRef elem_name = *StrRef::FromUtf8("elem");
  NodeId elem_id = doc.create_element(elem_name);

  StrRef attr_name = *StrRef::FromUtf8("attr");
  StrRef prefix = *StrRef::FromUtf8("p");
  StrRef ns_uri = *StrRef::FromUtf8("http://example.com/ns");
  StrRef val1 = *StrRef::FromUtf8("value1");
  StrRef val2 = *StrRef::FromUtf8("value2");

  ASSERT_THAT(ToStatusOr(doc.set_attribute_with_ns(elem_id, attr_name, prefix,
                                                   ns_uri, val1)),
              IsOk());

  absl::StatusOr<SliceRef<const Attribute>> attrs_or =
      ToStatusOr(doc.node_attributes(elem_id));
  ASSERT_THAT(attrs_or, IsOk());
  SliceRef<const Attribute> attrs = *attrs_or;
  ASSERT_THAT(attrs, SizeIs(1));
  EXPECT_EQ(attrs.data()[0].key.as_str(), "attr");
  EXPECT_TRUE(attrs.data()[0].prefix.has_value());
  EXPECT_EQ(attrs.data()[0].prefix->as_str(), "p");
  EXPECT_TRUE(attrs.data()[0].namespace_uri.has_value());
  EXPECT_EQ(attrs.data()[0].namespace_uri->as_str(), "http://example.com/ns");
  EXPECT_EQ(attrs.data()[0].value.as_str(), "value1");

  // Update existing attribute with namespace and different prefix
  StrRef new_prefix = *StrRef::FromUtf8("new_p");
  ASSERT_THAT(ToStatusOr(doc.set_attribute_with_ns(elem_id, attr_name,
                                                   new_prefix, ns_uri, val2)),
              IsOk());
  absl::StatusOr<SliceRef<const Attribute>> updated_attrs_or =
      ToStatusOr(doc.node_attributes(elem_id));
  ASSERT_THAT(updated_attrs_or, IsOk());
  SliceRef<const Attribute> updated_attrs = *updated_attrs_or;
  ASSERT_THAT(updated_attrs, SizeIs(1));
  EXPECT_EQ(updated_attrs.data()[0].prefix->as_str(), "new_p");
  EXPECT_EQ(updated_attrs.data()[0].value.as_str(), "value2");

  // Setting only prefix or only namespace_uri should fail
  EXPECT_FALSE(ToStatusOr(doc.set_attribute_with_ns(elem_id, attr_name, prefix,
                                                    std::nullopt, val1))
                   .ok());
  EXPECT_FALSE(ToStatusOr(doc.set_attribute_with_ns(elem_id, attr_name,
                                                    std::nullopt, ns_uri, val1))
                   .ok());

  // Setting empty prefix or empty namespace_uri should fail
  StrRef empty_str = *StrRef::FromUtf8("");
  EXPECT_FALSE(ToStatusOr(doc.set_attribute_with_ns(elem_id, attr_name,
                                                    empty_str, ns_uri, val1))
                   .ok());
  EXPECT_FALSE(ToStatusOr(doc.set_attribute_with_ns(elem_id, attr_name, prefix,
                                                    empty_str, val1))
                   .ok());
}

TEST(XmlTreeBindingsTest, DeleteAttributeWithNamespace) {
  static constexpr absl::string_view kXml = R"xml(
    <elem xmlns:p="http://example.com/ns" attr="value1" p:attr="value2"/>
  )xml";

  absl::StatusOr<XmlDocument> doc_or = ToStatusOr(rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml.data()),
                     kXml.size()),
      DEFAULT_MAX_DEPTH));
  ASSERT_THAT(doc_or, IsOk());
  XmlDocument doc = *std::move(doc_or);

  Option<NodeId> root_id = doc.root();
  ASSERT_TRUE(root_id.has_value());
  NodeId elem_id = *root_id;

  StrRef attr_name = *StrRef::FromUtf8("attr");
  StrRef ns_uri = *StrRef::FromUtf8("http://example.com/ns");

  absl::StatusOr<SliceRef<const Attribute>> attrs_or =
      ToStatusOr(doc.node_attributes(elem_id));
  ASSERT_THAT(attrs_or, IsOk());
  SliceRef<const Attribute> attrs = *attrs_or;
  ASSERT_THAT(attrs, SizeIs(2));

  // Delete namespaced attribute only
  ASSERT_THAT(ToStatusOr(doc.delete_attribute_by_name_and_namespace(
                  elem_id, attr_name, ns_uri)),
              IsOk());

  absl::StatusOr<SliceRef<const Attribute>> attrs_after_del_or =
      ToStatusOr(doc.node_attributes(elem_id));
  ASSERT_THAT(attrs_after_del_or, IsOk());
  SliceRef<const Attribute> attrs_after_del = *attrs_after_del_or;
  ASSERT_THAT(attrs_after_del, SizeIs(1));
  EXPECT_EQ(attrs_after_del.data()[0].key.as_str(), "attr");
  EXPECT_FALSE(attrs_after_del.data()[0].namespace_uri.has_value());

  // Deleting with empty namespace_uri should fail
  StrRef empty_str = *StrRef::FromUtf8("");
  EXPECT_FALSE(ToStatusOr(doc.delete_attribute_by_name_and_namespace(
                              elem_id, attr_name, empty_str))
                   .ok());

  // Delete unprefixed attribute
  ASSERT_THAT(ToStatusOr(doc.delete_attribute_by_name_and_namespace(
                  elem_id, attr_name, std::nullopt)),
              IsOk());
  absl::StatusOr<SliceRef<const Attribute>> final_attrs_or =
      ToStatusOr(doc.node_attributes(elem_id));
  ASSERT_THAT(final_attrs_or, IsOk());
  SliceRef<const Attribute> final_attrs = *final_attrs_or;
  // SliceRef lacks an .empty() method required by IsEmpty(), so use SizeIs(0).
  EXPECT_THAT(final_attrs, SizeIs(0));
}

std::string MakeNestedXml(size_t depth) {
  std::string xml;
  xml.reserve(depth * 7);
  for (size_t i = 0; i < depth; ++i) {
    xml.append("<a>");
  }
  for (size_t i = 0; i < depth; ++i) {
    xml.append("</a>");
  }
  return xml;
}

struct CustomNestingDepthTestCase {
  std::string test_name;
  size_t depth;
  size_t max_depth;
  bool expect_ok;
};

using XmlTreeBindingsCustomNestingDepthTest =
    TestWithParam<CustomNestingDepthTestCase>;

TEST_P(XmlTreeBindingsCustomNestingDepthTest, EnforcesCustomLimit) {
  const CustomNestingDepthTestCase& param = GetParam();
  std::string xml = MakeNestedXml(param.depth);
  absl::Span<const uint8_t> span =
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(xml.data()), xml.size());
  if (param.expect_ok) {
    EXPECT_THAT(ToStatusOr(rust::xmltree_bindings::parse(span, param.max_depth)),
                IsOk());
  } else {
    EXPECT_THAT(ToStatusOr(rust::xmltree_bindings::parse(span, param.max_depth)),
                StatusIs(_, HasSubstr("nesting depth")));
  }
}

TEST_P(XmlTreeBindingsCustomNestingDepthTest,
       ParseFragmentEnforcesCustomLimit) {
  const CustomNestingDepthTestCase& param = GetParam();
  XmlDocument doc = XmlDocument::new_();
  std::string xml = MakeNestedXml(param.depth);
  absl::Span<const uint8_t> span =
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(xml.data()), xml.size());
  if (param.expect_ok) {
    EXPECT_THAT(ToStatusOr(rust::xmltree_bindings::parse_fragment(doc, span,
                                                            param.max_depth)),
                IsOk());
  } else {
    EXPECT_THAT(ToStatusOr(rust::xmltree_bindings::parse_fragment(doc, span,
                                                            param.max_depth)),
                StatusIs(_, HasSubstr("nesting depth")));
  }
}

INSTANTIATE_TEST_SUITE_P(
    CustomNestingDepth, XmlTreeBindingsCustomNestingDepthTest,
    Values(
        CustomNestingDepthTestCase{
            .test_name = "BelowCustomLimitSucceeds",
            .depth = 3,
            .max_depth = 4,
            .expect_ok = true,
        },
        CustomNestingDepthTestCase{
            .test_name = "AtCustomLimitSucceeds",
            .depth = 3,
            .max_depth = 3,
            .expect_ok = true,
        },
        CustomNestingDepthTestCase{
            .test_name = "AboveCustomLimitFails",
            .depth = 3,
            .max_depth = 2,
            .expect_ok = false,
        },
        CustomNestingDepthTestCase{
            .test_name = "ExplicitLimitAboveDefaultSucceeds",
            .depth = DEFAULT_MAX_DEPTH + 1,
            .max_depth = DEFAULT_MAX_DEPTH + 1,
            .expect_ok = true,
        }),
    [](const TestParamInfo<CustomNestingDepthTestCase>& info) {
      return info.param.test_name;
    });

struct DefaultNestingDepthTestCase {
  std::string test_name;
  size_t depth;
  bool expect_ok;
};

using XmlTreeBindingsDefaultNestingDepthTest =
    TestWithParam<DefaultNestingDepthTestCase>;

TEST_P(XmlTreeBindingsDefaultNestingDepthTest, EnforcesDefaultLimit) {
  const DefaultNestingDepthTestCase& param = GetParam();
  std::string xml = MakeNestedXml(param.depth);
  absl::Span<const uint8_t> span =
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(xml.data()), xml.size());
  if (param.expect_ok) {
    EXPECT_THAT(ToStatusOr(rust::xmltree_bindings::parse(span, DEFAULT_MAX_DEPTH)),
                IsOk());
  } else {
    EXPECT_THAT(ToStatusOr(rust::xmltree_bindings::parse(span, DEFAULT_MAX_DEPTH)),
                StatusIs(_, HasSubstr("nesting depth")));
  }
}

TEST_P(XmlTreeBindingsDefaultNestingDepthTest,
       ParseFragmentEnforcesDefaultLimit) {
  const DefaultNestingDepthTestCase& param = GetParam();
  XmlDocument doc = XmlDocument::new_();
  std::string xml = MakeNestedXml(param.depth);
  absl::Span<const uint8_t> span =
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(xml.data()), xml.size());
  if (param.expect_ok) {
    EXPECT_THAT(ToStatusOr(rust::xmltree_bindings::parse_fragment(doc, span,
                                                            DEFAULT_MAX_DEPTH)),
                IsOk());
  } else {
    EXPECT_THAT(ToStatusOr(rust::xmltree_bindings::parse_fragment(doc, span,
                                                            DEFAULT_MAX_DEPTH)),
                StatusIs(_, HasSubstr("nesting depth")));
  }
}

INSTANTIATE_TEST_SUITE_P(
    DefaultNestingDepth, XmlTreeBindingsDefaultNestingDepthTest,
    Values(
        DefaultNestingDepthTestCase{
            .test_name = "BelowDefaultLimitSucceeds",
            .depth = DEFAULT_MAX_DEPTH - 1,
            .expect_ok = true,
        },
        DefaultNestingDepthTestCase{
            .test_name = "AtDefaultLimitSucceeds",
            .depth = DEFAULT_MAX_DEPTH,
            .expect_ok = true,
        },
        DefaultNestingDepthTestCase{
            .test_name = "AboveDefaultLimitFails",
            .depth = DEFAULT_MAX_DEPTH + 1,
            .expect_ok = false,
        }),
    [](const TestParamInfo<DefaultNestingDepthTestCase>& info) {
      return info.param.test_name;
    });

TEST(XmlTreeBindingsTest, ParseMalformedXmlWithinDepthPreservesSyntaxError) {
  std::string invalid_xml = "<root><unclosed></root>";
  absl::Span<const uint8_t> span = absl::MakeSpan(
      reinterpret_cast<const uint8_t*>(invalid_xml.data()), invalid_xml.size());
  EXPECT_THAT(
      ToStatusOr(rust::xmltree_bindings::parse(span, DEFAULT_MAX_DEPTH)),
      StatusIs(_, HasSubstr("Unexpected closing tag: root != unclosed")));
}

TEST(XmlTreeBindingsTest, RejectsEntityDeclarationsAndAllowsPredefined) {
  std::string payload(10000, 'A');
  std::string refs;
  refs.reserve(10000 * 3);
  for (int i = 0; i < 10000; ++i) {
    refs += "&a;";
  }
  std::string blowup_xml =
      absl::StrCat("<!DOCTYPE r [<!ENTITY a \"", payload, "\">]><r>", refs,
                   "</r>");
  EXPECT_THAT(
      ToStatusOr(rust::xmltree_bindings::parse(
          absl::MakeSpan(reinterpret_cast<const uint8_t*>(blowup_xml.data()),
                         blowup_xml.size()),
          DEFAULT_MAX_DEPTH)),
      StatusIs(_, HasSubstr("XML entity declarations are not allowed")));

  static constexpr absl::string_view kValidXml =
      "<!DOCTYPE r [<!ATTLIST r a CDATA #IMPLIED>]>"
      "<r a=\"&lt;&gt;&amp;&apos;&quot;\">&#65;&#x42;</r>";
  absl::StatusOr<XmlDocument> doc = ToStatusOr(rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kValidXml.data()),
                     kValidXml.size()),
      DEFAULT_MAX_DEPTH));
  ASSERT_THAT(doc, IsOk());
  Option<NodeId> root_id = doc->root();
  ASSERT_TRUE(root_id.has_value());
  EXPECT_THAT(ToStatusOr(doc->get_attribute(*root_id, "a")),
              IsOkAndHolds(Eq("<>&'\"")));
  EXPECT_THAT(ToStatusOr(doc->node_text(*root_id)), IsOkAndHolds(Eq("AB")));

  static constexpr absl::string_view kBadFragment =
      "</__dummy_root__><!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>"
      "<__dummy_root__>";
  EXPECT_FALSE(ToStatusOr(rust::xmltree_bindings::parse_fragment(
                              *doc,
                              absl::MakeSpan(reinterpret_cast<const uint8_t*>(
                                                 kBadFragment.data()),
                                             kBadFragment.size()),
                              DEFAULT_MAX_DEPTH))
                   .ok());

  static constexpr absl::string_view kGoodFragment =
      "<p>&lt;&gt;&amp;&apos;&quot;&#65;</p>";
  absl::StatusOr<NodeId> frag_id = ToStatusOr(rust::xmltree_bindings::parse_fragment(
      *doc,
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kGoodFragment.data()),
                     kGoodFragment.size()),
      DEFAULT_MAX_DEPTH));
  ASSERT_THAT(frag_id, IsOk());
  EXPECT_THAT(ToStatusOr(doc->node_text(*frag_id)),
              IsOkAndHolds(Eq("<>&'\"A")));
}

TEST(XmlTreeBindingsTest, CreateElementWithNamespace) {
  static constexpr absl::string_view kXml =
      R"xml(<w:p xmlns:w="http://example.com/w"/>)xml";
  absl::StatusOr<XmlDocument> doc_or = ToStatusOr(rust::xmltree_bindings::parse(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(kXml.data()),
                     kXml.size()),
      DEFAULT_MAX_DEPTH));
  ASSERT_THAT(doc_or, IsOk());
  XmlDocument doc = *std::move(doc_or);

  Option<NodeId> root_id = doc.root();
  ASSERT_TRUE(root_id.has_value());

  StrRef elem_name = *StrRef::FromUtf8("t");
  StrRef prefix = *StrRef::FromUtf8("w");
  StrRef ns_uri = *StrRef::FromUtf8("http://example.com/w");
  StrRef empty_str = *StrRef::FromUtf8("");

  // Prefixed namespaced element.
  absl::StatusOr<NodeId> prefixed_or =
      ToStatusOr(doc.create_element_with_ns(elem_name, prefix, ns_uri));
  ASSERT_THAT(prefixed_or, IsOk());
  EXPECT_THAT(ToStatusOr(doc.node_name(*prefixed_or)), IsOkAndHolds(Eq("t")));
  EXPECT_THAT(ToStatusOr(doc.node_prefix(*prefixed_or)),
              IsOkAndHolds(Optional(Eq("w"))));
  EXPECT_THAT(ToStatusOr(doc.node_namespace(*prefixed_or)),
              IsOkAndHolds(Optional(Eq("http://example.com/w"))));

  // Default-namespace element (no prefix, non-empty URI).
  absl::StatusOr<NodeId> default_ns_or =
      ToStatusOr(doc.create_element_with_ns(elem_name, std::nullopt, ns_uri));
  ASSERT_THAT(default_ns_or, IsOk());
  EXPECT_THAT(ToStatusOr(doc.node_prefix(*default_ns_or)),
              IsOkAndHolds(Eq(std::nullopt)));
  EXPECT_THAT(ToStatusOr(doc.node_namespace(*default_ns_or)),
              IsOkAndHolds(Optional(Eq("http://example.com/w"))));

  // Un-namespaced element (no prefix, no URI).
  absl::StatusOr<NodeId> plain_or = ToStatusOr(
      doc.create_element_with_ns(elem_name, std::nullopt, std::nullopt));
  ASSERT_THAT(plain_or, IsOk());
  EXPECT_THAT(ToStatusOr(doc.node_namespace(*plain_or)),
              IsOkAndHolds(Eq(std::nullopt)));

  // Error cases: prefix without URI, empty prefix, empty URI.
  EXPECT_FALSE(
      ToStatusOr(doc.create_element_with_ns(elem_name, prefix, std::nullopt))
          .ok());
  EXPECT_FALSE(
      ToStatusOr(doc.create_element_with_ns(elem_name, empty_str, ns_uri))
          .ok());
  EXPECT_FALSE(
      ToStatusOr(doc.create_element_with_ns(elem_name, prefix, empty_str))
          .ok());
  EXPECT_FALSE(
      ToStatusOr(doc.create_element_with_ns(elem_name, std::nullopt, empty_str))
          .ok());
}

}  // namespace
}  // namespace security::xml
