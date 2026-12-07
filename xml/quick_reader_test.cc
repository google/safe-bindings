#include "quick_reader.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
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
using ::absl_testing::StatusIs;
using ::testing::ElementsAre;
using ::testing::HasSubstr;

TEST(QuickReaderTest, CreateFromNonUtf8) {
  EXPECT_THAT(QuickReader::CreateBorrowing("\x80"),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickReaderTest, CreateFromInvalid) {
  absl::StatusOr<QuickReader> reader =
      QuickReader::CreateBorrowing("<valid utf8 invalid xml");
  ASSERT_THAT(reader, IsOk());
  EXPECT_THAT(reader->NextEvent(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickReaderTest, SmokeTest) {
  absl::StatusOr<QuickReader> reader =
      QuickReader::CreateBorrowing("<test b='c'>inner</test>");
  ASSERT_THAT(reader, IsOk());

  // <test>
  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  EXPECT_THAT(DescribeEvent(*event), HasSubstr("Start"));
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_FALSE(start.self_closing);
  EXPECT_EQ(start.name.QualifiedName(), "test");
  EXPECT_EQ(start.name.LocalName(), "test");
  EXPECT_TRUE(start.name.LocalNameValid());
  EXPECT_TRUE(start.name.PrefixValid());
  EXPECT_EQ(start.name.NamespacePrefix(), std::nullopt);
  EXPECT_THAT(start.name.ResolvedNamespace(),
              StatusIs(absl::StatusCode::kInvalidArgument));
  absl::StatusOr<std::optional<QuickReader::Attribute>> opt_attribute =
      start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  QuickReader::Attribute attribute = std::move(**opt_attribute);
  EXPECT_EQ(attribute.QualifiedName(), "b");
  EXPECT_EQ(attribute.LocalName(), "b");
  EXPECT_EQ(attribute.NamespacePrefix(), std::nullopt);
  EXPECT_THAT(attribute.ResolvedNamespace(),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(attribute.Value(), "c");
  opt_attribute = start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  EXPECT_FALSE(opt_attribute->has_value());

  // inner
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  EXPECT_THAT(DescribeEvent(*event), HasSubstr("Text"));
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*event));
  QuickReader::Text text = std::move(std::get<QuickReader::Text>(*event));
  EXPECT_EQ(text.data.Content(), "inner");

  // </test>
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  EXPECT_THAT(DescribeEvent(*event), HasSubstr("End"));
  ASSERT_TRUE(std::holds_alternative<QuickReader::End>(*event));
  QuickReader::End end = std::move(std::get<QuickReader::End>(*event));
  EXPECT_EQ(end.name.QualifiedName(), "test");
  EXPECT_EQ(end.name.LocalName(), "test");
  EXPECT_TRUE(end.name.LocalNameValid());
  EXPECT_TRUE(end.name.PrefixValid());
  EXPECT_EQ(end.name.NamespacePrefix(), std::nullopt);
  EXPECT_THAT(end.name.ResolvedNamespace(),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // EOF
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  EXPECT_THAT(DescribeEvent(*event), HasSubstr("Eof"));
  ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));

  // EOF is being signalled forever.
  for (int i = 0; i < 10; ++i) {
    event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
  }
}

TEST(QuickReaderTest, WhitespaceInAttributeValues) {
  absl::StatusOr<QuickReader> reader =
      QuickReader::CreateBorrowing("<a b='\tc\r \n\r\nd'/>");
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  absl::StatusOr<std::optional<QuickReader::Attribute>> opt_attribute =
      start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  QuickReader::Attribute attribute = std::move(**opt_attribute);
  EXPECT_EQ(attribute.Value(), " c    d");
  opt_attribute = start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  EXPECT_FALSE(opt_attribute->has_value());
}

TEST(QuickReaderTest, EntitiesInAttributeValues) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(
      "<test valid='&lt;+&#60;+&#x3c;' missingsemicolon='blah&lt' "
      "unsupported='&userdefined;' bom='\xEF\xBB\xBF&lt;&lt;'/>");
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));

  struct ExpectedAttribute {
    absl::string_view local_name;
    absl::string_view value;
  };
  for (const ExpectedAttribute& expected : {
           ExpectedAttribute{.local_name = "valid", .value = "<+<+<"},
           ExpectedAttribute{.local_name = "missingsemicolon",
                             .value = "blah&lt"},
           ExpectedAttribute{.local_name = "unsupported",
                             .value = "&userdefined;"},
           ExpectedAttribute{.local_name = "bom", .value = "\xEF\xBB\xBF<<"},
       }) {
    absl::StatusOr<std::optional<QuickReader::Attribute>> opt_attribute =
        start.attributes.NextAttribute();
    ASSERT_THAT(opt_attribute, IsOk());
    ASSERT_TRUE(opt_attribute->has_value());
    QuickReader::Attribute attribute = std::move(**opt_attribute);
    EXPECT_EQ(attribute.LocalName(), expected.local_name);
    EXPECT_EQ(attribute.Value(), expected.value);
  }

  absl::StatusOr<std::optional<QuickReader::Attribute>> opt_attribute =
      start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  EXPECT_FALSE(opt_attribute->has_value());
}

TEST(QuickReaderTest, TagNameInvalid) {
  static constexpr absl::string_view kXml = "<1foo:-bar><:-/></1foo:-bar>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kXml);
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), "-bar");
  EXPECT_FALSE(start.name.LocalNameValid());
  EXPECT_FALSE(start.name.PrefixValid());

  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), "-");
  EXPECT_FALSE(start.name.LocalNameValid());
  EXPECT_FALSE(start.name.PrefixValid());

  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::End>(*event));
  QuickReader::End end = std::move(std::get<QuickReader::End>(*event));
  EXPECT_EQ(end.name.LocalName(), "-bar");
  EXPECT_FALSE(end.name.LocalNameValid());
  EXPECT_FALSE(end.name.PrefixValid());
}

TEST(QuickReaderTest, AttributeNameInvalid) {
  static constexpr absl::string_view kXml = "<a 1foo='' -bar='' :-=''/>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kXml);
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), "a");
  EXPECT_TRUE(start.self_closing);

  // Attributes
  struct Expect {
    std::optional<absl::string_view> prefix;
    absl::string_view local;
  };
  for (const Expect& expect : {Expect{.local = "1foo"}, Expect{.local = "-bar"},
                               Expect{.prefix = "", .local = "-"}}) {
    absl::StatusOr<std::optional<QuickReader::Attribute>> opt_attribute =
        start.attributes.NextAttribute();
    ASSERT_THAT(opt_attribute, IsOk());
    ASSERT_TRUE(opt_attribute->has_value());
    QuickReader::Attribute attribute = std::move(**opt_attribute);
    EXPECT_EQ(attribute.LocalName(), expect.local);
    EXPECT_EQ(attribute.NamespacePrefix(), expect.prefix);
    EXPECT_FALSE(attribute.LocalNameValid());
    if (expect.prefix.has_value()) {
      EXPECT_FALSE(attribute.PrefixValid());
    } else {
      EXPECT_TRUE(attribute.PrefixValid());
    }
  }
}

TEST(QuickReaderTest, ResolveEmptyNamespace) {
  static constexpr absl::string_view kXml = "<a b='c'/>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kXml);
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_THAT(start.name.ResolvedNamespace(),
              StatusIs(absl::StatusCode::kInvalidArgument));

  absl::StatusOr<std::optional<QuickReader::Attribute>> opt_attribute =
      start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  QuickReader::Attribute attribute = std::move(**opt_attribute);
  EXPECT_THAT(attribute.ResolvedNamespace(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickReaderTest, Namespaces) {
  static constexpr absl::string_view kXml =
      "<some:test other:b='c' xmlns:some='http://some.org' "
      "xmlns:other='http://other.com' xmlns='example' "
      "xmlns:-='invalid'>inner</some:test>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kXml);
  ASSERT_THAT(reader, IsOk());

  // <some:test>
  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.QualifiedName(), "some:test");
  EXPECT_EQ(start.name.LocalName(), "test");
  EXPECT_EQ(start.name.NamespacePrefix(), "some");
  absl::StatusOr<absl::string_view> resolved_namespace =
      start.name.ResolvedNamespace();
  ASSERT_THAT(resolved_namespace, IsOk());
  EXPECT_EQ(*resolved_namespace, "http://some.org");

  // Attributes
  absl::StatusOr<std::optional<QuickReader::Attribute>> opt_attribute =
      start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  QuickReader::Attribute attribute = std::move(**opt_attribute);
  EXPECT_EQ(attribute.QualifiedName(), "other:b");
  EXPECT_EQ(attribute.LocalName(), "b");
  EXPECT_EQ(attribute.NamespacePrefix(), "other");
  resolved_namespace = attribute.ResolvedNamespace();
  ASSERT_THAT(resolved_namespace, IsOk());
  EXPECT_EQ(*resolved_namespace, "http://other.com");
  EXPECT_EQ(attribute.Value(), "c");

  opt_attribute = start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  attribute = std::move(**opt_attribute);
  // The `xmlns:-` attribute's local name is invalid, so it is not part of
  // namespace resolution and thus returned among the other attributes.
  EXPECT_EQ(attribute.QualifiedName(), "xmlns:-");

  opt_attribute = start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  EXPECT_FALSE(opt_attribute->has_value());

  // inner
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*event));
  QuickReader::Text text = std::move(std::get<QuickReader::Text>(*event));
  EXPECT_EQ(text.data.Content(), "inner");

  // </some:test>
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::End>(*event));
  QuickReader::End end = std::move(std::get<QuickReader::End>(*event));
  EXPECT_EQ(end.name.QualifiedName(), "some:test");
  EXPECT_EQ(end.name.LocalName(), "test");
  EXPECT_EQ(end.name.NamespacePrefix(), "some");
  resolved_namespace = end.name.ResolvedNamespace();
  ASSERT_THAT(resolved_namespace, IsOk());
  EXPECT_EQ(*resolved_namespace, "http://some.org");

  // EOF
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

