#include "quick_reader.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "crubit_helpers/string_conversions.h"
#include "absl/base/attributes.h"
#include "absl/functional/overload.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "support/rs_std/option.h"
#include "support/rs_std/result.h"
#include "support/rs_std/slice_ref.h"
#include "support/rs_std/str_ref.h"
#include "support/rs_std/vec.h"
#include "crubit/rust.h"

namespace security::xml {

namespace {

using ::security::crubit_helpers::StringViewFromVecU8;

absl::string_view StringViewFromSlice(rs_std::SliceRef<const uint8_t> slice) {
  return absl::string_view(reinterpret_cast<const char*>(slice.data()),
                           slice.size());
}

absl::string_view SubstringFromSpan(absl::string_view base,
                                    rust::Span span) {
  return base.substr(span.begin, span.end - span.begin);
}

absl::string_view LocalNameFromQName(absl::string_view qname) {
  size_t colon = qname.find(':');
  return colon == absl::string_view::npos ? qname : qname.substr(colon + 1);
}

std::optional<absl::string_view> PrefixFromQName(absl::string_view qname) {
  size_t colon = qname.find(':');
  return colon == absl::string_view::npos
             ? std::nullopt
             : std::make_optional(qname.substr(0, colon));
}

std::string NormalizeLineEndings(absl::string_view input) {
  std::string output;
  output.reserve(input.size());
  while (!input.empty()) {
    size_t cr = input.find('\r');
    if (cr == absl::string_view::npos) {
      output.append(input);
      break;
    }
    output.append(input.substr(0, cr));
    output.push_back('\n');
    input.remove_prefix(cr + 1);
    if (!input.empty() && input.front() == '\n') {
      input.remove_prefix(1);
    }
  }
  return output;
}

absl::StatusOr<absl::string_view> ResolveStatusToView(
    rust::ResolveStatus status, rs_std::SliceRef<const uint8_t> uri) {
  switch (status.tag) {
    case rust::ResolveStatus::Tag::Ok:
      return StringViewFromSlice(uri);
    case rust::ResolveStatus::Tag::NamespacesDisabled:
      return absl::FailedPreconditionError("Namespace resolution disabled.");
    case rust::ResolveStatus::Tag::Unbound:
      return absl::InvalidArgumentError("Unbound name.");
    case rust::ResolveStatus::Tag::Unknown:
      return absl::InvalidArgumentError("Unknown name.");
  }
  return absl::InternalError("Unknown resolve status.");
}

absl::Status XmlErrorToStatus(rust::XmlError err) {
  std::string msg(StringViewFromVecU8(err.message));
  switch (err.code.tag) {
    case rust::XmlErrorCode::Tag::InvalidArgument:
      return absl::InvalidArgumentError(msg);
    case rust::XmlErrorCode::Tag::FailedPrecondition:
      return absl::FailedPreconditionError(msg);
    case rust::XmlErrorCode::Tag::Internal:
      return absl::InternalError(msg);
  }
  return absl::InternalError(msg);
}

struct Substrings {
  absl::string_view inner;
  absl::string_view outer;
};

absl::StatusOr<Substrings> RangeToString(rust::Range range,
                                         absl::string_view base) {
  if (range.outer_begin >= base.size()) {
    return absl::FailedPreconditionError(
        absl::StrCat("Range start ", range.outer_begin,
                     " is out of bounds for base of size ", base.size()));
  }
  if (range.outer_end > base.size()) {
    return absl::FailedPreconditionError(
        absl::StrCat("Range end ", range.outer_end,
                     " is out of bounds for base of size ", base.size()));
  }
  if (range.outer_begin > range.outer_end) {
    return absl::FailedPreconditionError(absl::StrCat(
        "Range start ", range.outer_begin, " > end ", range.outer_end));
  }
  return Substrings{.inner = base.substr(range.inner_begin,
                                         range.inner_end - range.inner_begin),
                    .outer = base.substr(range.outer_begin,
                                         range.outer_end - range.outer_begin)};
}

absl::StatusOr<rs_std::StrRef> ToStrRef(absl::string_view xml) {
  std::optional<rs_std::StrRef> str_ref = rs_std::StrRef::FromUtf8(xml);
  if (!str_ref.has_value()) {
    return absl::InvalidArgumentError("Input string is not UTF-8");
  }
  return *str_ref;
}

rust::ReaderConfig ToRustConfig(const QuickReader::Config& config) {
  rust::ReaderConfig result;
  // LINT.IfChange(ReaderConfig)
  result.xml_substrings = config.xml_substrings;
  result.ignore_namespaces = config.ignore_namespaces;
  result.expand_empty_elements = config.expand_empty_elements;
  result.yield_xmlns_attributes = config.yield_xmlns_attributes;
  // LINT.ThenChange(
  //     rust/quick_reader.rs:ReaderConfig,
  //     quick_reader.h:ReaderConfig
  // )
  return result;
}

}  // namespace

absl::string_view QuickReader::Data::Content() & ABSL_ATTRIBUTE_LIFETIME_BOUND {
  if (!absl::StrContains(raw_content_, '\r')) {
    return raw_content_;
  }
  if (normalized_content_ == nullptr) {
    normalized_content_ =
        std::make_unique<std::string>(NormalizeLineEndings(raw_content_));
  }
  return *normalized_content_;
}

absl::string_view QuickReader::Name::QualifiedName() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return qname_;
}

