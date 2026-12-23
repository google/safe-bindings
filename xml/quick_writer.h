#ifndef SAFE_BINDINGS_XML_QUICK_WRITER_H_
#define SAFE_BINDINGS_XML_QUICK_WRITER_H_

#include <cstddef>
#include <string>
#include <type_traits>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "quick_reader.h"
#include "crubit/rust.h"

namespace security::xml {

// QuickWriter wraps the Rust quick-xml Writer in an idiomatic C++ interface.
// It is the counterpart to QuickReader and supports both writing events parsed
// by QuickReader and streaming XML generation.
//
// Inputs passed to QuickWriter methods must be valid UTF-8. Output can be
// encoded in UTF-8 (default) or another supported character encoding via
// `Config::output_encoding`, and can either be accumulated in memory or
// streamed incrementally to a caller-supplied `OutputSink`.
class QuickWriter {
 public:
  struct Config {
    // LINT.IfChange(WriterConfig)
    // If true, adds a space before the slash in empty elements (<tag />).
    bool add_space_before_slash_in_empty_elements = false;
    // If true, indents nested elements.
    bool perform_indent = false;
    // Character used for indentation when perform_indent is true. Must be a
    // valid ASCII XML 1.0 character (for example, ' ' or '\t').
    char indent_char = ' ';
    // Number of indent characters per level.
    size_t indent_size = 2;
    // LINT.ThenChange(
    //     rust/quick_writer.rs:WriterConfig,
    //     quick_writer.cc:WriterConfig
    // )
    // Output character encoding (IANA/WHATWG label, case-insensitive). Handled
    // separately from `QuickWriterConfig` at FFI construction time.
    // Supports UTF-8 (default), US-ASCII, ISO-8859-1, UTF-16 (UTF-16LE with
    // BOM), UTF-16LE, UTF-16BE, and WHATWG legacy encodings (such as
    // windows-1252, ISO-8859-2..16, Shift_JIS, EUC-JP, ISO-2022-JP, GBK,
    // gb18030, Big5, EUC-KR, and KOI8-R).
    //
    // Unmappable characters in text content and attribute values are written as
    // uppercase hexadecimal character references (`&#x...;`). Unmappable
    // characters in markup (tag/attribute names, comments, CDATA, processing
    // instructions, general references, or `indent_char`), as well as illegal
    // XML 1.0 characters in non-UTF-8 encodings, fail with
    // `InvalidArgumentError`.
    std::string output_encoding = "UTF-8";
    // Approximate byte threshold at which buffered output is automatically
    // flushed to an incremental `OutputSink`. Ignored when writing to the
    // in-memory buffer. Setting this to 0 flushes after every serialized write.
    size_t flush_threshold_bytes = 4096;
  };

  // Callback that receives incrementally serialized XML byte chunks in the
  // configured output encoding. `QuickWriter` never invokes the sink with an
  // empty chunk (`chunk.empty()` is always false). Returning a non-OK status
  // fails the current write or `Flush()` call and puts the writer into a failed
  // state until `Reset()` is called.
  //
  // Implementations must not invoke methods on the same `QuickWriter`
  // re-entrantly while a callback is running.
  using OutputSink = absl::AnyInvocable<absl::Status(absl::string_view)>;

  // Creates an in-memory QuickWriter, validating `config` immediately.
  static absl::StatusOr<QuickWriter> Create();
  static absl::StatusOr<QuickWriter> Create(Config config);

  // Creates a streaming QuickWriter that incrementally writes serialized byte
  // chunks to `sink`. `sink` must be non-null; passing an empty `OutputSink`
  // fails with `InvalidArgumentError`.
  //
  // Callers must call `Flush()` after finishing a document (or before reading
  // from the underlying destination) to flush any pending start element and
  // remaining buffered bytes. `~QuickWriter()` does not invoke `sink`.
  //
  // `Content()`, `TakeContent()`, and `ClearBuffer()` are not available on a
  // sink-backed writer and return `FailedPreconditionError`.
  static absl::StatusOr<QuickWriter> CreateWithSink(OutputSink sink);
  static absl::StatusOr<QuickWriter> CreateWithSink(OutputSink sink,
                                                    Config config);