TEST(QuickReaderTest, NamespacesOff) {
  static constexpr absl::string_view kXml =
      "<some:test other:b='c' xmlns:some='http://some.org' "
      "xmlns:other='http://other.com' xmlns='example' "
      "xmlns:-='invalid'>inner</some:test>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowingWithConfig(
      kXml, QuickReader::Config{.ignore_namespaces = true});
  ASSERT_THAT(reader, IsOk());

  // <some:test>
  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.QualifiedName(), "some:test");
  EXPECT_EQ(start.name.LocalName(), "test");
  EXPECT_EQ(start.name.NamespacePrefix(), "some");
  EXPECT_THAT(start.name.ResolvedNamespace(),
              StatusIs(absl::StatusCode::kFailedPrecondition));

  // Attributes
  absl::StatusOr<std::optional<QuickReader::Attribute>> opt_attribute =
      start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  QuickReader::Attribute attribute = std::move(**opt_attribute);
  EXPECT_EQ(attribute.QualifiedName(), "other:b");
  EXPECT_EQ(attribute.LocalName(), "b");
  EXPECT_EQ(attribute.NamespacePrefix(), "other");
  EXPECT_THAT(attribute.ResolvedNamespace(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_EQ(attribute.Value(), "c");
  EXPECT_TRUE(attribute.LocalNameValid());
  EXPECT_TRUE(attribute.PrefixValid());

  for (absl::string_view qualified_name :
       {"xmlns:some", "xmlns:other", "xmlns", "xmlns:-"}) {
    opt_attribute = start.attributes.NextAttribute();
    ASSERT_THAT(opt_attribute, IsOk());
    ASSERT_TRUE(opt_attribute->has_value());
    EXPECT_EQ((*opt_attribute)->QualifiedName(), qualified_name);
  }

  opt_attribute = start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  EXPECT_FALSE(opt_attribute->has_value());

  // inner
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*event));
  QuickReader::Text text = std::move(std::get<QuickReader::Text>(*event));
  EXPECT_EQ(text.data.Content(), "inner");

  // </some:test>
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::End>(*event));
  QuickReader::End end = std::move(std::get<QuickReader::End>(*event));
  EXPECT_EQ(end.name.QualifiedName(), "some:test");
  EXPECT_EQ(end.name.LocalName(), "test");
  EXPECT_EQ(end.name.NamespacePrefix(), "some");
  EXPECT_THAT(end.name.ResolvedNamespace(),
              StatusIs(absl::StatusCode::kFailedPrecondition));

  // EOF
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

using QuickReaderYieldXmlnsAttributesTest =
    testing::TestWithParam<QuickReader::Config>;

TEST_P(QuickReaderYieldXmlnsAttributesTest, YieldsXmlnsAttributes) {
  static constexpr absl::string_view kXml =
      "<some:test other:b='c' xmlns:some='http://some.org' "
      "xmlns:other='http://other.com' xmlns='example' "
      "xmlns:-='invalid'/>";
  const QuickReader::Config& config = GetParam();
  absl::StatusOr<QuickReader> reader =
      QuickReader::CreateBorrowingWithConfig(kXml, config);
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_TRUE(start.self_closing);
  EXPECT_EQ(start.name.QualifiedName(), "some:test");
  EXPECT_EQ(start.name.LocalName(), "test");
  EXPECT_EQ(start.name.NamespacePrefix(), "some");
  if (config.ignore_namespaces) {
    EXPECT_THAT(start.name.ResolvedNamespace(),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  } else {
    absl::StatusOr<absl::string_view> resolved_namespace =
        start.name.ResolvedNamespace();
    ASSERT_THAT(resolved_namespace, IsOk());
    EXPECT_EQ(*resolved_namespace, "http://some.org");
  }

  // Attributes:
  // 1) other:b='c'
  absl::StatusOr<std::optional<QuickReader::Attribute>> opt_attribute =
      start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  QuickReader::Attribute attribute = std::move(**opt_attribute);
  EXPECT_EQ(attribute.QualifiedName(), "other:b");
  EXPECT_EQ(attribute.LocalName(), "b");
  EXPECT_EQ(attribute.NamespacePrefix(), "other");
  if (config.ignore_namespaces) {
    EXPECT_THAT(attribute.ResolvedNamespace(),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  } else {
    absl::StatusOr<absl::string_view> resolved_namespace =
        attribute.ResolvedNamespace();
    ASSERT_THAT(resolved_namespace, IsOk());
    EXPECT_EQ(*resolved_namespace, "http://other.com");
  }
  EXPECT_EQ(attribute.Value(), "c");
  EXPECT_TRUE(attribute.LocalNameValid());
  EXPECT_TRUE(attribute.PrefixValid());

  // 2) xmlns:some='http://some.org'
  opt_attribute = start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  attribute = std::move(**opt_attribute);
  EXPECT_EQ(attribute.QualifiedName(), "xmlns:some");
  EXPECT_EQ(attribute.LocalName(), "some");
  EXPECT_EQ(attribute.NamespacePrefix(), "xmlns");
  EXPECT_EQ(attribute.Value(), "http://some.org");
  EXPECT_TRUE(attribute.LocalNameValid());
  EXPECT_TRUE(attribute.PrefixValid());

  // 3) xmlns:other='http://other.com'
  opt_attribute = start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  attribute = std::move(**opt_attribute);
  EXPECT_EQ(attribute.QualifiedName(), "xmlns:other");
  EXPECT_EQ(attribute.LocalName(), "other");
  EXPECT_EQ(attribute.NamespacePrefix(), "xmlns");
  EXPECT_EQ(attribute.Value(), "http://other.com");
  EXPECT_TRUE(attribute.LocalNameValid());
  EXPECT_TRUE(attribute.PrefixValid());

  // 4) xmlns='example'
  opt_attribute = start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  attribute = std::move(**opt_attribute);
  EXPECT_EQ(attribute.QualifiedName(), "xmlns");
  EXPECT_EQ(attribute.LocalName(), "xmlns");
  EXPECT_EQ(attribute.NamespacePrefix(), std::nullopt);
  EXPECT_EQ(attribute.Value(), "example");
  EXPECT_TRUE(attribute.LocalNameValid());
  EXPECT_TRUE(attribute.PrefixValid());

  // 5) xmlns:-='invalid'
  opt_attribute = start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());
  attribute = std::move(**opt_attribute);
  EXPECT_EQ(attribute.QualifiedName(), "xmlns:-");
  EXPECT_EQ(attribute.LocalName(), "-");
  EXPECT_EQ(attribute.NamespacePrefix(), "xmlns");
  EXPECT_EQ(attribute.Value(), "invalid");
  EXPECT_FALSE(attribute.LocalNameValid());
  EXPECT_TRUE(attribute.PrefixValid());

  // End of attributes
  opt_attribute = start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  EXPECT_FALSE(opt_attribute->has_value());

  // EOF
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

INSTANTIATE_TEST_SUITE_P(
    QuickReaderTest, QuickReaderYieldXmlnsAttributesTest,
    testing::Values(QuickReader::Config{.ignore_namespaces = false,
                                        .yield_xmlns_attributes = true},
                    QuickReader::Config{.ignore_namespaces = true,
                                        .yield_xmlns_attributes = true},
                    QuickReader::Config{.ignore_namespaces = true,
                                        .yield_xmlns_attributes = false}));

TEST(QuickReaderTest, InnerOuterXml) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(
      "<outer><middle><inner>X</inner></middle><empty/></outer>");
  ASSERT_THAT(reader, IsOk());

  // <outer>
  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), "outer");
  EXPECT_EQ(start.inner_xml.value_or("Expected value not set"),
            "<middle><inner>X</inner></middle><empty/>");
  EXPECT_EQ(start.outer_xml.value_or("Expected value not set"),
            "<outer><middle><inner>X</inner></middle><empty/></outer>");

  // <middle>
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), "middle");
  EXPECT_EQ(start.inner_xml.value_or("Expected value not set"),
            "<inner>X</inner>");
  EXPECT_EQ(start.outer_xml.value_or("Expected value not set"),
            "<middle><inner>X</inner></middle>");

  // <inner>
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), "inner");
  EXPECT_EQ(start.inner_xml.value_or("Expected value not set"), "X");
  EXPECT_EQ(start.outer_xml.value_or("Expected value not set"),
            "<inner>X</inner>");

  do {
    event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    ASSERT_FALSE(std::holds_alternative<QuickReader::Eof>(*event));
  } while (!std::holds_alternative<QuickReader::Start>(*event));

  // <empty/>
  QuickReader::Start empty = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_TRUE(empty.self_closing);
  EXPECT_EQ(empty.name.LocalName(), "empty");
  EXPECT_EQ(empty.inner_xml.value_or("Expected value not set"), "");
  EXPECT_EQ(empty.outer_xml.value_or("Expected value not set"), "<empty/>");
}

TEST(QuickReaderTest, SubstringsOff) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowingWithConfig(
      "<a/>", QuickReader::Config{.xml_substrings = false});
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start tag = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(tag.name.LocalName(), "a");
  EXPECT_EQ(tag.inner_xml, std::nullopt);
  EXPECT_EQ(tag.outer_xml, std::nullopt);

  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

