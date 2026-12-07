#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <utility>

#include "crubit_helpers/string_conversions.h"
#include "support/rs_std/option.h"
#include "support/rs_std/result.h"
#include "support/rs_std/slice_ref.h"
#include "support/rs_std/str_ref.h"
#include "support/rs_std/vec.h"

// Workaround for Crubit bug with serde re-exports (b/262052635).
// Required here because this test includes the generated rust bindings header
// directly, bypassing the wrapper in xml/quick_reader.h.
namespace serde_core::de {
template <typename T>
struct IntoDeserializer;
}
namespace serde::de {
template <typename T>
using IntoDeserializer = ::serde_core::de::IntoDeserializer<T>;
}

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/base/attributes.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "crubit/rust.h"

namespace security::xml {
namespace {

using ::absl_testing::IsOkAndHolds;
using ::rust::Attribute;
using ::rust::Attributes;
using ::rust::EventType;
using ::rust::QuickReader;
using ::rust::ReaderConfig;
using ::rust::ResolvedName;
using ResultQuickReader =
    ::rs_std::Result<::rust::QuickReader, ::rust::XmlError>;
using ResultXmlEvent =
    ::rs_std::Result<::rust::XmlEvent, ::rust::XmlError>;
using ResultResolvedName =
    ::rs_std::Result<::rust::ResolvedName, ::rust::XmlError>;
using ResultAttribute =
    ::rs_std::Result<::rs_std::Option<::rust::Attribute>,
                     ::rs_std::Vec<uint8_t>>;
using ::rust::XmlEvent;
using ::security::crubit_helpers::StringViewFromVecU8;
using ::testing::Eq;
using ::testing::FieldsAre;
using ::testing::Optional;

absl::string_view StringViewFromSlice(
    rs_std::SliceRef<const uint8_t> slice ABSL_ATTRIBUTE_LIFETIME_BOUND) {
  if (slice.empty()) {
    return absl::string_view();
  }
  return absl::string_view(reinterpret_cast<const char*>(slice.data()),
                           slice.size());
}

ResultQuickReader CreateDefaultReader(rs_std::StrRef xml) {
  return QuickReader::create_with_config(xml, ReaderConfig());
}

Attributes CreateEventAttributes(const XmlEvent& event) {
  return Attributes::create(event.raw_tag, event.name_len,
                            event.resolving_namespaces,
                            event.yield_xmlns_attributes);
}
MATCHER_P(VecU8Is, expected, "") {
  return ExplainMatchResult(Eq(expected), StringViewFromVecU8(arg),
                            result_listener);
}

MATCHER_P(SliceIs, expected, "") {
  return ExplainMatchResult(Eq(expected), StringViewFromSlice(arg),
                            result_listener);
}

TEST(QuickReaderBindingsTests, SmokeTest) {
  static constexpr absl::string_view kXml = "<test b='c'>inner</test>";

  ResultQuickReader reader_result = CreateDefaultReader(rs_std::StrRef(kXml));
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  // <test>
  ResultXmlEvent result1 = reader.next_event();
  ASSERT_TRUE(result1.has_value());
  XmlEvent event1 = std::move(result1).value();
  ASSERT_EQ(event1.event_type.tag, EventType::Tag::Start);
  EXPECT_TRUE(event1.local_name_valid);
  EXPECT_TRUE(event1.prefix_valid);
  EXPECT_THAT(event1.local_name, SliceIs("test"));
  Attributes attrs = CreateEventAttributes(event1);
  ResultAttribute attr_result = attrs.next_attribute();
  ASSERT_TRUE(attr_result.has_value());
  std::optional<Attribute> opt_attr = std::move(attr_result).value();
  ASSERT_TRUE(opt_attr.has_value());
  Attribute attribute = std::move(*opt_attr);
  EXPECT_THAT(attribute.key(), SliceIs("b"));
  EXPECT_THAT(attribute.local_name(), SliceIs("b"));
  EXPECT_TRUE(attribute.local_name_valid);
  EXPECT_TRUE(attribute.prefix_valid);
  EXPECT_FALSE(attribute.has_prefix());
  EXPECT_THAT(attribute.prefix(), SliceIs(""));
  EXPECT_THAT(attribute.value(), SliceIs("c"));

  ResultAttribute attr_result_eof = attrs.next_attribute();
  ASSERT_TRUE(attr_result_eof.has_value());
  EXPECT_FALSE(std::move(attr_result_eof).value().has_value());

  // inner
  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_EQ(event2.event_type.tag, EventType::Tag::Text);
  EXPECT_THAT(rust::normalize_line_endings(event2.raw_content),
              VecU8Is("inner"));

  // </test>
  ResultXmlEvent result3 = reader.next_event();
  ASSERT_TRUE(result3.has_value());
  XmlEvent event3 = std::move(result3).value();
  ASSERT_EQ(event3.event_type.tag, EventType::Tag::End);
  EXPECT_TRUE(event3.local_name_valid);
  EXPECT_TRUE(event3.prefix_valid);
  EXPECT_THAT(event3.local_name, SliceIs("test"));

  // EOF
  ResultXmlEvent result4 = reader.next_event();
  ASSERT_TRUE(result4.has_value());
  ASSERT_EQ(std::move(result4).value().event_type.tag, EventType::Tag::Eof);

  // EOF is being signalled forever.
  for (int i = 0; i < 10; ++i) {
    ResultXmlEvent result_loop = reader.next_event();
    ASSERT_TRUE(result_loop.has_value());
    ASSERT_EQ(std::move(result_loop).value().event_type.tag,
              EventType::Tag::Eof);
  }
}

TEST(QuickReaderBindingsTests, WhitespaceInAttributeValues) {
  static constexpr absl::string_view kXml = "<a b='\tc\r \n\r\nd'/>";

  ResultQuickReader reader_result = CreateDefaultReader(rs_std::StrRef(kXml));
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  ResultXmlEvent result = reader.next_event();
  ASSERT_TRUE(result.has_value());
  XmlEvent event = std::move(result).value();
  ASSERT_EQ(event.event_type.tag, EventType::Tag::Empty);
  Attributes attrs = CreateEventAttributes(event);
  ResultAttribute attr_result = attrs.next_attribute();
  ASSERT_TRUE(attr_result.has_value());
  std::optional<Attribute> opt_attr = std::move(attr_result).value();
  ASSERT_TRUE(opt_attr.has_value());
  Attribute attribute = std::move(*opt_attr);
  EXPECT_THAT(attribute.value(), SliceIs(" c    d"));

  ResultAttribute attr_result_eof = attrs.next_attribute();
  ASSERT_TRUE(attr_result_eof.has_value());
  EXPECT_FALSE(std::move(attr_result_eof).value().has_value());
}

TEST(QuickReaderBindingsTests, Namespaces) {
  static constexpr absl::string_view kXml =
      "<some:test other:b='c' xmlns:some='http://some.org' "
      "xmlns:other='http://other.com' xmlns='example' "
      "xmlns:-='invalid'>inner</some:test>";
  ResultQuickReader reader_result = CreateDefaultReader(rs_std::StrRef(kXml));
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  // <some:test>
  ResultXmlEvent result1 = reader.next_event();
  ASSERT_TRUE(result1.has_value());
  XmlEvent event1 = std::move(result1).value();
  ASSERT_EQ(event1.event_type.tag, EventType::Tag::Start);
  EXPECT_THAT(event1.local_name, SliceIs("test"));
  EXPECT_TRUE(event1.has_prefix);
  EXPECT_THAT(event1.prefix, SliceIs(absl::string_view("some", 4)));
  ResultResolvedName resolved_result1 = reader.resolve_tag(event1.qname);
  ASSERT_TRUE(resolved_result1.has_value());
  ResolvedName resolved_name1 = std::move(resolved_result1).value();
  EXPECT_THAT(resolved_name1.local_name, VecU8Is("test"));
  EXPECT_THAT(resolved_name1.namespace_uri, VecU8Is("http://some.org"));

  // Attributes
  Attributes attrs = CreateEventAttributes(event1);
  ResultAttribute attr_result1 = attrs.next_attribute();
  ASSERT_TRUE(attr_result1.has_value());
  std::optional<Attribute> opt_attr1 = std::move(attr_result1).value();
  ASSERT_TRUE(opt_attr1.has_value());
  Attribute attribute1 = std::move(*opt_attr1);
  EXPECT_THAT(attribute1.value(), SliceIs("c"));
  EXPECT_THAT(attribute1.local_name(), SliceIs("b"));
  EXPECT_TRUE(attribute1.has_prefix());
  EXPECT_THAT(attribute1.prefix(), SliceIs("other"));
  ResultResolvedName resolved_result2 =
      reader.resolve_attribute(attribute1.key());
  ASSERT_TRUE(resolved_result2.has_value());
  ResolvedName resolved_name2 = std::move(resolved_result2).value();
  EXPECT_THAT(resolved_name2.local_name, VecU8Is("b"));
  EXPECT_THAT(resolved_name2.namespace_uri, VecU8Is("http://other.com"));

  ResultAttribute attr_result2 = attrs.next_attribute();
  ASSERT_TRUE(attr_result2.has_value());
  std::optional<Attribute> opt_attr2 = std::move(attr_result2).value();
  ASSERT_TRUE(opt_attr2.has_value());
  Attribute attribute2 = std::move(*opt_attr2);
  // The `xmlns:-` attribute's local name is invalid, so it is not part of
  // namespace resolution and thus returned among the other attributes.
  EXPECT_THAT(attribute2.local_name(), SliceIs("-"));

  ResultAttribute attr_result3 = attrs.next_attribute();
  ASSERT_TRUE(attr_result3.has_value());
  EXPECT_FALSE(std::move(attr_result3).value().has_value());

  // inner
  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_EQ(event2.event_type.tag, EventType::Tag::Text);
  EXPECT_THAT(rust::normalize_line_endings(event2.raw_content),
              VecU8Is("inner"));

  // </test>
  ResultXmlEvent result3 = reader.next_event();
  ASSERT_TRUE(result3.has_value());
  XmlEvent event3 = std::move(result3).value();
  ASSERT_EQ(event3.event_type.tag, EventType::Tag::End);
  EXPECT_TRUE(event3.local_name_valid);
  EXPECT_TRUE(event3.prefix_valid);
  EXPECT_THAT(event3.local_name, SliceIs("test"));
  EXPECT_TRUE(event3.has_prefix);
  EXPECT_THAT(event3.prefix, SliceIs("some"));
  ResultResolvedName resolved_result3 = reader.resolve_tag(event3.qname);
  ASSERT_TRUE(resolved_result3.has_value());
  ResolvedName resolved_name3 = std::move(resolved_result3).value();
  EXPECT_THAT(resolved_name3.local_name, VecU8Is("test"));
  EXPECT_THAT(resolved_name3.namespace_uri, VecU8Is("http://some.org"));

  // EOF
  ResultXmlEvent result4 = reader.next_event();
  ASSERT_TRUE(result4.has_value());
  XmlEvent event4 = std::move(result4).value();
  ASSERT_EQ(event4.event_type.tag, EventType::Tag::Eof);
}

TEST(QuickReaderBindingsTests, NamespacesYieldXmlnsAttributes) {
  static constexpr absl::string_view kXml =
      "<some:test other:b='c' xmlns:some='http://some.org' "
      "xmlns:other='http://other.com' xmlns='example' "
      "xmlns:-='invalid'>inner</some:test>";
  ReaderConfig config;
  config.yield_xmlns_attributes = true;
  ResultQuickReader reader_result =
      QuickReader::create_with_config(rs_std::StrRef(kXml), std::move(config));
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  // <some:test>
  ResultXmlEvent result1 = reader.next_event();
  ASSERT_TRUE(result1.has_value());
  XmlEvent event1 = std::move(result1).value();
  ASSERT_EQ(event1.event_type.tag, EventType::Tag::Start);
  EXPECT_THAT(event1.local_name, SliceIs("test"));
  EXPECT_TRUE(event1.has_prefix);
  EXPECT_THAT(event1.prefix, SliceIs(absl::string_view("some", 4)));
  ResultResolvedName resolved_result1 = reader.resolve_tag(event1.qname);
  ASSERT_TRUE(resolved_result1.has_value());
  ResolvedName resolved_name1 = std::move(resolved_result1).value();
  EXPECT_THAT(resolved_name1.local_name, VecU8Is("test"));
  EXPECT_THAT(resolved_name1.namespace_uri, VecU8Is("http://some.org"));

  // Attributes:
  Attributes attrs = CreateEventAttributes(event1);

  // 1) other:b='c'
  ResultAttribute attr_result1 = attrs.next_attribute();
  ASSERT_TRUE(attr_result1.has_value());
  std::optional<Attribute> opt_attr1 = std::move(attr_result1).value();
  ASSERT_TRUE(opt_attr1.has_value());
  Attribute attribute1 = std::move(*opt_attr1);
  EXPECT_THAT(attribute1.value(), SliceIs("c"));
  EXPECT_THAT(attribute1.local_name(), SliceIs("b"));
  EXPECT_TRUE(attribute1.has_prefix());
  EXPECT_THAT(attribute1.prefix(), SliceIs("other"));
  ResultResolvedName resolved_result2 =
      reader.resolve_attribute(attribute1.key());
  ASSERT_TRUE(resolved_result2.has_value());
  ResolvedName resolved_name2 = std::move(resolved_result2).value();
  EXPECT_THAT(resolved_name2.local_name, VecU8Is("b"));
  EXPECT_THAT(resolved_name2.namespace_uri, VecU8Is("http://other.com"));

  // 2) xmlns:some
  ResultAttribute attr_result2 = attrs.next_attribute();
  ASSERT_TRUE(attr_result2.has_value());
  std::optional<Attribute> opt_attr2 = std::move(attr_result2).value();
  ASSERT_TRUE(opt_attr2.has_value());
  Attribute attribute2 = std::move(*opt_attr2);
  EXPECT_THAT(attribute2.key(), SliceIs("xmlns:some"));
  EXPECT_THAT(attribute2.local_name(), SliceIs("some"));
  EXPECT_TRUE(attribute2.has_prefix());
  EXPECT_THAT(attribute2.prefix(), SliceIs("xmlns"));
  EXPECT_THAT(attribute2.value(), SliceIs("http://some.org"));

  // 3) xmlns:other
  ResultAttribute attr_result3 = attrs.next_attribute();
  ASSERT_TRUE(attr_result3.has_value());
  std::optional<Attribute> opt_attr3 = std::move(attr_result3).value();
  ASSERT_TRUE(opt_attr3.has_value());
  Attribute attribute3 = std::move(*opt_attr3);
  EXPECT_THAT(attribute3.key(), SliceIs("xmlns:other"));
  EXPECT_THAT(attribute3.local_name(), SliceIs("other"));
  EXPECT_TRUE(attribute3.has_prefix());
  EXPECT_THAT(attribute3.prefix(), SliceIs("xmlns"));
  EXPECT_THAT(attribute3.value(), SliceIs("http://other.com"));

  // 4) xmlns
  ResultAttribute attr_result4 = attrs.next_attribute();
  ASSERT_TRUE(attr_result4.has_value());
  std::optional<Attribute> opt_attr4 = std::move(attr_result4).value();
  ASSERT_TRUE(opt_attr4.has_value());
  Attribute attribute4 = std::move(*opt_attr4);
  EXPECT_THAT(attribute4.key(), SliceIs("xmlns"));
  EXPECT_THAT(attribute4.local_name(), SliceIs("xmlns"));
  EXPECT_FALSE(attribute4.has_prefix());
  EXPECT_THAT(attribute4.value(), SliceIs("example"));

  // 5) xmlns:-
  ResultAttribute attr_result5 = attrs.next_attribute();
  ASSERT_TRUE(attr_result5.has_value());
  std::optional<Attribute> opt_attr5 = std::move(attr_result5).value();
  ASSERT_TRUE(opt_attr5.has_value());
  Attribute attribute5 = std::move(*opt_attr5);
  EXPECT_THAT(attribute5.key(), SliceIs("xmlns:-"));
  EXPECT_THAT(attribute5.local_name(), SliceIs("-"));
  EXPECT_TRUE(attribute5.has_prefix());
  EXPECT_THAT(attribute5.prefix(), SliceIs("xmlns"));
  EXPECT_THAT(attribute5.value(), SliceIs("invalid"));
  EXPECT_FALSE(attribute5.local_name_valid);
  EXPECT_TRUE(attribute5.prefix_valid);

  // EOF attributes
  ResultAttribute attr_result_eof = attrs.next_attribute();
  ASSERT_TRUE(attr_result_eof.has_value());
  EXPECT_FALSE(std::move(attr_result_eof).value().has_value());

  // inner
  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_EQ(event2.event_type.tag, EventType::Tag::Text);
  EXPECT_THAT(rust::normalize_line_endings(event2.raw_content),
              VecU8Is("inner"));

  // </test>
  ResultXmlEvent result3 = reader.next_event();
  ASSERT_TRUE(result3.has_value());
  XmlEvent event3 = std::move(result3).value();
  ASSERT_EQ(event3.event_type.tag, EventType::Tag::End);
  EXPECT_TRUE(event3.local_name_valid);
  EXPECT_TRUE(event3.prefix_valid);
  EXPECT_THAT(event3.local_name, SliceIs("test"));
  EXPECT_TRUE(event3.has_prefix);
  EXPECT_THAT(event3.prefix, SliceIs("some"));
  ResultResolvedName resolved_result3 = reader.resolve_tag(event3.qname);
  ASSERT_TRUE(resolved_result3.has_value());
  ResolvedName resolved_name3 = std::move(resolved_result3).value();
  EXPECT_THAT(resolved_name3.local_name, VecU8Is("test"));
  EXPECT_THAT(resolved_name3.namespace_uri, VecU8Is("http://some.org"));

  // EOF
  ResultXmlEvent result4_final = reader.next_event();
  ASSERT_TRUE(result4_final.has_value());
  XmlEvent event4_final = std::move(result4_final).value();
  ASSERT_EQ(event4_final.event_type.tag, EventType::Tag::Eof);
}

struct Substrings {
  absl::string_view inner;
  absl::string_view outer;
};

absl::StatusOr<Substrings> EventSubstrings(const XmlEvent& event,
                                           absl::string_view base) {
  if (!event.has_substrings) {
    return absl::InvalidArgumentError("Event has no substrings.");
  }
  if (event.subtree_outer_begin >= base.size()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Range start ", event.subtree_outer_begin,
                     " is out of bounds for base of size ", base.size()));
  }
  if (event.subtree_outer_end > base.size()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Range end ", event.subtree_outer_end,
                     " is out of bounds for base of size ", base.size()));
  }
  if (event.subtree_outer_begin > event.subtree_inner_begin ||
      event.subtree_inner_begin > event.subtree_inner_end ||
      event.subtree_inner_end > event.subtree_outer_end) {
    return absl::InvalidArgumentError("Invalid subtree range.");
  }
  return Substrings{
      .inner = base.substr(event.subtree_inner_begin,
                           event.subtree_inner_end - event.subtree_inner_begin),
      .outer =
          base.substr(event.subtree_outer_begin,
                      event.subtree_outer_end - event.subtree_outer_begin)};
}

