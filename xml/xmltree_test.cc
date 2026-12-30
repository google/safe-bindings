#include "xmltree.h"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"

namespace security::xml {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::AllOf;
using ::testing::ElementsAre;
using ::testing::Eq;
using ::testing::HasSubstr;
using ::testing::IsEmpty;
using ::testing::Not;
using ::testing::SizeIs;
using ::testing::TestParamInfo;
using ::testing::TestWithParam;
using ::testing::Values;

TEST(XmlDocumentTest, ParseAndTraverseValidXml) {
  std::string xml_data = R"xml(
    <p:root xmlns:p="http://ns">
      <p:child1 attr="val">text content</p:child1>
      <!-- comment node -->
      <p:child2>more text</p:child2>
    </p:root>
  )xml";

  absl::StatusOr<XmlDocument> doc_or = XmlDocument::Parse(xml_data);
  ASSERT_THAT(doc_or, IsOk());
  XmlDocument doc = *std::move(doc_or);
  XmlNodeId root_id = doc.Root();
  EXPECT_TRUE(root_id.IsValid());

  EXPECT_THAT(doc.GetName(root_id), IsOkAndHolds("root"));
  EXPECT_THAT(doc.GetPrefix(root_id), IsOkAndHolds("p"));
  EXPECT_THAT(doc.GetNamespace(root_id), IsOkAndHolds("http://ns"));
  EXPECT_THAT(doc.GetNodeType(root_id), IsOkAndHolds(NodeType::kElement));

  // Children
  absl::StatusOr<std::vector<XmlNodeId>> children = doc.GetChildren(root_id);
  ASSERT_THAT(children, IsOk());
  EXPECT_THAT(*children, SizeIs(7));

  // Child 1
  absl::StatusOr<XmlNodeId> child1_id = doc.FindChildByName(root_id, "child1");
  ASSERT_THAT(child1_id, IsOk());
  EXPECT_THAT(doc.GetName(*child1_id), IsOkAndHolds("child1"));
  EXPECT_THAT(doc.GetText(*child1_id), IsOkAndHolds("text content"));

  // Check parent
  EXPECT_THAT(doc.GetParent(*child1_id), IsOkAndHolds(root_id));

  // Attributes
  absl::StatusOr<std::vector<Attribute>> attrs = doc.GetAttributes(*child1_id);
  ASSERT_THAT(attrs, IsOk());
  ASSERT_THAT(*attrs, SizeIs(1));
  EXPECT_EQ((*attrs)[0].key, "attr");
  EXPECT_EQ((*attrs)[0].value, "val");

  // GetAttribute
  EXPECT_THAT(doc.GetAttribute(*child1_id, "attr"), IsOkAndHolds("val"));
  EXPECT_THAT(doc.GetAttribute(*child1_id, "nonexistent"),
              StatusIs(absl::StatusCode::kNotFound));

  // FindAttributeByName
  EXPECT_THAT(doc.FindAttributeByName(*child1_id, "attr"),
              IsOkAndHolds(std::optional<std::string>("val")));
  EXPECT_THAT(doc.FindAttributeByName(*child1_id, "nonexistent"),
              IsOkAndHolds(std::nullopt));

  // Comment node
  XmlNodeId comment_node_id = (*children)[3];
  EXPECT_THAT(doc.GetNodeType(comment_node_id),
              IsOkAndHolds(NodeType::kComment));
  EXPECT_THAT(doc.GetText(comment_node_id), IsOkAndHolds(" comment node "));

  // Child 2
  absl::StatusOr<XmlNodeId> child2_id = doc.FindChildByName(root_id, "child2");
  ASSERT_THAT(child2_id, IsOk());
  EXPECT_THAT(doc.GetText(*child2_id), IsOkAndHolds("more text"));
}

TEST(XmlDocumentTest, ParseInvalidXmlReturnsStatus) {
  std::string invalid_xml = "<root><unclosed></root>";
  EXPECT_THAT(XmlDocument::Parse(invalid_xml),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Unexpected closing tag: root != unclosed")));
}

TEST(XmlDocumentTest, ParseFragmentValidXml) {
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  std::string fragment =
      "<child1 attr=\"val\">text</child1><!-- comment --><child2/>";
  absl::StatusOr<std::vector<XmlNodeId>> children =
      doc->ParseFragment(fragment);
  ASSERT_THAT(children, IsOk());

  ASSERT_THAT(*children, SizeIs(3));

  EXPECT_THAT(doc->GetNodeType((*children)[0]),
              IsOkAndHolds(NodeType::kElement));
  EXPECT_THAT(doc->GetName((*children)[0]), IsOkAndHolds("child1"));
  EXPECT_THAT(doc->GetText((*children)[0]), IsOkAndHolds("text"));

  EXPECT_THAT(doc->GetNodeType((*children)[1]),
              IsOkAndHolds(NodeType::kComment));

  EXPECT_THAT(doc->GetNodeType((*children)[2]),
              IsOkAndHolds(NodeType::kElement));
  EXPECT_THAT(doc->GetName((*children)[2]), IsOkAndHolds("child2"));

  for (XmlNodeId child : *children) {
    EXPECT_THAT(doc->GetParent(child), IsOkAndHolds(Eq(XmlNodeId())));
  }
}

TEST(XmlDocumentTest, ParseFragmentInvalidXmlReturnsStatus) {
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  std::string invalid_fragment = "<child><unclosed>";
  EXPECT_THAT(doc->ParseFragment(invalid_fragment),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(XmlDocumentTest, SingleParentConstraintEnforcement) {
  std::string xml = "<root><child1/><child2/></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());

  XmlNodeId root_id = doc->Root();
  absl::StatusOr<XmlNodeId> child1_id = doc->FindChildByName(root_id, "child1");
  ASSERT_THAT(child1_id, IsOk());
  absl::StatusOr<XmlNodeId> child2_id = doc->FindChildByName(root_id, "child2");
  ASSERT_THAT(child2_id, IsOk());

  // Attempt to add child1 under child2 while child1 already has a parent (root)
  EXPECT_THAT(doc->AddChild(*child2_id, *child1_id),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("already has a parent")));
}

TEST(XmlDocumentTest, CyclePreventionEnforcement) {
  std::string xml = "<root><parent><child/></parent></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());

  XmlNodeId root_id = doc->Root();
  absl::StatusOr<XmlNodeId> parent_id = doc->FindChildByName(root_id, "parent");
  ASSERT_THAT(parent_id, IsOk());
  absl::StatusOr<XmlNodeId> child_node_id =
      doc->FindChildByName(*parent_id, "child");
  ASSERT_THAT(child_node_id, IsOk());

  // Detach parent_id so it has no parent and is not root, but is still
  // an ancestor of child_node_id.
  ASSERT_THAT(doc->DetachNode(*parent_id), IsOk());

  // Attempt to add parent_id as a child of child_node (creates cycle)
  EXPECT_THAT(doc->AddChild(*child_node_id, *parent_id),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("create a cycle")));
}

TEST(XmlDocumentTest, CrossDocumentBoundaryEnforcement) {
  absl::StatusOr<XmlDocument> doc1 = XmlDocument::Parse("<root1><c1/></root1>");
  ASSERT_THAT(doc1, IsOk());
  absl::StatusOr<XmlDocument> doc2 = XmlDocument::Parse("<root2><c2/></root2>");
  ASSERT_THAT(doc2, IsOk());

  XmlNodeId root1_id = doc1->Root();
  absl::StatusOr<XmlNodeId> c2_id = doc2->FindChildByName(doc2->Root(), "c2");
  ASSERT_THAT(c2_id, IsOk());

  // Attempt to add c2 (from doc2) into doc1
  EXPECT_THAT(doc1->AddChild(root1_id, *c2_id),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("belong to different documents")));
}

