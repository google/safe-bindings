#ifndef SAFE_BINDINGS_XML_QUICK_READER_H_
#define SAFE_BINDINGS_XML_QUICK_READER_H_

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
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
  // outlive them. Views returned by Data, Name, and Attribute accessors borrow
  // from the input `xml` buffer, from heap-allocated buffers owned by that
  // Event/Attribute, or (for ResolvedNamespace()) from the QuickReader's
  // current namespace resolver state. Thus, the Event/Attribute (or the
  // instance it was moved into) must outlive any view obtained from it, and
  // ResolvedNamespace() views must not outlive the next NextEvent() call.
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
  // Returns a view of the event's normalized content. When no '\r' line-ending
  // normalization is needed, the view borrows directly from the input `xml`
  // buffer; otherwise it borrows from a normalized buffer owned by `*this`.
  // The returned `string_view` must not outlive `*this` (or the instance it
  // was moved into) or the `QuickReader` / input `xml` buffer.
  //
  // WARNING: The returned string_view is NOT null-terminated. Do NOT pass
  // `.data()` to C APIs expecting null-terminated strings (`printf("%s")`,
  // `strcmp`). Construct a `std::string` first.
  absl::string_view Content() & ABSL_ATTRIBUTE_LIFETIME_BOUND;
  absl::string_view Content() && = delete;

 private:
  friend class QuickReader;

  explicit Data(absl::string_view raw_content) : raw_content_(raw_content) {}

  absl::string_view raw_content_;
  // Lazily allocated only when `raw_content_` contains '\r' and requires line
  // ending normalization. Heap-allocated via `unique_ptr` so views remain
  // valid across `Data`/`Event` moves even for short (SSO) strings.
  std::unique_ptr<std::string> normalized_content_;
};

class QuickReader::Name {
 public:
  // `QualifiedName()`, `LocalName()`, and `NamespacePrefix()` return views
  // directly into the input `xml` buffer. `ResolvedNamespace()` returns a view
  // into the `QuickReader`'s current namespace resolver state, which remains
  // valid until the next `NextEvent()` call or `QuickReader` destruction. The
  // returned `string_view`s must not outlive `*this`, the `QuickReader`, or
  // (for `ResolvedNamespace()`) the next `NextEvent()` call.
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
  Name(absl::string_view qname, rust::QuickReader* absl_nonnull reader
                                    ABSL_ATTRIBUTE_LIFETIME_BOUND)
      : reader_(ABSL_DIE_IF_NULL(reader)), qname_(qname) {}

  rust::QuickReader* reader_;  // Not owned.
  absl::string_view qname_;
};

class QuickReader::Attribute {
 public:
  // `QualifiedName()`, `LocalName()`, `NamespacePrefix()`, and `Value()` return
  // views into buffers owned by `*this` (valid as long as `*this` or the
  // instance it was moved into is alive). `ResolvedNamespace()` returns a view
  // into the `QuickReader`'s current namespace resolver state (valid until the
  // next `NextEvent()` call or `QuickReader` destruction).
  //
  // WARNING: The returned string_views from Attribute methods are NOT
  // null-terminated. Do NOT pass `.data()` to C-style APIs expecting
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

  Attribute(rust::Attribute&& attribute,
            rust::QuickReader* absl_nonnull reader
                ABSL_ATTRIBUTE_LIFETIME_BOUND)
      : reader_(ABSL_DIE_IF_NULL(reader)), attribute_(std::move(attribute)) {}

  rust::QuickReader* reader_;  // Not owned.
  // Owns the key and value, which are returned as views into it.
  rust::Attribute attribute_;
};

class QuickReader::Attributes {
 public:
  // Returns the next attribute of the current start-tag, or std::nullopt once
  // the attribute list is exhausted.
  //
  // Lifetime: the returned Attribute holds a non-owning pointer to the
  // QuickReader's heap-allocated parser state (used by ResolvedNamespace()),
  // and its key/value accessors hand out views into buffers owned by the
  // Attribute itself, while ResolvedNamespace() borrows from the QuickReader's
  // current namespace resolver state (valid until the next NextEvent() call).
  // The QuickReader must outlive the Attribute, and the Attribute (or the
  // instance it was moved into) must outlive any view taken from it.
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
  //     ASSIGN_OR_RETURN(std::optional<Attribute> attr,
  //                      attrs.NextAttribute());
  //     if (attr.has_value()) { absl::string_view v = attr->Value(); ... }
  absl::StatusOr<std::optional<Attribute>> NextAttribute()
      ABSL_ATTRIBUTE_LIFETIME_BOUND;

 private:
  friend class QuickReader;

  // `reader` is not owned by the constructed object and must outlive it.
  Attributes(absl::string_view raw_tag, size_t name_len,
             bool resolving_namespaces, bool yield_xmlns_attributes,
             rust::QuickReader* absl_nonnull reader
                 ABSL_ATTRIBUTE_LIFETIME_BOUND)
      : reader_(ABSL_DIE_IF_NULL(reader)),
        raw_tag_(raw_tag),
        name_len_(name_len),
        resolving_namespaces_(resolving_namespaces),
        yield_xmlns_attributes_(yield_xmlns_attributes) {}

  rust::QuickReader* reader_;  // Not owned.
  absl::string_view raw_tag_;
  size_t name_len_;
  bool resolving_namespaces_;
  bool yield_xmlns_attributes_;
  // Lazily initialized on the first NextAttribute() call when `raw_tag_` is
  // non-empty, avoiding Rust FFI and move overhead when attributes are unused.
  std::optional<rust::Attributes> attributes_;
};

struct QuickReader::Start {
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
// GeneralRef.
struct QuickReader::GeneralRef {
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

}  // namespace security::xml

#endif  // SAFE_BINDINGS_XML_QUICK_READER_H_
