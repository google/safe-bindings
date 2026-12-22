#include "quick_writer.h"

#include <cstddef>
#include <ios>
#include <sstream>
#include <string>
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
#include "quick_reader.h"

namespace security::xml {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::ElementsAre;
using ::testing::Gt;
using ::testing::HasSubstr;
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

TEST(QuickWriterTest, CreateValidatesDefaultAndCustomEncodings) {
  absl::StatusOr<QuickWriter> default_writer = QuickWriter::Create();
  ASSERT_THAT(default_writer, IsOk());
  EXPECT_THAT(default_writer->OutputEncoding(), IsOkAndHolds("UTF-8"));

  QuickWriter::Config latin1_config;
  latin1_config.output_encoding = "latin1";
  absl::StatusOr<QuickWriter> latin1_writer =
      QuickWriter::Create(latin1_config);
  ASSERT_THAT(latin1_writer, IsOk());
  EXPECT_THAT(latin1_writer->OutputEncoding(), IsOkAndHolds("ISO-8859-1"));

  QuickWriter::Config bad_config;
  bad_config.output_encoding = "NOT-A-REAL-ENCODING";
  EXPECT_THAT(QuickWriter::Create(bad_config),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Unsupported output encoding")));

  QuickWriter::Config empty_config;
  empty_config.output_encoding = "";
  EXPECT_THAT(QuickWriter::Create(empty_config),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickWriterTest, LegacyConstructorFailsClosedOnInvalidEncoding) {
  QuickWriter::Config bad_config;
  bad_config.output_encoding = "BOGUS-ENC";
  QuickWriter writer(bad_config);

  EXPECT_THAT(writer.OutputEncoding(),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer.StartDocument(),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer.StartElement("root"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer.Flush(), StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer.Content(), StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer.TakeContent(),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer.ClearBuffer(),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer.Reset(), StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickWriterTest, Iso88591OutputEncodingAndCharRefs) {
  QuickWriter::Config config;
  config.output_encoding = "ISO-8859-1";
  absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
  ASSERT_THAT(writer, IsOk());

  ASSERT_THAT(writer->StartDocument(), IsOk());
  ASSERT_THAT(writer->StartElement("root"), IsOk());
  ASSERT_THAT(writer->AddAttribute("author", "Urs H\xC3\xB6lzle \xE2\x82\xAC"),
              IsOk());
  ASSERT_THAT(writer->WriteText("r\xC3\xA9sum\xC3\xA9 & \xE2\x82\xAC"), IsOk());
  ASSERT_THAT(writer->EndElement("root"), IsOk());

  // ö -> 0xF6, é -> 0xE9 in ISO-8859-1; € (U+20AC) is unmappable -> &#x20AC;.
  const std::string expected =
      "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>"
      "<root author=\"Urs H\xF6lzle &#x20AC;\">"
      "r\xE9sum\xE9 &amp; &#x20AC;</root>";
  EXPECT_THAT(writer->Content(), IsOkAndHolds(expected));
}

TEST(QuickWriterTest, UsAsciiOutputEncodingEscapesNonAscii) {
  QuickWriter::Config config;
  config.output_encoding = "ascii";
  absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
  ASSERT_THAT(writer, IsOk());
  EXPECT_THAT(writer->OutputEncoding(), IsOkAndHolds("US-ASCII"));

  ASSERT_THAT(writer->StartDocument(), IsOk());
  ASSERT_THAT(writer->StartElement("p"), IsOk());
  ASSERT_THAT(writer->AddAttribute("title", "caf\xC3\xA9"), IsOk());
  ASSERT_THAT(writer->WriteText("caf\xC3\xA9 \xF0\x9F\x98\x80"), IsOk());
  ASSERT_THAT(writer->EndElement("p"), IsOk());

  EXPECT_THAT(writer->Content(),
              IsOkAndHolds(R"(<?xml version="1.0" encoding="US-ASCII"?>)"
                           R"(<p title="caf&#xE9;">caf&#xE9; &#x1F600;</p>)"));
}

TEST(QuickWriterTest, Windows1252OutputEncodingEncodesEuroDirectly) {
  QuickWriter::Config config;
  config.output_encoding = "windows-1252";
  absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
  ASSERT_THAT(writer, IsOk());

  ASSERT_THAT(writer->StartDocument(), IsOk());
  ASSERT_THAT(writer->StartElement("price"), IsOk());
  ASSERT_THAT(writer->WriteText("\xE2\x82\xAC"
                                "10 \xF0\x9F\x98\x80"),
              IsOk());
  ASSERT_THAT(writer->EndElement("price"), IsOk());

  const std::string expected =
      "<?xml version=\"1.0\" encoding=\"windows-1252\"?>"
      "<price>\x80"
      "10 &#x1F600;</price>";
  EXPECT_THAT(writer->Content(), IsOkAndHolds(expected));
}

TEST(QuickWriterTest, ShiftJisOutputEncoding) {
  QuickWriter::Config config;
  config.output_encoding = "Shift_JIS";
  absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
  ASSERT_THAT(writer, IsOk());
  EXPECT_THAT(writer->OutputEncoding(), IsOkAndHolds("Shift_JIS"));

  ASSERT_THAT(writer->StartDocument(), IsOk());
  ASSERT_THAT(writer->StartElement("jp"), IsOk());
  // "日本語" (U+65E5 U+672C U+8A9E) in Shift_JIS: 93 FA 96 7B 8C EA.
  ASSERT_THAT(writer->WriteText("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E"),
              IsOk());
  ASSERT_THAT(writer->EndElement("jp"), IsOk());

  const std::string expected =
      "<?xml version=\"1.0\" encoding=\"Shift_JIS\"?>"
      "<jp>\x93\xFA\x96\x7B\x8C\xEA</jp>";
  EXPECT_THAT(writer->Content(), IsOkAndHolds(expected));
}

TEST(QuickWriterTest, Utf16WithBomAndUtf16BeWithoutBom) {
  QuickWriter::Config utf16_config;
  utf16_config.output_encoding = "UTF-16";
  absl::StatusOr<QuickWriter> utf16_writer = QuickWriter::Create(utf16_config);
  ASSERT_THAT(utf16_writer, IsOk());
  EXPECT_THAT(utf16_writer->OutputEncoding(), IsOkAndHolds("UTF-16"));

  // Empty document should not emit a stray BOM.
  EXPECT_THAT(utf16_writer->Content(), IsOkAndHolds(IsEmpty()));

  ASSERT_THAT(utf16_writer->StartElement("a"), IsOk());
  ASSERT_THAT(utf16_writer->EndElement("a"), IsOk());
  const std::string expected_utf16(
      "\xFF\xFE"
      "<\0a\0>\0<\0/\0a\0>\0",
      16);
  EXPECT_THAT(utf16_writer->Content(), IsOkAndHolds(expected_utf16));

  QuickWriter::Config utf16be_config;
  utf16be_config.output_encoding = "UTF-16BE";
  absl::StatusOr<QuickWriter> utf16be_writer =
      QuickWriter::Create(utf16be_config);
  ASSERT_THAT(utf16be_writer, IsOk());
  ASSERT_THAT(utf16be_writer->StartElement("a"), IsOk());
  ASSERT_THAT(utf16be_writer->EndElement("a"), IsOk());
  const std::string expected_utf16be("\0<\0a\0>\0<\0/\0a\0>", 14);
  EXPECT_THAT(utf16be_writer->Content(), IsOkAndHolds(expected_utf16be));
}

TEST(QuickWriterTest, UnmappableMarkupCharactersFailWithoutCorruptingOutput) {
  QuickWriter::Config config;
  config.output_encoding = "US-ASCII";
  absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
  ASSERT_THAT(writer, IsOk());

  ASSERT_THAT(writer->StartElement("root"), IsOk());
  EXPECT_THAT(writer->AddAttribute("k\xC3\xA9y", "val"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteComment("caf\xC3\xA9"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteCData("caf\xC3\xA9"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteProcessingInstruction("target caf\xC3\xA9"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteGeneralReference("ref\xC3\xA9"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->StartElement("tag\xC3\xA9"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteEmptyElement("tag\xC3\xA9"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->EndElement("tag\xC3\xA9"),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // Previous open tag should remain intact and accept attributes cleanly.
  ASSERT_THAT(writer->AddAttribute("ok", "true"), IsOk());
  ASSERT_THAT(writer->EndElement("root"), IsOk());
  EXPECT_THAT(writer->Content(), IsOkAndHolds(R"(<root ok="true"></root>)"));
}

TEST(QuickWriterTest, WriteEventTranscodesUtf8ReaderToIso88591) {
  static constexpr absl::string_view kUtf8Input =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<doc attr=\"H\xC3\xB6lzle \xE2\x82\xAC\">"
      "caf\xC3\xA9 &amp; \xE2\x82\xAC</doc>";
  absl::StatusOr<QuickReader> reader = QuickReader::CreateBorrowing(kUtf8Input);
  ASSERT_THAT(reader, IsOk());

  QuickWriter::Config config;
  config.output_encoding = "ISO-8859-1";
  absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
  ASSERT_THAT(writer, IsOk());

  while (true) {
    absl::StatusOr<QuickReader::Event> event = reader->NextEvent();
    ASSERT_THAT(event, IsOk());
    if (std::holds_alternative<QuickReader::Eof>(*event)) {
      break;
    }
    ASSERT_THAT(writer->WriteEvent(*event), IsOk());
  }

  const std::string expected =
      "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>"
      "<doc attr=\"H\xF6lzle &#x20AC;\">caf\xE9 &amp; &#x20AC;</doc>";
  EXPECT_THAT(writer->Content(), IsOkAndHolds(expected));
}

TEST(QuickWriterTest, TakeContentAndClearBufferPreserveDocumentState) {
  QuickWriter::Config config;
  config.perform_indent = true;
  config.indent_char = ' ';
  config.indent_size = 2;

  absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
  ASSERT_THAT(writer, IsOk());

  ASSERT_THAT(writer->StartElement("root"), IsOk());
  EXPECT_THAT(writer->TakeContent(), IsOkAndHolds("<root>"));
  EXPECT_THAT(writer->Content(), IsOkAndHolds(IsEmpty()));

  ASSERT_THAT(writer->WriteEmptyElement("first"), IsOk());
  EXPECT_THAT(writer->TakeContent(), IsOkAndHolds("\n  <first/>"));

  // ClearBuffer drops buffered bytes while keeping indentation depth intact.
  ASSERT_THAT(writer->WriteEmptyElement("discarded"), IsOk());
  ASSERT_THAT(writer->ClearBuffer(), IsOk());
  EXPECT_THAT(writer->Content(), IsOkAndHolds(IsEmpty()));

  ASSERT_THAT(writer->WriteEmptyElement("second"), IsOk());
  ASSERT_THAT(writer->EndElement("root"), IsOk());
  EXPECT_THAT(writer->TakeContent(), IsOkAndHolds("\n  <second/>\n</root>"));
  EXPECT_THAT(writer->TakeContent(), IsOkAndHolds(IsEmpty()));
}

TEST(QuickWriterTest, ResetStartsFreshDocumentIncludingIndentationAndBom) {
  QuickWriter::Config config;
  config.perform_indent = true;
  config.indent_size = 2;
  config.output_encoding = "UTF-16";

  absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
  ASSERT_THAT(writer, IsOk());

  // Leave an unclosed nested element before resetting.
  ASSERT_THAT(writer->StartElement("aborted"), IsOk());
  ASSERT_THAT(writer->StartElement("nested"), IsOk());
  ASSERT_THAT(writer->Reset(), IsOk());

  ASSERT_THAT(writer->StartElement("fresh"), IsOk());
  ASSERT_THAT(writer->EndElement("fresh"), IsOk());

  const std::string expected(
      "\xFF\xFE"
      "<\0f\0r\0e\0s\0h\0>\0\n\0<\0/\0f\0r\0e\0s\0h\0>\0",
      34);
  EXPECT_THAT(writer->Content(), IsOkAndHolds(expected));
}

TEST(QuickWriterTest, CreateWithSinkRejectsNullSink) {
  EXPECT_THAT(QuickWriter::CreateWithSink(nullptr),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(QuickWriterTest, StreamingSinkDeliversIncrementalChunks) {
  std::vector<std::string> chunks;
  std::string combined;
  QuickWriter::Config config;
  config.flush_threshold_bytes = 16;

  absl::StatusOr<QuickWriter> writer = QuickWriter::CreateWithSink(
      [&chunks, &combined](absl::string_view chunk) -> absl::Status {
        EXPECT_FALSE(chunk.empty());
        chunks.emplace_back(chunk);
        absl::StrAppend(&combined, chunk);
        return absl::OkStatus();
      },
      config);
  ASSERT_THAT(writer, IsOk());

  ASSERT_THAT(writer->StartDocument(), IsOk());
  ASSERT_THAT(writer->StartElement("root"), IsOk());
  ASSERT_THAT(writer->AddAttribute("id", "1"), IsOk());
  for (int i = 0; i < 10; ++i) {
    ASSERT_THAT(writer->StartElement("item"), IsOk());
    ASSERT_THAT(writer->AddAttribute("idx", absl::StrCat(i)), IsOk());
    ASSERT_THAT(writer->WriteText("value"), IsOk());
    ASSERT_THAT(writer->EndElement("item"), IsOk());
  }
  ASSERT_THAT(writer->EndElement("root"), IsOk());
  // Multiple chunks must already have been streamed before Flush().
  EXPECT_THAT(chunks.size(), Gt(size_t{1}));

  ASSERT_THAT(writer->Flush(), IsOk());

  // Output must be byte-identical to an in-memory QuickWriter.
  QuickWriter reference;
  ASSERT_THAT(reference.StartDocument(), IsOk());
  ASSERT_THAT(reference.StartElement("root"), IsOk());
  ASSERT_THAT(reference.AddAttribute("id", "1"), IsOk());
  for (int i = 0; i < 10; ++i) {
    ASSERT_THAT(reference.StartElement("item"), IsOk());
    ASSERT_THAT(reference.AddAttribute("idx", absl::StrCat(i)), IsOk());
    ASSERT_THAT(reference.WriteText("value"), IsOk());
    ASSERT_THAT(reference.EndElement("item"), IsOk());
  }
  ASSERT_THAT(reference.EndElement("root"), IsOk());
  EXPECT_THAT(reference.Content(), IsOkAndHolds(combined));
}

TEST(QuickWriterTest, StreamingSinkThresholdZeroPreservesPendingAttributes) {
  std::vector<std::string> chunks;
  QuickWriter::Config config;
  config.flush_threshold_bytes = 0;

  absl::StatusOr<QuickWriter> writer = QuickWriter::CreateWithSink(
      [&chunks](absl::string_view chunk) -> absl::Status {
        chunks.emplace_back(chunk);
        return absl::OkStatus();
      },
      config);
  ASSERT_THAT(writer, IsOk());

  ASSERT_THAT(writer->StartElement("root"), IsOk());
  EXPECT_THAT(chunks, IsEmpty());
  ASSERT_THAT(writer->AddAttribute("a", "1"), IsOk());
  EXPECT_THAT(chunks, IsEmpty());

  ASSERT_THAT(writer->StartElement("child"), IsOk());
  EXPECT_THAT(chunks, ElementsAre(R"(<root a="1">)"));

  // Pending <child> must still accept attributes after <root a="1"> flushed.
  ASSERT_THAT(writer->AddAttribute("b", "2"), IsOk());
  ASSERT_THAT(writer->EndElement("child"), IsOk());
  ASSERT_THAT(writer->EndElement("root"), IsOk());
  ASSERT_THAT(writer->Flush(), IsOk());

  EXPECT_THAT(chunks, ElementsAre(R"(<root a="1">)", R"(<child b="2"></child>)",
                                  "</root>"));
}

TEST(QuickWriterTest, StreamingSinkToOstreamWithNonUtf8Encoding) {
  std::ostringstream os;
  QuickWriter::Config config;
  config.output_encoding = "ISO-8859-1";
  config.flush_threshold_bytes = 8;

  absl::StatusOr<QuickWriter> writer = QuickWriter::CreateWithSink(
      [&os](absl::string_view chunk) -> absl::Status {
        EXPECT_FALSE(chunk.empty());
        os.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        if (!os.good()) {
          return absl::InternalError("ostream write failed");
        }
        return absl::OkStatus();
      },
      config);
  ASSERT_THAT(writer, IsOk());

  ASSERT_THAT(writer->StartDocument(), IsOk());
  ASSERT_THAT(writer->StartElement("msg"), IsOk());
  ASSERT_THAT(writer->WriteText("caf\xC3\xA9 \xE2\x82\xAC"), IsOk());
  ASSERT_THAT(writer->EndElement("msg"), IsOk());
  ASSERT_THAT(writer->Flush(), IsOk());

  const std::string expected =
      "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>"
      "<msg>caf\xE9 &#x20AC;</msg>";
  EXPECT_EQ(os.str(), expected);
}

TEST(QuickWriterTest, InMemoryBufferMethodsFailOnSinkWriter) {
  absl::StatusOr<QuickWriter> writer = QuickWriter::CreateWithSink(
      [](absl::string_view) -> absl::Status { return absl::OkStatus(); });
  ASSERT_THAT(writer, IsOk());

  EXPECT_THAT(writer->Content(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(writer->TakeContent(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(writer->ClearBuffer(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}

TEST(QuickWriterTest, SinkErrorIsPropagatedStickyAndClearedByReset) {
  bool fail_next = true;
  std::string output;
  QuickWriter::Config config;
  config.flush_threshold_bytes = 0;

  absl::StatusOr<QuickWriter> writer = QuickWriter::CreateWithSink(
      [&fail_next, &output](absl::string_view chunk) -> absl::Status {
        if (fail_next) {
          return absl::ResourceExhaustedError("disk full");
        }
        absl::StrAppend(&output, chunk);
        return absl::OkStatus();
      },
      config);
  ASSERT_THAT(writer, IsOk());

  EXPECT_THAT(writer->WriteEmptyElement("a"),
              StatusIs(absl::StatusCode::kResourceExhausted, "disk full"));
  // Subsequent writes and Flush remain fail-closed until Reset().
  fail_next = false;
  EXPECT_THAT(writer->WriteEmptyElement("b"),
              StatusIs(absl::StatusCode::kResourceExhausted, "disk full"));
  EXPECT_THAT(writer->Flush(),
              StatusIs(absl::StatusCode::kResourceExhausted, "disk full"));
  EXPECT_THAT(output, IsEmpty());

  ASSERT_THAT(writer->Reset(), IsOk());
  ASSERT_THAT(writer->WriteEmptyElement("c"), IsOk());
  ASSERT_THAT(writer->Flush(), IsOk());
  EXPECT_EQ(output, "<c/>");
}

TEST(QuickWriterTest, ReentrantCallFromOutputSinkFailsSafely) {
  QuickWriter* writer_ptr = nullptr;
  absl::Status reentrant_write_status;
  absl::Status reentrant_reset_status;
  QuickWriter::Config config;
  config.flush_threshold_bytes = 0;

  absl::StatusOr<QuickWriter> writer = QuickWriter::CreateWithSink(
      [&writer_ptr, &reentrant_write_status,
       &reentrant_reset_status](absl::string_view) -> absl::Status {
        reentrant_write_status = writer_ptr->WriteText("nested");
        reentrant_reset_status = writer_ptr->Reset();
        return absl::OkStatus();
      },
      config);
  ASSERT_THAT(writer, IsOk());
  writer_ptr = &*writer;

  ASSERT_THAT(writer->WriteEmptyElement("a"), IsOk());
  EXPECT_THAT(reentrant_write_status,
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("re-entrantly")));
  EXPECT_THAT(reentrant_reset_status,
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("re-entrantly")));
}

TEST(QuickWriterTest, DestructorDoesNotInvokeOutputSink) {
  int calls = 0;
  {
    QuickWriter::Config config;
    config.flush_threshold_bytes = 1024;
    absl::StatusOr<QuickWriter> writer = QuickWriter::CreateWithSink(
        [&calls](absl::string_view) -> absl::Status {
          ++calls;
          return absl::OkStatus();
        },
        config);
    ASSERT_THAT(writer, IsOk());
    ASSERT_THAT(writer->WriteEmptyElement("buffered"), IsOk());
  }
  EXPECT_EQ(calls, 0);
}

TEST(QuickWriterTest, AddAttributeWithoutOpenElementReturnsFailedPrecondition) {
  QuickWriter writer;
  EXPECT_THAT(writer.AddAttribute("k", "v"),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}

TEST(QuickWriterTest, NonAsciiAndControlIndentCharsRejectedWithoutPanicking) {
  for (absl::string_view encoding : {"UTF-8", "ISO-8859-1", "ISO-2022-JP"}) {
    for (char bad_indent : {'\xE9', '\x00', '\x1B'}) {
      QuickWriter::Config config;
      config.output_encoding = std::string(encoding);
      config.perform_indent = true;
      config.indent_char = bad_indent;
      config.indent_size = 1;

      EXPECT_THAT(QuickWriter::Create(config),
                  StatusIs(absl::StatusCode::kInvalidArgument));

      QuickWriter legacy_writer(config);
      EXPECT_THAT(legacy_writer.StartElement("root"),
                  StatusIs(absl::StatusCode::kInvalidArgument));
    }
  }
}

TEST(QuickWriterTest, Iso2022JpRomanStateTerminatesInAsciiAndRejectsControl) {
  QuickWriter::Config config;
  config.output_encoding = "ISO-2022-JP";
  absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
  ASSERT_THAT(writer, IsOk());

  ASSERT_THAT(writer->StartDocument(), IsOk());
  ASSERT_THAT(writer->StartElement("price"), IsOk());
  ASSERT_THAT(writer->AddAttribute("sym", "\xC2\xA5"), IsOk());
  // Illegal XML 1.0 control bytes and non-characters must be rejected rather
  // than silently substituted with &#xFFFD; or emitted as &#xFFFE;.
  EXPECT_THAT(writer->WriteText(absl::string_view("\x1B", 1)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteText("\xEF\xBF\xBE"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  ASSERT_THAT(writer->WriteText("\xC2\xA5"
                                "100\xE2\x80\xBE"),
              IsOk());
  ASSERT_THAT(writer->EndElement("price"), IsOk());

  const std::string expected =
      "<?xml version=\"1.0\" encoding=\"ISO-2022-JP\"?>"
      "<price sym=\"\x1B(J\\\"\x1B(B>\x1B(J\\100~\x1B(B</price>";
  EXPECT_THAT(writer->Content(), IsOkAndHolds(expected));
}

TEST(QuickWriterTest, ClearBufferPreservesPendingStartElement) {
  absl::StatusOr<QuickWriter> writer = QuickWriter::Create();
  ASSERT_THAT(writer, IsOk());

  ASSERT_THAT(writer->StartElement("root"), IsOk());
  ASSERT_THAT(writer->StartElement("child"), IsOk());
  // `<root>` is already serialized and cleared; `<child>` stays pending.
  ASSERT_THAT(writer->ClearBuffer(), IsOk());
  ASSERT_THAT(writer->AddAttribute("k", "v"), IsOk());
  ASSERT_THAT(writer->EndElement("child"), IsOk());
  EXPECT_THAT(writer->Content(), IsOkAndHolds(R"(<child k="v"></child>)"));
}

TEST(QuickWriterTest, InMemoryFlushFlushesPendingStartElement) {
  absl::StatusOr<QuickWriter> writer = QuickWriter::Create();
  ASSERT_THAT(writer, IsOk());

  ASSERT_THAT(writer->StartElement("root"), IsOk());
  ASSERT_THAT(writer->Flush(), IsOk());
  EXPECT_THAT(writer->AddAttribute("late", "1"),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(writer->Content(), IsOkAndHolds("<root>"));
}

TEST(QuickWriterTest, OutputEncodingRemainsReadableAfterSinkErrorAndReset) {
  QuickWriter::Config config;
  config.output_encoding = "latin1";
  config.flush_threshold_bytes = 0;

  absl::StatusOr<QuickWriter> writer = QuickWriter::CreateWithSink(
      [](absl::string_view) -> absl::Status {
        return absl::UnavailableError("sink down");
      },
      config);
  ASSERT_THAT(writer, IsOk());
  EXPECT_THAT(writer->WriteEmptyElement("a"),
              StatusIs(absl::StatusCode::kUnavailable));
  EXPECT_THAT(writer->OutputEncoding(), IsOkAndHolds("ISO-8859-1"));
  ASSERT_THAT(writer->Reset(), IsOk());
  EXPECT_THAT(writer->OutputEncoding(), IsOkAndHolds("ISO-8859-1"));
}

TEST(QuickWriterTest, CreateWithSinkRejectsInvalidConfig) {
  QuickWriter::Config bad_config;
  bad_config.output_encoding = "NO-SUCH-ENCODING";
  EXPECT_THAT(
      QuickWriter::CreateWithSink(
          [](absl::string_view) -> absl::Status { return absl::OkStatus(); },
          bad_config),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("Unsupported output encoding")));
}

TEST(QuickWriterTest, Utf16AliasesAndUnsupportedUserDefinedEncoding) {
  // Explicit UTF-16LE and WHATWG alias `ucs-2` -> canonical UTF-16LE, no BOM.
  for (absl::string_view label : {"UTF-16LE", "ucs-2"}) {
    QuickWriter::Config config;
    config.output_encoding = std::string(label);
    absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
    ASSERT_THAT(writer, IsOk());
    EXPECT_THAT(writer->OutputEncoding(), IsOkAndHolds("UTF-16LE"));
    ASSERT_THAT(writer->StartElement("a"), IsOk());
    ASSERT_THAT(writer->WriteText(""), IsOk());
    ASSERT_THAT(writer->EndElement("a"), IsOk());
    const std::string expected("<\0a\0>\0<\0/\0a\0>\0", 14);
    EXPECT_THAT(writer->Content(), IsOkAndHolds(expected));
  }

  // WHATWG UTF-16BE alias `unicodefffe` -> canonical UTF-16BE, no BOM.
  {
    QuickWriter::Config config;
    config.output_encoding = "unicodefffe";
    absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
    ASSERT_THAT(writer, IsOk());
    EXPECT_THAT(writer->OutputEncoding(), IsOkAndHolds("UTF-16BE"));
    ASSERT_THAT(writer->StartElement("a"), IsOk());
    ASSERT_THAT(writer->EndElement("a"), IsOk());
    const std::string expected("\0<\0a\0>\0<\0/\0a\0>", 14);
    EXPECT_THAT(writer->Content(), IsOkAndHolds(expected));
  }

  // `x-user-defined` is intentionally rejected.
  QuickWriter::Config user_defined_config;
  user_defined_config.output_encoding = "x-user-defined";
  EXPECT_THAT(QuickWriter::Create(user_defined_config),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Unsupported output encoding")));
}

TEST(QuickWriterTest, UnmappableMarkupAndMultiChunkEncodingLoops) {
  // ISO-8859-1 rejects U+20AC in markup while allowing U+00E9.
  {
    QuickWriter::Config config;
    config.output_encoding = "ISO-8859-1";
    absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
    ASSERT_THAT(writer, IsOk());
    ASSERT_THAT(writer->StartElement("root"), IsOk());
    EXPECT_THAT(writer->WriteComment("\xE2\x82\xAC"),
                StatusIs(absl::StatusCode::kInvalidArgument));
    ASSERT_THAT(writer->WriteComment("caf\xC3\xA9"), IsOk());
    ASSERT_THAT(writer->EndElement("root"), IsOk());
    EXPECT_THAT(writer->Content(), IsOkAndHolds("<root><!--caf\xE9--></root>"));
  }

  // Shift_JIS rejects unmappable markup chars and handles >64B markup and
  // >256B text (exercising internal encoder chunk loops).
  {
    QuickWriter::Config config;
    config.output_encoding = "Shift_JIS";
    absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
    ASSERT_THAT(writer, IsOk());
    ASSERT_THAT(writer->StartElement("jp"), IsOk());
    EXPECT_THAT(writer->WriteComment("\xF0\x9F\x98\x80"),
                StatusIs(absl::StatusCode::kInvalidArgument));

    std::string long_jp;
    std::string expected_sjis;
    for (int i = 0; i < 60; ++i) {
      absl::StrAppend(&long_jp, "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E");
      absl::StrAppend(&expected_sjis, "\x93\xFA\x96\x7B\x8C\xEA");
    }
    ASSERT_THAT(writer->WriteComment(long_jp), IsOk());
    ASSERT_THAT(writer->WriteText(long_jp), IsOk());
    ASSERT_THAT(writer->EndElement("jp"), IsOk());
    EXPECT_THAT(writer->Content(),
                IsOkAndHolds(absl::StrCat("<jp><!--", expected_sjis, "-->",
                                          expected_sjis, "</jp>")));
  }

  // ISO-2022-JP Roman state followed directly by an unmappable character.
  {
    QuickWriter::Config config;
    config.output_encoding = "ISO-2022-JP";
    absl::StatusOr<QuickWriter> writer = QuickWriter::Create(config);
    ASSERT_THAT(writer, IsOk());
    ASSERT_THAT(writer->StartElement("p"), IsOk());
    ASSERT_THAT(writer->WriteText("\xC2\xA5\xF0\x9F\x98\x80"), IsOk());
    ASSERT_THAT(writer->EndElement("p"), IsOk());
    EXPECT_THAT(writer->Content(),
                IsOkAndHolds("<p>\x1B(J\\\x1B(B&#x1F600;</p>"));
  }
}

TEST(QuickWriterTest, TakeContentShrinksLargeBufferAndContinuesCleanly) {
  absl::StatusOr<QuickWriter> writer = QuickWriter::Create();
  ASSERT_THAT(writer, IsOk());

  const std::string payload(70 * 1024, 'x');
  ASSERT_THAT(writer->StartElement("big"), IsOk());
  ASSERT_THAT(writer->WriteText(payload), IsOk());
  EXPECT_THAT(writer->TakeContent(),
              IsOkAndHolds(absl::StrCat("<big>", payload)));

  ASSERT_THAT(writer->WriteText("tail"), IsOk());
  ASSERT_THAT(writer->EndElement("big"), IsOk());
  EXPECT_THAT(writer->TakeContent(), IsOkAndHolds("tail</big>"));
}

TEST(QuickWriterTest, RejectsInvalidUtf8AndEmptyEndElement) {
  QuickWriter::Config bad_enc;
  bad_enc.output_encoding = "\xFF";
  EXPECT_THAT(QuickWriter::Create(bad_enc),
              StatusIs(absl::StatusCode::kInvalidArgument));

  absl::StatusOr<QuickWriter> writer = QuickWriter::Create();
  ASSERT_THAT(writer, IsOk());
  ASSERT_THAT(writer->StartElement("root"), IsOk());

  EXPECT_THAT(writer->StartElement("\xFF"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->AddAttribute("\xFF", "v"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->AddAttribute("k", "\xFF"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->EndElement(""),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->EndElement("\xFF"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteEmptyElement("\xFF"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteText("\xFF"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteCData("\xFF"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteComment("\xFF"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteProcessingInstruction("\xFF"),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteGeneralReference("\xFF"),
              StatusIs(absl::StatusCode::kInvalidArgument));

  ASSERT_THAT(writer->EndElement("root"), IsOk());
  EXPECT_THAT(writer->Content(), IsOkAndHolds("<root></root>"));
}

TEST(QuickWriterTest, MoveConstructionAndAssignmentPreserveState) {
  // In-memory writer move.
  absl::StatusOr<QuickWriter> mem = QuickWriter::Create();
  ASSERT_THAT(mem, IsOk());
  ASSERT_THAT(mem->StartElement("doc"), IsOk());
  QuickWriter moved_mem = std::move(*mem);
  ASSERT_THAT(moved_mem.AddAttribute("a", "1"), IsOk());
  ASSERT_THAT(moved_mem.EndElement("doc"), IsOk());
  EXPECT_THAT(moved_mem.Content(), IsOkAndHolds(R"(<doc a="1"></doc>)"));

  // Sink-backed writer move construction and assignment.
  std::string out;
  QuickWriter::Config config;
  config.flush_threshold_bytes = 0;
  absl::StatusOr<QuickWriter> sink = QuickWriter::CreateWithSink(
      [&out](absl::string_view chunk) -> absl::Status {
        EXPECT_FALSE(chunk.empty());
        absl::StrAppend(&out, chunk);
        return absl::OkStatus();
      },
      config);
  ASSERT_THAT(sink, IsOk());
  ASSERT_THAT(sink->StartElement("s"), IsOk());
  QuickWriter moved_sink = std::move(*sink);
  moved_mem = std::move(moved_sink);
  ASSERT_THAT(moved_mem.EndElement("s"), IsOk());
  ASSERT_THAT(moved_mem.Flush(), IsOk());
  EXPECT_EQ(out, "<s></s>");
}

}  // namespace
}  // namespace security::xml
