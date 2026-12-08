#ifndef SAFE_BINDINGS_XML_QUICK_READER_H_
#define SAFE_BINDINGS_XML_QUICK_READER_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

// Workaround for Crubit bug with serde re-exports (b/262052635).
namespace serde_core::de {
template <typename T>
struct IntoDeserializer;
}
namespace serde::de {
template <typename T>
using IntoDeserializer = ::serde_core::de::IntoDeserializer<T>;
}

#include "absl/base/attributes.h"
#include "absl/base/macros.h"
#include "absl/base/nullability.h"
#include "absl/log/die_if_null.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "support/rs_std/slice_ref.h"
#include "support/rs_std/str_ref.h"
#include "support/rs_std/vec.h"
#include "crubit/rust.h"

namespace security::xml {

class QuickReader {
 public:
  // Ideally we would just use `rust::ReaderConfig`, but the way Crubit
  // generates it we cannot initialize it to any value (just the default one and
  // then set the fields).
  // LINT.IfChange(ReaderConfig)
  struct Config {
    // If true, inner and outer XML substrings will be filled in the start-tag
    // event.
    bool xml_substrings = true;
    // If true, the `QuickReader` will ignore namespaces in the XML string.
    bool ignore_namespaces = false;
    // If true, the `QuickReader` will expand self-closing tags to emit a start
    // and an end event. If false, a self-closing tag will just emit a start
    // event.
    bool expand_empty_elements = false;
    // If true, the `QuickReader` will always yield `xmlns` declarations as
    // attributes. This happens anyway if `ignore_namespaces` is `true`.
    bool yield_xmlns_attributes = false;
  };
  // LINT.ThenChange(
  //     rust/quick_reader.rs:ReaderConfig,
  //     quick_reader.cc:ReaderConfig
  // )

  struct Start;
  struct End;
  struct Text;
  struct CData;
  struct Comment;
  struct Decl;
  struct PI;
  struct DocType;
  struct GeneralRef;
  struct Eof {};

  using Event = std::variant<Start, End, Text, CData, Comment, Decl, PI,
                             DocType, GeneralRef, Eof>;

  // Accessor classes: used by the events to provide parsed data.
  class Data;
  class Name;
  class Attribute;
  class Attributes;

  // Creates a QuickReader that takes ownership of `xml`. Prefer these factories
  // unless zero-copy borrowing is needed; moving a heap-allocated `std::string`
  // avoids copying its contents.
  static absl::StatusOr<QuickReader> CreateOwning(std::string xml);
  static absl::StatusOr<QuickReader> CreateOwningWithConfig(std::string xml,
                                                            Config config);

  // WARNING: `xml` is borrowed, not copied. The underlying XML buffer must
  // outlive the `QuickReader` instance and any `Start` (`inner_xml` /
  // `outer_xml`), unconsumed `Attributes`, or unmaterialized `Data` handles
  // returned by it, and must not be mutated while they are alive. Views
  // returned by `Name` and `Attribute` accessors point into heap storage owned
  // by those handles rather than into `xml`.
  static absl::StatusOr<QuickReader> CreateBorrowing(
      absl::string_view xml ABSL_ATTRIBUTE_LIFETIME_BOUND);
  static absl::StatusOr<QuickReader> CreateBorrowingWithConfig(
      absl::string_view xml ABSL_ATTRIBUTE_LIFETIME_BOUND, Config config);

  // Deprecated aliases for CreateBorrowing / CreateBorrowingWithConfig. New
  // callers should use CreateOwning* unless zero-copy borrowing is required, in
  // which case they should call CreateBorrowing* explicitly.
  [[deprecated(
      "Prefer CreateOwning(); use CreateBorrowing() only if you cannot move "
      "the string in and need to avoid a copy.")]]  //
  ABSL_REFACTOR_INLINE static absl::StatusOr<QuickReader> Create(
      absl::string_view xml ABSL_ATTRIBUTE_LIFETIME_BOUND) {
    return CreateBorrowing(xml);
  }
  [[deprecated(
      "Prefer CreateOwningWithConfig(); use CreateBorrowingWithConfig() only "
      "if you cannot move the string in and need to avoid a copy.")]]
  ABSL_REFACTOR_INLINE static absl::StatusOr<QuickReader> CreateWithConfig(
      absl::string_view xml ABSL_ATTRIBUTE_LIFETIME_BOUND, Config config) {
    return CreateBorrowingWithConfig(xml, config);
  }