using QuickReaderBindingsSubtreeRangeTest =
    ::testing::TestWithParam<absl::string_view>;

TEST_P(QuickReaderBindingsSubtreeRangeTest, SubtreeRange) {
  static constexpr absl::string_view kBody =
      "<outer><middle><inner>X</inner></middle><empty/></outer>";
  const std::string xml = absl::StrCat(GetParam(), kBody);
  std::optional<rs_std::StrRef> str_ref = rs_std::StrRef::FromUtf8(xml);
  ASSERT_TRUE(str_ref.has_value());

  ResultQuickReader reader_result = CreateDefaultReader(*str_ref);
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  // <outer>
  ResultXmlEvent result1 = reader.next_event();
  ASSERT_TRUE(result1.has_value());
  XmlEvent event1 = std::move(result1).value();
  ASSERT_EQ(event1.event_type.tag, EventType::Tag::Start);
  EXPECT_THAT(event1.local_name, SliceIs("outer"));
  EXPECT_THAT(EventSubstrings(event1, xml),
              IsOkAndHolds(FieldsAre(
                  Eq("<middle><inner>X</inner></middle><empty/>"), Eq(kBody))));

  // <middle>
  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_EQ(event2.event_type.tag, EventType::Tag::Start);
  EXPECT_THAT(event2.local_name, SliceIs("middle"));
  EXPECT_THAT(EventSubstrings(event2, xml),
              IsOkAndHolds(FieldsAre(Eq("<inner>X</inner>"),
                                     Eq("<middle><inner>X</inner></middle>"))));

  // <inner>
  ResultXmlEvent result3 = reader.next_event();
  ASSERT_TRUE(result3.has_value());
  XmlEvent event3 = std::move(result3).value();
  ASSERT_EQ(event3.event_type.tag, EventType::Tag::Start);
  EXPECT_THAT(event3.local_name, SliceIs("inner"));
  EXPECT_THAT(EventSubstrings(event3, xml),
              IsOkAndHolds(FieldsAre(Eq("X"), Eq("<inner>X</inner>"))));

  std::optional<XmlEvent> loop_event;
  EventType::Tag tag;
  do {
    ResultXmlEvent result = reader.next_event();
    ASSERT_TRUE(result.has_value());
    loop_event = std::move(result).value();
    tag = loop_event->event_type.tag;
  } while (tag != EventType::Tag::Empty);

  // <empty/>
  EXPECT_THAT(loop_event->local_name, SliceIs("empty"));
  EXPECT_THAT(EventSubstrings(*loop_event, xml),
              IsOkAndHolds(FieldsAre(Eq(""), Eq("<empty/>"))));
}