TEST(QuickReaderTest, InnerOuterXmlInvalid) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing("<a>");
  ASSERT_THAT(reader, IsOk());

  EXPECT_THAT(reader->NextEvent(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickReaderTest, InnerOuterXmlWithUtf8Bom) {
  static constexpr absl::string_view kXml = "\xEF\xBB\xBF<a><b/></a>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kXml);
  ASSERT_THAT(reader, IsOk());

  // <a>
  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_FALSE(start.self_closing);
  EXPECT_EQ(start.name.LocalName(), "a");
  ASSERT_TRUE(start.inner_xml.has_value());
  ASSERT_TRUE(start.outer_xml.has_value());
  EXPECT_EQ(*start.inner_xml, "<b/>");
  EXPECT_EQ(*start.outer_xml, "<a><b/></a>");
  EXPECT_EQ(start.outer_xml->data() - kXml.data(), 3);
  EXPECT_EQ(reader->LastEventSpan().begin, 3);
  EXPECT_EQ(reader->LastEventSpan().end, 6);

  // <b/>
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_TRUE(start.self_closing);
  EXPECT_EQ(start.name.LocalName(), "b");
  ASSERT_TRUE(start.inner_xml.has_value());
  ASSERT_TRUE(start.outer_xml.has_value());
  EXPECT_EQ(*start.inner_xml, "");
  EXPECT_EQ(*start.outer_xml, "<b/>");
  EXPECT_EQ(start.outer_xml->data() - kXml.data(), 6);
  EXPECT_EQ(reader->LastEventSpan().begin, 6);
  EXPECT_EQ(reader->LastEventSpan().end, 10);
}

TEST(QuickReaderTest, InnerOuterXmlWithUtf8BomEmptyTag) {
  static constexpr absl::string_view kXml = "\xEF\xBB\xBF<a/>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kXml);
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_TRUE(start.self_closing);
  EXPECT_EQ(start.name.LocalName(), "a");
  ASSERT_TRUE(start.inner_xml.has_value());
  ASSERT_TRUE(start.outer_xml.has_value());
  EXPECT_EQ(*start.inner_xml, "");
  EXPECT_EQ(*start.outer_xml, "<a/>");
  EXPECT_EQ(start.outer_xml->data() - kXml.data(), 3);
  EXPECT_EQ(reader->LastEventSpan().begin, 3);
  EXPECT_EQ(reader->LastEventSpan().end, 7);
}

TEST(QuickReaderTest, InnerOuterXmlWithUtf8BomMultibyteUtf8) {
  static constexpr absl::string_view kXml = "\xEF\xBB\xBF<é attr='café'>Ω</é>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kXml);
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_FALSE(start.self_closing);
  EXPECT_EQ(start.name.LocalName(), "é");
  ASSERT_TRUE(start.inner_xml.has_value());
  ASSERT_TRUE(start.outer_xml.has_value());
  EXPECT_EQ(*start.inner_xml, "Ω");
  EXPECT_EQ(*start.outer_xml, "<é attr='café'>Ω</é>");
  EXPECT_EQ(start.outer_xml->data() - kXml.data(), 3);
  EXPECT_EQ(reader->LastEventSpan().begin, 3);
  EXPECT_EQ(reader->LastEventSpan().end, 20);
}

TEST(QuickReaderTest, InnerOuterXmlWithUtf8BomExpandEmptyAndIgnoreNamespaces) {
  static constexpr absl::string_view kXml = "\xEF\xBB\xBF<a/>";
  for (const QuickReader::Config& config : {
           QuickReader::Config{.expand_empty_elements = true},
           QuickReader::Config{.ignore_namespaces = true,
                               .expand_empty_elements = true},
       }) {
    absl::StatusOr<QuickReader> reader =
        QuickReader::CreateBorrowingWithConfig(kXml, config);
    ASSERT_THAT(reader, IsOk());

    absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
    QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
    EXPECT_FALSE(start.self_closing);
    EXPECT_EQ(start.name.LocalName(), "a");
    ASSERT_TRUE(start.inner_xml.has_value());
    ASSERT_TRUE(start.outer_xml.has_value());
    EXPECT_EQ(*start.inner_xml, "");
    EXPECT_EQ(*start.outer_xml, "<a/>");
    EXPECT_EQ(start.outer_xml->data() - kXml.data(), 3);
    EXPECT_EQ(reader->LastEventSpan().begin, 3);
    EXPECT_EQ(reader->LastEventSpan().end, 7);

    event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    ASSERT_TRUE(std::holds_alternative<QuickReader::End>(*event));
    EXPECT_EQ(std::get<QuickReader::End>(*event).name.LocalName(), "a");

    event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
  }
}

TEST(QuickReaderTest, Content) {
  static constexpr absl::string_view kXml =
      "<?xml version = '1.0' ?><a><![CDATA[ CDATA section ]]>text<?processing "
      "instruction >:-<~ ?><!-- comment -->&myentity;</a>";

  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kXml);
  ASSERT_THAT(reader, IsOk());

  // <?xml version = '1.0' ?>
  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Decl>(*event));
  QuickReader::Decl decl = std::move(std::get<QuickReader::Decl>(*event));
  EXPECT_EQ(decl.data.Content(), "xml version = '1.0' ");

  // <a>
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));

  // <![CDATA[ CDATA section ]]>
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::CData>(*event));
  QuickReader::CData cdata = std::move(std::get<QuickReader::CData>(*event));
  EXPECT_EQ(cdata.data.Content(), " CDATA section ");

  // text
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*event));
  QuickReader::Text text = std::move(std::get<QuickReader::Text>(*event));
  EXPECT_EQ(text.data.Content(), "text");

  // <?processing instruction >:-<~ ?>
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::PI>(*event));
  QuickReader::PI pi = std::move(std::get<QuickReader::PI>(*event));
  EXPECT_EQ(pi.data.Content(), "processing instruction >:-<~ ");

  // <!-- comment -->
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Comment>(*event));
  QuickReader::Comment comment =
      std::move(std::get<QuickReader::Comment>(*event));
  EXPECT_EQ(comment.data.Content(), " comment ");

  // &myentity;
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::GeneralRef>(*event));
  QuickReader::GeneralRef general_ref =
      std::move(std::get<QuickReader::GeneralRef>(*event));
  EXPECT_EQ(general_ref.data.Content(), "myentity");

  // </a>
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::End>(*event));

  // EOF
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

TEST(QuickReaderTest, UnclosedTag) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowingWithConfig(
      "<abcd>", QuickReader::Config{.xml_substrings = false});
  ASSERT_THAT(reader, IsOk());
  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), "abcd");
  // No error: The reader does not always verify the XML structure, just that
  // the tags are well-formed.
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

TEST(QuickReaderTest, MismatchedEndTag) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowingWithConfig(
      "<tag></other>", QuickReader::Config{.xml_substrings = false});
  ASSERT_THAT(reader, IsOk());
  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), "tag");
  EXPECT_THAT(reader->NextEvent(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickReaderTest, UnclosedTagSubstringsOn) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowingWithConfig(
      "<abcd>", QuickReader::Config{.xml_substrings = true});
  ASSERT_THAT(reader, IsOk());
  // Substrings are precomputed, which fails if the XML is invalid.
  EXPECT_THAT(reader->NextEvent(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickReaderTest, MismatchedEndTagSubstringsOn) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowingWithConfig(
      "<tag></other>", QuickReader::Config{.xml_substrings = true});
  ASSERT_THAT(reader, IsOk());
  // Substrings are precomputed, which fails if the XML is invalid.
  EXPECT_THAT(reader->NextEvent(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickReaderTest, LastEventSpan) {
  constexpr absl::string_view kXml = "<a x='1'>t&amp;<b/></a>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kXml);
  ASSERT_THAT(reader, IsOk());
  std::vector<absl::string_view> event_texts;
  std::vector<size_t> event_begins;
  while (true) {
    absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    const QuickReader::Span span = reader->LastEventSpan();
    event_texts.push_back(kXml.substr(span.begin, span.end - span.begin));
    event_begins.push_back(span.begin);
    if (std::holds_alternative<QuickReader::Eof>(*event)) break;
  }
  EXPECT_THAT(event_texts,
              ElementsAre("<a x='1'>", "t", "&amp;", "<b/>", "</a>", ""));
  EXPECT_THAT(event_begins, ElementsAre(0, 9, 10, 15, 19, 23));
}

TEST(QuickReaderTest, LastEventSpanCountsByteOrderMark) {
  absl::StatusOr<QuickReader> reader =
      QuickReader::CreateBorrowing("\xEF\xBB\xBF<a/>");
  ASSERT_THAT(reader, IsOk());
  EXPECT_EQ(reader->LastEventSpan().begin, 0);
  EXPECT_EQ(reader->LastEventSpan().end, 0);
  ASSERT_THAT(reader->NextEvent(), IsOk());
  EXPECT_EQ(reader->LastEventSpan().begin, 3);
  EXPECT_EQ(reader->LastEventSpan().end, 7);
}

TEST(QuickReaderTest, LastErrorPosition) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowingWithConfig(
      "<a>\n<b", QuickReader::Config{.xml_substrings = false});
  ASSERT_THAT(reader, IsOk());
  EXPECT_EQ(reader->LastErrorPosition(), 0);
  ASSERT_THAT(reader->NextEvent(), IsOk());  // <a>
  ASSERT_THAT(reader->NextEvent(), IsOk());  // \n
  EXPECT_THAT(reader->NextEvent(),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(reader->LastErrorPosition(), 4);  // The '<' of "<b".
}

TEST(QuickReaderTest, ExpandEmptyElements) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowingWithConfig(
      "<a/>", QuickReader::Config{.expand_empty_elements = true});
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start_tag =
      std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start_tag.name.LocalName(), "a");
  EXPECT_EQ(start_tag.inner_xml, "");
  EXPECT_EQ(start_tag.outer_xml, "<a/>");

  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::End>(*event));
  QuickReader::End end_tag = std::move(std::get<QuickReader::End>(*event));
  EXPECT_EQ(end_tag.name.LocalName(), "a");

  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

TEST(QuickReaderTest, ExpandEmptyElementsNamespacesOff) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowingWithConfig(
      "<a/>", QuickReader::Config{.ignore_namespaces = true,
                                  .expand_empty_elements = true});
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start_tag =
      std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start_tag.name.LocalName(), "a");
  EXPECT_EQ(start_tag.inner_xml, "");
  EXPECT_EQ(start_tag.outer_xml, "<a/>");

  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::End>(*event));
  QuickReader::End end_tag = std::move(std::get<QuickReader::End>(*event));
  EXPECT_EQ(end_tag.name.LocalName(), "a");

  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

struct EncodingTestParam {
  absl::string_view xml;
  std::optional<absl::string_view> encoding;
};

void PrintTo(const EncodingTestParam& param, std::ostream* os) {
  *os << "{xml=" << ::testing::PrintToString(param.xml)
      << ", encoding=" << ::testing::PrintToString(param.encoding) << "}";
}

using QuickReaderEncTest = ::testing::TestWithParam<EncodingTestParam>;

TEST_P(QuickReaderEncTest, ExtractEncodings) {
  const EncodingTestParam& param = GetParam();
  EXPECT_EQ(GetXmlEncoding(param.xml), param.encoding);
}

INSTANTIATE_TEST_SUITE_P(
    , QuickReaderEncTest,
    testing::Values(
        EncodingTestParam{
            .xml = "<?xml version=\"1.0\" "
                   "encoding=\"UTF-8\"?><data><item>Hello</item></data>",
            .encoding = "UTF-8",
        },
        EncodingTestParam{
            .xml = "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><doc/>",
            .encoding = "ISO-8859-1",
        },
        EncodingTestParam{
            .xml = "<?xml version=\"1.0\"?><root/>",
            .encoding = std::nullopt,
        },
        EncodingTestParam{
            .xml = "<my_document><content>Some text</content></my_document>",
            .encoding = std::nullopt,
        },
        EncodingTestParam{
            .xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><root",
            .encoding = "UTF-8",
        },
        EncodingTestParam{
            .xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"",
            .encoding = std::nullopt,
        },
        // Note: The string is not valid UTF-8, but the task is to extract the
        // encoding, not to validate the string.
        EncodingTestParam{
            .xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\xC0<root/>",
            .encoding = "UTF-8",
        }));

struct EntityExpansion {
  absl::string_view xml;
  absl::string_view expanded;
};

using QuickReaderEntityTest = ::testing::TestWithParam<EntityExpansion>;

TEST_P(QuickReaderEntityTest, ExpandEntities) {
  const EntityExpansion& param = GetParam();
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(param.xml);
  ASSERT_THAT(reader, IsOk());
  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::GeneralRef>(*event));
  QuickReader::GeneralRef& entity = std::get<QuickReader::GeneralRef>(*event);
  EXPECT_EQ(entity.expanded, param.expanded);
}