  QuickWriter();
  // Creates an in-memory QuickWriter with `config`.
  // Prefer `Create(config)` when `config.output_encoding` may be dynamic or
  // non-UTF-8: if `config` is invalid, this constructor cannot return an error
  // immediately and instead puts the writer into a failed state so all
  // subsequent operations return `InvalidArgumentError`.
  explicit QuickWriter(Config config);

  QuickWriter(const QuickWriter&) = delete;
  QuickWriter& operator=(const QuickWriter&) = delete;
  QuickWriter(QuickWriter&&) noexcept = default;
  QuickWriter& operator=(QuickWriter&&) noexcept = default;
  ~QuickWriter() = default;

  // Type-compatible API with QuickReader::Event.
  // Consumes a QuickReader event and emits the corresponding XML output.
  absl::Status WriteEvent(QuickReader::Event& event);

  // Streaming API.
  absl::Status StartDocument();
  absl::Status StartElement(absl::string_view name);
  absl::Status AddAttribute(absl::string_view name, absl::string_view value);
  absl::Status EndElement(absl::string_view name);
  absl::Status WriteEmptyElement(absl::string_view name);
  absl::Status WriteText(absl::string_view content);
  absl::Status WriteCData(absl::string_view content);
  absl::Status WriteComment(absl::string_view comment);
  absl::Status WriteProcessingInstruction(absl::string_view content);
  absl::Status WriteGeneralReference(absl::string_view name);

  // Flushes any pending start element and, for sink-backed writers, writes all
  // remaining buffered bytes to the `OutputSink`.
  //
  // Completed XML elements, comments, PIs, and CDATA sections always return
  // stateful encodings (such as ISO-2022-JP) to ASCII shift state. Calling
  // `Flush()` mid-document preserves encoder shift state across consecutive
  // `WriteText()` calls so concatenated chunks decode cleanly without spurious
  // escape transitions.
  absl::Status Flush();

  // Empties already-serialized bytes in the in-memory output buffer without
  // flushing any pending start element, while preserving the writer's
  // open-element indentation depth, output encoding, and BOM state so writing
  // can continue in the same document. Call `Flush()` or `Content()` first if
  // you also want a pending start element serialized before clearing. Returns
  // `FailedPreconditionError` on a sink-backed writer.
  absl::Status ClearBuffer();

  // Resets all per-document state (pending start element, indentation depth,
  // buffered bytes, BOM/encoder state, and any prior sink error) so the writer
  // can be reused for a new document with the same configuration and sink.
  // Does not invoke the `OutputSink`.
  absl::Status Reset();

  // Returns a copy of the accumulated in-memory XML output buffer (after
  // flushing any pending start element). Returns `FailedPreconditionError` on a
  // sink-backed writer.
  absl::StatusOr<std::string> Content();

  // Returns the accumulated in-memory XML output bytes (after flushing any
  // pending start element) and clears the internal buffer while preserving
  // open-element indentation, encoding, and BOM state for incremental draining.
  // Returns `FailedPreconditionError` on a sink-backed writer.
  absl::StatusOr<std::string> TakeContent();

  // Returns the canonical IANA/WHATWG name of the configured output encoding
  // (for example, "UTF-8", "ISO-8859-1", "US-ASCII", "UTF-16", or "Shift_JIS").
  absl::StatusOr<std::string> OutputEncoding() const;

 private:
  QuickWriter(rust::QuickWriter rust_writer, OutputSink sink,
              size_t flush_threshold_bytes);

  absl::Status CheckOperational() const;
  absl::Status MaybeFlushToSink();
  absl::Status DrainToSink(absl::string_view chunk);

  rust::QuickWriter rust_writer_;
  OutputSink sink_;
  size_t flush_threshold_bytes_ = 4096;
  absl::Status init_error_;
  absl::Status sink_error_;
  bool in_sink_callback_ = false;
};

static_assert(!std::is_copy_constructible_v<QuickWriter> &&
              !std::is_copy_assignable_v<QuickWriter>);
static_assert(std::is_move_constructible_v<QuickWriter> &&
              std::is_move_assignable_v<QuickWriter>);

}  // namespace security::xml

#endif  // SAFE_BINDINGS_XML_QUICK_WRITER_H_