absl::string_view QuickReader::Name::LocalName() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return LocalNameFromQName(qname_);
}

std::optional<absl::string_view> QuickReader::Name::NamespacePrefix() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return PrefixFromQName(qname_);
}

absl::StatusOr<absl::string_view> QuickReader::Name::ResolvedNamespace() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  rust::ResolveStatus status;
  // SAFETY: `qname_` is a subslice of the UTF-8-validated input `xml_` aligned
  // on valid UTF-8 code-point boundaries (tag delimiters).
  rs_std::SliceRef<const uint8_t> uri = reader_->resolve_tag_uri(
      rs_std::StrRef::FromUtf8Unchecked(qname_), status);
  return ResolveStatusToView(status, uri);
}

bool QuickReader::Name::LocalNameValid() const {
  // SAFETY: `qname_` is valid UTF-8 and ':' is single-byte ASCII, so the local
  // name slice starts and ends on valid UTF-8 boundaries.
  return rust::is_valid_ncname_str(
      rs_std::StrRef::FromUtf8Unchecked(LocalNameFromQName(qname_)));
}

bool QuickReader::Name::PrefixValid() const {
  std::optional<absl::string_view> prefix = PrefixFromQName(qname_);
  // SAFETY: `qname_` is valid UTF-8 and ':' is single-byte ASCII, so `*prefix`
  // starts and ends on valid UTF-8 boundaries.
  return !prefix.has_value() || rust::is_valid_ncname_str(
                                    rs_std::StrRef::FromUtf8Unchecked(*prefix));
}

QuickReader& QuickReader::operator=(QuickReader&& other) noexcept {
  if (this == &other) {
    return *this;
  }
  // Drop `reader_` before replacing `owned_xml_`, because `reader_` borrows a
  // `&str` into `*owned_xml_` when created with `CreateOwning*`.
  reader_.reset();
  owned_xml_ = std::move(other.owned_xml_);
  xml_ = other.xml_;
  reader_ = std::move(other.reader_);
  other.xml_ = absl::string_view();
  return *this;
}

absl::StatusOr<QuickReader> QuickReader::CreateInternal(
    std::unique_ptr<const std::string> owned_xml, absl::string_view xml,
    Config config) {
  ASSIGN_OR_RETURN(rs_std::StrRef str_ref, ToStrRef(xml));
  rs_std::Result<rust::QuickReader, rust::XmlError> reader =
      rust::QuickReader::create_with_config(std::move(str_ref),
                                                    ToRustConfig(config));
  if (!reader.has_value()) {
    return XmlErrorToStatus(std::move(reader).err());
  }
  return QuickReader(
      std::move(owned_xml), xml,
      std::make_unique<rust::QuickReader>(std::move(reader).value()));
}

absl::StatusOr<QuickReader> QuickReader::CreateOwning(std::string xml) {
  return CreateOwningWithConfig(std::move(xml), Config{});
}

