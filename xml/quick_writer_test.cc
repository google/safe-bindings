#include "quick_writer.h"

#include <string>
#include <utility>
#include <variant>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "quick_reader.h"

namespace security::xml {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::testing::IsEmpty;

TEST(QuickWriterTest, StreamingApiWritesExpectedXml) {
  QuickWriter writer;

  ASSERT_THAT(writer.StartDocument(), IsOk());
  ASSERT_THAT(writer.StartElement("root"), IsOk());
  ASSERT_THAT(writer.AddAttribute("id", "42"), IsOk());
  ASSERT_THAT(writer.StartElement("child"), IsOk());
  ASSERT_THAT(writer.WriteText("Hello & Welcome"), IsOk());
  ASSERT_THAT(writer.EndElement("child"), IsOk());
  ASSERT_THAT(writer.WriteEmptyElement("leaf"), IsOk());
  ASSERT_THAT(writer.WriteComment("comment text"), IsOk());
  ASSERT_THAT(writer.EndElement("root"), IsOk());

  static constexpr absl::string_view kExpected =
      R"(<?xml version="1.0" encoding="UTF-8"?><root id="42"><child>Hello &amp; Welcome</child><leaf/><!--comment text--></root>)";
  EXPECT_THAT(writer.Content(), IsOkAndHolds(kExpected));
}

TEST(QuickWriterTest, CacheInvalidatedOnStreamingWriteOperations) {
  QuickWriter writer;

  EXPECT_THAT(writer.Content(), IsOkAndHolds(IsEmpty()));

  ASSERT_THAT(writer.StartDocument(), IsOk());
  EXPECT_THAT(writer.Content(),
              IsOkAndHolds(R"(<?xml version="1.0" encoding="UTF-8"?>)"));

  ASSERT_THAT(writer.StartElement("root"), IsOk());
  EXPECT_THAT(writer.Content(),
              IsOkAndHolds(R"(<?xml version="1.0" encoding="UTF-8"?><root>)"));

  ASSERT_THAT(writer.WriteText("text"), IsOk());
  EXPECT_THAT(
      writer.Content(),
      IsOkAndHolds(R"(<?xml version="1.0" encoding="UTF-8"?><root>text)"));

  ASSERT_THAT(writer.WriteCData("cdata"), IsOk());
  EXPECT_THAT(
      writer.Content(),
      IsOkAndHolds(
          R"(<?xml version="1.0" encoding="UTF-8"?><root>text<![CDATA[cdata]]>)"));

  ASSERT_THAT(writer.WriteComment("comment"), IsOk());
  EXPECT_THAT(
      writer.Content(),
      IsOkAndHolds(
          R"(<?xml version="1.0" encoding="UTF-8"?><root>text<![CDATA[cdata]]><!--comment-->)"));

  ASSERT_THAT(writer.WriteProcessingInstruction("target pi"), IsOk());
  EXPECT_THAT(
      writer.Content(),
      IsOkAndHolds(
          R"(<?xml version="1.0" encoding="UTF-8"?><root>text<![CDATA[cdata]]><!--comment--><?target pi?>)"));

  ASSERT_THAT(writer.WriteGeneralReference("customRef"), IsOk());
  EXPECT_THAT(
      writer.Content(),
      IsOkAndHolds(
          R"(<?xml version="1.0" encoding="UTF-8"?><root>text<![CDATA[cdata]]><!--comment--><?target pi?>&customRef;)"));

  ASSERT_THAT(writer.WriteEmptyElement("leaf"), IsOk());
  EXPECT_THAT(
      writer.Content(),
      IsOkAndHolds(
          R"(<?xml version="1.0" encoding="UTF-8"?><root>text<![CDATA[cdata]]><!--comment--><?target pi?>&customRef;<leaf/>)"));

  ASSERT_THAT(writer.EndElement("root"), IsOk());
  EXPECT_THAT(
      writer.Content(),
      IsOkAndHolds(
          R"(<?xml version="1.0" encoding="UTF-8"?><root>text<![CDATA[cdata]]><!--comment--><?target pi?>&customRef;<leaf/></root>)"));
}

TEST(QuickWriterTest, CacheInvalidatedOnAddAttribute) {
  QuickWriter writer;
  EXPECT_THAT(writer.Content(), IsOkAndHolds(IsEmpty()));

  ASSERT_THAT(writer.StartElement("root"), IsOk());
  ASSERT_THAT(writer.AddAttribute("id", "42"), IsOk());
  EXPECT_THAT(writer.Content(), IsOkAndHolds(R"(<root id="42">)"));
}

TEST(QuickWriterTest, CacheInvalidatedOnWriteEvent) {
  static constexpr absl::string_view kInputXml =
      R"(<?xml version="1.0" encoding="UTF-8"?><root id="42"><child>text</child></root>)";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kInputXml);
  ASSERT_THAT(reader, IsOk());
  QuickWriter writer;

