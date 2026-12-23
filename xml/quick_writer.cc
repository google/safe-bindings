#include "quick_writer.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "absl/cleanup/cleanup.h"
#include "absl/functional/overload.h"
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs/result.h"
#include "support/rs/slice_ref.h"
#include "support/rs/str_ref.h"
#include "crubit_helpers/string_conversions.h"
#include "quick_reader.h"
#include "crubit/rust.h"

namespace security::xml {

namespace {

using ::security::crubit_helpers::StringViewFromVecU8;
using WriteResult = rs::Result<bool, rust::WriterError>;

rs::SliceRef<const uint8_t> SliceFromView(absl::string_view s) {
  return rs::SliceRef<const uint8_t>(absl::Span<const uint8_t>(
      reinterpret_cast<const uint8_t*>(s.data()), s.size()));
}

absl::string_view StringViewFromSlice(rs::SliceRef<const uint8_t> slice) {
  if (slice.empty()) {
    return absl::string_view();
  }
  return absl::string_view(reinterpret_cast<const char*>(slice.data()),
                           slice.size());
}

absl::Status WriterErrorToStatus(const rust::WriterError& err) {
  absl::string_view message = StringViewFromVecU8(err.message);
  if (err.is_invalid_argument()) {
    return absl::InvalidArgumentError(message);
  }
  if (err.is_failed_precondition()) {
    return absl::FailedPreconditionError(message);
  }
  return absl::InternalError(message);
}

rust::QuickWriterConfig ToRustConfig(
    const QuickWriter::Config& config) {
  rust::QuickWriterConfig rust_config;
  // LINT.IfChange(WriterConfig)
  rust_config.add_space_before_slash_in_empty_elements =
      config.add_space_before_slash_in_empty_elements;
  rust_config.perform_indent = config.perform_indent;
  // Validated as an ASCII XML 1.0 character in Rust when perform_indent is
  // true.
  rust_config.indent_char = static_cast<uint8_t>(config.indent_char);
  rust_config.indent_size = config.indent_size;
  // LINT.ThenChange(
  //     rust/quick_writer.rs:WriterConfig,
  //     quick_writer.h:WriterConfig
  // )
  return rust_config;
}

}  // namespace

absl::StatusOr<QuickWriter> QuickWriter::Create() { return Create(Config()); }

absl::StatusOr<QuickWriter> QuickWriter::Create(Config config) {
  rs::Result<rust::QuickWriter, rust::WriterError> res =
      rust::QuickWriter::try_new_with_config_and_encoding(
          ToRustConfig(config), SliceFromView(config.output_encoding));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return QuickWriter(std::move(res).value(), /*sink=*/nullptr,
                     config.flush_threshold_bytes);
}

absl::StatusOr<QuickWriter> QuickWriter::CreateWithSink(OutputSink sink) {
  return CreateWithSink(std::move(sink), Config());
}

absl::StatusOr<QuickWriter> QuickWriter::CreateWithSink(OutputSink sink,
                                                        Config config) {
  if (sink == nullptr) {
    return absl::InvalidArgumentError("OutputSink must not be null");
  }
  rs::Result<rust::QuickWriter, rust::WriterError> res =
      rust::QuickWriter::try_new_with_config_and_encoding(
          ToRustConfig(config), SliceFromView(config.output_encoding));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return QuickWriter(std::move(res).value(), std::move(sink),
                     config.flush_threshold_bytes);
}

QuickWriter::QuickWriter() : QuickWriter(Config()) {}

QuickWriter::QuickWriter(Config config)
    : flush_threshold_bytes_(config.flush_threshold_bytes) {
  rs::Result<rust::QuickWriter, rust::WriterError> res =
      rust::QuickWriter::try_new_with_config_and_encoding(
          ToRustConfig(config), SliceFromView(config.output_encoding));
  if (!res.has_value()) {
    init_error_ = WriterErrorToStatus(std::move(res).err());
    return;
  }
  rust_writer_ = std::move(res).value();
}

QuickWriter::QuickWriter(rust::QuickWriter rust_writer, OutputSink sink,
                         size_t flush_threshold_bytes)
    : rust_writer_(std::move(rust_writer)),
      sink_(std::move(sink)),
      flush_threshold_bytes_(flush_threshold_bytes) {}

absl::Status QuickWriter::CheckOperational() const {
  if (in_sink_callback_) {
    return absl::FailedPreconditionError(
        "QuickWriter methods cannot be called re-entrantly from OutputSink");
  }
  ABSL_RETURN_IF_ERROR(init_error_);
  ABSL_RETURN_IF_ERROR(sink_error_);
  return absl::OkStatus();
}

absl::Status QuickWriter::DrainToSink(absl::string_view chunk) {
  if (chunk.empty()) {
    return absl::OkStatus();
  }
  absl::Status status = absl::InternalError("OutputSink threw an exception");
  {
    in_sink_callback_ = true;
    auto cleanup = absl::MakeCleanup([&]() {
      in_sink_callback_ = false;
      rust_writer_.clear_buffered_bytes();
      if (!status.ok()) {
        sink_error_ = status;
      }
    });
    status = sink_(chunk);
  }
  return status;
}

absl::Status QuickWriter::MaybeFlushToSink() {
  if (sink_ == nullptr) {
    return absl::OkStatus();
  }
  const size_t buffered = rust_writer_.buffered_len();
  if (buffered == 0 || buffered < flush_threshold_bytes_) {
    return absl::OkStatus();
  }
  return DrainToSink(StringViewFromSlice(rust_writer_.buffered_bytes()));
}

absl::Status QuickWriter::StartDocument() {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  WriteResult res = rust_writer_.write_start_document();
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return MaybeFlushToSink();
}

absl::Status QuickWriter::StartElement(absl::string_view name) {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  WriteResult res = rust_writer_.write_start_element(SliceFromView(name));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return MaybeFlushToSink();
}

absl::Status QuickWriter::AddAttribute(absl::string_view name,
                                       absl::string_view value) {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  WriteResult res =
      rust_writer_.write_attribute(SliceFromView(name), SliceFromView(value));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return absl::OkStatus();
}

absl::Status QuickWriter::EndElement(absl::string_view name) {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  WriteResult res = rust_writer_.write_end_element(SliceFromView(name));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return MaybeFlushToSink();
}

absl::Status QuickWriter::WriteEmptyElement(absl::string_view name) {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  WriteResult res = rust_writer_.write_empty_element(SliceFromView(name));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return MaybeFlushToSink();
}

absl::Status QuickWriter::WriteText(absl::string_view content) {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  WriteResult res = rust_writer_.write_characters(SliceFromView(content));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return MaybeFlushToSink();
}

absl::Status QuickWriter::WriteCData(absl::string_view content) {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  WriteResult res = rust_writer_.write_cdata(SliceFromView(content));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return MaybeFlushToSink();
}

absl::Status QuickWriter::WriteComment(absl::string_view comment) {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  WriteResult res = rust_writer_.write_comment(SliceFromView(comment));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return MaybeFlushToSink();
}

absl::Status QuickWriter::WriteProcessingInstruction(
    absl::string_view content) {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  WriteResult res =
      rust_writer_.write_processing_instruction(SliceFromView(content));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return MaybeFlushToSink();
}

absl::Status QuickWriter::WriteGeneralReference(absl::string_view name) {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  WriteResult res = rust_writer_.write_general_reference(SliceFromView(name));
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return MaybeFlushToSink();
}

absl::Status QuickWriter::WriteEvent(QuickReader::Event& event) {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  return std::visit(
      absl::Overload{
          [this](QuickReader::Decl& decl) -> absl::Status {
            // Ignores version, encoding, and the standalone flag for
            // simplicity.
            return StartDocument();
          },
          [this](QuickReader::Start& start) -> absl::Status {
            absl::string_view qname = start.name.QualifiedName();
            absl::Status s = StartElement(qname);
            if (!s.ok()) return s;
            while (true) {
              absl::StatusOr<std::optional<QuickReader::Attribute>> attr =
                  start.attributes.NextAttribute();
              if (!attr.ok()) return attr.status();
              if (!attr->has_value()) break;
              s = AddAttribute((**attr).QualifiedName(), (**attr).Value());
              if (!s.ok()) return s;
            }
            if (start.self_closing) {
              // If the QuickReader parsed this as a self-closing tag (e.g.,
              // <a/>), we need to close the element. The current Rust writer
              // API does not provide a way to write a self-closing tag with
              // attributes after calling StartElement and AddAttribute. Calling
              // EndElement will result in <a></a> instead of <a/>, but it
              // ensures the XML remains well-formed. To achieve <a/>, the
              // underlying Rust quick_writer would need enhancement.
              return EndElement(qname);
            }
            return absl::OkStatus();
          },
          [this](QuickReader::End& end) -> absl::Status {
            return EndElement(end.name.QualifiedName());
          },
          [this](QuickReader::Text& text) -> absl::Status {
            return WriteText(text.data.Content());
          },
          [this](QuickReader::CData& cdata) -> absl::Status {
            return WriteCData(cdata.data.Content());
          },
          [this](QuickReader::Comment& comment) -> absl::Status {
            return WriteComment(comment.data.Content());
          },
          [this](QuickReader::PI& pi) -> absl::Status {
            return WriteProcessingInstruction(pi.data.Content());
          },
          [](QuickReader::DocType&) -> absl::Status {
            return absl::OkStatus();
          },
          [this](QuickReader::GeneralRef& ref) -> absl::Status {
            return WriteGeneralReference(ref.data.Content());
          },
          [](QuickReader::Eof) -> absl::Status { return absl::OkStatus(); },
      },
      event);
}

absl::Status QuickWriter::Flush() {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  rs::Result<rs::SliceRef<const uint8_t>, rust::WriterError> res =
      rust_writer_.content();
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  if (sink_ == nullptr) {
    return absl::OkStatus();
  }
  return DrainToSink(StringViewFromSlice(std::move(res).value()));
}

absl::Status QuickWriter::ClearBuffer() {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  if (sink_ != nullptr) {
    return absl::FailedPreconditionError(
        "ClearBuffer() is not supported when writing to an output sink");
  }
  rust_writer_.clear_buffered_bytes();
  return absl::OkStatus();
}

absl::Status QuickWriter::Reset() {
  if (in_sink_callback_) {
    return absl::FailedPreconditionError(
        "QuickWriter methods cannot be called re-entrantly from OutputSink");
  }
  ABSL_RETURN_IF_ERROR(init_error_);
  sink_error_ = absl::OkStatus();
  rust_writer_.reset();
  return absl::OkStatus();
}

absl::StatusOr<std::string> QuickWriter::Content() {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  if (sink_ != nullptr) {
    return absl::FailedPreconditionError(
        "Content() is not supported when writing to an output sink");
  }
  rs::Result<rs::SliceRef<const uint8_t>, rust::WriterError> res =
      rust_writer_.content();
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  return std::string(StringViewFromSlice(std::move(res).value()));
}

absl::StatusOr<std::string> QuickWriter::TakeContent() {
  ABSL_RETURN_IF_ERROR(CheckOperational());
  if (sink_ != nullptr) {
    return absl::FailedPreconditionError(
        "TakeContent() is not supported when writing to an output sink");
  }
  rs::Result<rs::SliceRef<const uint8_t>, rust::WriterError> res =
      rust_writer_.content();
  if (!res.has_value()) {
    return WriterErrorToStatus(std::move(res).err());
  }
  std::string out(StringViewFromSlice(std::move(res).value()));
  rust_writer_.clear_buffered_bytes();
  return out;
}

absl::StatusOr<std::string> QuickWriter::OutputEncoding() const {
  ABSL_RETURN_IF_ERROR(init_error_);
  rs::StrRef name = rust_writer_.output_encoding_name();
  return std::string(name.to_string_view());
}

}  // namespace security::xml