INSTANTIATE_TEST_SUITE_P(, QuickReaderBindingsSubtreeRangeTest,
                         testing::Values("", "\xEF\xBB\xBF"));

TEST(QuickReaderBindingsTests, SubtreeRangeOff) {
  static constexpr absl::string_view kXml = "<a/>";

  ReaderConfig config;
  config.xml_substrings = false;
  ResultQuickReader reader_result =
      QuickReader::create_with_config(rs_std::StrRef(kXml), std::move(config));
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  ResultXmlEvent result1 = reader.next_event();
  ASSERT_TRUE(result1.has_value());
  XmlEvent event1 = std::move(result1).value();
  ASSERT_EQ(event1.event_type.tag, EventType::Tag::Empty);
  EXPECT_THAT(event1.local_name, SliceIs("a"));
  EXPECT_FALSE(event1.has_substrings);

  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_EQ(event2.event_type.tag, EventType::Tag::Eof);
}

TEST(QuickReaderBindingsTests, Content) {
  static constexpr absl::string_view kXml =
      "<?xml version = '1.0' ?><a><![CDATA[ CDATA section ]]>text<?processing "
      "instruction >:-<~ ?><!-- comment -->&myentity;</a>";

  ResultQuickReader reader_result = CreateDefaultReader(rs_std::StrRef(kXml));
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  ResultXmlEvent result1 = reader.next_event();
  ASSERT_TRUE(result1.has_value());
  XmlEvent event1 = std::move(result1).value();
  ASSERT_EQ(event1.event_type.tag, EventType::Tag::Decl);
  EXPECT_THAT(rust::normalize_line_endings(event1.raw_content),
              VecU8Is("xml version = '1.0' "));

  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_EQ(event2.event_type.tag, EventType::Tag::Start);

  ResultXmlEvent result3 = reader.next_event();
  ASSERT_TRUE(result3.has_value());
  XmlEvent event3 = std::move(result3).value();
  ASSERT_EQ(event3.event_type.tag, EventType::Tag::CData);
  EXPECT_THAT(rust::normalize_line_endings(event3.raw_content),
              VecU8Is(" CDATA section "));

  ResultXmlEvent result4 = reader.next_event();
  ASSERT_TRUE(result4.has_value());
  XmlEvent event4 = std::move(result4).value();
  ASSERT_EQ(event4.event_type.tag, EventType::Tag::Text);
  EXPECT_THAT(rust::normalize_line_endings(event4.raw_content),
              VecU8Is("text"));

  ResultXmlEvent result5 = reader.next_event();
  ASSERT_TRUE(result5.has_value());
  XmlEvent event5 = std::move(result5).value();
  ASSERT_EQ(event5.event_type.tag, EventType::Tag::PI);
  EXPECT_THAT(rust::normalize_line_endings(event5.raw_content),
              VecU8Is("processing instruction >:-<~ "));

  ResultXmlEvent result6 = reader.next_event();
  ASSERT_TRUE(result6.has_value());
  XmlEvent event6 = std::move(result6).value();
  ASSERT_EQ(event6.event_type.tag, EventType::Tag::Comment);
  EXPECT_THAT(rust::normalize_line_endings(event6.raw_content),
              VecU8Is(" comment "));

  ResultXmlEvent result7 = reader.next_event();
  ASSERT_TRUE(result7.has_value());
  XmlEvent event7 = std::move(result7).value();
  ASSERT_EQ(event7.event_type.tag, EventType::Tag::GeneralRef);
  EXPECT_THAT(rust::normalize_line_endings(event7.raw_content),
              VecU8Is("myentity"));

  ResultXmlEvent result8 = reader.next_event();
  ASSERT_TRUE(result8.has_value());
  XmlEvent event8 = std::move(result8).value();
  ASSERT_EQ(event8.event_type.tag, EventType::Tag::End);

  ResultXmlEvent result9 = reader.next_event();
  ASSERT_TRUE(result9.has_value());
  XmlEvent event9 = std::move(result9).value();
  ASSERT_EQ(event9.event_type.tag, EventType::Tag::Eof);
}

