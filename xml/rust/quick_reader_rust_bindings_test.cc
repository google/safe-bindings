#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <utility>

#include "crubit_helpers/string_conversions.h"
#include "support/rs/enum.h"
#include "support/rs_std/option.h"
#include "support/rs_std/result.h"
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
using ::rust::Range;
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

MATCHER_P(VecU8Is, expected, "") {
  return ExplainMatchResult(Eq(expected), StringViewFromVecU8(arg),
                            result_listener);
}

TEST(QuickReaderBindingsTests, SmokeTest) {
  static constexpr absl::string_view kXml = "<test b='c'>inner</test>";

  ResultQuickReader reader_result = QuickReader::create(rs_std::StrRef(kXml));
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  // <test>
  ResultXmlEvent result1 = reader.next_event();
  ASSERT_TRUE(result1.has_value());
  XmlEvent event1 = std::move(result1).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Start>(event1.event_type()));
  EXPECT_TRUE(event1.local_name_valid);
  EXPECT_TRUE(event1.prefix_valid);
  EXPECT_THAT(event1.local_name(), VecU8Is("test"));
  Attributes attrs = event1.attrs();
  ResultAttribute attr_result = attrs.next_attribute();
  ASSERT_TRUE(attr_result.has_value());
  std::optional<Attribute> opt_attr = std::move(attr_result).value();
  ASSERT_TRUE(opt_attr.has_value());
  Attribute attribute = std::move(*opt_attr);
  EXPECT_THAT(attribute.key(), VecU8Is("b"));
  EXPECT_THAT(attribute.local_name(), VecU8Is("b"));
  EXPECT_TRUE(attribute.local_name_valid);
  EXPECT_TRUE(attribute.prefix_valid);
  EXPECT_EQ(attribute.namespace_prefix(), std::nullopt);
  EXPECT_THAT(attribute.value(), VecU8Is("c"));

  ResultAttribute attr_result_eof = attrs.next_attribute();
  ASSERT_TRUE(attr_result_eof.has_value());
  EXPECT_FALSE(std::move(attr_result_eof).value().has_value());

  // inner
  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Text>(event2.event_type()));
  EXPECT_THAT(event2.content(), VecU8Is("inner"));

  // </test>
  ResultXmlEvent result3 = reader.next_event();
  ASSERT_TRUE(result3.has_value());
  XmlEvent event3 = std::move(result3).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::End>(event3.event_type()));
  EXPECT_TRUE(event3.local_name_valid);
  EXPECT_TRUE(event3.prefix_valid);
  EXPECT_THAT(event3.local_name(), VecU8Is("test"));

  // EOF
  ResultXmlEvent result4 = reader.next_event();
  ASSERT_TRUE(result4.has_value());
  ASSERT_TRUE(rs::holds_alternative<EventType::Eof>(
      std::move(result4).value().event_type()));

  // EOF is being signalled forever.
  for (int i = 0; i < 10; ++i) {
    ResultXmlEvent result_loop = reader.next_event();
    ASSERT_TRUE(result_loop.has_value());
    ASSERT_TRUE(rs::holds_alternative<EventType::Eof>(
        std::move(result_loop).value().event_type()));
  }
}

TEST(QuickReaderBindingsTests, WhitespaceInAttributeValues) {
  static constexpr absl::string_view kXml = "<a b='\tc\r \n\r\nd'/>";

  ResultQuickReader reader_result = QuickReader::create(rs_std::StrRef(kXml));
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  ResultXmlEvent result = reader.next_event();
  ASSERT_TRUE(result.has_value());
  XmlEvent event = std::move(result).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Empty>(event.event_type()));
  Attributes attrs = event.attrs();
  ResultAttribute attr_result = attrs.next_attribute();
  ASSERT_TRUE(attr_result.has_value());
  std::optional<Attribute> opt_attr = std::move(attr_result).value();
  ASSERT_TRUE(opt_attr.has_value());
  Attribute attribute = std::move(*opt_attr);
  EXPECT_THAT(attribute.value(), VecU8Is(" c    d"));

  ResultAttribute attr_result_eof = attrs.next_attribute();
  ASSERT_TRUE(attr_result_eof.has_value());
  EXPECT_FALSE(std::move(attr_result_eof).value().has_value());
}