INSTANTIATE_TEST_SUITE_P(, QuickReaderEntityTest,
                         testing::Values(
                             EntityExpansion{
                                 .xml = "&lt;",
                                 .expanded = "<",
                             },
                             EntityExpansion{
                                 .xml = "&gt;",
                                 .expanded = ">",
                             },
                             EntityExpansion{
                                 .xml = "&quot;",
                                 .expanded = "\"",
                             },
                             EntityExpansion{
                                 .xml = "&apos;",
                                 .expanded = "'",
                             },
                             EntityExpansion{
                                 .xml = "&amp;",
                                 .expanded = "&",
                             },
                             EntityExpansion{
                                 .xml = "&#39;",
                                 .expanded = "'",
                             },
                             EntityExpansion{
                                 .xml = "&#x27;",
                                 .expanded = "'",
                             },
                             EntityExpansion{
                                 .xml = "&#x0027;",
                                 .expanded = "'",
                             },
                             EntityExpansion{
                                 .xml = "&#9;",
                                 .expanded = "\t",
                             },
                             EntityExpansion{
                                 .xml = "&#x9;",
                                 .expanded = "\t",
                             },
                             EntityExpansion{
                                 .xml = "&#10;",
                                 .expanded = "\n",
                             },
                             EntityExpansion{
                                 .xml = "&#xa;",
                                 .expanded = "\n",
                             },
                             EntityExpansion{
                                 .xml = "&#13;",
                                 .expanded = "\r",
                             },
                             EntityExpansion{
                                 .xml = "&#xd;",
                                 .expanded = "\r",
                             },
                             EntityExpansion{
                                 .xml = "&#x1f600;",
                                 .expanded = "😀",
                             },
                             EntityExpansion{
                                 .xml = "&unknown;",
                                 .expanded = "",
                             }));

using QuickReaderInvalidCharRefTest =
    ::testing::TestWithParam<absl::string_view>;

TEST_P(QuickReaderInvalidCharRefTest, RejectsInvalidAndIllegalCharRefs) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(GetParam());
  ASSERT_THAT(reader, IsOk());
  EXPECT_THAT(reader->NextEvent(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

INSTANTIATE_TEST_SUITE_P(, QuickReaderInvalidCharRefTest,
                         testing::Values("&#0;", "&#x0;", "&#1;", "&#x1F;",
                                         "&#xD800;", "&#xFFFE;", "&#xFFFF;",
                                         "&;", "&#;", "&#x;", "&#invalid;",
                                         "&#xinvalid;", "&#x110000;",
                                         "&#123456789123456789;",
                                         "&#x123456789123456789abcdef;"));

using QuickReaderInvalidAttrCharRefTest =
    ::testing::TestWithParam<absl::string_view>;

TEST_P(QuickReaderInvalidAttrCharRefTest,
       RejectsInvalidAndIllegalCharRefsInAttributes) {
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(GetParam());
  ASSERT_THAT(reader, IsOk());
  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_THAT(start.attributes.NextAttribute(),
              StatusIs(absl::StatusCode::kInternal));
}

INSTANTIATE_TEST_SUITE_P(
    , QuickReaderInvalidAttrCharRefTest,
    testing::Values("<a href=\"https://good.example/&#0;@evil.example\"/>",
                    "<a xmlns=\"&#0;\"/>",
                    "<p:a xmlns:p=\"https://good.example/&#0;@evil.example\"/>",
                    "<a x=\"&#x0;\"/>", "<a x=\"&#1;\"/>", "<a x=\"&#x1F;\"/>",
                    "<a x=\"&#xD800;\"/>", "<a x=\"&#xFFFE;\"/>",
                    "<a x=\"&#xFFFF;\"/>", "<a x=\"&#;\"/>", "<a x=\"&#x;\"/>",
                    "<a x=\"&;\"/>", "<a x=\"<\"/>",
                    "<yvy r='\xEF\xBB\xBF<<'/>\t"));

bool ParsesWithoutError(absl::string_view xml, QuickReader::Config config) {
  absl::StatusOr<QuickReader> reader =
      QuickReader::CreateBorrowingWithConfig(xml, config);
  if (!reader.ok()) {
    return false;
  }
  while (true) {
    absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
    if (!event.ok()) {
      return false;
    }
    if (std::holds_alternative<QuickReader::Eof>(*event)) {
      return true;
    }
    if (std::holds_alternative<QuickReader::Start>(*event)) {
      QuickReader::Start& start = std::get<QuickReader::Start>(*event);
      while (true) {
        absl::StatusOr<std::optional<QuickReader::Attribute>> attr =
            start.attributes.NextAttribute();
        if (!attr.ok()) {
          return false;
        }
        if (!attr->has_value()) {
          break;
        }
      }
    }
  }
}

TEST(QuickReaderTest, RejectsRawIllegalXmlChars) {
  static constexpr absl::string_view kInvalidInputs[] = {
      absl::string_view("<a x=\"1\0"
                        "2\"/>",
                        12),
      absl::string_view("<a x\0y=\"1\"/>", 12),
      absl::string_view("<p:a xmlns:p=\"http://good.example/\0"
                        "@evil.example\"/>",
                        51),
      absl::string_view("<a\0b/>", 6),
      absl::string_view("<a>t\0u</a>", 10),
      "<a>t\x01u</a>",
      absl::string_view("<a><![CDATA[t\0u]]></a>", 22),
      absl::string_view("<a><!--\0--></a>", 15),
      absl::string_view("<!DOCTYPE a [\0]><a/>", 20),
      absl::string_view("<?xml version=\"1.0\" \0?><a/>", 27),
      absl::string_view("<a><?pi \0?></a>", 15),
      "<a>\xef\xbf\xbe</a>",
      "<a>\xef\xbf\xbf</a>",
      absl::string_view("<a>&x\0y;</a>", 12),
      "<a>&x\x01y;</a>",
      "<a>&x\xef\xbf\xbey;</a>",
      "<a>&x\xef\xbf\xbfy;</a>",
      "<a>&\xef\xbf\xbe;</a>",
      "<a>&\xef\xbf\xbf;</a>",
      "<a>&\xed\xa0\x80;</a>",
  };
  static constexpr QuickReader::Config kConfigs[] = {
      QuickReader::Config{},
      QuickReader::Config{.ignore_namespaces = true,
                          .expand_empty_elements = true},
  };
  for (const QuickReader::Config& config : kConfigs) {
    for (absl::string_view xml : kInvalidInputs) {
      EXPECT_THAT(QuickReader::CreateBorrowingWithConfig(xml, config),
                  StatusIs(absl::StatusCode::kInvalidArgument));
    }
    EXPECT_FALSE(ParsesWithoutError("<a xmlns=\"&#0;\"/>", config));
  }
  for (absl::string_view xml : kInvalidInputs) {
    EXPECT_THAT(QuickReader::CreateBorrowing(xml),
                StatusIs(absl::StatusCode::kInvalidArgument));
  }
}

TEST(QuickReaderTest, LongTagNameRejected) {
  std::string long_tag(50001, 'a');
  std::string xml = absl::StrCat("<", long_tag, "/>");
  absl::StatusOr<QuickReader> reader =
      QuickReader::CreateOwning(std::move(xml));
  ASSERT_THAT(reader, IsOk());
  EXPECT_THAT(reader->NextEvent(),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickReaderTest, MovingReaderPreservesLiveEventAndAttributePointers) {
  static constexpr absl::string_view kXml =
      "<some:test other:b='c' xmlns:some='http://some.org' "
      "xmlns:other='http://other.com'>inner</some:test>";
  absl::StatusOr<QuickReader> reader_or = QuickReader::CreateBorrowing(kXml);
  ASSERT_THAT(reader_or, IsOk());
  QuickReader reader = *std::move(reader_or);
  absl::StatusOr<QuickReader::Event> event = reader.NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));

  // Move QuickReader while `start` (holding back-pointers in `Name` and
  // `Attributes`) is already live.
  QuickReader moved_reader = std::move(reader);
  absl::StatusOr<absl::string_view> tag_ns = start.name.ResolvedNamespace();
  ASSERT_THAT(tag_ns, IsOk());
  EXPECT_EQ(*tag_ns, "http://some.org");

  absl::StatusOr<std::optional<QuickReader::Attribute>> opt_attribute =
      start.attributes.NextAttribute();
  ASSERT_THAT(opt_attribute, IsOk());
  ASSERT_TRUE(opt_attribute->has_value());

  // Move QuickReader a second time while `opt_attribute` is live.
  QuickReader moved_again = std::move(moved_reader);
  absl::StatusOr<absl::string_view> attr_ns =
      (*opt_attribute)->ResolvedNamespace();
  ASSERT_THAT(attr_ns, IsOk());
  absl::string_view attr_val = (*opt_attribute)->Value();
  EXPECT_EQ(*attr_ns, "http://other.com");
  EXPECT_EQ(attr_val, "c");

  // Moving Attribute and Start transfers ownership of the heap-allocated
  // rs_std::Vec<uint8_t> caches without relocating their buffers.
  QuickReader::Attribute moved_attribute = std::move(**opt_attribute);
  QuickReader::Start moved_start = std::move(start);
  EXPECT_EQ(*tag_ns, "http://some.org");
  EXPECT_EQ(*attr_ns, "http://other.com");
  EXPECT_EQ(attr_val, "c");
  EXPECT_EQ(moved_attribute.Value(), "c");
  EXPECT_EQ(moved_start.name.LocalName(), "test");

  event = moved_again.NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*event));
  EXPECT_EQ(std::get<QuickReader::Text>(*event).data.Content(), "inner");
}

template <typename T>
concept CanContent = requires(T d) { std::forward<T>(d).Content(); };
template <typename T>
concept CanQualifiedName =
    requires(T x) { std::forward<T>(x).QualifiedName(); };
template <typename T>
concept CanLocalName = requires(T x) { std::forward<T>(x).LocalName(); };
template <typename T>
concept CanNamespacePrefix =
    requires(T x) { std::forward<T>(x).NamespacePrefix(); };
template <typename T>
concept CanResolvedNamespace =
    requires(T x) { std::forward<T>(x).ResolvedNamespace(); };
template <typename T>
concept CanValue = requires(T a) { std::forward<T>(a).Value(); };

static_assert(CanContent<QuickReader::Data&>);
static_assert(!CanContent<QuickReader::Data&&>);

