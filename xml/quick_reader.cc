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
#include "absl/functional/function_ref.h"
#include "absl/functional/overload.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "support/rs/enum.h"
#include "support/rs_std/option.h"
#include "support/rs_std/result.h"
#include "support/rs_std/slice_ref.h"
#include "support/rs_std/str_ref.h"
#include "support/rs_std/vec.h"
#include "crubit/rust.h"

namespace security::xml {

namespace {

using ::security::crubit_helpers::StringViewFromVecU8;

// Converts a Crubit byte slice to a `string_view`, returning a null-backed
// empty `string_view` when empty to match STL and Crubit conventions.
absl::string_view StringViewFromSlice(
    rs_std::SliceRef<const uint8_t> slice ABSL_ATTRIBUTE_LIFETIME_BOUND) {
  if (slice.empty()) {
    return absl::string_view();
  }
  return absl::string_view(reinterpret_cast<const char*>(slice.data()),
                           slice.size());
}

rs_std::Vec<uint8_t>& ReturnCached(
    std::optional<rs_std::Vec<uint8_t>>& cache,
    absl::FunctionRef<rs_std::Vec<uint8_t>()> get) {
  if (!cache.has_value()) {
    cache = get();
  }
  return *cache;
}

// The outer optional is the cache, the inner optional is the semantic of the
// value.
std::optional<absl::string_view> ReturnCachedOptional(
    std::optional<std::optional<rs_std::Vec<uint8_t>>>& cache,
    absl::FunctionRef<std::optional<rs_std::Vec<uint8_t>>()> get) {
  if (!cache.has_value()) {
    cache = get();
  }
  if ((*cache).has_value()) {
    return StringViewFromVecU8(**cache);
  }
  return std::nullopt;
}

absl::Status XmlErrorToStatus(rust::XmlError err) {
  std::string msg(StringViewFromVecU8(err.message));
  if (rs::holds_alternative<rust::XmlErrorCode::InvalidArgument>(
          err.code)) {
    return absl::InvalidArgumentError(msg);
  }
  if (rs::holds_alternative<rust::XmlErrorCode::FailedPrecondition>(
          err.code)) {
    return absl::FailedPreconditionError(msg);
  }
  if (rs::holds_alternative<rust::XmlErrorCode::Internal>(err.code)) {
    return absl::InternalError(msg);
  }
  return absl::InternalError(msg);
}

absl::StatusOr<absl::string_view> ResolveNamespace(
    rs_std::SliceRef<const uint8_t> qualified_name,
    std::optional<rs_std::Vec<uint8_t>>& cache,
    absl::FunctionRef<
        rs_std::Result<rust::ResolvedName, rust::XmlError>(
            rs_std::SliceRef<const uint8_t>)>
        resolver) {
  if (!cache.has_value()) {
    rs_std::Result<rust::ResolvedName, rust::XmlError>
        resolved_result = resolver(qualified_name);
    if (!resolved_result.has_value()) {
      return XmlErrorToStatus(std::move(resolved_result).err());
    }

    cache = std::move(std::move(resolved_result).value().namespace_uri);
  }
  return StringViewFromVecU8(*cache);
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
  return StringViewFromVecU8(
      ReturnCached(content_, [this]() { return event_.content(); }));
}

absl::string_view QuickReader::Name::QualifiedName() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return StringViewFromVecU8(
      ReturnCached(qualified_name_, [this]() { return event_.qname(); }));
}

absl::string_view QuickReader::Name::LocalName() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return StringViewFromVecU8(
      ReturnCached(local_name_, [this]() { return event_.local_name(); }));
}

std::optional<absl::string_view> QuickReader::Name::NamespacePrefix() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return ReturnCachedOptional(namespace_prefix_,
                              [this]() { return event_.namespace_prefix(); });
}

absl::StatusOr<absl::string_view> QuickReader::Name::ResolvedNamespace() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  if (reader_ == nullptr) {
    return absl::FailedPreconditionError("Moved-from Name.");
  }
  return ResolveNamespace(
      StringViewFromVecU8(
          ReturnCached(qualified_name_, [this]() { return event_.qname(); })),
      resolved_namespace_,
      [this](rs_std::SliceRef<const uint8_t> qualified_name) {
        return reader_->resolve_tag(qualified_name);
      });
}

bool QuickReader::Name::LocalNameValid() const {
  return event_.local_name_valid;
}