  QuickReader(const QuickReader&) = delete;
  QuickReader& operator=(const QuickReader&) = delete;
  QuickReader(QuickReader&&) noexcept = default;
  QuickReader& operator=(QuickReader&& other) noexcept;
  ~QuickReader() = default;

  // Provides the next event. When the parsing is complete, returns `Eof` and
  // keeps returning that afterwards.
  //
  // WARNING: Calling NextEvent() advances the streaming parser and updates
  // the reader's namespace state.
  //
  // Lifetime:
  // - `Name`, `Attribute`, and `Attributes` hold non-owning pointers to the
  //   `QuickReader` for namespace resolution, so the `QuickReader` (or the
  //   instance it was moved into) must outlive uncached `ResolvedNamespace()`
  //   calls.
  // - Views returned by `Data`, `Name`, and `Attribute` accessors borrow from
  //   heap buffers owned by that handle, so the handle (or the instance it was
  //   moved into) must outlive any view obtained from it.
  // - Under `CreateOwning*`, `Start`, `Attributes`, and `Data` share ownership
  //   of the immutable XML string until their raw slices are consumed or the
  //   handles are destroyed. Under `CreateBorrowing*`, the caller's input
  //   buffer must outlive them.
  //
  // `NextEvent()` and handle accessors are lvalue-qualified (`&& = delete`)
  // with `ABSL_ATTRIBUTE_LIFETIME_BOUND`. Note that
  // `absl::StatusOr::operator->` and `std::optional::operator->` return raw
  // pointers without propagating rvalue ref-qualification, and assignment into
  // an already-declared variable, escape from an inner scope, or laundering
  // through an unannotated function call are not diagnosed at compile time.
  // Bind `Event` to a named local variable before accessing its fields.
  absl::StatusOr<Event> NextEvent() & ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::StatusOr<Event> NextEvent() && = delete;

  // Byte offsets [begin, end) into the input XML.
  struct Span {
    size_t begin;
    size_t end;
  };

  // Where the event last returned by NextEvent() is in the input. Before the
  // first event, {0, 0}.
  Span LastEventSpan() const;

  // Where the last error returned by NextEvent() was found in the input, e.g.
  // the `<` of a malformed tag. 0 if there was no error. Errors from
  // Attributes::NextAttribute() do not change it; they are within the
  // LastEventSpan() of their start tag. Requires Config::xml_substrings =
  // false; otherwise NextEvent() fails on the first start tag when the document
  // has any syntax error, leaving this at 0.
  size_t LastErrorPosition() const;

 private:
  static absl::StatusOr<QuickReader> CreateInternal(
      std::shared_ptr<const std::string> owned_xml, absl::string_view xml,
      Config config);

  QuickReader(std::shared_ptr<const std::string> owned_xml,
              absl::string_view xml,
              std::unique_ptr<rust::QuickReader> reader)
      : owned_xml_(std::move(owned_xml)),
        xml_(xml),
        reader_(ABSL_DIE_IF_NULL(std::move(reader))) {}

  // Declared before `reader_` so destruction drops `reader_` before releasing
  // the backing XML buffer. Null when created via `CreateBorrowing*`. Shared
  // with derived `Start`, `Attributes`, and `Data` handles so zero-copy Rust
  // slices remain valid even if the `QuickReader` is moved or destroyed early.
  std::shared_ptr<const std::string> owned_xml_;
  absl::string_view xml_;
  std::unique_ptr<rust::QuickReader> reader_;
};

class QuickReader::Data {
 public:
  Data(const Data&) = delete;
  Data& operator=(const Data&) = delete;
  Data(Data&& other) noexcept
      : owned_xml_(std::move(other.owned_xml_)),
        raw_content_(std::exchange(other.raw_content_,
                                   rs_std::SliceRef<const uint8_t>())),
        content_(std::exchange(other.content_, std::nullopt)) {}
  Data& operator=(Data&& other) noexcept {
    if (this != &other) {
      content_.reset();
      raw_content_ = rs_std::SliceRef<const uint8_t>();
      owned_xml_.reset();
      owned_xml_ = std::move(other.owned_xml_);
      raw_content_ =
          std::exchange(other.raw_content_, rs_std::SliceRef<const uint8_t>());
      content_ = std::exchange(other.content_, std::nullopt);
    }
    return *this;
  }
  ~Data() = default;

