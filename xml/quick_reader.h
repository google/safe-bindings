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
#include "support/rs/vec.h"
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
    // If true, the `QuickReader` will reject markup that is not well-formed
    // (https://www.w3.org/TR/xml/#dt-wellformed) but that quick-xml accepts, as
    // expat does, e.g. an unescaped '&' in an attribute value, "]]>" in text,
    // "--" in a comment, or an element or attribute name that is not a valid
    // XML `Name`. If false, such markup is kept as written.
    bool reject_malformed_markup = false;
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
  // outlive the QuickReader instance and any events returned by it, and must
  // not be mutated while the QuickReader or any derived events are alive.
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
  // Lifetime: Events and their child accessor objects (Name, Attribute,
  // Attributes) hold non-owning pointers to the QuickReader's heap-allocated
  // parser state, so the QuickReader (or the instance it was moved into) must
  // outlive them. In addition, views returned by Data, Name, and Attribute
  // accessors borrow from cached buffers owned by that Event/Attribute object,
  // so the Event/Attribute (or the instance it was moved into) must outlive any
  // view obtained from it.
  //
  // Accessors are `&`-qualified with ABSL_ATTRIBUTE_LIFETIME_BOUND, so Clang
  // rejects (-Werror,-Wdangling) dangling initializations chained off a
  // temporary StatusOr<Event>. Three things are NOT diagnosed: assignment
  // into an already-declared variable, escape from an inner scope, and
  // laundering the view through an intervening unannotated function call.
  // Attributes::NextAttribute() has a further gap of its own; see there.
  // Bind the Event to a named local variable and copy anything that must
  // outlive the Event or the next NextEvent() call.
  absl::StatusOr<Event> NextEvent() ABSL_ATTRIBUTE_LIFETIME_BOUND;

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
      std::unique_ptr<const std::string> owned_xml, absl::string_view xml,
      Config config);

  QuickReader(std::unique_ptr<const std::string> owned_xml,
              absl::string_view xml,
              std::unique_ptr<rust::QuickReader> reader)
      : owned_xml_(std::move(owned_xml)),
        xml_(xml),
        reader_(ABSL_DIE_IF_NULL(std::move(reader))) {}

  // Declared before `reader_` so that destruction drops `reader_` before
  // freeing the backing XML buffer. Null when created via `CreateBorrowing*`.
  // Heap-allocated in a `unique_ptr` so small-string-optimization buffers do
  // not relocate when `QuickReader` is moved.
  std::unique_ptr<const std::string> owned_xml_;
  absl::string_view xml_;
  std::unique_ptr<rust::QuickReader> reader_;
};

class QuickReader::Data {
 public:
  Data(const Data&) = delete;
  Data& operator=(const Data&) = delete;
  Data(Data&& other) noexcept
      : event_(std::move(other.event_)),
        content_(std::exchange(other.content_, std::nullopt)) {}
  Data& operator=(Data&& other) noexcept {
    if (this != &other) {
      // Reset destination Rust state before moving from `other`: Crubit move
      // assignment uses `crubit::MemSwap`, which would otherwise swap `*this`'s
      // old borrows into the moved-from `other` instead of dropping them.
      content_.reset();
      event_ = rust::XmlEvent();
      event_ = std::move(other.event_);
      content_ = std::exchange(other.content_, std::nullopt);
    }
    return *this;
  }
  ~Data() = default;

  // The returned `string_view` must not outlive `*this`. A safer way to do this
  // would be to return a `std::string`, but that would force an extra copy for
  // every call. There already is a copy made on the Rust side, for other
  // reasons (lifetimes of references to the reader from the event), but sadly
  // we cannot turn that directly into a `std::string` there, because inside
  // Rust one cannot construct a `std::string`. Therefore Rust always delivers a
  // `rs::Vec<uint8_t>`. Turning that into a `std::string` on the C++ side
  // would be the second copy.
  //
  // WARNING: The returned string_view is NOT null-terminated. Do NOT pass
  // `.data()` to C APIs expecting null-terminated strings (`printf("%s")`,
  // `strcmp`). Construct a `std::string` first.
  absl::string_view Content() & ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::string_view Content() && = delete;

 private:
  friend class QuickReader;

  explicit Data(rust::XmlEvent event) : event_(std::move(event)) {}