static_assert(CanQualifiedName<QuickReader::Name&>);
static_assert(!CanQualifiedName<QuickReader::Name&&>);
static_assert(CanLocalName<QuickReader::Name&>);
static_assert(!CanLocalName<QuickReader::Name&&>);
static_assert(CanNamespacePrefix<QuickReader::Name&>);
static_assert(!CanNamespacePrefix<QuickReader::Name&&>);
static_assert(CanResolvedNamespace<QuickReader::Name&>);
static_assert(!CanResolvedNamespace<QuickReader::Name&&>);

static_assert(CanQualifiedName<QuickReader::Attribute&>);
static_assert(!CanQualifiedName<QuickReader::Attribute&&>);
static_assert(CanLocalName<QuickReader::Attribute&>);
static_assert(!CanLocalName<QuickReader::Attribute&&>);
static_assert(CanNamespacePrefix<QuickReader::Attribute&>);
static_assert(!CanNamespacePrefix<QuickReader::Attribute&&>);
static_assert(CanResolvedNamespace<QuickReader::Attribute&>);
static_assert(!CanResolvedNamespace<QuickReader::Attribute&&>);
static_assert(CanValue<QuickReader::Attribute&>);
static_assert(!CanValue<QuickReader::Attribute&&>);

static_assert(!std::is_copy_constructible_v<QuickReader>);
static_assert(!std::is_copy_assignable_v<QuickReader>);
static_assert(std::is_nothrow_move_constructible_v<QuickReader>);
static_assert(std::is_nothrow_move_assignable_v<QuickReader>);

std::string MakeTemporary(absl::string_view s) { return std::string(s); }

class UnannotatedQuickReaderWrapper {
 public:
  static absl::StatusOr<UnannotatedQuickReaderWrapper> Create(
      absl::string_view xml) {
    absl::StatusOr<QuickReader> reader =
        QuickReader::CreateOwning(std::string(xml));
    if (!reader.ok()) {
      return reader.status();
    }
    return UnannotatedQuickReaderWrapper(std::move(*reader));
  }

  QuickReader& reader() { return reader_; }

 private:
  explicit UnannotatedQuickReaderWrapper(QuickReader reader)
      : reader_(std::move(reader)) {}

  QuickReader reader_;
};

struct OwningXmlTestCase {
  std::string case_name;
  std::string xml;
  std::string other_xml;
  std::string expected_local_name;
  std::string expected_attr_local_name;
  std::string expected_attr_value;
  std::string expected_text;
  std::string expected_other_text;
  std::string expected_namespace;
};

using QuickReaderOwningTest = testing::TestWithParam<OwningXmlTestCase>;

TEST_P(QuickReaderOwningTest, CreateOwningFromTemporary) {
  const OwningXmlTestCase& test_case = GetParam();

  absl::StatusOr<QuickReader> from_temp =
      QuickReader::CreateOwning(MakeTemporary(test_case.xml));
  ASSERT_THAT(from_temp, IsOk());
  absl::StatusOr<QuickReader::Event> event = from_temp->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), test_case.expected_local_name);
  if (!test_case.expected_namespace.empty()) {
    absl::StatusOr<absl::string_view> ns = start.name.ResolvedNamespace();
    ASSERT_THAT(ns, IsOk());
    EXPECT_EQ(*ns, test_case.expected_namespace);
  }
  EXPECT_EQ(start.inner_xml, test_case.expected_text);
  EXPECT_EQ(start.outer_xml, test_case.xml);
  absl::StatusOr<std::optional<QuickReader::Attribute>> attr =
      start.attributes.NextAttribute();
  ASSERT_THAT(attr, IsOk());
  ASSERT_TRUE(attr->has_value());
  EXPECT_EQ((*attr)->LocalName(), test_case.expected_attr_local_name);
  EXPECT_EQ((*attr)->Value(), test_case.expected_attr_value);
  if (!test_case.expected_namespace.empty()) {
    absl::StatusOr<absl::string_view> attr_ns = (*attr)->ResolvedNamespace();
    ASSERT_THAT(attr_ns, IsOk());
    EXPECT_EQ(*attr_ns, test_case.expected_namespace);
  }

  event = from_temp->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*event));
  EXPECT_EQ(std::get<QuickReader::Text>(*event).data.Content(),
            test_case.expected_text);
  event = from_temp->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::End>(*event));
  EXPECT_EQ(std::get<QuickReader::End>(*event).name.LocalName(),
            test_case.expected_local_name);
  event = from_temp->NextEvent();
  ASSERT_THAT(event, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

TEST_P(QuickReaderOwningTest, CreateOwningMutateAndDestroyCallerString) {
  const OwningXmlTestCase& test_case = GetParam();

  std::optional<std::string> caller_buf = test_case.xml;
  absl::StatusOr<QuickReader> from_copied =
      QuickReader::CreateOwning(*caller_buf);
  ASSERT_THAT(from_copied, IsOk());
  caller_buf->assign(caller_buf->size(), '!');
  caller_buf.reset();

  absl::StatusOr<QuickReader::Event> event = from_copied->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  EXPECT_EQ(std::get<QuickReader::Start>(*event).outer_xml, test_case.xml);
  event = from_copied->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*event));
  EXPECT_EQ(std::get<QuickReader::Text>(*event).data.Content(),
            test_case.expected_text);
}

TEST_P(QuickReaderOwningTest, CreateOwningWithConfigFromTemporary) {
  const OwningXmlTestCase& test_case = GetParam();
  absl::StatusOr<QuickReader> reader = QuickReader::CreateOwningWithConfig(
      MakeTemporary(test_case.xml),
      QuickReader::Config{.xml_substrings = false, .ignore_namespaces = true});
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), test_case.expected_local_name);
  EXPECT_EQ(start.inner_xml, std::nullopt);
  EXPECT_EQ(start.outer_xml, std::nullopt);
  EXPECT_THAT(start.name.ResolvedNamespace(),
              StatusIs(absl::StatusCode::kFailedPrecondition));

  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*event));
  EXPECT_EQ(std::get<QuickReader::Text>(*event).data.Content(),
            test_case.expected_text);
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::End>(*event));
  event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

TEST_P(QuickReaderOwningTest, CreateOwningThroughUnannotatedWrapper) {
  const OwningXmlTestCase& test_case = GetParam();
  absl::StatusOr<UnannotatedQuickReaderWrapper> wrapper =
      UnannotatedQuickReaderWrapper::Create(MakeTemporary(test_case.xml));
  ASSERT_THAT(wrapper, IsOk());

  absl::StatusOr<QuickReader::Event> event = wrapper->reader().NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  EXPECT_EQ(start.name.LocalName(), test_case.expected_local_name);
  EXPECT_EQ(start.inner_xml, test_case.expected_text);
  EXPECT_EQ(start.outer_xml, test_case.xml);

  event = wrapper->reader().NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*event));
  EXPECT_EQ(std::get<QuickReader::Text>(*event).data.Content(),
            test_case.expected_text);
  event = wrapper->reader().NextEvent();
  ASSERT_THAT(event, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::End>(*event));
  event = wrapper->reader().NextEvent();
  ASSERT_THAT(event, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

TEST_P(QuickReaderOwningTest, MoveConstructPreservesBufferAndLiveAccessors) {
  const OwningXmlTestCase& test_case = GetParam();
  // Declare `moved` before `event`, `start`, and `attr` so the reader outlives
  // all derived events and attributes at scope exit.
  std::optional<QuickReader> moved;
  std::optional<QuickReader> source;
  {
    absl::StatusOr<QuickReader> initial_reader =
        QuickReader::CreateOwning(MakeTemporary(test_case.xml));
    ASSERT_THAT(initial_reader, IsOk());
    source.emplace(*std::move(initial_reader));
  }

  absl::StatusOr<QuickReader::Event> event = source->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  absl::StatusOr<std::optional<QuickReader::Attribute>> attr =
      start.attributes.NextAttribute();
  ASSERT_THAT(attr, IsOk());
  ASSERT_TRUE(attr->has_value());

  // Move out of `source` and immediately destroy `source` to prevent move
  // elision and verify the owned string buffer did not relocate.
  moved.emplace(std::move(*source));
  source.reset();

  EXPECT_EQ(start.name.LocalName(), test_case.expected_local_name);
  EXPECT_EQ(start.inner_xml, test_case.expected_text);
  EXPECT_EQ(start.outer_xml, test_case.xml);
  EXPECT_EQ((*attr)->LocalName(), test_case.expected_attr_local_name);
  EXPECT_EQ((*attr)->Value(), test_case.expected_attr_value);
  if (!test_case.expected_namespace.empty()) {
    absl::StatusOr<absl::string_view> ns = start.name.ResolvedNamespace();
    ASSERT_THAT(ns, IsOk());
    EXPECT_EQ(*ns, test_case.expected_namespace);
    absl::StatusOr<absl::string_view> attr_ns = (*attr)->ResolvedNamespace();
    ASSERT_THAT(attr_ns, IsOk());
    EXPECT_EQ(*attr_ns, test_case.expected_namespace);
  }

  event = moved->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*event));
  EXPECT_EQ(std::get<QuickReader::Text>(*event).data.Content(),
            test_case.expected_text);
  event = moved->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::End>(*event));
  EXPECT_EQ(std::get<QuickReader::End>(*event).name.LocalName(),
            test_case.expected_local_name);
  event = moved->NextEvent();
  ASSERT_THAT(event, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::Eof>(*event));
}

TEST_P(QuickReaderOwningTest, MoveAssignOwningToOwning) {
  const OwningXmlTestCase& test_case = GetParam();

  absl::StatusOr<QuickReader> dst_or =
      QuickReader::CreateOwning(MakeTemporary(test_case.xml));
  ASSERT_THAT(dst_or, IsOk());
  QuickReader dst = *std::move(dst_or);
  {
    absl::StatusOr<QuickReader::Event> dst_event = dst.NextEvent();
    ASSERT_THAT(dst_event, IsOk());
    ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*dst_event));
  }

  std::optional<QuickReader> src;
  {
    absl::StatusOr<QuickReader> initial_src =
        QuickReader::CreateOwning(MakeTemporary(test_case.other_xml));
    ASSERT_THAT(initial_src, IsOk());
    src.emplace(*std::move(initial_src));
  }
  absl::StatusOr<QuickReader::Event> src_event = src->NextEvent();
  ASSERT_THAT(src_event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*src_event));

  dst = std::move(*src);
  src.reset();
  EXPECT_EQ(std::get<QuickReader::Start>(*src_event).outer_xml,
            test_case.other_xml);

  absl::StatusOr<QuickReader::Event> next = dst.NextEvent();
  ASSERT_THAT(next, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*next));
  EXPECT_EQ(std::get<QuickReader::Text>(*next).data.Content(),
            test_case.expected_other_text);
  next = dst.NextEvent();
  ASSERT_THAT(next, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::End>(*next));
  next = dst.NextEvent();
  ASSERT_THAT(next, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::Eof>(*next));
}