  // Materializes line-ending-normalized content on first call and caches it in
  // `*this`. The returned `string_view` remains valid across moves of `*this`
  // and must not outlive `*this` (or the `Data` instance it was moved into).
  //
  // WARNING: The returned `string_view` is NOT null-terminated. Do NOT pass
  // `.data()` to C APIs expecting null-terminated strings (`printf("%s")`,
  // `strcmp`). Construct a `std::string` first.
  absl::string_view Content() & ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::string_view Content() && = delete;

 private:
  friend class QuickReader;

  Data(std::shared_ptr<const std::string> owned_xml,
       rs_std::SliceRef<const uint8_t> raw_content)
      : owned_xml_(std::move(owned_xml)), raw_content_(raw_content) {}

  // Declared before `raw_content_` so `raw_content_` is never left pointing at
  // a freed buffer during teardown. Released once `content_` is populated.
  std::shared_ptr<const std::string> owned_xml_;
  rs_std::SliceRef<const uint8_t> raw_content_;
  std::optional<rs_std::Vec<uint8_t>> content_;
};

class QuickReader::Name {
 public:
  Name(const Name&) = delete;
  Name& operator=(const Name&) = delete;
  Name(Name&& other) noexcept
      : reader_(std::exchange(other.reader_, nullptr)),
        buf_(std::move(other.buf_)),
        prefix_len_(std::exchange(other.prefix_len_, 0)),
        has_prefix_(std::exchange(other.has_prefix_, false)),
        local_name_valid_(std::exchange(other.local_name_valid_, false)),
        prefix_valid_(std::exchange(other.prefix_valid_, false)),
        resolved_namespace_(
            std::exchange(other.resolved_namespace_, std::nullopt)) {
    other.buf_.clear();
  }
  Name& operator=(Name&& other) noexcept {
    if (this != &other) {
      resolved_namespace_.reset();
      reader_ = std::exchange(other.reader_, nullptr);
      buf_ = std::move(other.buf_);
      other.buf_.clear();
      prefix_len_ = std::exchange(other.prefix_len_, 0);
      has_prefix_ = std::exchange(other.has_prefix_, false);
      local_name_valid_ = std::exchange(other.local_name_valid_, false);
      prefix_valid_ = std::exchange(other.prefix_valid_, false);
      resolved_namespace_ =
          std::exchange(other.resolved_namespace_, std::nullopt);
    }
    return *this;
  }
  ~Name() = default;

  // Views returned by `Name` methods point into non-SSO heap storage owned by
  // `*this`, so they remain valid across moves of `*this` and must not outlive
  // `*this` (or the `Name` instance it was moved into).
  //
  // WARNING: The returned `string_view`s are NOT null-terminated. Do NOT pass
  // `.data()` to C-style APIs expecting null-terminated strings.
  absl::string_view QualifiedName() & ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::string_view QualifiedName() && = delete;

  absl::string_view LocalName() & ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::string_view LocalName() && = delete;

  std::optional<absl::string_view> NamespacePrefix() &
      ABSL_ATTRIBUTE_LIFETIME_BOUND;
  std::optional<absl::string_view> NamespacePrefix() && = delete;

  absl::StatusOr<absl::string_view> ResolvedNamespace() &
      ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::StatusOr<absl::string_view> ResolvedNamespace() && = delete;

  bool LocalNameValid() const;
  bool PrefixValid() const;

 private:
  friend class QuickReader;

  // `reader` is not owned by the constructed object and must outlive it.
  Name(const rust::XmlEvent& event,
       rust::QuickReader* absl_nonnull reader
           ABSL_ATTRIBUTE_LIFETIME_BOUND);

  rust::QuickReader* reader_ = nullptr;  // Not owned.
  // Heap-allocated `std::vector<char>` (never subject to `std::string` SSO) so
  // views into `buf_` remain valid across moves of `Name`.
  std::vector<char> buf_;
  size_t prefix_len_ = 0;
  bool has_prefix_ = false;
  bool local_name_valid_ = false;
  bool prefix_valid_ = false;
  std::optional<rs_std::Vec<uint8_t>> resolved_namespace_;
};

class QuickReader::Attribute {
 public:
  Attribute(const Attribute&) = delete;
  Attribute& operator=(const Attribute&) = delete;
  Attribute(Attribute&& other) noexcept
      : reader_(std::exchange(other.reader_, nullptr)),
        attribute_(std::move(other.attribute_)),
        resolved_namespace_(
            std::exchange(other.resolved_namespace_, std::nullopt)) {}
  Attribute& operator=(Attribute&& other) noexcept {
    if (this != &other) {
      // Drop destination Rust state before moving (Crubit move-assign uses
      // `crubit::MemSwap`).
      resolved_namespace_.reset();
      attribute_ = rust::Attribute();
      reader_ = std::exchange(other.reader_, nullptr);
      attribute_ = std::move(other.attribute_);
      resolved_namespace_ =
          std::exchange(other.resolved_namespace_, std::nullopt);
    }
    return *this;
  }
  ~Attribute() = default;