absl::StatusOr<QuickReader> QuickReader::CreateOwningWithConfig(std::string xml,
                                                                Config config) {
  auto owned_xml = std::make_unique<const std::string>(std::move(xml));
  absl::string_view xml_view = *owned_xml;
  return CreateInternal(std::move(owned_xml), xml_view, config);
}

absl::StatusOr<QuickReader> QuickReader::CreateBorrowing(
    absl::string_view xml ABSL_ATTRIBUTE_LIFETIME_BOUND) {
  return CreateBorrowingWithConfig(xml, Config{});
}

absl::StatusOr<QuickReader> QuickReader::CreateBorrowingWithConfig(
    absl::string_view xml ABSL_ATTRIBUTE_LIFETIME_BOUND, Config config) {
  return CreateInternal(/*owned_xml=*/nullptr, xml, config);
}

absl::StatusOr<QuickReader::Event> QuickReader::NextEvent()
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  rs_std::Result<rust::FastEvent, rust::XmlError> result =
      reader_->next_event_fast();
  if (!result.has_value()) {
    return XmlErrorToStatus(std::move(result).err());
  }
  const rust::FastEvent fast = std::move(result).value();
  switch (fast.event_type.tag) {
    case rust::EventType::Tag::Empty:
    case rust::EventType::Tag::Start: {
      std::optional<absl::string_view> inner_xml;
      std::optional<absl::string_view> outer_xml;
      if (fast.has_subtree_range) {
        ASSIGN_OR_RETURN(Substrings substrings,
                         RangeToString(fast.subtree_range, xml_));
        inner_xml = substrings.inner;
        outer_xml = substrings.outer;
      }
      bool self_closing =
          fast.event_type.tag == rust::EventType::Tag::Empty;
      absl::string_view qname = SubstringFromSpan(xml_, fast.data_span);
      return Start{
          .name = Name(qname, reader_.get()),
          .attributes = Attributes(SubstringFromSpan(xml_, fast.attrs_span),
                                   qname.size(), fast.resolving_namespaces,
                                   fast.yield_xmlns_attributes, reader_.get()),
          .inner_xml = inner_xml,
          .outer_xml = outer_xml,
          .self_closing = self_closing};
    }
    case rust::EventType::Tag::End:
      return End{
          .name = Name(SubstringFromSpan(xml_, fast.data_span), reader_.get())};
    case rust::EventType::Tag::Text:
      return Text{.data = Data(SubstringFromSpan(xml_, fast.data_span))};
    case rust::EventType::Tag::CData:
      return CData{.data = Data(SubstringFromSpan(xml_, fast.data_span))};
    case rust::EventType::Tag::Comment:
      return Comment{.data = Data(SubstringFromSpan(xml_, fast.data_span))};
    case rust::EventType::Tag::Decl:
      return Decl{.data = Data(SubstringFromSpan(xml_, fast.data_span))};
    case rust::EventType::Tag::PI:
      return PI{.data = Data(SubstringFromSpan(xml_, fast.data_span))};
    case rust::EventType::Tag::DocType:
      return DocType{.data = Data(SubstringFromSpan(xml_, fast.data_span))};
    case rust::EventType::Tag::GeneralRef:
      return GeneralRef{.data = Data(SubstringFromSpan(xml_, fast.data_span)),
                        .expanded = std::string(StringViewFromSlice(
                            reader_->last_expanded_entity()))};
    case rust::EventType::Tag::Eof:
      return Eof{};
  }
  // If this is reached, the event value is likely invalid and undefined
  // behaviour might be triggering. Following go/logging#severity, this
  // means the need to abort.
  LOG(FATAL) << "Invalid event type: " << static_cast<int>(fast.event_type.tag);
}

QuickReader::Span QuickReader::LastEventSpan() const {
  rust::Span span = reader_->last_event_span();
  return {.begin = span.begin, .end = span.end};
}

size_t QuickReader::LastErrorPosition() const {
  return reader_->last_error_position();
}