  EXPECT_THAT(writer.Content(), IsOkAndHolds(IsEmpty()));

  std::string previous_content;
  while (true) {
    absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    if (std::holds_alternative<QuickReader::Eof>(*event)) {
      break;
    }
    ASSERT_THAT(writer.WriteEvent(*event), IsOk());
    absl::StatusOr<std::string> current_content = writer.Content();
    ASSERT_THAT(current_content, IsOk());
    EXPECT_NE(*current_content, previous_content);
    previous_content = *std::move(current_content);
  }

  EXPECT_THAT(writer.Content(), IsOkAndHolds(kInputXml));
}

TEST(QuickWriterTest, ConfigOptions) {
  QuickWriter::Config config;
  config.add_space_before_slash_in_empty_elements = true;
  config.perform_indent = true;
  config.indent_char = ' ';
  config.indent_size = 2;

  QuickWriter writer(config);
  ASSERT_THAT(writer.StartElement("root"), IsOk());
  ASSERT_THAT(writer.WriteEmptyElement("child"), IsOk());
  ASSERT_THAT(writer.EndElement("root"), IsOk());

  static constexpr absl::string_view kExpected = "<root>\n  <child />\n</root>";
  EXPECT_THAT(writer.Content(), IsOkAndHolds(kExpected));
}

TEST(QuickWriterTest, ConfigNonStandardTabIndentation) {
  QuickWriter::Config config;
  config.add_space_before_slash_in_empty_elements = false;
  config.perform_indent = true;
  config.indent_char = '\t';
  config.indent_size = 1;

  QuickWriter writer(config);
  ASSERT_THAT(writer.StartElement("root"), IsOk());
  ASSERT_THAT(writer.StartElement("child"), IsOk());
  ASSERT_THAT(writer.WriteEmptyElement("grandchild"), IsOk());
  ASSERT_THAT(writer.EndElement("child"), IsOk());
  ASSERT_THAT(writer.EndElement("root"), IsOk());

  static constexpr absl::string_view kExpected =
      "<root>\n\t<child>\n\t\t<grandchild/>\n\t</child>\n</root>";
  EXPECT_THAT(writer.Content(), IsOkAndHolds(kExpected));
}

TEST(QuickWriterTest, ConfigNonStandardIndentCharAndSize) {
  QuickWriter::Config config;
  config.add_space_before_slash_in_empty_elements = true;
  config.perform_indent = true;
  config.indent_char = '.';
  config.indent_size = 4;

  QuickWriter writer(config);
  ASSERT_THAT(writer.StartElement("root"), IsOk());
  ASSERT_THAT(writer.StartElement("child"), IsOk());
  ASSERT_THAT(writer.WriteEmptyElement("grandchild"), IsOk());
  ASSERT_THAT(writer.EndElement("child"), IsOk());
  ASSERT_THAT(writer.EndElement("root"), IsOk());

  static constexpr absl::string_view kExpected =
      "<root>\n....<child>\n........<grandchild />\n....</child>\n</root>";
  EXPECT_THAT(writer.Content(), IsOkAndHolds(kExpected));
}

TEST(QuickWriterTest, ConfigDisabledIndentWithSpaceInEmptyElements) {
  QuickWriter::Config config;
  config.add_space_before_slash_in_empty_elements = true;
  config.perform_indent = false;
  config.indent_char = '\t';
  config.indent_size = 4;

  QuickWriter writer(config);
  ASSERT_THAT(writer.StartElement("root"), IsOk());
  ASSERT_THAT(writer.StartElement("child"), IsOk());
  ASSERT_THAT(writer.WriteEmptyElement("grandchild"), IsOk());
  ASSERT_THAT(writer.EndElement("child"), IsOk());
  ASSERT_THAT(writer.EndElement("root"), IsOk());

  static constexpr absl::string_view kExpected =
      "<root><child><grandchild /></child></root>";
  EXPECT_THAT(writer.Content(), IsOkAndHolds(kExpected));
}

TEST(QuickWriterTest, DefaultConstructorMatchesConfigConstructor) {
  QuickWriter default_writer;
  QuickWriter config_writer((QuickWriter::Config()));

  ASSERT_THAT(default_writer.StartElement("root"), IsOk());
  ASSERT_THAT(default_writer.WriteEmptyElement("child"), IsOk());
  ASSERT_THAT(default_writer.EndElement("root"), IsOk());

  ASSERT_THAT(config_writer.StartElement("root"), IsOk());
  ASSERT_THAT(config_writer.WriteEmptyElement("child"), IsOk());
  ASSERT_THAT(config_writer.EndElement("root"), IsOk());

  absl::StatusOr<std::string> default_content = default_writer.Content();
  ASSERT_THAT(default_content, IsOk());
  absl::StatusOr<std::string> config_content = config_writer.Content();
  ASSERT_THAT(config_content, IsOk());
  EXPECT_EQ(*default_content, *config_content);
}