  // Views returned by `Attribute` methods point into heap storage owned by
  // `*this`, so they remain valid across moves of `*this` and must not outlive
  // `*this` (or the `Attribute` instance it was moved into).
  //
  // WARNING: The returned `string_view`s are NOT null-terminated. Do NOT pass
  // `.data()` to C-style APIs expecting null-terminated strings.
  absl::string_view QualifiedName() & ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::string_view QualifiedName() && = delete;

  // Returns the local name part of the key.
  absl::string_view LocalName() & ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::string_view LocalName() && = delete;

  std::optional<absl::string_view> NamespacePrefix() &
      ABSL_ATTRIBUTE_LIFETIME_BOUND;
  std::optional<absl::string_view> NamespacePrefix() && = delete;

  absl::StatusOr<absl::string_view> ResolvedNamespace() &
      ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::StatusOr<absl::string_view> ResolvedNamespace() && = delete;

  absl::string_view Value() & ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::string_view Value() && = delete;

  bool LocalNameValid() const;
  bool PrefixValid() const;

 private:
  friend class Attributes;

  Attribute(rust::Attribute attribute,
            rust::QuickReader* absl_nonnull reader
                ABSL_ATTRIBUTE_LIFETIME_BOUND)
      : reader_(ABSL_DIE_IF_NULL(reader)), attribute_(std::move(attribute)) {}

  rust::QuickReader* reader_ = nullptr;  // Not owned.
  // Owns `[key | value]` in a single buffer, exposed as views via accessors.
  rust::Attribute attribute_;
  std::optional<rs_std::Vec<uint8_t>> resolved_namespace_;
};

class QuickReader::Attributes {
 public:
  Attributes(const Attributes&) = delete;
  Attributes& operator=(const Attributes&) = delete;
  Attributes(Attributes&& other) noexcept
      : owned_xml_(std::move(other.owned_xml_)),
        reader_(std::exchange(other.reader_, nullptr)),
        raw_tag_(std::exchange(other.raw_tag_, rs_std::StrRef())),
        name_len_(std::exchange(other.name_len_, 0)),
        resolving_namespaces_(
            std::exchange(other.resolving_namespaces_, false)),
        yield_xmlns_attributes_(
            std::exchange(other.yield_xmlns_attributes_, false)),
        attributes_(std::exchange(other.attributes_, std::nullopt)) {}
  Attributes& operator=(Attributes&& other) noexcept {
    if (this != &other) {
      // Drop destination Rust borrows before releasing `owned_xml_` and before
      // moving from `other` (Crubit move-assign uses `crubit::MemSwap`).
      if (attributes_.has_value()) {
        *attributes_ = rust::Attributes();
        attributes_.reset();
      }
      raw_tag_ = rs_std::StrRef();
      owned_xml_.reset();

      owned_xml_ = std::move(other.owned_xml_);
      reader_ = std::exchange(other.reader_, nullptr);
      raw_tag_ = std::exchange(other.raw_tag_, rs_std::StrRef());
      name_len_ = std::exchange(other.name_len_, 0);
      resolving_namespaces_ = std::exchange(other.resolving_namespaces_, false);
      yield_xmlns_attributes_ =
          std::exchange(other.yield_xmlns_attributes_, false);
      attributes_ = std::exchange(other.attributes_, std::nullopt);
    }
    return *this;
  }
  ~Attributes() = default;

  // Returns the next attribute of the current start-tag, or `std::nullopt` once
  // the attribute list is exhausted.
  //
  // Lifetime: the returned `Attribute` owns its `[key | value]` buffer on the
  // heap and holds a non-owning pointer to the `QuickReader` for uncached
  // `ResolvedNamespace()` lookups. Under `CreateOwning*`, `Attributes` shares
  // ownership of the XML buffer until attribute iteration finishes or `*this`
  // is destroyed; under `CreateBorrowing*`, the caller's input buffer must
  // outlive `*this`.
  //
  // KNOWN GAP: `absl::StatusOr::operator->` and `std::optional::operator->`
  // return raw pointers without propagating rvalue ref-qualification, so
  // `(*attrs.NextAttribute())->Value()` compiles without hitting the deleted
  // `&&` overload and dangles at runtime. Bind the optional to a named local:
  //     ASSIGN_OR_RETURN(std::optional<Attribute> attr,
  //                      attrs.NextAttribute());
  //     if (attr.has_value()) { absl::string_view v = attr->Value(); ... }
  absl::StatusOr<std::optional<Attribute>> NextAttribute() &
      ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::StatusOr<std::optional<Attribute>> NextAttribute() && = delete;