absl::string_view QuickReader::Attribute::QualifiedName() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  // `attribute_` already owns the key and value, so view them without copying.
  return StringViewFromVecU8(attribute_.key);
}

absl::string_view QuickReader::Attribute::LocalName() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return LocalNameFromQName(QualifiedName());
}

std::optional<absl::string_view> QuickReader::Attribute::NamespacePrefix() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return PrefixFromQName(QualifiedName());
}

absl::StatusOr<absl::string_view> QuickReader::Attribute::ResolvedNamespace() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  rust::ResolveStatus status;
  // SAFETY: `QualifiedName()` is validated UTF-8 produced by quick-xml.
  rs_std::SliceRef<const uint8_t> uri = reader_->resolve_attribute_uri(
      rs_std::StrRef::FromUtf8Unchecked(QualifiedName()), status);
  return ResolveStatusToView(status, uri);
}

absl::string_view QuickReader::Attribute::Value() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return StringViewFromVecU8(attribute_.value);
}

bool QuickReader::Attribute::LocalNameValid() const {
  return attribute_.local_name_valid;
}

bool QuickReader::Attribute::PrefixValid() const {
  return attribute_.prefix_valid;
}

absl::StatusOr<std::optional<QuickReader::Attribute>>
QuickReader::Attributes::NextAttribute() ABSL_ATTRIBUTE_LIFETIME_BOUND {
  if (raw_tag_.empty()) {
    return std::nullopt;
  }
  if (!attributes_.has_value()) {
    // SAFETY: `raw_tag_` is a subslice of UTF-8-validated `xml_` delimited by
    // ASCII tag boundaries.
    attributes_.emplace(rust::Attributes::from_raw(
        rs_std::StrRef::FromUtf8Unchecked(raw_tag_), name_len_,
        resolving_namespaces_, yield_xmlns_attributes_));
  }
  rs_std::Result<rs_std::Option<rust::Attribute>, rs_std::Vec<uint8_t>>
      attr_result = attributes_->next_attribute();
  if (!attr_result.has_value()) {
    return absl::InternalError(
        absl::StrCat("Failed to read attribute: ",
                     StringViewFromVecU8(std::move(attr_result).err())));
  }
  std::optional<rust::Attribute> opt_attr =
      std::move(attr_result).value();
  if (!opt_attr.has_value()) {
    return std::nullopt;
  }
  return Attribute(std::move(*opt_attr), reader_);
}

std::optional<std::string> GetXmlEncoding(absl::string_view xml) {
  std::optional<rs_std::Vec<uint8_t>> encoding =
      rust::get_xml_encoding(xml);
  if (!encoding.has_value()) {
    return std::nullopt;
  }
  return std::string(StringViewFromVecU8(*encoding));
}

std::string DescribeEvent(QuickReader::Event& event) {
  auto visitor = absl::Overload{
      [](const QuickReader::Eof&) -> std::string { return "Eof"; },
      [](QuickReader::Start& start) -> std::string {
        return absl::StrCat("Start(", start.name.QualifiedName(), ")");
      },
      [](QuickReader::DocType& dt) -> std::string {
        return absl::StrCat("DocType(", dt.data.Content(), ")");
      },
      [](QuickReader::Text& t) -> std::string {
        return absl::StrCat("Text(", t.data.Content(), ")");
      },
      [](QuickReader::CData& cdata) -> std::string {
        return absl::StrCat("CData(", cdata.data.Content(), ")");
      },
      [](QuickReader::PI& pi) -> std::string {
        return absl::StrCat("PI(", pi.data.Content(), ")");
      },
      [](QuickReader::Comment& comment) -> std::string {
        return absl::StrCat("Comment(", comment.data.Content(), ")");
      },
      [](QuickReader::GeneralRef& ref) -> std::string {
        return absl::StrCat("GeneralRef(", ref.data.Content(), ")");
      },
      [](QuickReader::Decl& decl) -> std::string {
        return absl::StrCat("Decl(", decl.data.Content(), ")");
      },
      [](QuickReader::End& end) -> std::string {
        return absl::StrCat("End(", end.name.QualifiedName(), ")");
      }};
  return std::visit(visitor, event);
}

}  // namespace security::xml