TEST(QuickReaderBindingsTests, AttributesCreateInvalidOffsetFailsClosed) {
  // Mid-UTF-8 character boundary (`'ů'` is 2 bytes at offsets 1..3).
  Attributes mid_utf8 = Attributes::create("dům a='1'", 2, true, false);
  ResultAttribute res1 = mid_utf8.next_attribute();
  EXPECT_FALSE(res1.has_value());
  ResultAttribute res1_eof = mid_utf8.next_attribute();
  ASSERT_TRUE(res1_eof.has_value());
  EXPECT_FALSE(std::move(res1_eof).value().has_value());

  // Out-of-bounds offset (`999 > len`).
  Attributes out_of_bounds = Attributes::create("a b='1'", 999, true, false);
  ResultAttribute res2 = out_of_bounds.next_attribute();
  EXPECT_FALSE(res2.has_value());
}

struct EncodingTestParam {
  absl::string_view xml;
  std::optional<absl::string_view> encoding;
};

void PrintTo(const EncodingTestParam& param, std::ostream* os) {
  *os << "{xml=" << ::testing::PrintToString(param.xml)
      << ", encoding=" << ::testing::PrintToString(param.encoding) << "}";
}

using QuickReaderBindingsEncTest = ::testing::TestWithParam<EncodingTestParam>;