 private:
  friend class QuickReader;

  // `reader` is not owned by the constructed object and must outlive it.
  Attributes(std::shared_ptr<const std::string> owned_xml,
             const rust::XmlEvent& event,
             rust::QuickReader* absl_nonnull reader
                 ABSL_ATTRIBUTE_LIFETIME_BOUND)
      : owned_xml_(std::move(owned_xml)),
        reader_(ABSL_DIE_IF_NULL(reader)),
        raw_tag_(event.raw_tag),
        name_len_(event.name_len),
        resolving_namespaces_(event.resolving_namespaces),
        yield_xmlns_attributes_(event.yield_xmlns_attributes) {}

  // Declared before `raw_tag_` and `attributes_` so destruction drops all Rust
  // borrows into `*owned_xml_` before releasing the backing XML buffer.
  std::shared_ptr<const std::string> owned_xml_;
  rust::QuickReader* reader_ = nullptr;  // Not owned.
  rs_std::StrRef raw_tag_;
  size_t name_len_ = 0;
  bool resolving_namespaces_ = false;
  bool yield_xmlns_attributes_ = false;
  std::optional<rust::Attributes> attributes_;
};

struct QuickReader::Start {
 private:
  // Declared first so reverse-declaration-order destruction drops `outer_xml`,
  // `inner_xml`, `attributes`, and `name` before releasing the shared XML
  // buffer.
  std::shared_ptr<const std::string> owned_xml_;

 public:
  Start(QuickReader::Name name, QuickReader::Attributes attributes,
        std::optional<absl::string_view> inner_xml,
        std::optional<absl::string_view> outer_xml, bool self_closing)
      : Start(/*owned_xml=*/nullptr, std::move(name), std::move(attributes),
              inner_xml, outer_xml, self_closing) {}
  Start(const Start&) = delete;
  Start& operator=(const Start&) = delete;
  Start(Start&& other) noexcept
      : owned_xml_(std::move(other.owned_xml_)),
        name(std::move(other.name)),
        attributes(std::move(other.attributes)),
        inner_xml(std::exchange(other.inner_xml, std::nullopt)),
        outer_xml(std::exchange(other.outer_xml, std::nullopt)),
        self_closing(std::exchange(other.self_closing, false)) {}
  Start& operator=(Start&& other) noexcept {
    if (this != &other) {
      inner_xml.reset();
      outer_xml.reset();
      attributes = std::move(other.attributes);
      name = std::move(other.name);
      owned_xml_ = std::move(other.owned_xml_);
      inner_xml = std::exchange(other.inner_xml, std::nullopt);
      outer_xml = std::exchange(other.outer_xml, std::nullopt);
      self_closing = std::exchange(other.self_closing, false);
    }
    return *this;
  }
  ~Start() = default;

  QuickReader::Name name;
  QuickReader::Attributes attributes;
  // The substring of the input XML that is the subtree of the tag, excluding
  // and including, resp., the tag itself. Filled if and only if the
  // `xml_substrings` option was enabled.
  //
  // Lifetime: these views point directly into the input XML buffer (not
  // null-terminated). Under `CreateOwning*`, `Start` shares ownership of that
  // immutable heap buffer so `inner_xml` and `outer_xml` remain valid across
  // `NextEvent()`, moves of `Start`, and even destruction of the `QuickReader`
  // until `Start` itself is destroyed or moved-from. Under `CreateBorrowing*`,
  // they remain valid for as long as the caller's input buffer stays alive and
  // unmutated. Being plain data members, they carry no ref-qualification or
  // `ABSL_ATTRIBUTE_LIFETIME_BOUND` check.
  std::optional<absl::string_view> inner_xml;
  std::optional<absl::string_view> outer_xml;
  bool self_closing;

 private:
  friend class QuickReader;