bool QuickReader::Name::PrefixValid() const { return event_.prefix_valid; }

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
  rs_std::Result<rust::XmlEvent, rust::XmlError> result =
      reader_->next_event();
  if (!result.has_value()) {
    return XmlErrorToStatus(std::move(result).err());
  }
  rust::XmlEvent event = std::move(result).value();
  rust::EventType event_type = event.event_type();
  if (rs::holds_alternative<rust::EventType::Empty>(event_type) ||
      rs::holds_alternative<rust::EventType::Start>(event_type)) {
    rs_std::Result<rs_std::Option<rust::Range>, rust::XmlError>
        range_result = reader_->subtree_range();
    if (!range_result.has_value()) {
      absl::Status status = XmlErrorToStatus(std::move(range_result).err());
      return absl::Status(status.code(),
                          absl::StrCat("Range is not ok: ", status.message()));
    }
    std::optional<rust::Range> opt_range =
        std::move(range_result).value();
    std::optional<absl::string_view> inner_xml;
    std::optional<absl::string_view> outer_xml;
    if (opt_range.has_value()) {
      ASSIGN_OR_RETURN(Substrings substrings,
                       RangeToString(std::move(*opt_range), xml_));
      inner_xml = substrings.inner;
      outer_xml = substrings.outer;
    }
    rust::Attributes attrs = event.attrs();
    bool self_closing =
        rs::holds_alternative<rust::EventType::Empty>(event_type);
    return Start(Name(std::move(event), reader_.get()),
                 Attributes(std::move(attrs), reader_.get()), inner_xml,
                 outer_xml, self_closing);
  }
  if (rs::holds_alternative<rust::EventType::End>(event_type)) {
    return End{.name = Name(std::move(event), reader_.get())};
  }
  if (rs::holds_alternative<rust::EventType::Text>(event_type)) {
    return Text{.data = Data(std::move(event))};
  }
  if (rs::holds_alternative<rust::EventType::CData>(event_type)) {
    return CData{.data = Data(std::move(event))};
  }
  if (rs::holds_alternative<rust::EventType::Comment>(event_type)) {
    return Comment{.data = Data(std::move(event))};
  }
  if (rs::holds_alternative<rust::EventType::Decl>(event_type)) {
    return Decl{.data = Data(std::move(event))};
  }
  if (rs::holds_alternative<rust::EventType::PI>(event_type)) {
    return PI{.data = Data(std::move(event))};
  }
  if (rs::holds_alternative<rust::EventType::DocType>(event_type)) {
    return DocType{.data = Data(std::move(event))};
  }
  if (rs::holds_alternative<rust::EventType::GeneralRef>(event_type)) {
    std::string expanded(StringViewFromSlice(event.expanded_entity()));
    return GeneralRef(Data(std::move(event)), std::move(expanded));
  }
  if (rs::holds_alternative<rust::EventType::Eof>(event_type)) {
    return Eof{};
  }
  // If this is reached, the event value is likely invalid and undefined
  // behaviour might be triggering. Following go/logging#severity, this
  // means the need to abort.
  LOG(FATAL) << "Invalid event type";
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
  return StringViewFromSlice(attribute_.key());
}

absl::string_view QuickReader::Attribute::LocalName() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return StringViewFromSlice(attribute_.local_name());
}

std::optional<absl::string_view> QuickReader::Attribute::NamespacePrefix() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  std::optional<rs_std::SliceRef<const uint8_t>> prefix =
      attribute_.namespace_prefix();
  if (!prefix.has_value()) {
    return std::nullopt;
  }
  return StringViewFromSlice(*prefix);
}

absl::StatusOr<absl::string_view> QuickReader::Attribute::ResolvedNamespace() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  if (reader_ == nullptr) {
    return absl::FailedPreconditionError("Moved-from Attribute.");
  }
  return ResolveNamespace(
      attribute_.key(), resolved_namespace_,
      [this](rs_std::SliceRef<const uint8_t> qualified_key) {
        return reader_->resolve_attribute(qualified_key);
      });
}

absl::string_view QuickReader::Attribute::Value() &
    ABSL_ATTRIBUTE_LIFETIME_BOUND {
  return StringViewFromSlice(attribute_.value());
}

bool QuickReader::Attribute::LocalNameValid() const {
  return attribute_.local_name_valid;
}

bool QuickReader::Attribute::PrefixValid() const {
  return attribute_.prefix_valid;
}

absl::StatusOr<std::optional<QuickReader::Attribute>>
QuickReader::Attributes::NextAttribute() ABSL_ATTRIBUTE_LIFETIME_BOUND {
  rs_std::Result<rs_std::Option<rust::Attribute>, rs_std::Vec<uint8_t>>
      attr_result = attributes_.next_attribute();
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