TEST(XmlDocumentTest, MismatchedDocumentGetters) {
  absl::StatusOr<XmlDocument> doc1 = XmlDocument::Parse("<root1><c1/></root1>");
  ASSERT_THAT(doc1, IsOk());
  absl::StatusOr<XmlDocument> doc2 = XmlDocument::Parse("<root2><c2/></root2>");
  ASSERT_THAT(doc2, IsOk());

  absl::StatusOr<XmlNodeId> c2_id = doc2->FindChildByName(doc2->Root(), "c2");
  ASSERT_THAT(c2_id, IsOk());

  // Call getters on doc1 with c2_id (which belongs to doc2)
  EXPECT_THAT(doc1->GetName(*c2_id),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(doc1->GetNodeType(*c2_id),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(doc1->GetChildren(*c2_id),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(doc1->GetParent(*c2_id),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(doc1->GetText(*c2_id),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(XmlDocumentTest, DeleteNode) {
  std::string xml = "<root><c1><gc1/></c1><c2/></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());

  XmlNodeId root_id = doc->Root();
  absl::StatusOr<XmlNodeId> c1_id = doc->FindChildByName(root_id, "c1");
  ASSERT_THAT(c1_id, IsOk());
  absl::StatusOr<XmlNodeId> gc1_id = doc->FindChildByName(*c1_id, "gc1");
  ASSERT_THAT(gc1_id, IsOk());

  // Delete c1 (and its descendant gc1)
  EXPECT_THAT(doc->DeleteNode(*c1_id), IsOk());

  // c1 and gc1 are no longer valid
  EXPECT_THAT(doc->GetName(*c1_id), StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(doc->GetName(*gc1_id), StatusIs(absl::StatusCode::kNotFound));

  // Deleting already-deleted node returns error
  EXPECT_THAT(doc->DeleteNode(*c1_id), StatusIs(absl::StatusCode::kNotFound));

  // Root's children count decreases to 1
  EXPECT_THAT(doc->GetChildren(root_id), IsOkAndHolds(SizeIs(1)));
}

TEST(XmlDocumentTest, DetachAndMoveChildNode) {
  std::string xml = "<root><p1><c1/></p1><p2/></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());

  XmlNodeId root_id = doc->Root();
  absl::StatusOr<XmlNodeId> p1_id = doc->FindChildByName(root_id, "p1");
  ASSERT_THAT(p1_id, IsOk());
  absl::StatusOr<XmlNodeId> p2_id = doc->FindChildByName(root_id, "p2");
  ASSERT_THAT(p2_id, IsOk());
  absl::StatusOr<XmlNodeId> c1_id = doc->FindChildByName(*p1_id, "c1");
  ASSERT_THAT(c1_id, IsOk());

  // Detach c1 from p1
  EXPECT_THAT(doc->DetachNode(*c1_id), IsOk());

  // c1 has no parent now
  EXPECT_THAT(doc->GetParent(*c1_id), IsOkAndHolds(Eq(XmlNodeId())));

  // Add c1 to p2 (successful AddChild)
  EXPECT_THAT(doc->AddChild(*p2_id, *c1_id), IsOk());

  // c1 parent is now p2
  EXPECT_THAT(doc->GetParent(*c1_id), IsOkAndHolds(*p2_id));

  // p1 now has 0 children
  EXPECT_THAT(doc->GetChildren(*p1_id), IsOkAndHolds(IsEmpty()));

  // p2 now has 1 child (c1)
  EXPECT_THAT(doc->GetChildren(*p2_id), IsOkAndHolds(ElementsAre(*c1_id)));
}

TEST(XmlDocumentTest, FindChildByNameWithInvalidUtf8ReturnsError) {
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root><c1/></root>");
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  std::string invalid_utf8 = "\xFF\xFE\xFD";
  EXPECT_THAT(doc->FindChildByName(root_id, invalid_utf8),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Invalid UTF-8 name")));
}

TEST(XmlDocumentTest, InvalidNodeTypeReturnsFailedPrecondition) {
  std::string xml = "<root><!-- comment --></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  absl::StatusOr<std::vector<XmlNodeId>> children = doc->GetChildren(root_id);
  ASSERT_THAT(children, IsOk());
  ASSERT_THAT(*children, SizeIs(1));
  XmlNodeId comment_id = (*children)[0];

  EXPECT_THAT(doc->GetName(comment_id),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("Invalid node type")));
  EXPECT_THAT(doc->GetPrefix(comment_id),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("Invalid node type")));
  EXPECT_THAT(doc->GetNamespace(comment_id),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("Invalid node type")));
  EXPECT_THAT(doc->GetAttributes(comment_id),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("Invalid node type")));
  EXPECT_THAT(doc->GetChildren(comment_id),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("Invalid node type")));
}

TEST(XmlDocumentTest, NodeNotFoundReturnsNotFound) {
  std::string xml = "<root><c1/></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  absl::StatusOr<XmlNodeId> c1_id = doc->FindChildByName(root_id, "c1");
  ASSERT_THAT(c1_id, IsOk());

  EXPECT_THAT(doc->DeleteNode(*c1_id), IsOk());

  EXPECT_THAT(doc->GetName(*c1_id),
              StatusIs(absl::StatusCode::kNotFound,
                       HasSubstr("Node not found in document")));
}

TEST(XmlDocumentTest, SetRootTest) {
  std::string xml = "<root><c1/><c2/></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());

  XmlNodeId root_id = doc->Root();
  absl::StatusOr<XmlNodeId> c1_id = doc->FindChildByName(root_id, "c1");
  ASSERT_THAT(c1_id, IsOk());

  // 1. Calling SetRoot on a non-detached node fails.
  EXPECT_THAT(doc->SetRoot(*c1_id),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("set_root argument must be a detached node")));
  EXPECT_EQ(doc->Root(), root_id);

  // 2. Detach c1, then SetRoot succeeds.
  EXPECT_THAT(doc->DetachNode(*c1_id), IsOk());
  EXPECT_THAT(doc->SetRoot(*c1_id), IsOk());
  EXPECT_EQ(doc->Root(), *c1_id);

  // 3. The old root is now detached.
  EXPECT_THAT(doc->GetName(root_id), IsOkAndHolds("root"));
  EXPECT_THAT(doc->GetParent(root_id), IsOkAndHolds(Eq(XmlNodeId())));
}

TEST(XmlDocumentTest, GetTextAndProcessingInstructionTest) {
  std::string xml =
      "<root>hello <child1>world <gc>here</gc></child1> <!-- comment --> "
      "<?target some pi data?><child2>again</child2>!</root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();

  // 1. Recursive GetText ignores comments and PIs encountered as descendants
  EXPECT_THAT(doc->GetText(root_id), IsOkAndHolds("hello world here  again!"));

  // 2. Direct GetName and GetText on a Processing Instruction node
  absl::StatusOr<std::vector<XmlNodeId>> children = doc->GetChildren(root_id);
  ASSERT_THAT(children, IsOk());
  ASSERT_THAT(*children, SizeIs(8));
  XmlNodeId pi_id = (*children)[5];
  EXPECT_THAT(doc->GetNodeType(pi_id),
              IsOkAndHolds(NodeType::kProcessingInstruction));

  EXPECT_THAT(doc->GetName(pi_id), IsOkAndHolds("target"));

  EXPECT_THAT(doc->GetText(pi_id), IsOkAndHolds("some pi data"));
}

TEST(XmlDocumentTest, NodeCreationAndMutationTest) {
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();

  // Create Element
  absl::StatusOr<XmlNodeId> elem_id = doc->CreateElement("new_elem");
  ASSERT_THAT(elem_id, IsOk());
  EXPECT_THAT(doc->GetName(*elem_id), IsOkAndHolds("new_elem"));
  EXPECT_THAT(doc->GetParent(*elem_id), IsOkAndHolds(Eq(XmlNodeId())));

  // Create Text Node
  absl::StatusOr<XmlNodeId> text_id = doc->CreateTextNode("new_text");
  ASSERT_THAT(text_id, IsOk());
  EXPECT_THAT(doc->GetNodeType(*text_id), IsOkAndHolds(NodeType::kText));
  EXPECT_THAT(doc->GetText(*text_id), IsOkAndHolds("new_text"));

  // Add attributes
  EXPECT_THAT(doc->SetAttribute(*elem_id, "key1", "val1"), IsOk());
  EXPECT_THAT(doc->SetAttribute(*elem_id, "key2", "val2"), IsOk());

  // Update attribute
  EXPECT_THAT(doc->SetAttribute(*elem_id, "key1", "new_val1"), IsOk());

  absl::StatusOr<std::vector<Attribute>> attrs = doc->GetAttributes(*elem_id);
  ASSERT_THAT(attrs, IsOk());
  ASSERT_THAT(*attrs, SizeIs(2));
  EXPECT_EQ((*attrs)[0].key, "key1");
  EXPECT_EQ((*attrs)[0].value, "new_val1");
  EXPECT_EQ((*attrs)[1].key, "key2");
  EXPECT_EQ((*attrs)[1].value, "val2");

  // Construct tree
  EXPECT_THAT(doc->AddChild(*elem_id, *text_id), IsOk());
  EXPECT_THAT(doc->AddChild(root_id, *elem_id), IsOk());

  EXPECT_THAT(doc->SerializeDocument(),
              IsOkAndHolds(AllOf(
                  HasSubstr("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"),
                  HasSubstr("<root><new_elem "), HasSubstr("key1=\"new_val1\""),
                  HasSubstr("key2=\"val2\""),
                  HasSubstr(">new_text</new_elem></root>"))));
}

TEST(XmlDocumentTest, CloneAndSerializeTest) {
  absl::StatusOr<XmlDocument> doc =
      XmlDocument::Parse("<root><child attr=\"val\">text</child></root>");
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();

  absl::StatusOr<XmlNodeId> child_id = doc->FindChildByName(root_id, "child");
  ASSERT_THAT(child_id, IsOk());

  // Clone node
  absl::StatusOr<XmlNodeId> clone_id = doc->CloneNode(*child_id);
  ASSERT_THAT(clone_id, IsOk());

  EXPECT_THAT(doc->GetParent(*clone_id), IsOkAndHolds(Eq(XmlNodeId())));

  // Verify that the child of the cloned node points to the clone as its parent.
  absl::StatusOr<std::vector<XmlNodeId>> clone_children =
      doc->GetChildren(*clone_id);
  ASSERT_THAT(clone_children, IsOk());
  ASSERT_THAT(*clone_children, SizeIs(1));
  EXPECT_THAT(doc->GetParent((*clone_children)[0]), IsOkAndHolds(*clone_id));

  // Add cloned node to root
  EXPECT_THAT(doc->AddChild(root_id, *clone_id), IsOk());

  // Serialize Document
  EXPECT_THAT(
      doc->SerializeDocument(),
      IsOkAndHolds("<?xml version=\"1.0\" encoding=\"UTF-8\"?><root><child "
                   "attr=\"val\">text</child>"
                   "<child attr=\"val\">text</child></root>"));

  // Serialize Node
  EXPECT_THAT(doc->SerializeNode(*clone_id),
              IsOkAndHolds("<child attr=\"val\">text</child>"));
}

TEST(XmlDocumentTest, NodeCreationAndMutationWithInvalidUtf8ReturnsError) {
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  std::string invalid_utf8 = "\xFF\xFE\xFD";

  EXPECT_THAT(doc->CreateElement(invalid_utf8),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Invalid UTF-8 name in CreateElement")));

  EXPECT_THAT(doc->CreateTextNode(invalid_utf8),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Invalid UTF-8 content in CreateTextNode")));

  EXPECT_THAT(doc->SetAttribute(root_id, invalid_utf8, "value"),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Invalid UTF-8 key in SetAttribute")));

  EXPECT_THAT(doc->SetAttribute(root_id, "key", invalid_utf8),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Invalid UTF-8 value in SetAttribute")));
}

TEST(XmlDocumentTest, PreservesPrefixesAndNamespaces) {
  std::string xml =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?><root "
      "xmlns:foo=\"http://foo.com\"><foo:child>text</foo:child></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  EXPECT_THAT(doc->SerializeDocument(), IsOkAndHolds(Eq(xml)));
}

TEST(XmlDocumentTest, PreservesDefaultNamespace) {
  std::string xml =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?><root "
      "xmlns=\"http://foo.com\"><child>text</child></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  EXPECT_THAT(doc->SerializeDocument(), IsOkAndHolds(Eq(xml)));
}

TEST(XmlDocumentTest, NodeIdsRemainValidAcrossDocumentGrowth) {
  std::string xml = "<root><child>text</child></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  absl::StatusOr<XmlNodeId> child_id = doc->FindChildByName(root_id, "child");
  ASSERT_THAT(child_id, IsOk());

  // Add a large number of nodes to force underlying vector reallocations.
  const int kNumNodesToAdd = 10000;
  for (int i = 0; i < kNumNodesToAdd; ++i) {
    absl::StatusOr<XmlNodeId> new_elem = doc->CreateElement("new_child");
    ASSERT_THAT(new_elem, IsOk());
    EXPECT_THAT(doc->AddChild(root_id, *new_elem), IsOk());
  }

  // Verify that the old NodeIds are still valid.
  EXPECT_THAT(doc->GetName(root_id), IsOkAndHolds("root"));
  EXPECT_THAT(doc->GetName(*child_id), IsOkAndHolds("child"));

  // Verify the root has the expected number of children (1 + 10000).
  absl::StatusOr<std::vector<XmlNodeId>> children = doc->GetChildren(root_id);
  ASSERT_THAT(children, IsOk());
  EXPECT_THAT(*children, SizeIs(kNumNodesToAdd + 1));
}

TEST(XmlDocumentTest, NodeIdsRemainValidAfterDocumentMove) {
  std::string xml = "<root><child>text</child></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  absl::StatusOr<XmlNodeId> child_id = doc->FindChildByName(root_id, "child");
  ASSERT_THAT(child_id, IsOk());

  // Move the document.
  XmlDocument new_doc = *std::move(doc);

  // Verify that the NodeIds still work with the new document instance.
  EXPECT_THAT(new_doc.GetName(root_id), IsOkAndHolds("root"));
  EXPECT_THAT(new_doc.GetName(*child_id), IsOkAndHolds("child"));

  XmlNodeId new_doc_root = new_doc.Root();
  EXPECT_EQ(new_doc_root, root_id);
}

TEST(XmlDocumentTest, NodeIdsRemainValidAfterTreeChanges) {
  std::string xml = "<root><c1><c2><c3>deep</c3></c2></c1><other/></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();

  absl::StatusOr<XmlNodeId> c1_id = doc->FindChildByName(root_id, "c1");
  ASSERT_THAT(c1_id, IsOk());
  absl::StatusOr<XmlNodeId> c2_id = doc->FindChildByName(*c1_id, "c2");
  ASSERT_THAT(c2_id, IsOk());
  absl::StatusOr<XmlNodeId> c3_id = doc->FindChildByName(*c2_id, "c3");
  ASSERT_THAT(c3_id, IsOk());
  absl::StatusOr<XmlNodeId> other_id = doc->FindChildByName(root_id, "other");
  ASSERT_THAT(other_id, IsOk());

  // Detach c2 from c1 and attach it to other.
  EXPECT_THAT(doc->DetachNode(*c2_id), IsOk());
  EXPECT_THAT(doc->AddChild(*other_id, *c2_id), IsOk());

  // Delete c1.
  EXPECT_THAT(doc->DeleteNode(*c1_id), IsOk());

  // Verify c3 (the deeply nested node) is still valid and reachable.
  EXPECT_THAT(doc->GetName(*c3_id), IsOkAndHolds("c3"));
  EXPECT_THAT(doc->GetText(*c3_id), IsOkAndHolds("deep"));
  EXPECT_THAT(doc->GetParent(*c3_id), IsOkAndHolds(*c2_id));
}

TEST(XmlDocumentTest, DeleteAttribute) {
  absl::StatusOr<XmlDocument> doc =
      XmlDocument::Parse("<root key1=\"val1\" key2=\"val2\"/>");
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  EXPECT_THAT(doc->DeleteAttribute(root_id, "key1"), IsOk());
  absl::StatusOr<std::vector<Attribute>> attrs = doc->GetAttributes(root_id);
  ASSERT_THAT(attrs, IsOk());
  ASSERT_THAT(*attrs, SizeIs(1));
  EXPECT_EQ((*attrs)[0].key, "key2");
  EXPECT_EQ((*attrs)[0].value, "val2");

  // Try deleting non-existent attribute
  EXPECT_THAT(doc->DeleteAttribute(root_id, "non_existent"), IsOk());
}

TEST(XmlDocumentTest, DeleteAttributeWithNamespace) {
  std::string xml =
      "<node "
      "xmlns:ext=\"http://dbus.extensions.com/schemas/dbus-extensions-v1.0\">"
      "<ext:member type=\"i\" ext:type=\"[ExtendedType]\" "
      "name=\"extendedType\"/></node>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();

  absl::StatusOr<XmlNodeId> member_id = doc->FindChildByName(root_id, "member");
  ASSERT_THAT(member_id, IsOk());
  absl::StatusOr<std::vector<Attribute>> attrs = doc->GetAttributes(*member_id);
  ASSERT_THAT(attrs, IsOk());
  ASSERT_THAT(*attrs, SizeIs(3));

  // Deleting with empty namespace_uri should fail
  EXPECT_THAT(doc->DeleteAttribute(*member_id, "type", ""),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // Delete only the namespaced "ext:type" attribute
  EXPECT_THAT(doc->DeleteAttribute(
                  *member_id, "type",
                  "http://dbus.extensions.com/schemas/dbus-extensions-v1.0"),
              IsOk());

  absl::StatusOr<std::vector<Attribute>> attrs_after_del =
      doc->GetAttributes(*member_id);
  ASSERT_THAT(attrs_after_del, IsOk());
  ASSERT_THAT(*attrs_after_del, SizeIs(2));
  EXPECT_THAT(doc->FindAttributeByNameAndNamespace(
                  *member_id, "type",
                  "http://dbus.extensions.com/schemas/dbus-extensions-v1.0"),
              IsOkAndHolds(std::nullopt));
  EXPECT_THAT(
      doc->FindAttributeByNameAndNamespace(*member_id, "type", std::nullopt),
      IsOkAndHolds(std::optional<std::string>("i")));
  EXPECT_THAT(
      doc->FindAttributeByNameAndNamespace(*member_id, "name", std::nullopt),
      IsOkAndHolds(std::optional<std::string>("extendedType")));

  // Delete the unprefixed "type" attribute using std::nullopt
  EXPECT_THAT(doc->DeleteAttribute(*member_id, "type", std::nullopt), IsOk());
  absl::StatusOr<std::vector<Attribute>> final_attrs =
      doc->GetAttributes(*member_id);
  ASSERT_THAT(final_attrs, IsOk());
  ASSERT_THAT(*final_attrs, SizeIs(1));
  EXPECT_THAT(
      doc->FindAttributeByNameAndNamespace(*member_id, "type", std::nullopt),
      IsOkAndHolds(std::nullopt));
  EXPECT_THAT(
      doc->FindAttributeByNameAndNamespace(*member_id, "name", std::nullopt),
      IsOkAndHolds(std::optional<std::string>("extendedType")));

  // Deleting non-existent attribute succeeds
  EXPECT_THAT(doc->DeleteAttribute(*member_id, "nonexistent", std::nullopt),
              IsOk());
}

TEST(XmlDocumentTest, SetElementName) {
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  EXPECT_THAT(doc->SetElementName(root_id, "new_root"), IsOk());
  EXPECT_THAT(doc->GetName(root_id), IsOkAndHolds("new_root"));
}

TEST(XmlDocumentTest, SetText) {
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root>text</root>");
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  absl::StatusOr<std::vector<XmlNodeId>> children = doc->GetChildren(root_id);
  ASSERT_THAT(children, IsOk());
  ASSERT_THAT(*children, SizeIs(1));
  XmlNodeId text_id = (*children)[0];
  EXPECT_THAT(doc->SetText(text_id, "new_text"), IsOk());
  EXPECT_THAT(doc->GetText(text_id), IsOkAndHolds("new_text"));
}

TEST(XmlDocumentTest, InsertChildAfter) {
  absl::StatusOr<XmlDocument> doc =
      XmlDocument::Parse("<root><child1/><child2/></root>");
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  absl::StatusOr<XmlNodeId> child1_id = doc->FindChildByName(root_id, "child1");
  ASSERT_THAT(child1_id, IsOk());
  absl::StatusOr<XmlNodeId> child3_id = doc->CreateElement("child3");
  ASSERT_THAT(child3_id, IsOk());
  EXPECT_THAT(doc->InsertChildAfter(root_id, *child3_id, *child1_id), IsOk());

  absl::StatusOr<std::vector<XmlNodeId>> children = doc->GetChildren(root_id);
  ASSERT_THAT(children, IsOk());
  ASSERT_THAT(*children, SizeIs(3));
  EXPECT_THAT(doc->GetName((*children)[0]), IsOkAndHolds("child1"));
  EXPECT_THAT(doc->GetName((*children)[1]), IsOkAndHolds("child3"));
  EXPECT_THAT(doc->GetName((*children)[2]), IsOkAndHolds("child2"));
}

TEST(XmlDocumentTest, PreservesAttributeNamespacesAndPrefixes) {
  std::string xml =
      "<EntitiesDescriptor Name=\"urn:mace:test\" "
      "xmlns:mdui=\"urn:oasis:names:tc:SAML:metadata:ui\">"
      "<mdui:DisplayName xml:lang=\"en\">TestShib Test "
      "IdP</mdui:DisplayName></EntitiesDescriptor>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();

  absl::StatusOr<XmlNodeId> display_name_id =
      doc->FindChildByName(root_id, "DisplayName");
  ASSERT_THAT(display_name_id, IsOk());
  absl::StatusOr<std::vector<Attribute>> attrs =
      doc->GetAttributes(*display_name_id);
  ASSERT_THAT(attrs, IsOk());
  ASSERT_THAT(*attrs, SizeIs(1));
  EXPECT_EQ((*attrs)[0].key, "lang");
  EXPECT_EQ((*attrs)[0].prefix, "xml");
  EXPECT_EQ((*attrs)[0].namespace_uri, "http://www.w3.org/XML/1998/namespace");
  EXPECT_EQ((*attrs)[0].value, "en");

  EXPECT_THAT(doc->FindAttributeByName(*display_name_id, "lang"),
              IsOkAndHolds(std::optional<std::string>("en")));
  EXPECT_THAT(
      doc->FindAttributeByNameAndNamespace(
          *display_name_id, "lang", "http://www.w3.org/XML/1998/namespace"),
      IsOkAndHolds(std::optional<std::string>("en")));
  EXPECT_THAT(doc->FindAttributeByNameAndNamespace(*display_name_id, "lang",
                                                   "http://wrong.namespace"),
              IsOkAndHolds(std::nullopt));
  EXPECT_THAT(doc->FindAttributeByNameAndNamespace(*display_name_id, "lang"),
              IsOkAndHolds(std::nullopt));
  EXPECT_THAT(
      doc->FindAttributeByNameAndNamespace(*display_name_id, "lang", ""),
      StatusIs(absl::StatusCode::kInvalidArgument));

  EXPECT_THAT(doc->FindAttributeByNameAndNamespace(root_id, "Name"),
              IsOkAndHolds(std::optional<std::string>("urn:mace:test")));
}

TEST(XmlDocumentTest, MultipleAttributesSameLocalNameDifferentNamespaces) {
  std::string xml =
      "<node "
      "xmlns:ext=\"http://dbus.extensions.com/schemas/dbus-extensions-v1.0\">"
      "<ext:member type=\"i\" ext:type=\"[ExtendedType]\" "
      "name=\"extendedType\"/></node>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();

  absl::StatusOr<XmlNodeId> member_id = doc->FindChildByName(root_id, "member");
  ASSERT_THAT(member_id, IsOk());
  absl::StatusOr<std::vector<Attribute>> attrs = doc->GetAttributes(*member_id);
  ASSERT_THAT(attrs, IsOk());
  ASSERT_THAT(*attrs, SizeIs(3));

  EXPECT_THAT(doc->FindAttributeByNameAndNamespace(*member_id, "type"),
              IsOkAndHolds(std::optional<std::string>("i")));
  EXPECT_THAT(doc->FindAttributeByNameAndNamespace(
                  *member_id, "type",
                  "http://dbus.extensions.com/schemas/dbus-extensions-v1.0"),
              IsOkAndHolds(std::optional<std::string>("[ExtendedType]")));
  EXPECT_THAT(doc->FindAttributeByNameAndNamespace(*member_id, "name"),
              IsOkAndHolds(std::optional<std::string>("extendedType")));

  // GetAttribute returns the first attribute matching the local name (ignoring
  // namespace)
  EXPECT_THAT(doc->GetAttribute(*member_id, "type"), IsOkAndHolds("i"));
  EXPECT_THAT(doc->GetAttribute(*member_id, "name"),
              IsOkAndHolds("extendedType"));
  EXPECT_THAT(doc->GetAttribute(*member_id, "nonexistent"),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST(XmlDocumentTest, SetAttributeWithNamespaceAndPrefix) {
  std::string xml = "<root xmlns:ext=\"http://ext.example.com\"><item/></root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(xml);
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  absl::StatusOr<XmlNodeId> item_id = doc->FindChildByName(root_id, "item");
  ASSERT_THAT(item_id, IsOk());

  EXPECT_THAT(doc->SetAttribute(*item_id, "type", "plain_val"), IsOk());
  EXPECT_THAT(doc->SetAttribute(
                  *item_id, "type",
                  Namespace{.uri = "http://ext.example.com", .prefix = "ext"},
                  "ext_val"),
              IsOk());

  absl::StatusOr<std::vector<Attribute>> attrs = doc->GetAttributes(*item_id);
  ASSERT_THAT(attrs, IsOk());
  ASSERT_THAT(*attrs, SizeIs(2));
  EXPECT_EQ((*attrs)[0].key, "type");
  EXPECT_EQ((*attrs)[0].prefix, std::nullopt);
  EXPECT_EQ((*attrs)[0].namespace_uri, std::nullopt);
  EXPECT_EQ((*attrs)[0].value, "plain_val");

  EXPECT_EQ((*attrs)[1].key, "type");
  EXPECT_EQ((*attrs)[1].prefix, "ext");
  EXPECT_EQ((*attrs)[1].namespace_uri, "http://ext.example.com");
  EXPECT_EQ((*attrs)[1].value, "ext_val");

  // Update attribute with namespace and different prefix using Namespace{"uri",
  // "prefix"}
  EXPECT_THAT(doc->SetAttribute(*item_id, "type",
                                Namespace{"http://ext.example.com", "ext2"},
                                "new_ext_val"),
              IsOk());
  absl::StatusOr<std::vector<Attribute>> updated_attrs =
      doc->GetAttributes(*item_id);
  ASSERT_THAT(updated_attrs, IsOk());
  ASSERT_THAT(*updated_attrs, SizeIs(2));
  EXPECT_EQ((*updated_attrs)[1].prefix, "ext2");
  EXPECT_EQ((*updated_attrs)[1].value, "new_ext_val");

  // Clone node preserves namespace attributes
  absl::StatusOr<XmlNodeId> cloned_id = doc->CloneNode(*item_id);
  ASSERT_THAT(cloned_id, IsOk());
  absl::StatusOr<std::vector<Attribute>> cloned_attrs =
      doc->GetAttributes(*cloned_id);
  ASSERT_THAT(cloned_attrs, IsOk());
  ASSERT_THAT(*cloned_attrs, SizeIs(2));
  EXPECT_EQ((*cloned_attrs)[1].key, "type");
  EXPECT_EQ((*cloned_attrs)[1].prefix, "ext2");
  EXPECT_EQ((*cloned_attrs)[1].namespace_uri, "http://ext.example.com");
  EXPECT_EQ((*cloned_attrs)[1].value, "new_ext_val");

  // Setting empty prefix or empty uri should fail
  EXPECT_THAT(
      doc->SetAttribute(
          *item_id, "type3",
          Namespace{.uri = "http://ext.example.com", .prefix = ""}, "val"),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(doc->SetAttribute(*item_id, "type3",
                                Namespace{.uri = "", .prefix = "ext"}, "val"),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // Setting with std::nullopt works as unprefixed
  EXPECT_THAT(doc->SetAttribute(*item_id, "nullopt_attr", std::nullopt, "val"),
              IsOk());
  absl::StatusOr<std::vector<Attribute>> final_attrs =
      doc->GetAttributes(*item_id);
  ASSERT_THAT(final_attrs, IsOk());
  EXPECT_EQ(final_attrs->back().key, "nullopt_attr");
  EXPECT_EQ(final_attrs->back().prefix, std::nullopt);
  EXPECT_EQ(final_attrs->back().namespace_uri, std::nullopt);
  EXPECT_EQ(final_attrs->back().value, "val");
}

constexpr size_t kDeepNestingDepth = 100000;

std::string MakeOpenNestedXml(size_t depth) {
  std::string xml;
  xml.reserve(depth * 3);
  for (size_t i = 0; i < depth; ++i) {
    xml += "<a>";
  }
  return xml;
}

std::string MakeNestedXml(size_t depth) {
  std::string xml;
  xml.reserve(depth * 7);
  for (size_t i = 0; i < depth; ++i) {
    xml += "<a>";
  }
  for (size_t i = 0; i < depth; ++i) {
    xml += "</a>";
  }
  return xml;
}

struct CustomNestingDepthTestCase {
  std::string test_name;
  std::string xml;
  size_t max_depth;
  bool expect_ok;
};

using XmlDocumentCustomNestingDepthTest =
    TestWithParam<CustomNestingDepthTestCase>;

TEST_P(XmlDocumentCustomNestingDepthTest, EnforcesCustomLimit) {
  const CustomNestingDepthTestCase& param = GetParam();
  if (param.expect_ok) {
    EXPECT_THAT(XmlDocument::Parse(param.xml, param.max_depth), IsOk());
  } else {
    EXPECT_THAT(XmlDocument::Parse(param.xml, param.max_depth),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("exceeded maximum nesting depth")));
  }
}

TEST_P(XmlDocumentCustomNestingDepthTest, ParseFragmentEnforcesCustomLimit) {
  const CustomNestingDepthTestCase& param = GetParam();
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  if (param.expect_ok) {
    EXPECT_THAT(doc->ParseFragment(param.xml, param.max_depth), IsOk());
  } else {
    EXPECT_THAT(doc->ParseFragment(param.xml, param.max_depth),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("exceeded maximum nesting depth")));
  }
}

INSTANTIATE_TEST_SUITE_P(
    CustomNestingDepth, XmlDocumentCustomNestingDepthTest,
    Values(
        CustomNestingDepthTestCase{
            .test_name = "ZeroLimitRejectsSingleElement",
            .xml = "<a/>",
            .max_depth = 0,
            .expect_ok = false,
        },
        CustomNestingDepthTestCase{
            .test_name = "OneLimitAcceptsSingleElement",
            .xml = "<a/>",
            .max_depth = 1,
            .expect_ok = true,
        },
        CustomNestingDepthTestCase{
            .test_name = "OneLimitRejectsChildElement",
            .xml = "<a><b/></a>",
            .max_depth = 1,
            .expect_ok = false,
        },
        CustomNestingDepthTestCase{
            .test_name = "BelowCustomLimitSucceeds",
            .xml = "<a><b/></a>",
            .max_depth = 3,
            .expect_ok = true,
        },
        CustomNestingDepthTestCase{
            .test_name = "AtCustomLimitSucceeds",
            .xml = "<a><b><c/></b></a>",
            .max_depth = 3,
            .expect_ok = true,
        },
        CustomNestingDepthTestCase{
            .test_name = "AboveCustomLimitFails",
            .xml = "<a><b><c><d/></c></b></a>",
            .max_depth = 3,
            .expect_ok = false,
        },
        CustomNestingDepthTestCase{
            .test_name = "ExplicitLimitAboveDefaultSucceeds",
            .xml = MakeNestedXml(kDefaultMaxDepth + 1),
            .max_depth = kDefaultMaxDepth + 4,
            .expect_ok = true,
        }),
    [](const TestParamInfo<CustomNestingDepthTestCase>& info) {
      return info.param.test_name;
    });

using XmlDocumentParseFragmentSpecificDepthTest =
    TestWithParam<CustomNestingDepthTestCase>;

TEST_P(XmlDocumentParseFragmentSpecificDepthTest,
       EnforcesCustomLimitOnFragments) {
  const CustomNestingDepthTestCase& param = GetParam();
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  if (param.expect_ok) {
    EXPECT_THAT(doc->ParseFragment(param.xml, param.max_depth), IsOk());
  } else {
    EXPECT_THAT(doc->ParseFragment(param.xml, param.max_depth),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("exceeded maximum nesting depth")));
  }
}

INSTANTIATE_TEST_SUITE_P(
    ParseFragmentSpecificDepth, XmlDocumentParseFragmentSpecificDepthTest,
    Values(
        CustomNestingDepthTestCase{
            .test_name = "ZeroLimitAcceptsTextOnlyFragment",
            .xml = "text only",
            .max_depth = 0,
            .expect_ok = true,
        },
        CustomNestingDepthTestCase{
            .test_name = "SiblingElementsAtLimitSucceed",
            .xml = "<p>one</p><p><b>two</b></p>",
            .max_depth = 2,
            .expect_ok = true,
        },
        CustomNestingDepthTestCase{
            .test_name = "SiblingElementsAboveLimitFail",
            .xml = "<p>one</p><p><b>two</b></p>",
            .max_depth = 1,
            .expect_ok = false,
        }),
    [](const TestParamInfo<CustomNestingDepthTestCase>& info) {
      return info.param.test_name;
    });

struct FragmentWrapperBreakoutTestCase {
  std::string test_name;
  std::string fragment;
  std::string expected_error_substring;
};

using XmlDocumentFragmentWrapperBreakoutTest =
    TestWithParam<FragmentWrapperBreakoutTestCase>;

TEST_P(XmlDocumentFragmentWrapperBreakoutTest,
       RejectsDummyRootWrapperBreakoutWithSyntaxError) {
  const FragmentWrapperBreakoutTestCase& param = GetParam();
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  EXPECT_THAT(
      doc->ParseFragment(param.fragment),
      StatusIs(absl::StatusCode::kInvalidArgument,
               AllOf(HasSubstr(param.expected_error_substring),
                     Not(HasSubstr("exceeded maximum nesting depth")))));
}

INSTANTIATE_TEST_SUITE_P(
    FragmentWrapperBreakout, XmlDocumentFragmentWrapperBreakoutTest,
    Values(
        FragmentWrapperBreakoutTestCase{
            .test_name = "TrailingElementAndReopenWrapper",
            .fragment = "<p>ok</p></__dummy_root__><evil/><__dummy_root__>",
            .expected_error_substring = "Unexpected token: <",
        },
        FragmentWrapperBreakoutTestCase{
            .test_name = "ReopenWrapper",
            .fragment = "</__dummy_root__><__dummy_root__>",
            .expected_error_substring = "Unexpected token: <",
        },
        FragmentWrapperBreakoutTestCase{
            .test_name = "CommentThenReopenWrapper",
            .fragment =
                "<p>ok</p></__dummy_root__><!-- evil --><__dummy_root__>",
            .expected_error_substring = "Unexpected token: <",
        },
        FragmentWrapperBreakoutTestCase{
            .test_name = "EarlyCloseOnly",
            .fragment = "<p>ok</p></__dummy_root__>",
            .expected_error_substring = "Unexpected token: </",
        },
        FragmentWrapperBreakoutTestCase{
            .test_name = "FragmentWrapperBreakout100kFails",
            .fragment = absl::StrCat("</__dummy_root__><x>",
                                     MakeNestedXml(kDeepNestingDepth),
                                     "</x><__dummy_root__>"),
            .expected_error_substring = "Unexpected token: <",
        }),
    [](const TestParamInfo<FragmentWrapperBreakoutTestCase>& info) {
      return info.param.test_name;
    });

TEST(XmlDocumentTest, ParseRejectsMultipleRootElements) {
  EXPECT_THAT(XmlDocument::Parse("<a>1</a><b>2</b>"),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Unexpected token: <")));
  EXPECT_THAT(XmlDocument::Parse("<a/><b/>"),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Unexpected token: <")));
  EXPECT_THAT(XmlDocument::Parse("<a>1</a><!-- c --><b>2</b>"),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Unexpected token: <")));
}

TEST(XmlDocumentTest, ParseAcceptsSingleRootWithPrologAndEpilogMisc) {
  absl::StatusOr<XmlDocument> doc =
      XmlDocument::Parse("<!-- pre --><a>1</a><!-- post --><?pi d?>  ");
  ASSERT_THAT(doc, IsOk());
  EXPECT_THAT(doc->GetName(doc->Root()), IsOkAndHolds("a"));
  EXPECT_THAT(doc->GetText(doc->Root()), IsOkAndHolds("1"));
}

TEST(XmlDocumentTest,
     ParseFragmentPreservesValidSiblingsAndNestedDummyRootElement) {
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());

  absl::StatusOr<std::vector<XmlNodeId>> siblings =
      doc->ParseFragment("<p>one</p><p>two</p>");
  ASSERT_THAT(siblings, IsOk());
  ASSERT_THAT(*siblings, SizeIs(2));
  EXPECT_THAT(doc->GetName((*siblings)[0]), IsOkAndHolds("p"));
  EXPECT_THAT(doc->GetText((*siblings)[0]), IsOkAndHolds("one"));
  EXPECT_THAT(doc->GetName((*siblings)[1]), IsOkAndHolds("p"));
  EXPECT_THAT(doc->GetText((*siblings)[1]), IsOkAndHolds("two"));

  absl::StatusOr<std::vector<XmlNodeId>> nested_dummy =
      doc->ParseFragment("<__dummy_root__>nested</__dummy_root__>");
  ASSERT_THAT(nested_dummy, IsOk());
  ASSERT_THAT(*nested_dummy, SizeIs(1));
  EXPECT_THAT(doc->GetName((*nested_dummy)[0]), IsOkAndHolds("__dummy_root__"));
  EXPECT_THAT(doc->GetText((*nested_dummy)[0]), IsOkAndHolds("nested"));
}

struct DefaultNestingDepthTestCase {
  std::string test_name;
  size_t depth;
  bool expect_ok;
};

using XmlDocumentDefaultNestingDepthTest =
    TestWithParam<DefaultNestingDepthTestCase>;

TEST_P(XmlDocumentDefaultNestingDepthTest, EnforcesDefaultLimit) {
  const DefaultNestingDepthTestCase& param = GetParam();
  if (param.expect_ok) {
    EXPECT_THAT(XmlDocument::Parse(MakeNestedXml(param.depth)), IsOk());
  } else {
    EXPECT_THAT(XmlDocument::Parse(MakeNestedXml(param.depth)),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("exceeded maximum nesting depth")));
  }
}

TEST_P(XmlDocumentDefaultNestingDepthTest, ParseFragmentEnforcesDefaultLimit) {
  const DefaultNestingDepthTestCase& param = GetParam();
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  if (param.expect_ok) {
    EXPECT_THAT(doc->ParseFragment(MakeNestedXml(param.depth)), IsOk());
  } else {
    EXPECT_THAT(doc->ParseFragment(MakeNestedXml(param.depth)),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("exceeded maximum nesting depth")));
  }
}

INSTANTIATE_TEST_SUITE_P(
    DefaultNestingDepth, XmlDocumentDefaultNestingDepthTest,
    Values(
        DefaultNestingDepthTestCase{
            .test_name = "BelowDefaultLimitSucceeds",
            .depth = kDefaultMaxDepth - 1,
            .expect_ok = true,
        },
        DefaultNestingDepthTestCase{
            .test_name = "AtDefaultLimitSucceeds",
            .depth = kDefaultMaxDepth,
            .expect_ok = true,
        },
        DefaultNestingDepthTestCase{
            .test_name = "AboveDefaultLimitFails",
            .depth = kDefaultMaxDepth + 1,
            .expect_ok = false,
        }),
    [](const TestParamInfo<DefaultNestingDepthTestCase>& info) {
      return info.param.test_name;
    });

// 4-level chained entity expansion: 64 * 10^3 = 64,000 nested elements from an
// 838-byte input, staying well within xml-rs's entity length (1 MB) and entity
// depth (10) limits so the nesting depth guard is what prevents stack overflow.
std::string MakeMultiLevelEntityNestedXml() {
  std::string open_64;
  std::string close_64;
  for (int i = 0; i < 64; ++i) {
    open_64 += "<a>";
    close_64 += "</a>";
  }
  return "<!DOCTYPE r ["
         "<!ENTITY a1 \"" +
         open_64 +
         "\">"
         "<!ENTITY c1 \"" +
         close_64 +
         "\">"
         "<!ENTITY a2 \"&a1;&a1;&a1;&a1;&a1;&a1;&a1;&a1;&a1;&a1;\">"
         "<!ENTITY c2 \"&c1;&c1;&c1;&c1;&c1;&c1;&c1;&c1;&c1;&c1;\">"
         "<!ENTITY a3 \"&a2;&a2;&a2;&a2;&a2;&a2;&a2;&a2;&a2;&a2;\">"
         "<!ENTITY c3 \"&c2;&c2;&c2;&c2;&c2;&c2;&c2;&c2;&c2;&c2;\">"
         "<!ENTITY a4 \"&a3;&a3;&a3;&a3;&a3;&a3;&a3;&a3;&a3;&a3;\">"
         "<!ENTITY c4 \"&c3;&c3;&c3;&c3;&c3;&c3;&c3;&c3;&c3;&c3;\">"
         "]><r>&a4;&c4;</r>";
}

std::string EncodeUtf16LeWithBom(absl::string_view ascii_xml) {
  std::string out;
  out.reserve(2 + ascii_xml.size() * 2);
  out.push_back('\xFF');
  out.push_back('\xFE');
  for (char c : ascii_xml) {
    out.push_back(c);
    out.push_back('\x00');
  }
  return out;
}

std::string EncodeUtf16BeWithBom(absl::string_view ascii_xml) {
  std::string out;
  out.reserve(2 + ascii_xml.size() * 2);
  out.push_back('\xFE');
  out.push_back('\xFF');
  for (char c : ascii_xml) {
    out.push_back('\x00');
    out.push_back(c);
  }
  return out;
}

std::string MakeSequentialTextBlowupXml() {
  std::string payload(10000, 'A');
  std::string refs;
  refs.reserve(20000 * 3);
  for (int i = 0; i < 20000; ++i) {
    refs += "&a;";
  }
  return absl::StrCat("<!DOCTYPE r [<!ENTITY a \"", payload, "\">]><r>", refs,
                      "</r>");
}

std::string MakeSequentialAttributeBlowupXml() {
  std::string payload(10000, 'A');
  std::string refs;
  refs.reserve(10000 * 3);
  for (int i = 0; i < 10000; ++i) {
    refs += "&a;";
  }
  return absl::StrCat("<!DOCTYPE r [<!ENTITY a \"", payload, "\">]><r attr=\"",
                      refs, "\"/>");
}

std::string MakeParameterEntityExponentialXml() {
  std::string dtd = "<!DOCTYPE r [<!ENTITY % p0 \"AAAAAAAAAA\">";
  for (int i = 1; i <= 25; ++i) {
    absl::StrAppend(&dtd, "<!ENTITY % p", i, " \"%p", i - 1, ";%p", i - 1,
                    ";\">");
  }
  dtd += "]><r/>";
  return dtd;
}

std::string MakeParameterEntitySequentialDtdXml() {
  std::string payload(10000, ' ');
  std::string refs;
  refs.reserve(10000 * 3);
  for (int i = 0; i < 10000; ++i) {
    refs += "%p;";
  }
  return absl::StrCat("<!DOCTYPE r [<!ENTITY % p \"", payload, "\">", refs,
                      "]><r/>");
}

struct EntityExpansionTestCase {
  std::string test_name;
  std::string xml;
};

using XmlDocumentEntityExpansionTest = TestWithParam<EntityExpansionTestCase>;

TEST_P(XmlDocumentEntityExpansionTest, RejectsEntityDeclarations) {
  const EntityExpansionTestCase& param = GetParam();
  EXPECT_THAT(XmlDocument::Parse(param.xml),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("XML entity declarations are not allowed")));
}

INSTANTIATE_TEST_SUITE_P(
    EntityExpansion, XmlDocumentEntityExpansionTest,
    Values(
        EntityExpansionTestCase{
            .test_name = "SimpleInternalEntityReferenced",
            .xml = "<!DOCTYPE r [<!ENTITY e \"hello\">]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "SimpleInternalEntityUnreferenced",
            .xml = "<!DOCTYPE r [<!ENTITY e \"hello\">]><r>ok</r>",
        },
        EntityExpansionTestCase{
            .test_name = "ExternalSystemEntity",
            .xml = "<!DOCTYPE r [<!ENTITY e SYSTEM \"file:///etc/passwd\">]>"
                   "<r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "ExternalPublicEntity",
            .xml = "<!DOCTYPE r [<!ENTITY e PUBLIC \"-//id//\" "
                   "\"http://example.com\">]><r/>",
        },
        EntityExpansionTestCase{
            .test_name = "SequentialQuadraticBlowupInElementText",
            .xml = MakeSequentialTextBlowupXml(),
        },
        EntityExpansionTestCase{
            .test_name = "SequentialQuadraticBlowupInAttributeValue",
            .xml = MakeSequentialAttributeBlowupXml(),
        },
        EntityExpansionTestCase{
            .test_name = "ExponentialParameterEntityExpansionInDtd",
            .xml = MakeParameterEntityExponentialXml(),
        },
        EntityExpansionTestCase{
            .test_name = "SequentialParameterEntityExpansionInDtd",
            .xml = MakeParameterEntitySequentialDtdXml(),
        },
        EntityExpansionTestCase{
            .test_name = "CustomEntityExceedingDefaultNestingDepth",
            .xml = "<!DOCTYPE r [<!ENTITY e \"" +
                   MakeNestedXml(kDefaultMaxDepth) + "\">]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "DeepCustomEntityPreventingStackOverflow",
            .xml = "<!DOCTYPE r [<!ENTITY e \"" +
                   MakeNestedXml(kDeepNestingDepth) + "\">]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "MultiLevelCustomEntityExceedingDefaultNestingDepth",
            .xml = MakeMultiLevelEntityNestedXml(),
        },
        EntityExpansionTestCase{
            .test_name = "BillionLaughsExponentialEntityExpansion",
            .xml = "<!DOCTYPE doc ["
                   "<!ENTITY ha \"Ha !\">"
                   "<!ENTITY ha2 \"&ha; &ha; &ha; &ha; &ha;\">"
                   "<!ENTITY ha3 \"&ha2; &ha2; &ha2; &ha2; &ha2;\">"
                   "<!ENTITY ha4 \"&ha3; &ha3; &ha3; &ha3; &ha3;\">"
                   "<!ENTITY ha5 \"&ha4; &ha4; &ha4; &ha4; &ha4;\">"
                   "<!ENTITY ha6 \"&ha5; &ha5; &ha5; &ha5; &ha5;\">"
                   "<!ENTITY ha7 \"&ha6; &ha6; &ha6; &ha6; &ha6;\">"
                   "<!ENTITY ha8 \"&ha7; &ha7; &ha7; &ha7; &ha7;\">"
                   "<!ENTITY ha9 \"&ha8; &ha8; &ha8; &ha8; &ha8;\">"
                   "<!ENTITY ha10 \"&ha9; &ha9; &ha9; &ha9; &ha9;\">"
                   "<!ENTITY ha11 \"&ha10; &ha10; &ha10; &ha10; &ha10;\">"
                   "<!ENTITY ha12 \"&ha11; &ha11; &ha11; &ha11; &ha11;\">"
                   "<!ENTITY ha13 \"&ha12; &ha12; &ha12; &ha12; &ha12;\">"
                   "<!ENTITY ha14 \"&ha13; &ha13; &ha13; &ha13; &ha13;\">"
                   "<!ENTITY ha15 \"&ha14; &ha14; &ha14; &ha14; &ha14;\">"
                   "]>"
                   "<ele>&ha15;</ele>",
        },
        EntityExpansionTestCase{
            .test_name = "ExponentialNestedTagsEntityExpansion",
            .xml = "<!DOCTYPE doc ["
                   "<!ENTITY a \"<a><a></a></a>\">"
                   "<!ENTITY a2 \"<a>&a;&a;</a>\">"
                   "<!ENTITY a3 \"<a>&a2;&a2;</a>\">"
                   "<!ENTITY a4 \"<a>&a3;&a3;</a>\">"
                   "<!ENTITY a5 \"<a>&a4;&a4;</a>\">"
                   "<!ENTITY a6 \"<a>&a5;&a5;</a>\">"
                   "<!ENTITY a7 \"<a>&a6;&a6;</a>\">"
                   "<!ENTITY a8 \"<a>&a7;&a7;</a>\">"
                   "<!ENTITY a9 \"<a>&a8;&a8;</a>\">"
                   "<!ENTITY a10 \"<a>&a9;&a9;</a>\">"
                   "<!ENTITY a11 \"<a>&a10;&a10;</a>\">"
                   "<!ENTITY a12 \"<a>&a11;&a11;</a>\">"
                   "<!ENTITY a13 \"<a>&a12;&a12;</a>\">"
                   "<!ENTITY a14 \"<a>&a13;&a13;</a>\">"
                   "<!ENTITY a15 \"<a>&a14;&a14;</a>\">"
                   "]>"
                   "<ele>&a15;</ele>",
        },
        EntityExpansionTestCase{
            .test_name = "Utf8BomEntity",
            .xml = "\xEF\xBB\xBF<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "Utf16LeBomEntity",
            .xml = EncodeUtf16LeWithBom(
                "<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>"),
        },
        EntityExpansionTestCase{
            .test_name = "Utf16BeBomEntity",
            .xml = EncodeUtf16BeWithBom(
                "<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>"),
        },
        EntityExpansionTestCase{
            .test_name = "Latin1WithNonUtf8PrologCommentEntity",
            .xml = "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>"
                   "<!-- caf\xE9 --><!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "DoctypeWithoutSpaceAfterKeyword",
            .xml = "<!DOCTYPEroot [<!ENTITY e \"x\">]><root>&e;</root>",
        },
        EntityExpansionTestCase{
            .test_name = "DoctypeRepeatedInternalSubsets",
            .xml = "<!DOCTYPE r [][<!ENTITY e \"x\">]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "DoctypeSystemLiteralWithBracketBeforeSubset",
            .xml = "<!DOCTYPE r SYSTEM \"a[b\" [<!ENTITY e \"x\">]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "DoctypeAttlistQuotedGtBeforeEntity",
            .xml = "<!DOCTYPE r [<!ATTLIST r a CDATA \">\"> <!ENTITY e \"x\">]>"
                   "<r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "DoctypeTabAfterEntityKeyword",
            .xml = "<!DOCTYPE r [<!ENTITY\te \"x\">]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "DoctypePiContainingGtBeforeEntity",
            .xml = "<!DOCTYPE r [ <?pi > ??> <!ENTITY e \"x\"> ]><r>&e;</r>",
        }),
    [](const TestParamInfo<EntityExpansionTestCase>& info) {
      return info.param.test_name;
    });

using XmlDocumentDoctypeBareQuoteTest = TestWithParam<EntityExpansionTestCase>;

TEST_P(XmlDocumentDoctypeBareQuoteTest, RejectsBareQuotesInInternalSubset) {
  const EntityExpansionTestCase& param = GetParam();
  EXPECT_THAT(
      XmlDocument::Parse(param.xml),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("Unexpected quote in DOCTYPE internal subset")));
}

INSTANTIATE_TEST_SUITE_P(
    DoctypeBareQuote, XmlDocumentDoctypeBareQuoteTest,
    Values(
        EntityExpansionTestCase{
            .test_name = "DoctypeQuotedBracketStringBeforeEntity",
            .xml = "<!DOCTYPE r [\"a]b\" <!ENTITY e \"x\">]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "DoctypeStringWithCommentMaskingQuoteBeforeEntity",
            .xml =
                "<!DOCTYPE r [ \"<!-- \" -->\" <!ENTITY e \"x\"> ]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "DoctypeStringWithCdataMaskingQuoteBeforeEntity",
            .xml = "<!DOCTYPE r [ \"<![CDATA[\" \"]]>\" <!ENTITY e \"x\"> ]>"
                   "<r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "DoctypeStringWithMarkupDeclQuoteBeforeEntity",
            .xml =
                "<!DOCTYPE r [ \"<!A '\"' >\" <!ENTITY e \"x\"> ]><r>&e;</r>",
        },
        EntityExpansionTestCase{
            .test_name = "DoctypeStringWithGtAndDoctypeRestoreBeforeEntity",
            .xml = "<!DOCTYPE r [ \">\" \"<!DOCTYPE\" <!ENTITY e \"x\"> ]>"
                   "<r>&e;</r>",
        }),
    [](const TestParamInfo<EntityExpansionTestCase>& info) {
      return info.param.test_name;
    });

TEST(XmlDocumentTest, ParseFragmentRejectsCustomEntitiesAndDoctypeBreakout) {
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  EXPECT_THAT(doc->ParseFragment("<child>&custom;</child>"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(doc->ParseFragment("<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(doc->ParseFragment(
                  "</__dummy_root__><!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>"
                  "<__dummy_root__>"),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(XmlDocumentTest, AllowsPredefinedEntitiesCharRefsAndEntityFreeDoctypes) {
  static constexpr absl::string_view kXml =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<!-- <!ENTITY comment_entity \"x\"> -->"
      "<?pi <!ENTITY pi_entity \"x\"> ?>"
      "<!DOCTYPE root SYSTEM \"http://example.com/a[ENTITY]\" ["
      "<!-- <!ENTITY dtd_comment \"x\"> -->"
      "<?pi <!ENTITY dtd_pi \"x\"> ?>"
      "<!ELEMENT root (#PCDATA)>"
      "<!ATTLIST root attr CDATA \"<!ENTITY attlist 'x'>]\">"
      "<!NOTATION n SYSTEM \"http://example.com/n\">"
      "]>"
      "<root attr=\"&lt;&gt;&amp;&apos;&quot;&#65;&#x42;\">"
      "&lt;&gt;&amp;&apos;&quot;&#65;&#x42;"
      "<![CDATA[<!ENTITY cdata \"x\">]]>"
      "</root>";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(kXml);
  ASSERT_THAT(doc, IsOk());
  EXPECT_THAT(doc->GetAttribute(doc->Root(), "attr"), IsOkAndHolds("<>&'\"AB"));
  EXPECT_THAT(doc->GetText(doc->Root()),
              IsOkAndHolds("<>&'\"AB<!ENTITY cdata \"x\">"));

  absl::StatusOr<std::vector<XmlNodeId>> frag_nodes =
      doc->ParseFragment("<p>&lt;&gt;&amp;&apos;&quot;&#65;&#x42;</p>");
  ASSERT_THAT(frag_nodes, IsOk());
  ASSERT_THAT(*frag_nodes, SizeIs(1));
  EXPECT_THAT(doc->GetText((*frag_nodes)[0]), IsOkAndHolds("<>&'\"AB"));

  absl::StatusOr<XmlDocument> html_doc =
      XmlDocument::Parse("<!DOCTYPE html><html/>");
  ASSERT_THAT(html_doc, IsOk());
  EXPECT_THAT(html_doc->GetName(html_doc->Root()), IsOkAndHolds("html"));
}

std::string MakeUtf16LeSiblingsXml(size_t count) {
  std::string ascii_xml = "<r>";
  for (size_t i = 0; i < count; ++i) {
    ascii_xml += "<b></b>";
  }
  ascii_xml += "</r>";
  return EncodeUtf16LeWithBom(ascii_xml);
}

struct EncodingTestCase {
  std::string test_name;
  std::string xml;
  size_t max_depth;
  std::optional<std::string> expected_text;
};

using XmlDocumentEncodingTest = TestWithParam<EncodingTestCase>;

TEST_P(XmlDocumentEncodingTest, SupportsEncodingsAndEnforcesNestingDepth) {
  const EncodingTestCase& param = GetParam();
  if (param.expected_text.has_value()) {
    absl::StatusOr<XmlDocument> doc =
        XmlDocument::Parse(param.xml, param.max_depth);
    ASSERT_THAT(doc, IsOk());
    EXPECT_THAT(doc->GetText(doc->Root()), IsOkAndHolds(*param.expected_text));
  } else {
    EXPECT_THAT(XmlDocument::Parse(param.xml, param.max_depth),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("exceeded maximum nesting depth")));
  }
}

INSTANTIATE_TEST_SUITE_P(
    Encodings, XmlDocumentEncodingTest,
    Values(
        EncodingTestCase{
            .test_name = "Utf8WithoutBomWithinLimit",
            .xml = "<root><child>caf\xC3\xA9</child></root>",
            .max_depth = 2,
            .expected_text = "caf\xC3\xA9",
        },
        EncodingTestCase{
            .test_name = "Utf8WithoutBomExceedingLimit",
            .xml = "<root><child>caf\xC3\xA9</child></root>",
            .max_depth = 1,
            .expected_text = std::nullopt,
        },
        EncodingTestCase{
            .test_name = "Utf8WithBomWithinLimit",
            .xml = "\xEF\xBB\xBF<root><child>caf\xC3\xA9</child></root>",
            .max_depth = 2,
            .expected_text = "caf\xC3\xA9",
        },
        EncodingTestCase{
            .test_name = "Utf8WithBomExceedingLimit",
            .xml = "\xEF\xBB\xBF<root><child>caf\xC3\xA9</child></root>",
            .max_depth = 1,
            .expected_text = std::nullopt,
        },
        EncodingTestCase{
            .test_name = "Utf16LeWithBomWithinLimit",
            .xml = EncodeUtf16LeWithBom("<root><child>hello</child></root>"),
            .max_depth = 2,
            .expected_text = "hello",
        },
        EncodingTestCase{
            .test_name = "Utf16LeWithBomExceedingLimit",
            .xml = EncodeUtf16LeWithBom("<root><child>hello</child></root>"),
            .max_depth = 1,
            .expected_text = std::nullopt,
        },
        EncodingTestCase{
            .test_name = "Utf16LeWithBom200SiblingsWithinLimit",
            .xml = MakeUtf16LeSiblingsXml(200),
            .max_depth = kDefaultMaxDepth,
            .expected_text = "",
        },
        EncodingTestCase{
            .test_name = "Utf16BeWithBomWithinLimit",
            .xml = EncodeUtf16BeWithBom("<root><child>hello</child></root>"),
            .max_depth = 2,
            .expected_text = "hello",
        },
        EncodingTestCase{
            .test_name = "Utf16BeWithBomExceedingLimit",
            .xml = EncodeUtf16BeWithBom("<root><child>hello</child></root>"),
            .max_depth = 1,
            .expected_text = std::nullopt,
        },
        EncodingTestCase{
            .test_name = "Latin1Iso88591WithinLimit",
            .xml = "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>"
                   "<root><child>caf\xE9</child></root>",
            .max_depth = 2,
            .expected_text = "caf\xC3\xA9",
        },
        EncodingTestCase{
            .test_name = "Latin1Iso88591ExceedingLimit",
            .xml = "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>"
                   "<root><child>caf\xE9</child></root>",
            .max_depth = 1,
            .expected_text = std::nullopt,
        },
        EncodingTestCase{
            .test_name = "Latin1Iso88591Deep100kExceedingLimit",
            .xml = "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><r>caf\xE9" +
                   MakeNestedXml(kDeepNestingDepth) + "</r>",
            .max_depth = kDefaultMaxDepth,
            .expected_text = std::nullopt,
        },
        EncodingTestCase{
            .test_name = "Latin1AliasWithinLimit",
            .xml = "<?xml version=\"1.0\" encoding=\"latin1\"?>"
                   "<root><child>caf\xE9</child></root>",
            .max_depth = 2,
            .expected_text = "caf\xC3\xA9",
        },
        EncodingTestCase{
            .test_name = "Latin1AliasExceedingLimit",
            .xml = "<?xml version=\"1.0\" encoding=\"latin1\"?>"
                   "<root><child>caf\xE9</child></root>",
            .max_depth = 1,
            .expected_text = std::nullopt,
        }),
    [](const TestParamInfo<EncodingTestCase>& info) {
      return info.param.test_name;
    });

std::string MakeUtf16BeSpoofedClosingTagXml(size_t depth) {
  std::string xml = "\xFE\xFF";
  for (size_t i = 0; i < depth; ++i) {
    // UTF-16BE for "<a>".
    xml.append("\000<\000a\000>", 6);
    // Raw UTF-8 bytes for "</a>" (0x3C, 0x2F, 0x61, 0x3E).
    // In UTF-16BE, these 4 bytes decode to two CJK characters (U+3C2F, U+613E)
    // as element text content, NOT a closing tag. A naive UTF-8 scanner would
    // see "</a>" and decrement depth after each "<a>".
    xml.append("</a>", 4);
  }
  for (size_t i = 0; i < depth; ++i) {
    // Real UTF-16BE closing tag "</a>".
    xml.append("\000<\000/\000a\000>", 8);
  }
  return xml;
}

std::string MakeUtf16LeSpoofedClosingTagXml(size_t depth) {
  std::string xml = "\xFF\xFE";
  for (size_t i = 0; i < depth; ++i) {
    // UTF-16LE for "<a>".
    xml.append("<\000a\000>\000", 6);
    // Raw UTF-8 bytes for "</a>" (0x3C, 0x2F, 0x61, 0x3E).
    // In UTF-16LE, these 4 bytes decode to U+2F3C and U+3E61 (character text).
    xml.append("</a>", 4);
  }
  for (size_t i = 0; i < depth; ++i) {
    // Real UTF-16LE closing tag "</a>".
    xml.append("<\000/\000a\000>\000", 8);
  }
  return xml;
}

std::string MakeUtf16LeCodeUnitSpoofedClosingTagXml(size_t depth) {
  std::string xml = "\xFF\xFE";
  // "<r>" followed by U+2F3C, U+7200, U+3E00 (bytes "</\0r\0>").
  xml.append("<\000r\000>\000</\000r\000>", 12);
  for (size_t i = 0; i < depth; ++i) {
    // "<a>" followed by U+2F3C, U+6100, U+3E00 (bytes "</\0a\0>").
    xml.append("<\000a\000>\000</\000a\000>", 12);
  }
  for (size_t i = 0; i < depth; ++i) {
    // "</a>" followed by U+2F3C, U+2F00, U+6100, U+3E00 (bytes "</\0/\0a\0>").
    xml.append("<\000/\000a\000>\000</\000/\000a\000>", 16);
  }
  xml.append("<\000/\000r\000>\000", 8);
  return xml;
}

struct Utf16ClosingTagSpoofingTestCase {
  std::string test_name;
  std::string xml;
  std::optional<size_t> max_depth;
  bool expect_ok;
};

using XmlDocumentUtf16ClosingTagSpoofingTest =
    TestWithParam<Utf16ClosingTagSpoofingTestCase>;

TEST_P(XmlDocumentUtf16ClosingTagSpoofingTest,
       CannotBypassNestingDepthLimitWithUtf8ClosingTagBytes) {
  const Utf16ClosingTagSpoofingTestCase& param = GetParam();
  absl::StatusOr<XmlDocument> result =
      param.max_depth.has_value()
          ? XmlDocument::Parse(param.xml, *param.max_depth)
          : XmlDocument::Parse(param.xml);
  if (param.expect_ok) {
    EXPECT_THAT(result, IsOk());
  } else {
    EXPECT_THAT(result, StatusIs(absl::StatusCode::kInvalidArgument,
                                 HasSubstr("exceeded maximum nesting depth")));
  }
}

INSTANTIATE_TEST_SUITE_P(
    Utf16ClosingTagSpoofing, XmlDocumentUtf16ClosingTagSpoofingTest,
    Values(
        Utf16ClosingTagSpoofingTestCase{
            .test_name = "Utf16BeSpoofedClosingTagsWithinCustomLimitSucceeds",
            .xml = MakeUtf16BeSpoofedClosingTagXml(3),
            .max_depth = 3,
            .expect_ok = true,
        },
        Utf16ClosingTagSpoofingTestCase{
            .test_name = "Utf16BeSpoofedClosingTagsAboveCustomLimitFails",
            .xml = MakeUtf16BeSpoofedClosingTagXml(3),
            .max_depth = 2,
            .expect_ok = false,
        },
        Utf16ClosingTagSpoofingTestCase{
            .test_name = "Utf16BeSpoofedClosingTagsAboveDefaultLimitFails",
            .xml = MakeUtf16BeSpoofedClosingTagXml(kDefaultMaxDepth + 1),
            .max_depth = std::nullopt,
            .expect_ok = false,
        },
        Utf16ClosingTagSpoofingTestCase{
            .test_name = "Utf16BeSpoofedClosingTags100kFails",
            .xml = MakeUtf16BeSpoofedClosingTagXml(kDeepNestingDepth),
            .max_depth = std::nullopt,
            .expect_ok = false,
        },
        Utf16ClosingTagSpoofingTestCase{
            .test_name = "Utf16LeSpoofedClosingTagsWithinCustomLimitSucceeds",
            .xml = MakeUtf16LeSpoofedClosingTagXml(3),
            .max_depth = 3,
            .expect_ok = true,
        },
        Utf16ClosingTagSpoofingTestCase{
            .test_name = "Utf16LeSpoofedClosingTagsAboveCustomLimitFails",
            .xml = MakeUtf16LeSpoofedClosingTagXml(3),
            .max_depth = 2,
            .expect_ok = false,
        },
        Utf16ClosingTagSpoofingTestCase{
            .test_name = "Utf16LeSpoofedClosingTagsAboveDefaultLimitFails",
            .xml = MakeUtf16LeSpoofedClosingTagXml(kDefaultMaxDepth + 1),
            .max_depth = std::nullopt,
            .expect_ok = false,
        },
        Utf16ClosingTagSpoofingTestCase{
            .test_name = "Utf16LeSpoofedClosingTags100kFails",
            .xml = MakeUtf16LeSpoofedClosingTagXml(kDeepNestingDepth),
            .max_depth = std::nullopt,
            .expect_ok = false,
        },
        Utf16ClosingTagSpoofingTestCase{
            .test_name = "Utf16LeCodeUnitSpoofedClosingTags100kFails",
            .xml = MakeUtf16LeCodeUnitSpoofedClosingTagXml(kDeepNestingDepth),
            .max_depth = std::nullopt,
            .expect_ok = false,
        }),
    [](const TestParamInfo<Utf16ClosingTagSpoofingTestCase>& info) {
      return info.param.test_name;
    });

struct DeepParserDifferentialTestCase {
  std::string test_name;
  std::string xml;
  bool expect_depth_exceeded_error;
};

using XmlDocumentDeepParserDifferentialTest =
    TestWithParam<DeepParserDifferentialTestCase>;

TEST_P(XmlDocumentDeepParserDifferentialTest,
       RejectsDeepNestingOrMalformedXmlWithoutStackOverflow) {
  const DeepParserDifferentialTestCase& param = GetParam();
  if (param.expect_depth_exceeded_error) {
    EXPECT_THAT(XmlDocument::Parse(param.xml),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("exceeded maximum nesting depth")));
  } else {
    EXPECT_THAT(XmlDocument::Parse(param.xml),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         Not(HasSubstr("exceeded maximum nesting depth"))));
  }
}

INSTANTIATE_TEST_SUITE_P(
    DeepParserDifferential, XmlDocumentDeepParserDifferentialTest,
    Values(
        DeepParserDifferentialTestCase{
            .test_name = "MalformedAfterDeepPrefix",
            .xml = MakeOpenNestedXml(kDeepNestingDepth) + "<<<garbage",
            .expect_depth_exceeded_error = true,
        },
        DeepParserDifferentialTestCase{
            .test_name = "MultipleRoots",
            .xml = "<r/>" + MakeNestedXml(kDeepNestingDepth),
            .expect_depth_exceeded_error = false,
        },
        DeepParserDifferentialTestCase{
            .test_name = "DoctypeQuotedBracket",
            .xml = "<!DOCTYPE root [<!ATTLIST root a CDATA \"]>\">]><root>" +
                   MakeNestedXml(kDeepNestingDepth) + "</root>",
            .expect_depth_exceeded_error = true,
        },
        DeepParserDifferentialTestCase{
            .test_name = "DoctypeCommentBracket",
            .xml = "<!DOCTYPE root [<!-- ] -->]><root>" +
                   MakeNestedXml(kDeepNestingDepth) + "</root>",
            .expect_depth_exceeded_error = true,
        },
        DeepParserDifferentialTestCase{
            .test_name = "EndTagWithSpace",
            .xml = "<root><x></x >" + MakeNestedXml(kDeepNestingDepth) +
                   "</root>",
            .expect_depth_exceeded_error = true,
        },
        DeepParserDifferentialTestCase{
            .test_name = "CdataWithClosingTags",
            .xml = "<root><![CDATA[</a></a></a>]]>" +
                   MakeNestedXml(kDeepNestingDepth) + "</root>",
            .expect_depth_exceeded_error = true,
        },
        DeepParserDifferentialTestCase{
            .test_name = "AttributeWithGreaterThan",
            .xml = "<root><x a=\"1>2\"/>" + MakeNestedXml(kDeepNestingDepth) +
                   "</root>",
            .expect_depth_exceeded_error = true,
        },
        DeepParserDifferentialTestCase{
            .test_name = "ProcessingInstructionWithClosingTags",
            .xml = "<root><?pi </a></a> ?>" + MakeNestedXml(kDeepNestingDepth) +
                   "</root>",
            .expect_depth_exceeded_error = true,
        },
        DeepParserDifferentialTestCase{
            .test_name = "CharRefClosingTag",
            .xml = "<root>&#60;/a&#62;" + MakeNestedXml(kDeepNestingDepth) +
                   "</root>",
            .expect_depth_exceeded_error = true,
        },
        DeepParserDifferentialTestCase{
            .test_name = "Utf16DeclaredWithoutBom",
            .xml = "<?xml version=\"1.0\" encoding=\"UTF-16\"?><r>" +
                   MakeNestedXml(kDeepNestingDepth) + "</r>",
            .expect_depth_exceeded_error = false,
        },
        DeepParserDifferentialTestCase{
            .test_name = "DoctypeWithoutName",
            .xml = "<!DOCTYPE><root>" + MakeNestedXml(kDeepNestingDepth) +
                   "</root>",
            .expect_depth_exceeded_error = false,
        },
        DeepParserDifferentialTestCase{
            .test_name = "CommentWithDoubleDash",
            .xml = "<root><!-- a -- b -->" + MakeNestedXml(kDeepNestingDepth) +
                   "</root>",
            .expect_depth_exceeded_error = false,
        },
        DeepParserDifferentialTestCase{
            .test_name = "UnknownEntityReference",
            .xml = "<root>&nbsp;" + MakeNestedXml(kDeepNestingDepth) +
                   "</root>",
            .expect_depth_exceeded_error = false,
        }),
    [](const TestParamInfo<DeepParserDifferentialTestCase>& info) {
      return info.param.test_name;
    });

struct InvalidQNameTestCase {
  std::string test_name;
  std::string xml;
  std::string expected_qname;
};

using XmlDocumentInvalidQNameTest = TestWithParam<InvalidQNameTestCase>;

TEST_P(XmlDocumentInvalidQNameTest, RejectsInvalidQNamesInParseAndFragment) {
  const InvalidQNameTestCase& param = GetParam();
  std::string expected_error =
      absl::StrCat("Qualified name is invalid: ", param.expected_qname);

  EXPECT_THAT(
      XmlDocument::Parse(param.xml),
      StatusIs(absl::StatusCode::kInvalidArgument, HasSubstr(expected_error)));

  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());
  EXPECT_THAT(
      doc->ParseFragment(param.xml),
      StatusIs(absl::StatusCode::kInvalidArgument, HasSubstr(expected_error)));
}

INSTANTIATE_TEST_SUITE_P(
    InvalidQNames, XmlDocumentInvalidQNameTest,
    Values(
        InvalidQNameTestCase{
            .test_name = "ElementLocalNameStartingWithDigit",
            .xml =
                "<w:root xmlns:w=\"http://ns\"><w:8right w:w=\"45\"/></w:root>",
            .expected_qname = "w:8right",
        },
        InvalidQNameTestCase{
            .test_name = "ElementLocalNameStartingWithHyphen",
            .xml = "<w:root xmlns:w=\"http://ns\"><w:-elem/></w:root>",
            .expected_qname = "w:-elem",
        },
        InvalidQNameTestCase{
            .test_name = "ElementLocalNameStartingWithDot",
            .xml = "<w:root xmlns:w=\"http://ns\"><w:.elem/></w:root>",
            .expected_qname = "w:.elem",
        },
        InvalidQNameTestCase{
            .test_name = "AttributeLocalNameStartingWithDigit",
            .xml = "<!--J--><a i=\"\" xml:9ii=\"\"/>",
            .expected_qname = "xml:9ii",
        },
        InvalidQNameTestCase{
            .test_name = "AttributeLocalNameStartingWithHyphen",
            .xml = "<a xmlns:w=\"http://ns\" w:-attr=\"val\"/>",
            .expected_qname = "w:-attr",
        },
        InvalidQNameTestCase{
            .test_name = "XmlnsPrefixStartingWithDigit",
            .xml = "<a xmlns:1=\"http://ns\"/>",
            .expected_qname = "xmlns:1",
        }),
    [](const TestParamInfo<InvalidQNameTestCase>& info) {
      return info.param.test_name;
    });

TEST(XmlDocumentTest, ParseRejectsTrailingInvalidUtf8AfterSelfClosingRoot) {
  EXPECT_THAT(XmlDocument::Parse("<c\t xml:id=\"ll\rDD\t6\"/>\225\001"),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(XmlDocumentTest, ParseAllowsNonNcnameXmlIdAndNormalizesWhitespace) {
  absl::StatusOr<XmlDocument> doc =
      XmlDocument::Parse("<c\t xml:id=\"ll\rDD\t6\"/>");
  ASSERT_THAT(doc, IsOk());
  XmlNodeId root_id = doc->Root();
  EXPECT_THAT(doc->GetName(root_id), IsOkAndHolds("c"));
  EXPECT_THAT(doc->GetAttributes(root_id),
              IsOkAndHolds(ElementsAre(Attribute{
                  .key = "id",
                  .prefix = "xml",
                  .namespace_uri = "http://www.w3.org/XML/1998/namespace",
                  .value = "ll DD 6",
              })));
  EXPECT_THAT(doc->FindAttributeByNameAndNamespace(
                  root_id, "id", "http://www.w3.org/XML/1998/namespace"),
              IsOkAndHolds(std::optional<std::string>("ll DD 6")));
}

TEST(XmlDocumentTest, CreateElementWithNamespace) {
  static constexpr absl::string_view kWmlNs =
      "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse(
      R"xml(<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:p/></w:document>)xml");
  ASSERT_THAT(doc, IsOk());

  XmlNodeId root = doc->Root();
  absl::StatusOr<XmlNodeId> para = doc->FindChildByName(root, "p");
  ASSERT_THAT(para, IsOk());
  ASSERT_TRUE(para->IsValid());

  // Prefixed namespaced element: inherits ancestor xmlns:w without redundant
  // namespace declarations on serialization.
  absl::StatusOr<XmlNodeId> text_elem =
      doc->CreateElement("t", Namespace{.uri = kWmlNs, .prefix = "w"});
  ASSERT_THAT(text_elem, IsOk());
  EXPECT_THAT(doc->GetName(*text_elem), IsOkAndHolds("t"));
  EXPECT_THAT(doc->GetPrefix(*text_elem), IsOkAndHolds("w"));
  EXPECT_THAT(doc->GetNamespace(*text_elem), IsOkAndHolds(kWmlNs));

  absl::StatusOr<XmlNodeId> text_node = doc->CreateTextNode("Hello");
  ASSERT_THAT(text_node, IsOk());
  ASSERT_THAT(doc->AddChild(*text_elem, *text_node), IsOk());
  ASSERT_THAT(doc->AddChild(*para, *text_elem), IsOk());

  EXPECT_THAT(
      doc->SerializeDocument(),
      IsOkAndHolds(
          R"xml(<?xml version="1.0" encoding="UTF-8"?><w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:p><w:t>Hello</w:t></w:p></w:document>)xml"));

  // Default-namespace element (non-empty URI, empty prefix).
  absl::StatusOr<XmlNodeId> default_ns_elem = doc->CreateElement(
      "item", Namespace{.uri = "http://example.com/default", .prefix = ""});
  ASSERT_THAT(default_ns_elem, IsOk());
  EXPECT_THAT(doc->GetName(*default_ns_elem), IsOkAndHolds("item"));
  EXPECT_THAT(doc->GetPrefix(*default_ns_elem), IsOkAndHolds(""));
  EXPECT_THAT(doc->GetNamespace(*default_ns_elem),
              IsOkAndHolds("http://example.com/default"));

  // Un-namespaced element via std::nullopt.
  absl::StatusOr<XmlNodeId> plain_elem =
      doc->CreateElement("plain", std::nullopt);
  ASSERT_THAT(plain_elem, IsOk());
  EXPECT_THAT(doc->GetName(*plain_elem), IsOkAndHolds("plain"));
  EXPECT_THAT(doc->GetPrefix(*plain_elem), IsOkAndHolds(""));
  EXPECT_THAT(doc->GetNamespace(*plain_elem), IsOkAndHolds(""));

  // Cloning preserves the element's namespace and prefix.
  absl::StatusOr<XmlNodeId> cloned = doc->CloneNode(*text_elem);
  ASSERT_THAT(cloned, IsOk());
  EXPECT_THAT(doc->GetName(*cloned), IsOkAndHolds("t"));
  EXPECT_THAT(doc->GetPrefix(*cloned), IsOkAndHolds("w"));
  EXPECT_THAT(doc->GetNamespace(*cloned), IsOkAndHolds(kWmlNs));
}

TEST(XmlDocumentTest, CreateElementWithNamespaceDefaultNsSerialization) {
  absl::StatusOr<XmlDocument> doc =
      XmlDocument::Parse(R"xml(<root xmlns="http://example.com/ns"/>)xml");
  ASSERT_THAT(doc, IsOk());

  absl::StatusOr<XmlNodeId> child = doc->CreateElement(
      "child", Namespace{.uri = "http://example.com/ns", .prefix = ""});
  ASSERT_THAT(child, IsOk());
  ASSERT_THAT(doc->AddChild(doc->Root(), *child), IsOk());

  EXPECT_THAT(
      doc->SerializeDocument(),
      IsOkAndHolds(
          R"xml(<?xml version="1.0" encoding="UTF-8"?><root xmlns="http://example.com/ns"><child /></root>)xml"));
}

TEST(XmlDocumentTest, CreateElementWithNamespaceErrors) {
  absl::StatusOr<XmlDocument> doc = XmlDocument::Parse("<root/>");
  ASSERT_THAT(doc, IsOk());

  // Empty namespace URI is rejected (with or without prefix).
  EXPECT_THAT(doc->CreateElement("elem", Namespace{.uri = "", .prefix = "w"}),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(doc->CreateElement("elem", Namespace{.uri = "", .prefix = ""}),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // Invalid UTF-8 in name, prefix, or URI is rejected.
  static constexpr absl::string_view kInvalidUtf8("\xFF\xFE", 2);
  EXPECT_THAT(
      doc->CreateElement(kInvalidUtf8, Namespace{.uri = "http://example.com/ns",
                                                 .prefix = "w"}),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      doc->CreateElement("elem", Namespace{.uri = "http://example.com/ns",
                                           .prefix = kInvalidUtf8}),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      doc->CreateElement("elem", Namespace{.uri = kInvalidUtf8, .prefix = "w"}),
      StatusIs(absl::StatusCode::kInvalidArgument));
}

}  // namespace
}  // namespace security::xml