  rust::XmlEvent event_;
  // `content_` is lazily initialized to avoid copying the content if it is not
  // needed, which might frequently be the case.
  std::optional<rs::Vec<uint8_t>> content_;
};

class QuickReader::Name {
 public:
  Name(const Name&) = delete;
  Name& operator=(const Name&) = delete;
  Name(Name&& other) noexcept
      : reader_(std::exchange(other.reader_, nullptr)),
        event_(std::move(other.event_)),
        qualified_name_(std::exchange(other.qualified_name_, std::nullopt)),
        local_name_(std::exchange(other.local_name_, std::nullopt)),
        namespace_prefix_(std::exchange(other.namespace_prefix_, std::nullopt)),
        resolved_namespace_(
            std::exchange(other.resolved_namespace_, std::nullopt)) {}
  Name& operator=(Name&& other) noexcept {
    if (this != &other) {
      // Drop destination Rust state before moving (see `Data::operator=`).
      qualified_name_.reset();
      local_name_.reset();
      namespace_prefix_.reset();
      resolved_namespace_.reset();
      event_ = rust::XmlEvent();
      reader_ = std::exchange(other.reader_, nullptr);
      event_ = std::move(other.event_);
      qualified_name_ = std::exchange(other.qualified_name_, std::nullopt);
      local_name_ = std::exchange(other.local_name_, std::nullopt);
      namespace_prefix_ = std::exchange(other.namespace_prefix_, std::nullopt);
      resolved_namespace_ =
          std::exchange(other.resolved_namespace_, std::nullopt);
    }
    return *this;
  }
  ~Name() = default;

  // The returned `string_view`s must not outlive `*this`. A safer way to do
  // this would be to return a `std::string`, but that would force an extra copy
  // for every call. Even if there were just one call, there would be two
  // copies, because inside Rust one cannot construct a `std::string` so it's
  // always input -> `rs::Vec<uint8_t>` -> `std::string`.
  //
  // WARNING: The returned string_views are NOT null-terminated. Do NOT pass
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
  Name(rust::XmlEvent event,
       rust::QuickReader* absl_nonnull reader
           ABSL_ATTRIBUTE_LIFETIME_BOUND)
      : reader_(ABSL_DIE_IF_NULL(reader)), event_(std::move(event)) {}

  rust::QuickReader* reader_;  // Not owned.
  rust::XmlEvent event_;
  // The following 4 fields are lazily initialized to avoid copying the content
  // if not needed, which might frequently be the case.
  std::optional<rs::Vec<uint8_t>> qualified_name_;
  std::optional<rs::Vec<uint8_t>> local_name_;
  // The double-optional is on purpose: the outer one is for the lazy retrieval.
  // The inner one matches the Rust API, which can signal that there was no
  // prefix (no ":" in the qualified name) as opposed to an empty prefix.
  std::optional<std::optional<rs::Vec<uint8_t>>> namespace_prefix_;
  std::optional<rs::Vec<uint8_t>> resolved_namespace_;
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
      // Drop destination Rust state before moving (see `Data::operator=`).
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

  // WARNING: The returned string_views from Attribute methods are NOT
  // null-terminated, empty views may have `data() == nullptr` (check `empty()`
  // before forwarding `(data(), size())` to C APIs such as `memcpy`/`memcmp`),
  // and returned string_views must not outlive `*this` (or the Attribute it was
  // moved into). Do NOT pass `.data()` to C-style APIs expecting
  // null-terminated strings.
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

  rust::QuickReader* reader_;  // Not owned.
  // Owns `[key | value]` in a single buffer, exposed as views via accessors.
  rust::Attribute attribute_;
  std::optional<rs::Vec<uint8_t>> resolved_namespace_;
};

class QuickReader::Attributes {
 public:
  Attributes(const Attributes&) = delete;
  Attributes& operator=(const Attributes&) = delete;
  Attributes(Attributes&& other) noexcept
      : reader_(std::exchange(other.reader_, nullptr)),
        attributes_(std::move(other.attributes_)) {}
  Attributes& operator=(Attributes&& other) noexcept {
    if (this != &other) {
      // Drop destination Rust state before moving (see `Data::operator=`).
      attributes_ = rust::Attributes();
      reader_ = std::exchange(other.reader_, nullptr);
      attributes_ = std::move(other.attributes_);
    }
    return *this;
  }
  ~Attributes() = default;