TEST_P(QuickReaderOwningTest, MoveAssignBorrowingToOwning) {
  const OwningXmlTestCase& test_case = GetParam();

  const std::string borrowed = "<r k='v'>borrowed</r>";
  absl::StatusOr<QuickReader> dst_or =
      QuickReader::CreateOwning(MakeTemporary(test_case.xml));
  ASSERT_THAT(dst_or, IsOk());
  QuickReader dst = *std::move(dst_or);
  ASSERT_THAT(dst.NextEvent(), IsOk());

  std::optional<QuickReader> src;
  {
    absl::StatusOr<QuickReader> initial_src =
        QuickReader::CreateBorrowing(borrowed);
    ASSERT_THAT(initial_src, IsOk());
    src.emplace(*std::move(initial_src));
  }
  ASSERT_THAT(src->NextEvent(), IsOk());

  dst = std::move(*src);
  src.reset();

  absl::StatusOr<QuickReader::Event> next = dst.NextEvent();
  ASSERT_THAT(next, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*next));
  EXPECT_EQ(std::get<QuickReader::Text>(*next).data.Content(), "borrowed");
  next = dst.NextEvent();
  ASSERT_THAT(next, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::End>(*next));
  next = dst.NextEvent();
  ASSERT_THAT(next, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::Eof>(*next));
}

TEST_P(QuickReaderOwningTest, MoveAssignOwningToBorrowing) {
  const OwningXmlTestCase& test_case = GetParam();

  std::string borrowed = "<r k='v'>borrowed</r>";
  absl::StatusOr<QuickReader> dst_or = QuickReader::CreateBorrowing(borrowed);
  ASSERT_THAT(dst_or, IsOk());
  QuickReader dst = *std::move(dst_or);
  ASSERT_THAT(dst.NextEvent(), IsOk());

  std::optional<QuickReader> src;
  {
    absl::StatusOr<QuickReader> initial_src =
        QuickReader::CreateOwning(MakeTemporary(test_case.xml));
    ASSERT_THAT(initial_src, IsOk());
    src.emplace(*std::move(initial_src));
  }
  ASSERT_THAT(src->NextEvent(), IsOk());

  dst = std::move(*src);
  src.reset();
  borrowed.assign(borrowed.size(), '!');

  absl::StatusOr<QuickReader::Event> next = dst.NextEvent();
  ASSERT_THAT(next, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*next));
  EXPECT_EQ(std::get<QuickReader::Text>(*next).data.Content(),
            test_case.expected_text);
  next = dst.NextEvent();
  ASSERT_THAT(next, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::End>(*next));
  next = dst.NextEvent();
  ASSERT_THAT(next, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::Eof>(*next));
}

TEST_P(QuickReaderOwningTest, SelfMoveAssign) {
  const OwningXmlTestCase& test_case = GetParam();

  absl::StatusOr<QuickReader> reader_or =
      QuickReader::CreateOwning(MakeTemporary(test_case.xml));
  ASSERT_THAT(reader_or, IsOk());
  QuickReader reader = *std::move(reader_or);
  absl::StatusOr<QuickReader::Event> first = reader.NextEvent();
  ASSERT_THAT(first, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*first));

  // Indirected through a reference to avoid -Wself-move.
  QuickReader& self_ref = reader;
  reader = std::move(self_ref);

  absl::StatusOr<QuickReader::Event> next = reader.NextEvent();
  ASSERT_THAT(next, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Text>(*next));
  EXPECT_EQ(std::get<QuickReader::Text>(*next).data.Content(),
            test_case.expected_text);
  next = reader.NextEvent();
  ASSERT_THAT(next, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::End>(*next));
  next = reader.NextEvent();
  ASSERT_THAT(next, IsOk());
  EXPECT_TRUE(std::holds_alternative<QuickReader::Eof>(*next));
}

INSTANTIATE_TEST_SUITE_P(
    , QuickReaderOwningTest,
    testing::Values(
        OwningXmlTestCase{
            .case_name = "ShortSso",
            // 14 bytes (<= 15 bytes so it fits in SSO on standard libraries).
            .xml = "<a b='c'>d</a>",
            .other_xml = "<x y='z'>w</x>",
            .expected_local_name = "a",
            .expected_attr_local_name = "b",
            .expected_attr_value = "c",
            .expected_text = "d",
            .expected_other_text = "w",
            .expected_namespace = "",
        },
        OwningXmlTestCase{
            .case_name = "LongHeap",
            .xml = absl::StrCat(
                "<p:tag xmlns:p='https://example.com/ns' p:attr='val'>",
                std::string(120, 'x'), "</p:tag>"),
            .other_xml = absl::StrCat("<other k='v'>", std::string(120, 'y'),
                                      "</other>"),
            .expected_local_name = "tag",
            .expected_attr_local_name = "attr",
            .expected_attr_value = "val",
            .expected_text = std::string(120, 'x'),
            .expected_other_text = std::string(120, 'y'),
            .expected_namespace = "https://example.com/ns",
        }),
    [](const testing::TestParamInfo<OwningXmlTestCase>& info) {
      return info.param.case_name;
    });

TEST(QuickReaderTest, CreateBorrowingPreservesZeroCopyIdentity) {
  const std::string xml = "<root attr='val'><child>body</child></root>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(xml);
  ASSERT_THAT(reader, IsOk());

  absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
  ASSERT_THAT(event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*event));
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*event));
  ASSERT_TRUE(start.outer_xml.has_value());
  ASSERT_TRUE(start.inner_xml.has_value());
  EXPECT_EQ(*start.outer_xml, xml);
  EXPECT_EQ(*start.inner_xml, "<child>body</child>");
  EXPECT_EQ(start.outer_xml->data(), xml.data());
  EXPECT_GE(start.inner_xml->data(), xml.data());
  EXPECT_LE(start.inner_xml->data() + start.inner_xml->size(),
            xml.data() + xml.size());

  absl::StatusOr<QuickReader> configured =
      QuickReader::CreateBorrowingWithConfig(
          xml, QuickReader::Config{.xml_substrings = false});
  ASSERT_THAT(configured, IsOk());
  absl::StatusOr<QuickReader::Event> configured_event = configured->NextEvent();
  ASSERT_THAT(configured_event, IsOk());
  ASSERT_TRUE(std::holds_alternative<QuickReader::Start>(*configured_event));
  QuickReader::Start configured_start =
      std::move(std::get<QuickReader::Start>(*configured_event));
  EXPECT_EQ(configured_start.name.LocalName(), "root");
  EXPECT_EQ(configured_start.inner_xml, std::nullopt);
  EXPECT_EQ(configured_start.outer_xml, std::nullopt);
}