TEST_P(QuickReaderBindingsEncTest, ExtractEncodings) {
  const EncodingTestParam& param = GetParam();
  std::optional<rs_std::Vec<uint8_t>> encoding =
      rust::get_xml_encoding(param.xml);
  if (param.encoding.has_value()) {
    EXPECT_THAT(encoding, Optional(VecU8Is(*param.encoding)));
  } else {
    EXPECT_FALSE(encoding.has_value());
  }
}

INSTANTIATE_TEST_SUITE_P(
    , QuickReaderBindingsEncTest,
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

}  // namespace

TEST(QuickReaderBindingsTests, LongTagNameRejected) {
  std::string long_tag(50001, 'a');
  std::string xml = absl::StrCat("<", long_tag, "/>");
  auto str_ref = rs_std::StrRef::FromUtf8(xml);
  ASSERT_TRUE(str_ref.has_value());
  ResultQuickReader reader_result = CreateDefaultReader(*str_ref);
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  ResultXmlEvent result = reader.next_event();
  EXPECT_FALSE(result.has_value());
}

TEST(QuickReaderBindingsTests, IllegalXmlCharactersRejected) {
  for (absl::string_view xml :
       {absl::string_view("<a>t\0u</a>", 10),
        absl::string_view("<a>\xef\xbf\xbe</a>"),
        absl::string_view("<a>&x\0y;</a>", 12),
        absl::string_view("<a>&x\x01y;</a>"),
        absl::string_view("<a>&x\xef\xbf\xbey;</a>"),
        absl::string_view("<a>&x\xef\xbf\xbfy;</a>"),
        absl::string_view("<a>&\xef\xbf\xbe;</a>"),
        absl::string_view("<a>&\xef\xbf\xbf;</a>"),
        absl::string_view("<a x=\"1\0"
                          "2\"/>",
                          12),
        absl::string_view("<a x\0y=\"1\"/>", 12),
        absl::string_view("<p:a xmlns:p=\"http://good.example/\0"
                          "@evil.example\"/>",
                          51)}) {
    std::optional<rs_std::StrRef> str_ref = rs_std::StrRef::FromUtf8(xml);
    ASSERT_TRUE(str_ref.has_value());
    ResultQuickReader reader_result = CreateDefaultReader(*str_ref);
    EXPECT_FALSE(reader_result.has_value());
  }
  EXPECT_FALSE(rs_std::StrRef::FromUtf8("<a>&\xed\xa0\x80;</a>").has_value());

  for (absl::string_view xml : {absl::string_view("<a>&#0;</a>"),
                                absl::string_view("<a>&#xFFFF;</a>")}) {
    std::optional<rs_std::StrRef> str_ref = rs_std::StrRef::FromUtf8(xml);
    ASSERT_TRUE(str_ref.has_value());
    ResultQuickReader reader_result = CreateDefaultReader(*str_ref);
    ASSERT_TRUE(reader_result.has_value());
    QuickReader reader = std::move(reader_result).value();
    ResultXmlEvent start_result = reader.next_event();
    ASSERT_TRUE(start_result.has_value());
    ResultXmlEvent content_result = reader.next_event();
    EXPECT_FALSE(content_result.has_value());
  }

  for (absl::string_view xml : {absl::string_view("<a x=\"&#0;\"/>"),
                                absl::string_view("<a xmlns=\"&#0;\"/>")}) {
    std::optional<rs_std::StrRef> str_ref = rs_std::StrRef::FromUtf8(xml);
    ASSERT_TRUE(str_ref.has_value());
    ResultQuickReader reader_result = CreateDefaultReader(*str_ref);
    ASSERT_TRUE(reader_result.has_value());
    QuickReader reader = std::move(reader_result).value();
    ResultXmlEvent start_result = reader.next_event();
    ASSERT_TRUE(start_result.has_value());
    XmlEvent event = std::move(start_result).value();
    Attributes attrs = CreateEventAttributes(event);
    ResultAttribute attr_result = attrs.next_attribute();
    EXPECT_FALSE(attr_result.has_value());
  }
}

}  // namespace security::xml