TEST(QuickReaderBindingsTests, Namespaces) {
  static constexpr absl::string_view kXml =
      "<some:test other:b='c' xmlns:some='http://some.org' "
      "xmlns:other='http://other.com' xmlns='example' "
      "xmlns:-='invalid'>inner</some:test>";
  ResultQuickReader reader_result = QuickReader::create(rs_std::StrRef(kXml));
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  // <some:test>
  ResultXmlEvent result1 = reader.next_event();
  ASSERT_TRUE(result1.has_value());
  XmlEvent event1 = std::move(result1).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Start>(event1.event_type()));
  EXPECT_THAT(event1.local_name(), VecU8Is("test"));
  std::optional<rs_std::Vec<uint8_t>> np = event1.namespace_prefix();
  EXPECT_THAT(event1.namespace_prefix(),
              Optional(VecU8Is(absl::string_view("some", 4))));
  ResultResolvedName resolved_result1 = reader.resolve_tag(event1.qname());
  ASSERT_TRUE(resolved_result1.has_value());
  ResolvedName resolved_name1 = std::move(resolved_result1).value();
  EXPECT_THAT(resolved_name1.local_name, VecU8Is("test"));
  EXPECT_THAT(resolved_name1.namespace_uri, VecU8Is("http://some.org"));

  // Attributes
  Attributes attrs = event1.attrs();
  ResultAttribute attr_result1 = attrs.next_attribute();
  ASSERT_TRUE(attr_result1.has_value());
  std::optional<Attribute> opt_attr1 = std::move(attr_result1).value();
  ASSERT_TRUE(opt_attr1.has_value());
  Attribute attribute1 = std::move(*opt_attr1);
  EXPECT_THAT(attribute1.value(), VecU8Is("c"));
  EXPECT_THAT(attribute1.local_name(), VecU8Is("b"));
  EXPECT_THAT(attribute1.namespace_prefix(), Optional(VecU8Is("other")));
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
  EXPECT_THAT(attribute2.local_name(), VecU8Is("-"));

  ResultAttribute attr_result3 = attrs.next_attribute();
  ASSERT_TRUE(attr_result3.has_value());
  EXPECT_FALSE(std::move(attr_result3).value().has_value());

  // inner
  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Text>(event2.event_type()));
  EXPECT_THAT(event2.content(), VecU8Is("inner"));

  // </test>
  ResultXmlEvent result3 = reader.next_event();
  ASSERT_TRUE(result3.has_value());
  XmlEvent event3 = std::move(result3).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::End>(event3.event_type()));
  EXPECT_TRUE(event3.local_name_valid);
  EXPECT_TRUE(event3.prefix_valid);
  EXPECT_THAT(event3.local_name(), VecU8Is("test"));
  EXPECT_THAT(event3.namespace_prefix(), Optional(VecU8Is("some")));
  ResultResolvedName resolved_result3 = reader.resolve_tag(event3.qname());
  ASSERT_TRUE(resolved_result3.has_value());
  ResolvedName resolved_name3 = std::move(resolved_result3).value();
  EXPECT_THAT(resolved_name3.local_name, VecU8Is("test"));
  EXPECT_THAT(resolved_name3.namespace_uri, VecU8Is("http://some.org"));

  // EOF
  ResultXmlEvent result4 = reader.next_event();
  ASSERT_TRUE(result4.has_value());
  XmlEvent event4 = std::move(result4).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Eof>(event4.event_type()));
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
  ASSERT_TRUE(rs::holds_alternative<EventType::Start>(event1.event_type()));
  EXPECT_THAT(event1.local_name(), VecU8Is("test"));
  EXPECT_THAT(event1.namespace_prefix(),
              Optional(VecU8Is(absl::string_view("some", 4))));
  ResultResolvedName resolved_result1 = reader.resolve_tag(event1.qname());
  ASSERT_TRUE(resolved_result1.has_value());
  ResolvedName resolved_name1 = std::move(resolved_result1).value();
  EXPECT_THAT(resolved_name1.local_name, VecU8Is("test"));
  EXPECT_THAT(resolved_name1.namespace_uri, VecU8Is("http://some.org"));

  // Attributes:
  Attributes attrs = event1.attrs();

  // 1) other:b='c'
  ResultAttribute attr_result1 = attrs.next_attribute();
  ASSERT_TRUE(attr_result1.has_value());
  std::optional<Attribute> opt_attr1 = std::move(attr_result1).value();
  ASSERT_TRUE(opt_attr1.has_value());
  Attribute attribute1 = std::move(*opt_attr1);
  EXPECT_THAT(attribute1.value(), VecU8Is("c"));
  EXPECT_THAT(attribute1.local_name(), VecU8Is("b"));
  EXPECT_THAT(attribute1.namespace_prefix(), Optional(VecU8Is("other")));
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
  EXPECT_THAT(attribute2.key(), VecU8Is("xmlns:some"));
  EXPECT_THAT(attribute2.local_name(), VecU8Is("some"));
  EXPECT_THAT(attribute2.namespace_prefix(), Optional(VecU8Is("xmlns")));
  EXPECT_THAT(attribute2.value(), VecU8Is("http://some.org"));

  // 3) xmlns:other
  ResultAttribute attr_result3 = attrs.next_attribute();
  ASSERT_TRUE(attr_result3.has_value());
  std::optional<Attribute> opt_attr3 = std::move(attr_result3).value();
  ASSERT_TRUE(opt_attr3.has_value());
  Attribute attribute3 = std::move(*opt_attr3);
  EXPECT_THAT(attribute3.key(), VecU8Is("xmlns:other"));
  EXPECT_THAT(attribute3.local_name(), VecU8Is("other"));
  EXPECT_THAT(attribute3.namespace_prefix(), Optional(VecU8Is("xmlns")));
  EXPECT_THAT(attribute3.value(), VecU8Is("http://other.com"));

  // 4) xmlns
  ResultAttribute attr_result4 = attrs.next_attribute();
  ASSERT_TRUE(attr_result4.has_value());
  std::optional<Attribute> opt_attr4 = std::move(attr_result4).value();
  ASSERT_TRUE(opt_attr4.has_value());
  Attribute attribute4 = std::move(*opt_attr4);
  EXPECT_THAT(attribute4.key(), VecU8Is("xmlns"));
  EXPECT_THAT(attribute4.local_name(), VecU8Is("xmlns"));
  EXPECT_EQ(attribute4.namespace_prefix(), std::nullopt);
  EXPECT_THAT(attribute4.value(), VecU8Is("example"));

  // 5) xmlns:-
  ResultAttribute attr_result5 = attrs.next_attribute();
  ASSERT_TRUE(attr_result5.has_value());
  std::optional<Attribute> opt_attr5 = std::move(attr_result5).value();
  ASSERT_TRUE(opt_attr5.has_value());
  Attribute attribute5 = std::move(*opt_attr5);
  EXPECT_THAT(attribute5.key(), VecU8Is("xmlns:-"));
  EXPECT_THAT(attribute5.local_name(), VecU8Is("-"));
  EXPECT_THAT(attribute5.namespace_prefix(), Optional(VecU8Is("xmlns")));
  EXPECT_THAT(attribute5.value(), VecU8Is("invalid"));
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
  ASSERT_TRUE(rs::holds_alternative<EventType::Text>(event2.event_type()));
  EXPECT_THAT(event2.content(), VecU8Is("inner"));

  // </test>
  ResultXmlEvent result3 = reader.next_event();
  ASSERT_TRUE(result3.has_value());
  XmlEvent event3 = std::move(result3).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::End>(event3.event_type()));
  EXPECT_TRUE(event3.local_name_valid);
  EXPECT_TRUE(event3.prefix_valid);
  EXPECT_THAT(event3.local_name(), VecU8Is("test"));
  EXPECT_THAT(event3.namespace_prefix(), Optional(VecU8Is("some")));
  ResultResolvedName resolved_result3 = reader.resolve_tag(event3.qname());
  ASSERT_TRUE(resolved_result3.has_value());
  ResolvedName resolved_name3 = std::move(resolved_result3).value();
  EXPECT_THAT(resolved_name3.local_name, VecU8Is("test"));
  EXPECT_THAT(resolved_name3.namespace_uri, VecU8Is("http://some.org"));

  // EOF
  ResultXmlEvent result4_final = reader.next_event();
  ASSERT_TRUE(result4_final.has_value());
  XmlEvent event4_final = std::move(result4_final).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Eof>(event4_final.event_type()));
}