  Start(std::shared_ptr<const std::string> owned_xml, QuickReader::Name name,
        QuickReader::Attributes attributes,
        std::optional<absl::string_view> inner_xml,
        std::optional<absl::string_view> outer_xml, bool self_closing)
      : owned_xml_(std::move(owned_xml)),
        name(std::move(name)),
        attributes(std::move(attributes)),
        inner_xml(inner_xml),
        outer_xml(outer_xml),
        self_closing(self_closing) {}
};

struct QuickReader::End {
  QuickReader::Name name;
};

struct QuickReader::Text {
  QuickReader::Data data;
};

struct QuickReader::CData {
  QuickReader::Data data;
};

struct QuickReader::Comment {
  QuickReader::Data data;
};

struct QuickReader::Decl {
  QuickReader::Data data;
};

struct QuickReader::PI {
  QuickReader::Data data;
};

struct QuickReader::DocType {
  QuickReader::Data data;
};

// Represents an XML entity reference (e.g. "&lt;"). Invalid or illegal
// character references cause NextEvent() to return an error instead of a
// GeneralRef.
struct QuickReader::GeneralRef {
  GeneralRef(QuickReader::Data data, std::string expanded)
      : data(std::move(data)), expanded(std::move(expanded)) {}
  GeneralRef(const GeneralRef&) = delete;
  GeneralRef& operator=(const GeneralRef&) = delete;
  GeneralRef(GeneralRef&& other) noexcept
      : data(std::move(other.data)),
        expanded(std::exchange(other.expanded, std::string())) {}
  GeneralRef& operator=(GeneralRef&& other) noexcept {
    if (this != &other) {
      data = std::move(other.data);
      expanded = std::exchange(other.expanded, std::string());
    }
    return *this;
  }
  ~GeneralRef() = default;

  QuickReader::Data data;
  // The string expanded from the entity reference (e.g. "<"). Works also for
  // numeric entities ("&#...;"), but is empty for user-defined named entities,
  // to prevent XXE attacks.
  std::string expanded;
};

// Returns the encoding of the XML document, if it is declared. `xml` must be in
// an ASCII-compatible encoding (so, e.g., UTF-16 will not work).
std::optional<std::string> GetXmlEncoding(absl::string_view xml);

// Provides a human-readable description of the event for debugging/logging. It
// may call some methods on `event` that may trigger string copies of the
// associated portions of the XML document. Those copies are cached, which is
// why `event` needs to be a mutable reference.
std::string DescribeEvent(QuickReader::Event& event);

static_assert(!std::is_copy_constructible_v<QuickReader> &&
              !std::is_copy_assignable_v<QuickReader>);
static_assert(!std::is_copy_constructible_v<QuickReader::Event> &&
              !std::is_copy_assignable_v<QuickReader::Event>);
static_assert(!std::is_copy_constructible_v<QuickReader::Data> &&
              !std::is_copy_assignable_v<QuickReader::Data>);
static_assert(!std::is_copy_constructible_v<QuickReader::Name> &&
              !std::is_copy_assignable_v<QuickReader::Name>);
static_assert(!std::is_copy_constructible_v<QuickReader::Attribute> &&
              !std::is_copy_assignable_v<QuickReader::Attribute>);
static_assert(!std::is_copy_constructible_v<QuickReader::Attributes> &&
              !std::is_copy_assignable_v<QuickReader::Attributes>);
static_assert(!std::is_copy_constructible_v<QuickReader::Start> &&
              !std::is_copy_assignable_v<QuickReader::Start>);
static_assert(!std::is_copy_constructible_v<QuickReader::End> &&
              !std::is_copy_assignable_v<QuickReader::End>);
static_assert(!std::is_copy_constructible_v<QuickReader::Text> &&
              !std::is_copy_assignable_v<QuickReader::Text>);
static_assert(!std::is_copy_constructible_v<QuickReader::CData> &&
              !std::is_copy_assignable_v<QuickReader::CData>);
static_assert(!std::is_copy_constructible_v<QuickReader::Comment> &&
              !std::is_copy_assignable_v<QuickReader::Comment>);
static_assert(!std::is_copy_constructible_v<QuickReader::Decl> &&
              !std::is_copy_assignable_v<QuickReader::Decl>);
static_assert(!std::is_copy_constructible_v<QuickReader::PI> &&
              !std::is_copy_assignable_v<QuickReader::PI>);
static_assert(!std::is_copy_constructible_v<QuickReader::DocType> &&
              !std::is_copy_assignable_v<QuickReader::DocType>);
static_assert(!std::is_copy_constructible_v<QuickReader::GeneralRef> &&
              !std::is_copy_assignable_v<QuickReader::GeneralRef>);

}  // namespace security::xml

#endif  // SAFE_BINDINGS_XML_QUICK_READER_H_