TEST(QuickReaderTest, CreateOwningRejectsInvalidUtf8AndIllegalChars) {
  EXPECT_THAT(QuickReader::CreateOwning("\x80"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(QuickReader::CreateOwningWithConfig(
                  "\x80", QuickReader::Config{.xml_substrings = false}),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(QuickReader::CreateOwning(std::string("<a\0b/>", 6)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      QuickReader::CreateOwningWithConfig(
          "<a>\x01</a>", QuickReader::Config{.ignore_namespaces = true}),
      StatusIs(absl::StatusCode::kInvalidArgument));
}

template <typename T>
constexpr bool kIsMoveOnlyNothrow =
    !std::is_copy_constructible_v<T> && !std::is_copy_assignable_v<T> &&
    std::is_nothrow_move_constructible_v<T> &&
    std::is_nothrow_move_assignable_v<T>;

static_assert(kIsMoveOnlyNothrow<QuickReader>);
static_assert(kIsMoveOnlyNothrow<QuickReader::Data>);
static_assert(kIsMoveOnlyNothrow<QuickReader::Name>);
static_assert(kIsMoveOnlyNothrow<QuickReader::Attribute>);
static_assert(kIsMoveOnlyNothrow<QuickReader::Attributes>);
static_assert(kIsMoveOnlyNothrow<QuickReader::Start>);
static_assert(kIsMoveOnlyNothrow<QuickReader::End>);
static_assert(kIsMoveOnlyNothrow<QuickReader::Text>);
static_assert(kIsMoveOnlyNothrow<QuickReader::CData>);
static_assert(kIsMoveOnlyNothrow<QuickReader::Comment>);
static_assert(kIsMoveOnlyNothrow<QuickReader::Decl>);
static_assert(kIsMoveOnlyNothrow<QuickReader::PI>);
static_assert(kIsMoveOnlyNothrow<QuickReader::DocType>);
static_assert(kIsMoveOnlyNothrow<QuickReader::GeneralRef>);

template <typename T>
concept CanCallLvalueNextEvent = requires(T& t) { t.NextEvent(); };
template <typename T>
concept CanCallRvalueNextEvent = requires(T t) { std::move(t).NextEvent(); };
template <typename T>
concept CanCallLvalueNextAttribute = requires(T& t) { t.NextAttribute(); };
template <typename T>
concept CanCallRvalueNextAttribute =
    requires(T t) { std::move(t).NextAttribute(); };

static_assert(CanCallLvalueNextEvent<QuickReader>);
static_assert(!CanCallRvalueNextEvent<QuickReader>);
static_assert(CanCallLvalueNextAttribute<QuickReader::Attributes>);
static_assert(!CanCallRvalueNextAttribute<QuickReader::Attributes>);
// Verifies that move-assigning into an engaged handle immediately releases the
// destination's prior Rust state rather than swapping it into the moved-from
// source (which could outlive the destination's owning QuickReader).
TEST(QuickReaderTest,
     EngagedMoveAssignmentReleasesDestinationBorrowsBeforeSourceDestruction) {
  absl::StatusOr<QuickReader> outer_reader_or =
      QuickReader::CreateOwning("<outer k='v'>outer_body&gt;</outer>");
  ASSERT_THAT(outer_reader_or, IsOk());
  QuickReader outer_reader = *std::move(outer_reader_or);
  absl::StatusOr<QuickReader::Event> outer_ev = outer_reader.NextEvent();
  ASSERT_THAT(outer_ev, IsOk());
  auto outer_start = std::move(std::get<QuickReader::Start>(*outer_ev));
  absl::StatusOr<std::optional<QuickReader::Attribute>> outer_attr =
      outer_start.attributes.NextAttribute();
  ASSERT_THAT(outer_attr, IsOk());
  ASSERT_TRUE(outer_attr->has_value());
  absl::StatusOr<QuickReader::Event> outer_text_ev = outer_reader.NextEvent();
  ASSERT_THAT(outer_text_ev, IsOk());
  auto outer_text = std::move(std::get<QuickReader::Text>(*outer_text_ev));
  absl::StatusOr<QuickReader::Event> outer_ref_ev = outer_reader.NextEvent();
  ASSERT_THAT(outer_ref_ev, IsOk());
  auto outer_ref = std::move(std::get<QuickReader::GeneralRef>(*outer_ref_ev));

  {
    absl::StatusOr<QuickReader> inner_reader_or =
        QuickReader::CreateOwning("<inner a='1' b='2'>inner_body&lt;</inner>");
    ASSERT_THAT(inner_reader_or, IsOk());
    QuickReader inner_reader = *std::move(inner_reader_or);
    absl::StatusOr<QuickReader::Event> inner_ev = inner_reader.NextEvent();
    ASSERT_THAT(inner_ev, IsOk());
    auto inner_start = std::move(std::get<QuickReader::Start>(*inner_ev));
    absl::StatusOr<std::optional<QuickReader::Attribute>> inner_attr =
        inner_start.attributes.NextAttribute();
    ASSERT_THAT(inner_attr, IsOk());
    ASSERT_TRUE(inner_attr->has_value());
    EXPECT_EQ(inner_start.name.LocalName(), "inner");
    EXPECT_EQ((*inner_attr)->Value(), "1");
    absl::StatusOr<QuickReader::Event> inner_text_ev = inner_reader.NextEvent();
    ASSERT_THAT(inner_text_ev, IsOk());
    auto inner_text = std::move(std::get<QuickReader::Text>(*inner_text_ev));
    EXPECT_EQ(inner_text.data.Content(), "inner_body");
    absl::StatusOr<QuickReader::Event> inner_ref_ev = inner_reader.NextEvent();
    ASSERT_THAT(inner_ref_ev, IsOk());
    auto inner_ref =
        std::move(std::get<QuickReader::GeneralRef>(*inner_ref_ev));
    EXPECT_EQ(inner_ref.expanded, "<");

    // Overwrite inner handles with outer handles before `inner_reader` dies;
    // `outer_*` moved-from shells stay alive outside this scope.
    inner_start = std::move(outer_start);
    **inner_attr = std::move(**outer_attr);
    inner_text = std::move(outer_text);
    inner_ref = std::move(outer_ref);

    EXPECT_EQ(inner_start.name.LocalName(), "outer");
    EXPECT_EQ((*inner_attr)->Value(), "v");
    EXPECT_EQ(inner_text.data.Content(), "outer_body");
    EXPECT_EQ(inner_ref.data.Content(), "gt");
    EXPECT_EQ(inner_ref.expanded, ">");

    // Deterministically verify that moved-from shells were reset rather than
    // receiving `<inner>`'s prior borrows (including the unconsumed `b='2'`
    // attribute) via `crubit::MemSwap`.
    // NOLINTNEXTLINE(bugprone-use-after-move)
    EXPECT_TRUE(outer_start.name.LocalName().empty());
    EXPECT_THAT(outer_start.name.ResolvedNamespace(),
                StatusIs(absl::StatusCode::kFailedPrecondition));
    EXPECT_EQ(outer_start.inner_xml, std::nullopt);
    EXPECT_EQ(outer_start.outer_xml, std::nullopt);
    EXPECT_THAT(outer_start.attributes.NextAttribute(),
                StatusIs(absl::StatusCode::kInternal));
    EXPECT_TRUE((*outer_attr)->Value().empty());
    EXPECT_THAT((*outer_attr)->ResolvedNamespace(),
                StatusIs(absl::StatusCode::kFailedPrecondition));
    // NOLINTNEXTLINE(bugprone-use-after-move)
    EXPECT_TRUE(outer_text.data.Content().empty());
    // NOLINTNEXTLINE(bugprone-use-after-move)
    EXPECT_TRUE(outer_ref.data.Content().empty());
    EXPECT_TRUE(outer_ref.expanded.empty());
  }
}

TEST(QuickReaderTest, SelfMoveAssignmentPreservesHandlesAndReader) {
  // >32-byte XML ensures non-SSO heap allocation under CreateOwning.
  absl::StatusOr<QuickReader> reader_or = QuickReader::CreateOwning(
      "<p:root xmlns:p='https://example.com/ns' p:attr='value'>"
      "body_text&#x1F600;</p:root>");
  ASSERT_THAT(reader_or, IsOk());
  QuickReader reader = *std::move(reader_or);
  QuickReader& reader_self = reader;
  reader = std::move(reader_self);

  absl::StatusOr<QuickReader::Event> ev1 = reader.NextEvent();
  ASSERT_THAT(ev1, IsOk());
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*ev1));
  QuickReader::Start& start_self = start;
  start = std::move(start_self);

  QuickReader::Name& name_self = start.name;
  start.name = std::move(name_self);
  EXPECT_EQ(start.name.QualifiedName(), "p:root");
  EXPECT_EQ(start.name.LocalName(), "root");
  EXPECT_EQ(start.name.NamespacePrefix(), "p");
  absl::StatusOr<absl::string_view> root_ns = start.name.ResolvedNamespace();
  ASSERT_THAT(root_ns, IsOk());
  EXPECT_EQ(*root_ns, "https://example.com/ns");
  ASSERT_TRUE(start.inner_xml.has_value());
  EXPECT_EQ(*start.inner_xml, "body_text&#x1F600;");

  QuickReader::Attributes& attrs_self = start.attributes;
  start.attributes = std::move(attrs_self);
  absl::StatusOr<std::optional<QuickReader::Attribute>> attr_or =
      start.attributes.NextAttribute();
  ASSERT_THAT(attr_or, IsOk());
  ASSERT_TRUE(attr_or->has_value());
  QuickReader::Attribute& attr_self = **attr_or;
  **attr_or = std::move(attr_self);
  EXPECT_EQ((*attr_or)->QualifiedName(), "p:attr");
  EXPECT_EQ((*attr_or)->LocalName(), "attr");
  EXPECT_EQ((*attr_or)->NamespacePrefix(), "p");
  EXPECT_EQ((*attr_or)->Value(), "value");
  absl::StatusOr<absl::string_view> attr_ns = (*attr_or)->ResolvedNamespace();
  ASSERT_THAT(attr_ns, IsOk());
  EXPECT_EQ(*attr_ns, "https://example.com/ns");

  absl::StatusOr<QuickReader::Event> ev2 = reader.NextEvent();
  ASSERT_THAT(ev2, IsOk());
  QuickReader::Text text = std::move(std::get<QuickReader::Text>(*ev2));
  QuickReader::Data& data_self = text.data;
  text.data = std::move(data_self);
  QuickReader::Text& text_self = text;
  text = std::move(text_self);
  EXPECT_EQ(text.data.Content(), "body_text");
  QuickReader::Data& data_self_again = text.data;
  text.data = std::move(data_self_again);
  EXPECT_EQ(text.data.Content(), "body_text");

  absl::StatusOr<QuickReader::Event> ev3 = reader.NextEvent();
  ASSERT_THAT(ev3, IsOk());
  QuickReader::GeneralRef gen_ref =
      std::move(std::get<QuickReader::GeneralRef>(*ev3));
  QuickReader::GeneralRef& gen_ref_self = gen_ref;
  gen_ref = std::move(gen_ref_self);
  EXPECT_EQ(gen_ref.data.Content(), "#x1F600");
  EXPECT_EQ(gen_ref.expanded, "\xF0\x9F\x98\x80");

  absl::StatusOr<QuickReader::Event> ev4 = reader.NextEvent();
  ASSERT_THAT(ev4, IsOk());
  QuickReader::End end = std::move(std::get<QuickReader::End>(*ev4));
  QuickReader::End& end_self = end;
  end = std::move(end_self);
  EXPECT_EQ(end.name.QualifiedName(), "p:root");
}

TEST(QuickReaderTest, AttributeEmptyViewsAndMalformedColonNames) {
  absl::StatusOr<QuickReader> reader_or =
      QuickReader::CreateOwning("<root :a='' b:='' :='' p:k='v'/>");
  ASSERT_THAT(reader_or, IsOk());
  QuickReader reader = *std::move(reader_or);
  absl::StatusOr<QuickReader::Event> ev = reader.NextEvent();
  ASSERT_THAT(ev, IsOk());
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*ev));

  // :a -> empty prefix (invalid), local "a" (valid), empty value.
  absl::StatusOr<std::optional<QuickReader::Attribute>> a1 =
      start.attributes.NextAttribute();
  ASSERT_THAT(a1, IsOk());
  ASSERT_TRUE(a1->has_value());
  EXPECT_EQ((*a1)->QualifiedName(), ":a");
  EXPECT_EQ((*a1)->LocalName(), "a");
  ASSERT_TRUE((*a1)->NamespacePrefix().has_value());
  EXPECT_EQ(*(*a1)->NamespacePrefix(), "");
  EXPECT_EQ((*a1)->Value(), "");
  EXPECT_TRUE((*a1)->LocalNameValid());
  EXPECT_FALSE((*a1)->PrefixValid());

  // b: -> prefix "b" (valid), empty local name (invalid).
  absl::StatusOr<std::optional<QuickReader::Attribute>> a2 =
      start.attributes.NextAttribute();
  ASSERT_THAT(a2, IsOk());
  ASSERT_TRUE(a2->has_value());
  EXPECT_EQ((*a2)->LocalName(), "");
  EXPECT_EQ((*a2)->NamespacePrefix(), "b");
  EXPECT_FALSE((*a2)->LocalNameValid());
  EXPECT_TRUE((*a2)->PrefixValid());

  // : -> empty prefix (invalid), empty local name (invalid).
  absl::StatusOr<std::optional<QuickReader::Attribute>> a3 =
      start.attributes.NextAttribute();
  ASSERT_THAT(a3, IsOk());
  ASSERT_TRUE(a3->has_value());
  EXPECT_EQ((*a3)->LocalName(), "");
  ASSERT_TRUE((*a3)->NamespacePrefix().has_value());
  EXPECT_EQ(*(*a3)->NamespacePrefix(), "");
  EXPECT_FALSE((*a3)->LocalNameValid());
  EXPECT_FALSE((*a3)->PrefixValid());

  // p:k -> views point directly inside QualifiedName() without extra copies.
  absl::StatusOr<std::optional<QuickReader::Attribute>> a4 =
      start.attributes.NextAttribute();
  ASSERT_THAT(a4, IsOk());
  ASSERT_TRUE(a4->has_value());
  absl::string_view qn = (*a4)->QualifiedName();
  absl::string_view ln = (*a4)->LocalName();
  std::optional<absl::string_view> pref = (*a4)->NamespacePrefix();
  absl::string_view val = (*a4)->Value();
  EXPECT_EQ(qn, "p:k");
  EXPECT_EQ(ln, "k");
  ASSERT_TRUE(pref.has_value());
  EXPECT_EQ(*pref, "p");
  EXPECT_EQ(val, "v");
  EXPECT_EQ(pref->data(), qn.data());
  EXPECT_EQ(ln.data(), qn.substr(2).data());
}