struct Substrings {
  absl::string_view inner;
  absl::string_view outer;
};

absl::StatusOr<Substrings> RangeToString(Range range, absl::string_view base) {
  if (range.outer_begin >= base.size()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Range start ", range.outer_begin,
                     " is out of bounds for base of size ", base.size()));
  }
  if (range.outer_end > base.size()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Range end ", range.outer_end,
                     " is out of bounds for base of size ", base.size()));
  }
  if (range.outer_begin > range.outer_end) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Range start ", range.outer_begin, " > end ", range.outer_end));
  }
  return Substrings{.inner = base.substr(range.inner_begin,
                                         range.inner_end - range.inner_begin),
                    .outer = base.substr(range.outer_begin,
                                         range.outer_end - range.outer_begin)};
}

using QuickReaderBindingsSubtreeRangeTest =
    ::testing::TestWithParam<absl::string_view>;

TEST_P(QuickReaderBindingsSubtreeRangeTest, SubtreeRange) {
  static constexpr absl::string_view kBody =
      "<outer><middle><inner>X</inner></middle><empty/></outer>";
  const std::string xml = absl::StrCat(GetParam(), kBody);
  std::optional<rs_std::StrRef> str_ref = rs_std::StrRef::FromUtf8(xml);
  ASSERT_TRUE(str_ref.has_value());

  ResultQuickReader reader_result = QuickReader::create(*str_ref);
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  // <outer>
  ResultXmlEvent result1 = reader.next_event();
  ASSERT_TRUE(result1.has_value());
  XmlEvent event1 = std::move(result1).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Start>(event1.event_type()));
  EXPECT_THAT(event1.local_name(), VecU8Is("outer"));
  auto range_result1 = reader.subtree_range();
  ASSERT_TRUE(range_result1.has_value());
  std::optional<rust::Range> opt_range1 =
      std::move(range_result1).value();
  ASSERT_TRUE(opt_range1.has_value());
  EXPECT_THAT(RangeToString(std::move(*opt_range1), xml),
              IsOkAndHolds(FieldsAre(
                  Eq("<middle><inner>X</inner></middle><empty/>"), Eq(kBody))));

  // <middle>
  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Start>(event2.event_type()));
  EXPECT_THAT(event2.local_name(), VecU8Is("middle"));
  auto range_result2 = reader.subtree_range();
  ASSERT_TRUE(range_result2.has_value());
  std::optional<rust::Range> opt_range2 =
      std::move(range_result2).value();
  ASSERT_TRUE(opt_range2.has_value());
  EXPECT_THAT(RangeToString(std::move(*opt_range2), xml),
              IsOkAndHolds(FieldsAre(Eq("<inner>X</inner>"),
                                     Eq("<middle><inner>X</inner></middle>"))));

  // <inner>
  ResultXmlEvent result3 = reader.next_event();
  ASSERT_TRUE(result3.has_value());
  XmlEvent event3 = std::move(result3).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Start>(event3.event_type()));
  EXPECT_THAT(event3.local_name(), VecU8Is("inner"));
  auto range_result3 = reader.subtree_range();
  ASSERT_TRUE(range_result3.has_value());
  std::optional<rust::Range> opt_range3 =
      std::move(range_result3).value();
  ASSERT_TRUE(opt_range3.has_value());
  EXPECT_THAT(RangeToString(std::move(*opt_range3), xml),
              IsOkAndHolds(FieldsAre(Eq("X"), Eq("<inner>X</inner>"))));

  std::optional<XmlEvent> loop_event;
  do {
    ResultXmlEvent result = reader.next_event();
    ASSERT_TRUE(result.has_value());
    loop_event = std::move(result).value();
  } while (!rs::holds_alternative<EventType::Empty>(loop_event->event_type()));

  // <empty/>
  EXPECT_THAT(loop_event->local_name(), VecU8Is("empty"));
  auto range_result4 = reader.subtree_range();
  ASSERT_TRUE(range_result4.has_value());
  std::optional<rust::Range> opt_range4 =
      std::move(range_result4).value();
  ASSERT_TRUE(opt_range4.has_value());
  EXPECT_THAT(RangeToString(std::move(*opt_range4), xml),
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
  ASSERT_TRUE(rs::holds_alternative<EventType::Empty>(event1.event_type()));
  EXPECT_THAT(event1.local_name(), VecU8Is("a"));

  auto range_result = reader.subtree_range();
  ASSERT_TRUE(range_result.has_value());
  std::optional<rust::Range> opt_range =
      std::move(range_result).value();
  EXPECT_EQ(opt_range, std::nullopt);

  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Eof>(event2.event_type()));
}