TEST(QuickWriterTest, StreamingApiEscapesAttrValues) {
  QuickWriter writer;

  ASSERT_THAT(writer.StartDocument(), IsOk());
  ASSERT_THAT(writer.StartElement("a"), IsOk());
  ASSERT_THAT(writer.AddAttribute("b", "c&d"), IsOk());
  ASSERT_THAT(writer.EndElement("a"), IsOk());

  static constexpr absl::string_view kExpected =
      R"(<?xml version="1.0" encoding="UTF-8"?><a b="c&amp;d"></a>)";
  EXPECT_THAT(writer.Content(), IsOkAndHolds(kExpected));
}

TEST(QuickWriterTest, QuickReaderToQuickWriterRoundTrip) {
  static constexpr absl::string_view kInputXml =
      R"(<?xml version="1.0" encoding="UTF-8"?><library name="central"><book author="Ada">Computing Engine</book><foo></foo><!--catalog entry--></library>)";

  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kInputXml);
  ASSERT_THAT(reader, IsOk());
  QuickWriter writer;

  static constexpr int kMaxEvents = 1000;
  for (int i = 0; i < kMaxEvents; ++i) {
    absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    if (std::holds_alternative<QuickReader::Eof>(*event)) {
      break;
    }
    ASSERT_THAT(writer.WriteEvent(*event), IsOk());
    ASSERT_LT(i, kMaxEvents - 1)
        << "Exceeded maximum event count (" << kMaxEvents << ") without Eof";
  }

  EXPECT_THAT(writer.Content(), IsOkAndHolds(kInputXml));
}

TEST(QuickWriterTest, WriteEventWithMultipleAttributes) {
  static constexpr absl::string_view kInputXml =
      R"(<element first="1" second="2" third="3"></element>)";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kInputXml);
  ASSERT_THAT(reader, IsOk());
  QuickWriter writer;

  while (true) {
    absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    if (std::holds_alternative<QuickReader::Eof>(*event)) {
      break;
    }
    ASSERT_THAT(writer.WriteEvent(*event), IsOk());
  }

  EXPECT_THAT(writer.Content(), IsOkAndHolds(kInputXml));
}

TEST(QuickWriterTest, WriteEventWithSelfClosingTagAndMultipleAttributes) {
  static constexpr absl::string_view kInputXml =
      R"(<leaf id="42" name="test" enabled="true"/>)";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kInputXml);
  ASSERT_THAT(reader, IsOk());
  QuickWriter writer;

  while (true) {
    absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    if (std::holds_alternative<QuickReader::Eof>(*event)) {
      break;
    }
    ASSERT_THAT(writer.WriteEvent(*event), IsOk());
  }

  static constexpr absl::string_view kExpected =
      R"(<leaf id="42" name="test" enabled="true"></leaf>)";
  EXPECT_THAT(writer.Content(), IsOkAndHolds(kExpected));
}

TEST(QuickWriterTest, QuickReaderToQuickWriterRoundTripNonStandardEntity) {
  static constexpr absl::string_view kInputXml =
      R"(<?xml version="1.0" encoding="UTF-8"?><message>&customEntity;</message>)";

  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kInputXml);
  ASSERT_THAT(reader, IsOk());
  QuickWriter writer;

  static constexpr int kMaxEvents = 1000;
  for (int i = 0; i < kMaxEvents; ++i) {
    absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    if (std::holds_alternative<QuickReader::Eof>(*event)) {
      break;
    }
    ASSERT_THAT(writer.WriteEvent(*event), IsOk());
    ASSERT_LT(i, kMaxEvents - 1)
        << "Exceeded maximum event count (" << kMaxEvents << ") without Eof";
  }

  EXPECT_THAT(writer.Content(), IsOkAndHolds(kInputXml));
}

// While a round trip should generally work, empty tags can be written in two
// ways: <empty/> and <empty></empty>. The writer currently only supports the
// latter.
TEST(QuickWriterTest, QuickReaderToQuickWriterRoundTripEmptyElement) {
  static constexpr absl::string_view kInputXml = R"(<empty/>)";

  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kInputXml);
  ASSERT_THAT(reader, IsOk());
  QuickWriter writer;

  static constexpr int kMaxEvents = 10;
  for (int i = 0; i < kMaxEvents; ++i) {
    absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    if (std::holds_alternative<QuickReader::Eof>(*event)) {
      break;
    }
    ASSERT_THAT(writer.WriteEvent(*event), IsOk());
    ASSERT_LT(i, kMaxEvents - 1)
        << "Exceeded maximum event count (" << kMaxEvents << ") without Eof";
  }

  EXPECT_THAT(writer.Content(), IsOkAndHolds("<empty></empty>"));
}

}  // namespace
}  // namespace security::xml