TEST(QuickReaderTest, MovedFromHandlesClearDeterministicState) {
  absl::StatusOr<QuickReader> reader_or =
      QuickReader::CreateOwning("<p:root a='1'>txt</p:root>");
  ASSERT_THAT(reader_or, IsOk());
  QuickReader reader = *std::move(reader_or);
  absl::StatusOr<QuickReader::Event> ev = reader.NextEvent();
  ASSERT_THAT(ev, IsOk());
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*ev));

  QuickReader::Start moved_start = std::move(start);
  // NOLINTNEXTLINE(bugprone-use-after-move)
  EXPECT_EQ(start.inner_xml, std::nullopt);
  EXPECT_EQ(start.outer_xml, std::nullopt);
  EXPECT_FALSE(start.self_closing);
  EXPECT_EQ(start.name.QualifiedName(), "");
  EXPECT_EQ(start.name.LocalName(), "");
  EXPECT_EQ(start.name.NamespacePrefix(), std::nullopt);
  EXPECT_FALSE(start.name.LocalNameValid());
  EXPECT_FALSE(start.name.PrefixValid());
  EXPECT_THAT(start.name.ResolvedNamespace(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(start.attributes.NextAttribute(),
              StatusIs(absl::StatusCode::kInternal));

  EXPECT_EQ(moved_start.name.QualifiedName(), "p:root");
  EXPECT_EQ(moved_start.name.LocalName(), "root");
  EXPECT_EQ(moved_start.name.NamespacePrefix(), "p");
}

TEST(QuickReaderTest, SubtreeSubstringsEmptyOpenTagAndUtf8BomOffsets) {
  const std::string empty_open = "<a></a>";
  absl::StatusOr<QuickReader> reader1_or =
      QuickReader::CreateBorrowing(empty_open);
  ASSERT_THAT(reader1_or, IsOk());
  QuickReader reader1 = *std::move(reader1_or);
  absl::StatusOr<QuickReader::Event> ev1 = reader1.NextEvent();
  ASSERT_THAT(ev1, IsOk());
  QuickReader::Start start1 = std::move(std::get<QuickReader::Start>(*ev1));
  ASSERT_TRUE(start1.outer_xml.has_value());
  ASSERT_TRUE(start1.inner_xml.has_value());
  EXPECT_EQ(*start1.outer_xml, "<a></a>");
  EXPECT_EQ(*start1.inner_xml, "");
  EXPECT_EQ(start1.inner_xml->data(),
            absl::string_view(empty_open).substr(3, 0).data());

  absl::StatusOr<QuickReader> reader2_or =
      QuickReader::CreateOwning("\xEF\xBB\xBF<é>x</é>");
  ASSERT_THAT(reader2_or, IsOk());
  QuickReader reader2 = *std::move(reader2_or);
  absl::StatusOr<QuickReader::Event> ev2 = reader2.NextEvent();
  ASSERT_THAT(ev2, IsOk());
  QuickReader::Start start2 = std::move(std::get<QuickReader::Start>(*ev2));
  EXPECT_EQ(start2.outer_xml, "<é>x</é>");
  EXPECT_EQ(start2.inner_xml, "x");
}

TEST(QuickReaderTest,
     CreateOwningPreservesBackingXmlAcrossEarlyReaderDestruction) {
  static constexpr absl::string_view kFirstXml =
      "<p:root xmlns:p='urn:ns' k='v' a='1\r\n2'>hello\r\nworld</p:root>";
  std::optional<QuickReader> reader;
  {
    absl::StatusOr<QuickReader> created =
        QuickReader::CreateOwning(std::string(kFirstXml));
    ASSERT_THAT(created, IsOk());
    reader.emplace(*std::move(created));
  }

  absl::StatusOr<QuickReader::Event> ev1 = reader->NextEvent();
  ASSERT_THAT(ev1, IsOk());
  QuickReader::Start start = std::move(std::get<QuickReader::Start>(*ev1));
  QuickReader::Name extracted_name = std::move(start.name);
  const absl::string_view pre_qn = extracted_name.QualifiedName();
  QuickReader::Attributes extracted_attrs = std::move(start.attributes);

  // Materialize one Attribute before overwriting `*reader`, leaving the rest
  // unconsumed in `extracted_attrs`.
  absl::StatusOr<std::optional<QuickReader::Attribute>> early_attr =
      extracted_attrs.NextAttribute();
  ASSERT_THAT(early_attr, IsOk());
  ASSERT_TRUE(early_attr->has_value());
  const absl::string_view pre_attr_val = (*early_attr)->Value();

  absl::StatusOr<QuickReader::Event> ev2 = reader->NextEvent();
  ASSERT_THAT(ev2, IsOk());
  QuickReader::Text text = std::move(std::get<QuickReader::Text>(*ev2));

  absl::StatusOr<QuickReader::Event> ev3 = reader->NextEvent();
  ASSERT_THAT(ev3, IsOk());
  QuickReader::End end = std::move(std::get<QuickReader::End>(*ev3));

  // Move-assign a brand-new CreateOwning reader over `*reader` before
  // destroying `reader`, while handles/views from the first XML remain live.
  absl::StatusOr<QuickReader> replacement =
      QuickReader::CreateOwning("<other k='2'>replacement_body</other>");
  ASSERT_THAT(replacement, IsOk());
  *reader = *std::move(replacement);
  absl::StatusOr<QuickReader::Event> rep_ev = reader->NextEvent();
  ASSERT_THAT(rep_ev, IsOk());
  EXPECT_EQ(std::get<QuickReader::Start>(*rep_ev).name.LocalName(), "other");
  reader.reset();

  QuickReader::Start& start_self = start;
  start = std::move(start_self);

  EXPECT_EQ(start.outer_xml, kFirstXml);
  EXPECT_EQ(start.inner_xml, "hello\r\nworld");
  EXPECT_EQ(pre_qn, "p:root");
  EXPECT_EQ(extracted_name.QualifiedName(), "p:root");
  EXPECT_EQ(extracted_name.LocalName(), "root");
  EXPECT_EQ(extracted_name.NamespacePrefix(), "p");
  EXPECT_EQ(end.name.QualifiedName(), "p:root");

  EXPECT_EQ((*early_attr)->QualifiedName(), "k");
  EXPECT_EQ(pre_attr_val, "v");

  absl::StatusOr<std::optional<QuickReader::Attribute>> attr =
      extracted_attrs.NextAttribute();
  ASSERT_THAT(attr, IsOk());
  ASSERT_TRUE(attr->has_value());
  EXPECT_EQ((*attr)->QualifiedName(), "a");
  EXPECT_EQ((*attr)->Value(), "1 2");
  absl::StatusOr<std::optional<QuickReader::Attribute>> attr_eof =
      extracted_attrs.NextAttribute();
  ASSERT_THAT(attr_eof, IsOk());
  EXPECT_FALSE(attr_eof->has_value());

  EXPECT_EQ(text.data.Content(), "hello\nworld");
}

QuickReader::Config ConfigFromBits(uint8_t bits) {
  return QuickReader::Config{
      .xml_substrings = (bits & 1) != 0,
      .ignore_namespaces = (bits & 2) != 0,
      .expand_empty_elements = (bits & 4) != 0,
      .yield_xmlns_attributes = (bits & 8) != 0,
  };
}

TEST(QuickReaderTest, EmptyTagNamesNeverTriggerInternalErrorAcrossConfigs) {
  static constexpr absl::string_view kWellFormedInputs[] = {
      "< ><a/></>",
      "< ><b></b></>",
      "< />",
  };
  for (uint8_t bits = 0; bits < 16; ++bits) {
    const QuickReader::Config cfg = ConfigFromBits(bits);
    for (absl::string_view xml : kWellFormedInputs) {
      absl::StatusOr<QuickReader> reader_or =
          QuickReader::CreateBorrowingWithConfig(xml, cfg);
      ASSERT_THAT(reader_or, IsOk());
      QuickReader reader = *std::move(reader_or);
      size_t empty_starts = 0;
      size_t empty_ends = 0;
      while (true) {
        absl::StatusOr<QuickReader::Event> ev = reader.NextEvent();
        ASSERT_THAT(ev, IsOk());
        if (std::holds_alternative<QuickReader::Eof>(*ev)) {
          break;
        }
        if (auto* s = std::get_if<QuickReader::Start>(&*ev)) {
          if (s->name.QualifiedName().empty()) {
            EXPECT_EQ(s->name.QualifiedName(), "");
            EXPECT_FALSE(s->name.LocalNameValid());
            ++empty_starts;
          }
        } else if (auto* e = std::get_if<QuickReader::End>(&*ev)) {
          if (e->name.QualifiedName().empty()) {
            EXPECT_EQ(e->name.QualifiedName(), "");
            EXPECT_FALSE(e->name.LocalNameValid());
            ++empty_ends;
          }
        }
      }
      EXPECT_EQ(empty_starts, 1);
      const size_t expected_empty_ends =
          (xml == "< />" && !cfg.expand_empty_elements) ? 0 : 1;
      EXPECT_EQ(empty_ends, expected_empty_ends);
    }

    // Unclosed outer `< >` followed by self-closing `< />`.
    absl::StatusOr<QuickReader> unclosed =
        QuickReader::CreateBorrowingWithConfig("< >< />", cfg);
    ASSERT_THAT(unclosed, IsOk());
    size_t unclosed_empty_ends = 0;
    while (true) {
      absl::StatusOr<QuickReader::Event> ev = unclosed->NextEvent();
      if (!ev.ok()) {
        EXPECT_NE(ev.status().code(), absl::StatusCode::kInternal);
        EXPECT_EQ(ev.status().code(), absl::StatusCode::kInvalidArgument);
        break;
      }
      if (std::holds_alternative<QuickReader::Eof>(*ev)) {
        break;
      }
      if (auto* e = std::get_if<QuickReader::End>(&*ev)) {
        EXPECT_EQ(e->name.QualifiedName(), "");
        EXPECT_FALSE(e->name.LocalNameValid());
        ++unclosed_empty_ends;
      }
    }
    if (!cfg.xml_substrings && cfg.expand_empty_elements) {
      EXPECT_EQ(unclosed_empty_ends, 1);
    }
  }
}

}  // namespace
}  // namespace security::xml