TEST(QuickReaderBindingsTests, Content) {
  static constexpr absl::string_view kXml =
      "<?xml version = '1.0' ?><a><![CDATA[ CDATA section ]]>text<?processing "
      "instruction >:-<~ ?><!-- comment -->&myentity;</a>";

  ResultQuickReader reader_result = QuickReader::create(rs_std::StrRef(kXml));
  ASSERT_TRUE(reader_result.has_value());
  QuickReader reader = std::move(reader_result).value();

  ResultXmlEvent result1 = reader.next_event();
  ASSERT_TRUE(result1.has_value());
  XmlEvent event1 = std::move(result1).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Decl>(event1.event_type()));
  EXPECT_THAT(event1.content(), VecU8Is("xml version = '1.0' "));

  ResultXmlEvent result2 = reader.next_event();
  ASSERT_TRUE(result2.has_value());
  XmlEvent event2 = std::move(result2).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Start>(event2.event_type()));

  ResultXmlEvent result3 = reader.next_event();
  ASSERT_TRUE(result3.has_value());
  XmlEvent event3 = std::move(result3).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::CData>(event3.event_type()));
  EXPECT_THAT(event3.content(), VecU8Is(" CDATA section "));

  ResultXmlEvent result4 = reader.next_event();
  ASSERT_TRUE(result4.has_value());
  XmlEvent event4 = std::move(result4).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Text>(event4.event_type()));
  EXPECT_THAT(event4.content(), VecU8Is("text"));

  ResultXmlEvent result5 = reader.next_event();
  ASSERT_TRUE(result5.has_value());
  XmlEvent event5 = std::move(result5).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::PI>(event5.event_type()));
  EXPECT_THAT(event5.content(), VecU8Is("processing instruction >:-<~ "));

  ResultXmlEvent result6 = reader.next_event();
  ASSERT_TRUE(result6.has_value());
  XmlEvent event6 = std::move(result6).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Comment>(event6.event_type()));
  EXPECT_THAT(event6.content(), VecU8Is(" comment "));

  ResultXmlEvent result7 = reader.next_event();
  ASSERT_TRUE(result7.has_value());
  XmlEvent event7 = std::move(result7).value();
  ASSERT_TRUE(
      rs::holds_alternative<EventType::GeneralRef>(event7.event_type()));
  EXPECT_THAT(event7.content(), VecU8Is("myentity"));

  ResultXmlEvent result8 = reader.next_event();
  ASSERT_TRUE(result8.has_value());
  XmlEvent event8 = std::move(result8).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::End>(event8.event_type()));

  ResultXmlEvent result9 = reader.next_event();
  ASSERT_TRUE(result9.has_value());
  XmlEvent event9 = std::move(result9).value();
  ASSERT_TRUE(rs::holds_alternative<EventType::Eof>(event9.event_type()));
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
  ResultQuickReader reader_result = QuickReader::create(*str_ref);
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
    ResultQuickReader reader_result = QuickReader::create(*str_ref);
    EXPECT_FALSE(reader_result.has_value());
  }
  EXPECT_FALSE(rs_std::StrRef::FromUtf8("<a>&\xed\xa0\x80;</a>").has_value());

  for (absl::string_view xml : {absl::string_view("<a>&#0;</a>"),
                                absl::string_view("<a>&#xFFFF;</a>")}) {
    std::optional<rs_std::StrRef> str_ref = rs_std::StrRef::FromUtf8(xml);
    ASSERT_TRUE(str_ref.has_value());
    ResultQuickReader reader_result = QuickReader::create(*str_ref);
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
    ResultQuickReader reader_result = QuickReader::create(*str_ref);
    ASSERT_TRUE(reader_result.has_value());
    QuickReader reader = std::move(reader_result).value();
    ResultXmlEvent start_result = reader.next_event();
    ASSERT_TRUE(start_result.has_value());
    XmlEvent event = std::move(start_result).value();
    Attributes attrs = event.attrs();
    ResultAttribute attr_result = attrs.next_attribute();
    EXPECT_FALSE(attr_result.has_value());
  }
}

}  // namespace security::xml