  // Returns the next attribute of the current start-tag, or std::nullopt once
  // the attribute list is exhausted.
  //
  // Lifetime: the returned Attribute holds a non-owning pointer to the
  // QuickReader's heap-allocated parser state (used by ResolvedNamespace()),
  // and its accessors hand out views into its packed buffer (and lazily cached
  // ResolvedNamespace() buffer) owned by the Attribute itself. The QuickReader
  // must outlive the Attribute, and the Attribute (or the instance it was moved
  // into) must outlive any view taken from it.
  //
  // KNOWN GAP: the return type routes through std::optional, and
  // `std::optional::operator->` is the one optional accessor that is neither
  // ref-qualified nor ABSL_ATTRIBUTE_LIFETIME_BOUND. It therefore breaks the
  // lifetime chain, and this compiles *silently* and dangles at runtime:
  //     absl::string_view v = (*attrs.NextAttribute())->Value();
  // Fully dereferencing instead reaches the deleted `&&` overload and IS
  // rejected, but it is an unpleasant spelling:
  //     absl::string_view v = (**attrs.NextAttribute()).Value();  // error
  // Prefer binding the optional to a named local:
  //     ABSL_ASSIGN_OR_RETURN(std::optional<Attribute> attr,
  //                           attrs.NextAttribute());
  //     if (attr.has_value()) { absl::string_view v = attr->Value(); ... }
  absl::StatusOr<std::optional<Attribute>> NextAttribute()
      ABSL_ATTRIBUTE_LIFETIME_BOUND;

 private:
  friend class QuickReader;

  // `reader` is not owned by the constructed object and must outlive it.
  Attributes(rust::Attributes attributes,
             rust::QuickReader* absl_nonnull reader
                 ABSL_ATTRIBUTE_LIFETIME_BOUND)
      : reader_(ABSL_DIE_IF_NULL(reader)), attributes_(std::move(attributes)) {}

  rust::QuickReader* reader_;  // Not owned.
  rust::Attributes attributes_;
};

struct QuickReader::Start {
  Start(QuickReader::Name name, QuickReader::Attributes attributes,
        std::optional<absl::string_view> inner_xml,
        std::optional<absl::string_view> outer_xml, bool self_closing)
      : name(std::move(name)),
        attributes(std::move(attributes)),
        inner_xml(inner_xml),
        outer_xml(outer_xml),
        self_closing(self_closing) {}
  Start(const Start&) = delete;
  Start& operator=(const Start&) = delete;
  Start(Start&& other) noexcept
      : name(std::move(other.name)),
        attributes(std::move(other.attributes)),
        inner_xml(std::exchange(other.inner_xml, std::nullopt)),
        outer_xml(std::exchange(other.outer_xml, std::nullopt)),
        self_closing(std::exchange(other.self_closing, false)) {}
  Start& operator=(Start&& other) noexcept {
    if (this != &other) {
      name = std::move(other.name);
      attributes = std::move(other.attributes);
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
  // Lifetime differs from other views in this header: these point into the
  // underlying XML buffer rather than into per-event caches, so they are NOT
  // invalidated by the next NextEvent(). When created via `CreateBorrowing*`
  // (or `Create*`), they point into the caller's input buffer and stay valid
  // for as long as that buffer remains alive and unmutated. When created via
  // `CreateOwning*`, they point into the `QuickReader`'s owned buffer and stay
  // valid across `NextEvent()` and moves of the `QuickReader`, but dangle once
  // the `QuickReader` is destroyed or move-assigned over. Being plain data
  // members, they carry no ref-qualification or LIFETIME_BOUND guard at all;
  // nothing here is checked at compile time.
  std::optional<absl::string_view> inner_xml;
  std::optional<absl::string_view> outer_xml;
  bool self_closing;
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
// GeneralRef, and so do entity references whose name is not a valid XML `Name`
// (https://www.w3.org/TR/xml/#NT-EntityRef) if
// `Config::reject_malformed_markup` is set.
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

// Returns the length of the longest prefix of `xml` that is valid UTF-8 and
// only has characters that XML 1.0 allows
// (https://www.w3.org/TR/xml/#charsets), i.e. the offset of the first byte for
// which `QuickReader` would reject `xml`, or `xml.size()` if there is none.
size_t SpanValidXmlChars(absl::string_view xml);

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
