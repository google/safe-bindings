#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs/result.h"
#include "support/rs/unit.h"
#include "support/rs/vec.h"
#include "crubit_helpers/string_conversions.h"
#include "test_utils/file_utils.h"
#include "crubit/rust.h"

namespace {

using ::absl_testing::IsOk;
using ::security::crubit_helpers::StringViewFromVecU8;
using ::security::safe_bindings::test_utils::GetTempFilePathWithRandomName;

constexpr absl::string_view kZipTestdataDir = "zip/testdata";

std::string GetTestFilePath(absl::string_view filename) {
  return security::safe_bindings::test_utils::GetTestdataPath(kZipTestdataDir,
                                                              filename);
}

absl::StatusOr<std::string> ReadTestFile(absl::string_view filename) {
  return security::safe_bindings::test_utils::ReadTestdataFile(kZipTestdataDir,
                                                               filename);
}

absl::Span<const uint8_t> SpanFromString(absl::string_view s) {
  return absl::Span<const uint8_t>(reinterpret_cast<const uint8_t*>(s.data()),
                                   s.size());
}

constexpr absl::string_view kTestZipFile = "test_zip.zip";
constexpr absl::string_view kTestfileNotInZIP = "notinzip";
constexpr std::array<absl::string_view, 2> kTestfileNames =
    std::to_array<absl::string_view>({"binary", "text"});

absl::Status VerifyArchiveContents(rust::FsZipArchive& archive,
                                   rust::FsZipWriter* writer = nullptr) {
  uint64_t num_files = archive.get_length();
  if (num_files != kTestfileNames.size()) {
    return absl::InternalError(
        absl::StrCat("Unexpected number of files: ", num_files));
  }
  rust::ZipWriterFileOptions options =
      rust::ZipWriterFileOptions::new_();
  for (size_t i = 0; i < kTestfileNames.size(); ++i) {
    rs::Result<rust::FsZipFile, rust::ZipError> file_result =
        archive.get_file_by_index(i);
    if (!file_result.has_value()) {
      return absl::InternalError("Failed to get file by index.");
    }
    rust::FsZipFile file = std::move(file_result).value();
    if (file.is_none()) {
      return absl::InternalError("File is none.");
    }
    std::string file_name(StringViewFromVecU8(file.get_file_name()));
    if (file_name != kTestfileNames[i]) {
      return absl::InternalError(
          absl::StrCat("Unexpected file name: ", file_name));
    }
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> file_data_result =
        file.get_file_data();
    if (!file_data_result.has_value()) {
      return absl::InternalError("Failed to get file data.");
    }
    ABSL_ASSIGN_OR_RETURN(std::string ref_file_data,
                          ReadTestFile(kTestfileNames[i]));
    rs::Vec<uint8_t> file_data = std::move(file_data_result).value();
    if (StringViewFromVecU8(file_data) != ref_file_data) {
      return absl::InternalError("File data mismatch.");
    }
    if (writer) {
      if (!writer->start_file(SpanFromString(file_name), options).has_value()) {
        return absl::InternalError("Failed to start file in writer.");
      }
      if (!writer->write_data(absl::MakeConstSpan(file_data)).has_value()) {
        return absl::InternalError("Failed to write data to writer.");
      }
    }
  }
  return absl::OkStatus();
}

absl::Status VerifyArchiveContents(
    rust::BufferedZipArchive& archive,
    rust::BufferedZipWriter* writer = nullptr) {
  uint64_t num_files = archive.get_length();
  if (num_files != kTestfileNames.size()) {
    return absl::InternalError(
        absl::StrCat("Unexpected number of files: ", num_files));
  }
  rust::ZipWriterFileOptions options =
      rust::ZipWriterFileOptions::new_();
  for (size_t i = 0; i < kTestfileNames.size(); ++i) {
    rs::Result<rust::BufferedZipFile, rust::ZipError>
        file_result = archive.get_file_by_index(i);
    if (!file_result.has_value()) {
      return absl::InternalError("Failed to get file by index.");
    }
    rust::BufferedZipFile file = std::move(file_result).value();
    if (file.is_none()) {
      return absl::InternalError("File is none.");
    }
    std::string file_name(StringViewFromVecU8(file.get_file_name()));
    if (file_name != kTestfileNames[i]) {
      return absl::InternalError(
          absl::StrCat("Unexpected file name: ", file_name));
    }
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> file_data_result =
        file.get_file_data();
    if (!file_data_result.has_value()) {
      return absl::InternalError("Failed to get file data.");
    }
    ABSL_ASSIGN_OR_RETURN(std::string ref_file_data,
                          ReadTestFile(kTestfileNames[i]));
    rs::Vec<uint8_t> file_data = std::move(file_data_result).value();
    if (StringViewFromVecU8(file_data) != ref_file_data) {
      return absl::InternalError("File data mismatch.");
    }
    if (writer) {
      if (!writer->start_file(SpanFromString(file_name), options).has_value()) {
        return absl::InternalError("Failed to start file in writer.");
      }
      if (!writer->write_data(absl::MakeConstSpan(file_data)).has_value()) {
        return absl::InternalError("Failed to write data to writer.");
      }
    }
  }
  return absl::OkStatus();
}

TEST(ReadWriteCcApiTest, ReadWriteZipFileSuccess) {
  // Read the test zip file.
  std::string real_path = GetTestFilePath(kTestZipFile);
  rs::Result<rust::FsZipArchive, rust::ZipError> archive_result =
      rust::FsZipArchive::new_from_path(SpanFromString(real_path));
  ASSERT_TRUE(archive_result.has_value())
      << StringViewFromVecU8(std::move(archive_result).err().message);
  rust::FsZipArchive archive = std::move(archive_result).value();
  ASSERT_FALSE(archive.is_none());
  // For each file in the archive, read the file name, file data and compare
  // with the original file.
  // Then write the file to a new zip file.
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  rs::Result<rust::FsZipWriter, rust::ZipError> writer_result =
      rust::FsZipWriter::new_from_path(SpanFromString(*temp_file_path),
                                              /*append=*/false);
  ASSERT_TRUE(writer_result.has_value())
      << StringViewFromVecU8(std::move(writer_result).err().message);
  rust::FsZipWriter writer = std::move(writer_result).value();
  ASSERT_THAT(VerifyArchiveContents(archive, &writer), IsOk());
  rs::Result<rs::unit_t, rust::ZipError> finish_result = writer.finish();
  ASSERT_TRUE(finish_result.has_value())
      << StringViewFromVecU8(std::move(finish_result).err().message);
  // Read the written zip file back and check that it is identical to the
  // original zip file.
  rs::Result<rust::FsZipArchive, rust::ZipError>
      written_archive_result = rust::FsZipArchive::new_from_path(
          SpanFromString(*temp_file_path));
  ASSERT_TRUE(written_archive_result.has_value())
      << StringViewFromVecU8(std::move(written_archive_result).err().message);
  rust::FsZipArchive written_archive =
      std::move(written_archive_result).value();
  ASSERT_FALSE(written_archive.is_none());
  EXPECT_THAT(VerifyArchiveContents(written_archive), IsOk());
}

TEST(ReadWriteCcApiTest, WriteWithStoredCompression) {
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  rs::Result<rust::FsZipWriter, rust::ZipError> writer_result =
      rust::FsZipWriter::new_from_path(SpanFromString(*temp_file_path),
                                              /*append=*/false);
  ASSERT_TRUE(writer_result.has_value())
      << StringViewFromVecU8(std::move(writer_result).err().message);
  rust::FsZipWriter writer = std::move(writer_result).value();

  rust::ZipWriterFileOptions options =
      rust::ZipWriterFileOptions::new_();
  rust::CompressionMethod compression_method =
      rust::CompressionMethod();
  compression_method.tag = rust::CompressionMethod::Tag::Stored;
  options = options.compression_method(compression_method);

  absl::string_view file_name = "stored_file.txt";
  absl::string_view file_data = "This data should be stored uncompressed.";

  rs::Result<rs::unit_t, rust::ZipError> start_file_result =
      writer.start_file(SpanFromString(file_name), options);
  ASSERT_TRUE(start_file_result.has_value())
      << StringViewFromVecU8(std::move(start_file_result).err().message);
  rs::Result<rs::unit_t, rust::ZipError> write_data_result =
      writer.write_data(SpanFromString(file_data));
  ASSERT_TRUE(write_data_result.has_value())
      << StringViewFromVecU8(std::move(write_data_result).err().message);
  rs::Result<rs::unit_t, rust::ZipError> finish_result = writer.finish();
  ASSERT_TRUE(finish_result.has_value())
      << StringViewFromVecU8(std::move(finish_result).err().message);

  // Read the written zip file back and verify contents.
  rs::Result<rust::FsZipArchive, rust::ZipError> archive_result =
      rust::FsZipArchive::new_from_path(SpanFromString(*temp_file_path));
  ASSERT_TRUE(archive_result.has_value())
      << StringViewFromVecU8(std::move(archive_result).err().message);
  rust::FsZipArchive archive = std::move(archive_result).value();
  ASSERT_FALSE(archive.is_none());
  ASSERT_EQ(archive.get_length(), 1);

  rs::Result<rust::FsZipFile, rust::ZipError> file_result =
      archive.get_file_by_index(0);
  ASSERT_TRUE(file_result.has_value())
      << StringViewFromVecU8(std::move(file_result).err().message);
  rust::FsZipFile file = std::move(file_result).value();
  ASSERT_FALSE(file.is_none());
  rs::Vec<uint8_t> read_name_vec = file.get_file_name();
  EXPECT_EQ(StringViewFromVecU8(read_name_vec), file_name);

  rs::Result<rs::Vec<uint8_t>, rust::ZipError> file_data_result =
      file.get_file_data();
  ASSERT_TRUE(file_data_result.has_value())
      << StringViewFromVecU8(std::move(file_data_result).err().message);
  rs::Vec<uint8_t> read_data = std::move(file_data_result).value();
  EXPECT_EQ(StringViewFromVecU8(read_data), file_data);
}

TEST(ReadCcApiTest, ReadZipFileSuccess) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  rs::Result<rust::FsZipArchive, rust::ZipError> archive_result =
      rust::FsZipArchive::new_from_path(SpanFromString(real_path));
  ASSERT_TRUE(archive_result.has_value())
      << StringViewFromVecU8(std::move(archive_result).err().message);
  rust::FsZipArchive archive = std::move(archive_result).value();
  ASSERT_FALSE(archive.is_none());
  uint64_t num_files = archive.get_length();
  ASSERT_EQ(num_files, kTestfileNames.size());
  for (size_t i = 0; i < kTestfileNames.size(); ++i) {
    rs::Result<rust::FsZipFile, rust::ZipError> file_result =
        archive.get_file_by_index(i);
    ASSERT_TRUE(file_result.has_value())
        << StringViewFromVecU8(std::move(file_result).err().message);
    rust::FsZipFile file = std::move(file_result).value();
    ASSERT_FALSE(file.is_none());
    std::string file_name(StringViewFromVecU8(file.get_file_name()));
    ASSERT_EQ(file_name, kTestfileNames[i]);
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> file_data_result =
        file.get_file_data();
    ASSERT_TRUE(file_data_result.has_value())
        << StringViewFromVecU8(std::move(file_data_result).err().message);
    absl::StatusOr<std::string> ref_file_data = ReadTestFile(kTestfileNames[i]);
    ASSERT_THAT(ref_file_data, IsOk());
    rs::Vec<uint8_t> file_data = std::move(file_data_result).value();
    ASSERT_EQ(StringViewFromVecU8(file_data), *ref_file_data);
  }
}

TEST(ReadCcApiTest, ReadZipFileFailure) {
  std::string real_path = GetTestFilePath(kTestfileNotInZIP);
  rs::Result<rust::FsZipArchive, rust::ZipError> archive_result =
      rust::FsZipArchive::new_from_path(SpanFromString(real_path));
  EXPECT_FALSE(archive_result.has_value());
}

TEST(ReadWriteCcApiTest, ReadWriteZipBufferSuccess) {
  absl::StatusOr<std::string> data_str = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data_str, IsOk());
  rs::Result<rust::BufferedZipArchive, rust::ZipError>
      archive_result = rust::BufferedZipArchive::new_from_data(
          SpanFromString(*data_str));
  ASSERT_TRUE(archive_result.has_value())
      << StringViewFromVecU8(std::move(archive_result).err().message);
  rust::BufferedZipArchive archive = std::move(archive_result).value();
  ASSERT_FALSE(archive.is_none());
  // For each file in the archive, read the file name, file data and compare
  // with the original file.
  // Then write the file to a new zip buffer.
  rs::Result<rust::BufferedZipWriter, rust::ZipError>
      writer_result = rust::BufferedZipWriter::new_from_data(
          absl::Span<const uint8_t>(), /*append=*/false);
  ASSERT_TRUE(writer_result.has_value())
      << StringViewFromVecU8(std::move(writer_result).err().message);
  rust::BufferedZipWriter writer = std::move(writer_result).value();
  ASSERT_THAT(VerifyArchiveContents(archive, &writer), IsOk());
  rs::Result<rs::Vec<uint8_t>, rust::ZipError> finished_data_result =
      writer.finish();
  ASSERT_TRUE(finished_data_result.has_value())
      << StringViewFromVecU8(std::move(finished_data_result).err().message);
  rs::Vec<uint8_t> output_data = std::move(finished_data_result).value();
  // Read the written zip buffer back and check that it is identical to the
  // original zip buffer.
  rs::Result<rust::BufferedZipArchive, rust::ZipError>
      written_archive_result = rust::BufferedZipArchive::new_from_data(
          absl::MakeConstSpan(output_data));
  ASSERT_TRUE(written_archive_result.has_value())
      << StringViewFromVecU8(std::move(written_archive_result).err().message);
  rust::BufferedZipArchive written_archive =
      std::move(written_archive_result).value();
  ASSERT_FALSE(written_archive.is_none());
  EXPECT_THAT(VerifyArchiveContents(written_archive), IsOk());
}

TEST(ReadCcApiTest, ReadZipBufferSuccess) {
  absl::StatusOr<std::string> data_str = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data_str, IsOk());
  rs::Result<rust::BufferedZipArchive, rust::ZipError>
      archive_result = rust::BufferedZipArchive::new_from_data(
          SpanFromString(*data_str));
  ASSERT_TRUE(archive_result.has_value())
      << StringViewFromVecU8(std::move(archive_result).err().message);
  rust::BufferedZipArchive archive = std::move(archive_result).value();
  ASSERT_FALSE(archive.is_none());
  uint64_t num_files = archive.get_length();
  ASSERT_EQ(num_files, kTestfileNames.size());
  for (size_t i = 0; i < kTestfileNames.size(); ++i) {
    rs::Result<rust::BufferedZipFile, rust::ZipError>
        file_result = archive.get_file_by_index(i);
    ASSERT_TRUE(file_result.has_value())
        << StringViewFromVecU8(std::move(file_result).err().message);
    rust::BufferedZipFile file = std::move(file_result).value();
    ASSERT_FALSE(file.is_none());
    std::string file_name(StringViewFromVecU8(file.get_file_name()));
    ASSERT_EQ(file_name, kTestfileNames[i]);
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> file_data_result =
        file.get_file_data();
    ASSERT_TRUE(file_data_result.has_value())
        << StringViewFromVecU8(std::move(file_data_result).err().message);
    absl::StatusOr<std::string> ref_file_data = ReadTestFile(kTestfileNames[i]);
    ASSERT_THAT(ref_file_data, IsOk());
    rs::Vec<uint8_t> file_data = std::move(file_data_result).value();
    ASSERT_EQ(StringViewFromVecU8(file_data), *ref_file_data);
  }
}

TEST(ReadCcApiTest, ReadZipBufferFailure) {
  absl::StatusOr<std::string> data_str = ReadTestFile(kTestfileNotInZIP);
  ASSERT_THAT(data_str, IsOk());
  rs::Result<rust::BufferedZipArchive, rust::ZipError>
      archive_result = rust::BufferedZipArchive::new_from_data(
          SpanFromString(*data_str));
  EXPECT_FALSE(archive_result.has_value());
}

TEST(ReadWriteCcApiTest, ReadRawAndWrite) {
  // Read the test zip file.
  std::string real_path = GetTestFilePath(kTestZipFile);
  rs::Result<rust::FsZipArchive, rust::ZipError> archive_result =
      rust::FsZipArchive::new_from_path(SpanFromString(real_path));
  ASSERT_TRUE(archive_result.has_value())
      << StringViewFromVecU8(std::move(archive_result).err().message);
  rust::FsZipArchive archive = std::move(archive_result).value();
  ASSERT_FALSE(archive.is_none());

  // Create a new zip file writer.
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  rs::Result<rust::FsZipWriter, rust::ZipError> writer_result =
      rust::FsZipWriter::new_from_path(SpanFromString(*temp_file_path),
                                              /*append=*/false);
  ASSERT_TRUE(writer_result.has_value())
      << StringViewFromVecU8(std::move(writer_result).err().message);
  rust::FsZipWriter writer = std::move(writer_result).value();
  rust::ZipWriterFileOptions options =
      rust::ZipWriterFileOptions::new_();
  rust::CompressionMethod compression_method;
  compression_method.tag = rust::CompressionMethod::Tag::Stored;
  options = options.compression_method(compression_method);

  uint64_t num_files = archive.get_length();
  ASSERT_EQ(num_files, kTestfileNames.size());

  for (size_t i = 0; i < num_files; ++i) {
    // Get raw file.
    rs::Result<rust::FsZipFile, rust::ZipError> raw_file_result =
        archive.get_file_by_index_raw(i);
    ASSERT_TRUE(raw_file_result.has_value())
        << StringViewFromVecU8(std::move(raw_file_result).err().message);
    rust::FsZipFile raw_file = std::move(raw_file_result).value();
    ASSERT_FALSE(raw_file.is_none());
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> raw_file_data_result =
        raw_file.get_file_data();
    ASSERT_TRUE(raw_file_data_result.has_value())
        << StringViewFromVecU8(std::move(raw_file_data_result).err().message);
    rs::Vec<uint8_t> raw_file_data = std::move(raw_file_data_result).value();

    // Get decompressed file.
    rs::Result<rust::FsZipFile, rust::ZipError> file_result =
        archive.get_file_by_index(i);
    ASSERT_TRUE(file_result.has_value())
        << StringViewFromVecU8(std::move(file_result).err().message);
    rust::FsZipFile file = std::move(file_result).value();
    ASSERT_FALSE(file.is_none());
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> file_data_result =
        file.get_file_data();
    ASSERT_TRUE(file_data_result.has_value())
        << StringViewFromVecU8(std::move(file_data_result).err().message);
    rs::Vec<uint8_t> file_data = std::move(file_data_result).value();

    // Raw and decompressed data should be different for compressed files.
    EXPECT_NE(StringViewFromVecU8(raw_file_data),
              StringViewFromVecU8(file_data));

    // Write raw data to new archive.
    // This data will be treated as uncompressed and be compressed again using
    // the stored compression method.
    // Zip-rs writer does not support writing compressed data as-is.
    std::string file_name(StringViewFromVecU8(raw_file.get_file_name()));
    rs::Result<rs::unit_t, rust::ZipError> start_file_result =
        writer.start_file(SpanFromString(file_name), options);
    ASSERT_TRUE(start_file_result.has_value())
        << StringViewFromVecU8(std::move(start_file_result).err().message);
    rs::Result<rs::unit_t, rust::ZipError> write_data_result =
        writer.write_data(absl::MakeConstSpan(raw_file_data));
    ASSERT_TRUE(write_data_result.has_value())
        << StringViewFromVecU8(std::move(write_data_result).err().message);
  }
  rs::Result<rs::unit_t, rust::ZipError> finish_result = writer.finish();
  ASSERT_TRUE(finish_result.has_value())
      << StringViewFromVecU8(std::move(finish_result).err().message);

  // Read the written zip file and retrieve the original compressed data.
  // Compare with the original zip file data using get_file_by_index_raw.
  rs::Result<rust::FsZipArchive, rust::ZipError>
      written_archive_result = rust::FsZipArchive::new_from_path(
          SpanFromString(*temp_file_path));
  ASSERT_TRUE(written_archive_result.has_value())
      << StringViewFromVecU8(std::move(written_archive_result).err().message);
  rust::FsZipArchive written_archive =
      std::move(written_archive_result).value();
  ASSERT_FALSE(written_archive.is_none());

  rs::Result<rust::FsZipArchive, rust::ZipError> archive2_result =
      rust::FsZipArchive::new_from_path(SpanFromString(real_path));
  ASSERT_TRUE(archive2_result.has_value())
      << StringViewFromVecU8(std::move(archive2_result).err().message);
  rust::FsZipArchive archive2 = std::move(archive2_result).value();
  ASSERT_FALSE(archive2.is_none());

  uint64_t num_files_written = written_archive.get_length();
  ASSERT_EQ(num_files_written, num_files);
  for (size_t i = 0; i < num_files; ++i) {
    rs::Result<rust::FsZipFile, rust::ZipError>
        written_file_result = written_archive.get_file_by_index(i);
    ASSERT_TRUE(written_file_result.has_value())
        << StringViewFromVecU8(std::move(written_file_result).err().message);
    rust::FsZipFile written_file =
        std::move(written_file_result).value();
    rs::Result<rs::Vec<uint8_t>, rust::ZipError>
        written_file_data_result = written_file.get_file_data();
    ASSERT_TRUE(written_file_data_result.has_value()) << StringViewFromVecU8(
        std::move(written_file_data_result).err().message);
    rs::Vec<uint8_t> written_file_data =
        std::move(written_file_data_result).value();

    rs::Result<rust::FsZipFile, rust::ZipError> orig_file_result =
        archive2.get_file_by_index_raw(i);
    ASSERT_TRUE(orig_file_result.has_value())
        << StringViewFromVecU8(std::move(orig_file_result).err().message);
    rust::FsZipFile orig_file = std::move(orig_file_result).value();
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> orig_data_result =
        orig_file.get_file_data();
    ASSERT_TRUE(orig_data_result.has_value())
        << StringViewFromVecU8(std::move(orig_data_result).err().message);
    rs::Vec<uint8_t> orig_data = std::move(orig_data_result).value();

    EXPECT_EQ(StringViewFromVecU8(written_file_data),
              StringViewFromVecU8(orig_data));
  }
}

TEST(ZipWrapperBindingTest, BufferedZipStreamWriterBasic) {
  rust::BufferedZipStreamWriter writer =
      rust::BufferedZipStreamWriter::new_stream();
  EXPECT_FALSE(writer.is_none());
  EXPECT_FALSE(writer.is_seek_possible());

  rust::ZipWriterFileOptions options =
      rust::ZipWriterFileOptions::new_();
  rust::CompressionMethod compression_method =
      rust::CompressionMethod();
  compression_method.tag = rust::CompressionMethod::Tag::Deflated;
  options = options.compression_method(compression_method);
  rs::Result<rs::unit_t, rust::ZipError> start_res =
      writer.start_file(SpanFromString("stream_entry.txt"), options);
  ASSERT_TRUE(start_res.has_value())
      << StringViewFromVecU8(std::move(start_res).err().message);

  rs::Result<rs::unit_t, rust::ZipError> write_res =
      writer.write_data(SpanFromString("streaming content 12345"));
  ASSERT_TRUE(write_res.has_value())
      << StringViewFromVecU8(std::move(write_res).err().message);

  // Comments need a seek on finish, which a stream writer cannot do.
  rs::Result<rs::unit_t, rust::ZipError> comment_res =
      writer.set_comment(SpanFromString("stream archive comment"));
  ASSERT_FALSE(comment_res.has_value());
  EXPECT_EQ(std::move(comment_res).err().code,
            rust::ZipErrorCode::MakeFailedPrecondition());

  rs::Result<rs::unit_t, rust::ZipError> flush_res = writer.flush();
  ASSERT_TRUE(flush_res.has_value())
      << StringViewFromVecU8(std::move(flush_res).err().message);

  rs::Result<rs::Vec<uint8_t>, rust::ZipError> finish_res =
      writer.finish();
  ASSERT_TRUE(finish_res.has_value())
      << StringViewFromVecU8(std::move(finish_res).err().message);

  rs::Vec<uint8_t> zip_bytes = std::move(finish_res).value();
  ASSERT_GT(zip_bytes.size(), 0);

  // Read back using standard seekable archive (since new_stream produces
  // central directory).
  rs::Result<rust::BufferedZipArchive, rust::ZipError>
      archive_res = rust::BufferedZipArchive::new_from_data(
          absl::MakeConstSpan(zip_bytes));
  ASSERT_TRUE(archive_res.has_value())
      << StringViewFromVecU8(std::move(archive_res).err().message);
  rust::BufferedZipArchive archive = std::move(archive_res).value();
  EXPECT_EQ(archive.get_length(), 1);
  EXPECT_TRUE(StringViewFromVecU8(archive.get_comment()).empty());

  rs::Result<rust::BufferedZipFile, rust::ZipError> file_res =
      archive.get_file_by_index(0);
  ASSERT_TRUE(file_res.has_value())
      << StringViewFromVecU8(std::move(file_res).err().message);
  rust::BufferedZipFile file = std::move(file_res).value();
  EXPECT_EQ(StringViewFromVecU8(file.get_file_name()), "stream_entry.txt");
  rs::Result<rs::Vec<uint8_t>, rust::ZipError> data_res =
      file.get_file_data();
  ASSERT_TRUE(data_res.has_value())
      << StringViewFromVecU8(std::move(data_res).err().message);
  EXPECT_EQ(StringViewFromVecU8(std::move(data_res).value()),
            "streaming content 12345");
}

TEST(ZipWrapperBindingTest, FsZipStreamWriterBasic) {
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  rs::Result<rust::FsZipStreamWriter, rust::ZipError> writer_res =
      rust::FsZipStreamWriter::new_from_path(
          SpanFromString(*temp_file_path));
  ASSERT_TRUE(writer_res.has_value())
      << StringViewFromVecU8(std::move(writer_res).err().message);
  rust::FsZipStreamWriter writer = std::move(writer_res).value();
  EXPECT_FALSE(writer.is_none());
  EXPECT_FALSE(writer.is_seek_possible());

  rust::ZipWriterFileOptions options =
      rust::ZipWriterFileOptions::new_();
  rust::CompressionMethod compression_method =
      rust::CompressionMethod();
  compression_method.tag = rust::CompressionMethod::Tag::Stored;
  options = options.compression_method(compression_method);
  rs::Result<rs::unit_t, rust::ZipError> start_res =
      writer.start_file(SpanFromString("fs_stream.txt"), options);
  ASSERT_TRUE(start_res.has_value())
      << StringViewFromVecU8(std::move(start_res).err().message);

  rs::Result<rs::unit_t, rust::ZipError> write_res =
      writer.write_data(SpanFromString("fs streaming payload"));
  ASSERT_TRUE(write_res.has_value())
      << StringViewFromVecU8(std::move(write_res).err().message);

  rs::Result<rs::unit_t, rust::ZipError> dir_res =
      writer.add_directory(SpanFromString("nested/"), options);
  ASSERT_TRUE(dir_res.has_value())
      << StringViewFromVecU8(std::move(dir_res).err().message);

  rs::Result<rs::unit_t, rust::ZipError> comment_res =
      writer.set_comment(SpanFromString("fs stream comment"));
  ASSERT_FALSE(comment_res.has_value());
  EXPECT_EQ(std::move(comment_res).err().code,
            rust::ZipErrorCode::MakeFailedPrecondition());

  rs::Result<rs::unit_t, rust::ZipError> flush_res = writer.flush();
  ASSERT_TRUE(flush_res.has_value())
      << StringViewFromVecU8(std::move(flush_res).err().message);

  rs::Result<rs::unit_t, rust::ZipError> finish_res = writer.finish();
  ASSERT_TRUE(finish_res.has_value())
      << StringViewFromVecU8(std::move(finish_res).err().message);

  // Verify file on disk.
  rs::Result<rust::FsZipArchive, rust::ZipError> archive_res =
      rust::FsZipArchive::new_from_path(SpanFromString(*temp_file_path));
  ASSERT_TRUE(archive_res.has_value())
      << StringViewFromVecU8(std::move(archive_res).err().message);
  rust::FsZipArchive archive = std::move(archive_res).value();
  EXPECT_EQ(archive.get_length(), 2);
  EXPECT_TRUE(StringViewFromVecU8(archive.get_comment()).empty());
}

TEST(ZipWrapperBindingTest, BufferedZipStreamReaderAndChunkedRead) {
  // Create a zip using BufferedZipWriter (which writes sizes in local headers
  // without data descriptors).
  rs::Result<rust::BufferedZipWriter, rust::ZipError> writer_res =
      rust::BufferedZipWriter::new_from_data(absl::Span<const uint8_t>(),
                                                    /*append=*/false);
  ASSERT_TRUE(writer_res.has_value())
      << StringViewFromVecU8(std::move(writer_res).err().message);
  rust::BufferedZipWriter writer = std::move(writer_res).value();

  rust::ZipWriterFileOptions options =
      rust::ZipWriterFileOptions::new_();
  rust::CompressionMethod compression_method =
      rust::CompressionMethod();
  compression_method.tag = rust::CompressionMethod::Tag::Stored;
  options = options.compression_method(compression_method);
  ASSERT_TRUE(
      writer.start_file(SpanFromString("first.txt"), options).has_value());
  ASSERT_TRUE(
      writer.write_data(SpanFromString("hello world streaming")).has_value());

  ASSERT_TRUE(
      writer.start_file(SpanFromString("second.txt"), options).has_value());
  ASSERT_TRUE(
      writer.write_data(SpanFromString("second file content")).has_value());

  rs::Result<rs::Vec<uint8_t>, rust::ZipError> finish_res =
      writer.finish();
  ASSERT_TRUE(finish_res.has_value())
      << StringViewFromVecU8(std::move(finish_res).err().message);
  rs::Vec<uint8_t> zip_bytes = std::move(finish_res).value();

  // Now read using BufferedZipStreamReader.
  rs::Result<rust::BufferedZipStreamReader, rust::ZipError>
      reader_res = rust::BufferedZipStreamReader::new_from_data(
          absl::MakeConstSpan(zip_bytes));
  ASSERT_TRUE(reader_res.has_value())
      << StringViewFromVecU8(std::move(reader_res).err().message);
  rust::BufferedZipStreamReader reader = std::move(reader_res).value();
  EXPECT_FALSE(reader.is_none());
  EXPECT_FALSE(reader.is_finished());

  // First file.
  {
    rs::Result<rust::BufferedZipFile, rust::ZipError> file1_res =
        reader.read_next_file();
    ASSERT_TRUE(file1_res.has_value())
        << StringViewFromVecU8(std::move(file1_res).err().message);
    rust::BufferedZipFile file1 = std::move(file1_res).value();
    EXPECT_FALSE(file1.is_none());
    EXPECT_EQ(StringViewFromVecU8(file1.get_file_name()), "first.txt");

    // Read chunked using read_bytes.
    std::string accumulated;
    while (true) {
      rs::Result<rs::Vec<uint8_t>, rust::ZipError> chunk_res =
          file1.read_bytes(5);
      ASSERT_TRUE(chunk_res.has_value())
          << StringViewFromVecU8(std::move(chunk_res).err().message);
      rs::Vec<uint8_t> chunk = std::move(chunk_res).value();
      if (chunk.empty()) break;
      accumulated.append(StringViewFromVecU8(chunk));
    }
    EXPECT_EQ(accumulated, "hello world streaming");
  }

  // Second file.
  {
    rs::Result<rust::BufferedZipFile, rust::ZipError> file2_res =
        reader.read_next_file();
    ASSERT_TRUE(file2_res.has_value())
        << StringViewFromVecU8(std::move(file2_res).err().message);
    rust::BufferedZipFile file2 = std::move(file2_res).value();
    EXPECT_FALSE(file2.is_none());
    EXPECT_EQ(StringViewFromVecU8(file2.get_file_name()), "second.txt");
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> file2_data =
        file2.get_file_data();
    ASSERT_TRUE(file2_data.has_value())
        << StringViewFromVecU8(std::move(file2_data).err().message);
    EXPECT_EQ(StringViewFromVecU8(file2_data.value()), "second file content");
  }

  // End of stream.
  rs::Result<rust::BufferedZipFile, rust::ZipError> file3_res =
      reader.read_next_file();
  ASSERT_TRUE(file3_res.has_value())
      << StringViewFromVecU8(std::move(file3_res).err().message);
  rust::BufferedZipFile file3 = std::move(file3_res).value();
  EXPECT_TRUE(file3.is_none());
  EXPECT_TRUE(reader.is_finished());
}

TEST(ZipWrapperBindingTest, FsZipStreamReaderOnTestZip) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  rs::Result<rust::FsZipStreamReader, rust::ZipError> reader_res =
      rust::FsZipStreamReader::new_from_path(SpanFromString(real_path));
  ASSERT_TRUE(reader_res.has_value())
      << StringViewFromVecU8(std::move(reader_res).err().message);
  rust::FsZipStreamReader reader = std::move(reader_res).value();
  EXPECT_FALSE(reader.is_none());
  EXPECT_FALSE(reader.is_finished());

  // Read first file.
  {
    rs::Result<rust::FsZipFile, rust::ZipError> file1_res =
        reader.read_next_file();
    ASSERT_TRUE(file1_res.has_value())
        << StringViewFromVecU8(std::move(file1_res).err().message);
    rust::FsZipFile file1 = std::move(file1_res).value();
    EXPECT_FALSE(file1.is_none());
    EXPECT_EQ(StringViewFromVecU8(file1.get_file_name()), kTestfileNames[0]);
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> data1_res =
        file1.get_file_data();
    ASSERT_TRUE(data1_res.has_value())
        << StringViewFromVecU8(std::move(data1_res).err().message);
    absl::StatusOr<std::string> ref_file_data1 =
        ReadTestFile(kTestfileNames[0]);
    ASSERT_THAT(ref_file_data1, IsOk());
    EXPECT_EQ(StringViewFromVecU8(data1_res.value()), *ref_file_data1);
  }

  // Read second file with compressed size hint.
  // Obtain actual compressed size of the second file from the archive.
  rs::Result<rust::FsZipArchive, rust::ZipError> ref_archive_res =
      rust::FsZipArchive::new_from_path(SpanFromString(real_path));
  ASSERT_TRUE(ref_archive_res.has_value())
      << StringViewFromVecU8(std::move(ref_archive_res).err().message);
  rust::FsZipArchive ref_archive = std::move(ref_archive_res).value();
  rs::Result<rust::FsZipFile, rust::ZipError> ref_file2_res =
      ref_archive.get_file_by_index(1);
  ASSERT_TRUE(ref_file2_res.has_value())
      << StringViewFromVecU8(std::move(ref_file2_res).err().message);
  uint64_t file2_compressed_size = ref_file2_res.value().get_compressed_size();

  {
    rs::Result<rust::FsZipFile, rust::ZipError> file2_res =
        reader.read_next_file_with_compressed_size(file2_compressed_size);
    ASSERT_TRUE(file2_res.has_value())
        << StringViewFromVecU8(std::move(file2_res).err().message);
    rust::FsZipFile file2 = std::move(file2_res).value();
    EXPECT_FALSE(file2.is_none());
    EXPECT_EQ(StringViewFromVecU8(file2.get_file_name()), kTestfileNames[1]);

    // Read chunked.
    std::string accumulated;
    while (true) {
      rs::Result<rs::Vec<uint8_t>, rust::ZipError> chunk_res =
          file2.read_bytes(32);
      ASSERT_TRUE(chunk_res.has_value())
          << StringViewFromVecU8(std::move(chunk_res).err().message);
      rs::Vec<uint8_t> chunk = std::move(chunk_res).value();
      if (chunk.empty()) break;
      accumulated.append(StringViewFromVecU8(chunk));
    }
    absl::StatusOr<std::string> ref_file_data2 =
        ReadTestFile(kTestfileNames[1]);
    ASSERT_THAT(ref_file_data2, IsOk());
    EXPECT_EQ(accumulated, *ref_file_data2);
  }

  // End of stream.
  rs::Result<rust::FsZipFile, rust::ZipError> file3_res =
      reader.read_next_file();
  ASSERT_TRUE(file3_res.has_value())
      << StringViewFromVecU8(std::move(file3_res).err().message);
  EXPECT_TRUE(file3_res.value().is_none());
  EXPECT_TRUE(reader.is_finished());
}

TEST(ZipWrapperBindingTest, StreamReaderMethods) {
  // Create an archive in memory to test BufferedZipStreamReader::read_next_file
  // and read_next_file_with_compressed_size.
  rs::Result<rust::BufferedZipWriter, rust::ZipError> writer_res =
      rust::BufferedZipWriter::new_from_data(absl::Span<const uint8_t>(),
                                                    /*append=*/false);
  ASSERT_TRUE(writer_res.has_value())
      << StringViewFromVecU8(std::move(writer_res).err().message);
  rust::BufferedZipWriter b_writer = std::move(writer_res).value();
  rust::ZipWriterFileOptions options =
      rust::ZipWriterFileOptions::new_();
  rust::CompressionMethod comp_method = rust::CompressionMethod();
  comp_method.tag = rust::CompressionMethod::Tag::Stored;
  options = options.compression_method(comp_method);

  ASSERT_TRUE(
      b_writer.start_file(SpanFromString("entry1.txt"), options).has_value());
  ASSERT_TRUE(b_writer.write_data(SpanFromString("data1")).has_value());
  ASSERT_TRUE(
      b_writer.start_file(SpanFromString("entry2.txt"), options).has_value());
  ASSERT_TRUE(b_writer.write_data(SpanFromString("data2")).has_value());
  rs::Result<rs::Vec<uint8_t>, rust::ZipError> finish_res =
      b_writer.finish();
  ASSERT_TRUE(finish_res.has_value())
      << StringViewFromVecU8(std::move(finish_res).err().message);
  rs::Vec<uint8_t> data_vec = std::move(finish_res).value();

  rs::Result<rust::BufferedZipStreamReader, rust::ZipError>
      b_reader_res = rust::BufferedZipStreamReader::new_from_data(
          absl::MakeConstSpan(data_vec));
  ASSERT_TRUE(b_reader_res.has_value())
      << StringViewFromVecU8(std::move(b_reader_res).err().message);
  rust::BufferedZipStreamReader b_reader =
      std::move(b_reader_res).value();

  {
    rs::Result<rust::BufferedZipFile, rust::ZipError> entry_res =
        b_reader.read_next_file();
    ASSERT_TRUE(entry_res.has_value())
        << StringViewFromVecU8(std::move(entry_res).err().message);
    rust::BufferedZipFile entry = std::move(entry_res).value();
    EXPECT_FALSE(entry.is_none());
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> entry_data =
        entry.get_file_data();
    ASSERT_TRUE(entry_data.has_value())
        << StringViewFromVecU8(std::move(entry_data).err().message);
    EXPECT_EQ(StringViewFromVecU8(entry_data.value()), "data1");
  }

  {
    // Stored compression so compressed size equals uncompressed size (5 bytes:
    // "data2").
    rs::Result<rust::BufferedZipFile, rust::ZipError> entry2_res =
        b_reader.read_next_file_with_compressed_size(5);
    ASSERT_TRUE(entry2_res.has_value())
        << StringViewFromVecU8(std::move(entry2_res).err().message);
    rust::BufferedZipFile entry2 = std::move(entry2_res).value();
    EXPECT_FALSE(entry2.is_none());
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> entry2_data =
        entry2.get_file_data();
    ASSERT_TRUE(entry2_data.has_value())
        << StringViewFromVecU8(std::move(entry2_data).err().message);
    EXPECT_EQ(StringViewFromVecU8(entry2_data.value()), "data2");
  }

  // Test FsZipStreamReader::read_next_file on real path.
  std::string real_path = GetTestFilePath(kTestZipFile);
  rs::Result<rust::FsZipArchive, rust::ZipError> ref_archive_res =
      rust::FsZipArchive::new_from_path(SpanFromString(real_path));
  ASSERT_TRUE(ref_archive_res.has_value())
      << StringViewFromVecU8(std::move(ref_archive_res).err().message);
  rust::FsZipArchive ref_archive = std::move(ref_archive_res).value();
  rs::Result<rust::FsZipFile, rust::ZipError> ref_file2_res =
      ref_archive.get_file_by_index(1);
  ASSERT_TRUE(ref_file2_res.has_value())
      << StringViewFromVecU8(std::move(ref_file2_res).err().message);
  uint64_t file2_compressed_size = ref_file2_res.value().get_compressed_size();

  rs::Result<rust::FsZipStreamReader, rust::ZipError>
      fs_reader_res = rust::FsZipStreamReader::new_from_path(
          SpanFromString(real_path));
  ASSERT_TRUE(fs_reader_res.has_value())
      << StringViewFromVecU8(std::move(fs_reader_res).err().message);
  rust::FsZipStreamReader fs_reader = std::move(fs_reader_res).value();

  {
    rs::Result<rust::FsZipFile, rust::ZipError> fs_entry_res =
        fs_reader.read_next_file();
    ASSERT_TRUE(fs_entry_res.has_value())
        << StringViewFromVecU8(std::move(fs_entry_res).err().message);
    rust::FsZipFile fs_entry = std::move(fs_entry_res).value();
    EXPECT_FALSE(fs_entry.is_none());
    EXPECT_EQ(StringViewFromVecU8(fs_entry.get_file_name()), kTestfileNames[0]);
    absl::StatusOr<std::string> ref_data0 = ReadTestFile(kTestfileNames[0]);
    ASSERT_THAT(ref_data0, IsOk());
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> fs_entry_data =
        fs_entry.get_file_data();
    ASSERT_TRUE(fs_entry_data.has_value())
        << StringViewFromVecU8(std::move(fs_entry_data).err().message);
    EXPECT_EQ(StringViewFromVecU8(fs_entry_data.value()), *ref_data0);
  }

  {
    rs::Result<rust::FsZipFile, rust::ZipError> fs_entry2_res =
        fs_reader.read_next_file_with_compressed_size(file2_compressed_size);
    ASSERT_TRUE(fs_entry2_res.has_value())
        << StringViewFromVecU8(std::move(fs_entry2_res).err().message);
    rust::FsZipFile fs_entry2 = std::move(fs_entry2_res).value();
    EXPECT_FALSE(fs_entry2.is_none());
    EXPECT_EQ(StringViewFromVecU8(fs_entry2.get_file_name()),
              kTestfileNames[1]);
    absl::StatusOr<std::string> ref_data1 = ReadTestFile(kTestfileNames[1]);
    ASSERT_THAT(ref_data1, IsOk());
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> fs_entry2_data =
        fs_entry2.get_file_data();
    ASSERT_TRUE(fs_entry2_data.has_value())
        << StringViewFromVecU8(std::move(fs_entry2_data).err().message);
    EXPECT_EQ(StringViewFromVecU8(fs_entry2_data.value()), *ref_data1);
  }
}

TEST(ZipWrapperBindingTest, WriterMethodsSeekCommentFlush) {
  rust::ZipWriterFileOptions options =
      rust::ZipWriterFileOptions::new_();

  // BufferedZipWriter: is_seek_possible is true and the comment round-trips.
  rs::Result<rust::BufferedZipWriter, rust::ZipError>
      b_writer_res = rust::BufferedZipWriter::new_from_data(
          absl::Span<const uint8_t>(), false);
  ASSERT_TRUE(b_writer_res.has_value())
      << StringViewFromVecU8(std::move(b_writer_res).err().message);
  rust::BufferedZipWriter b_writer = std::move(b_writer_res).value();
  EXPECT_TRUE(b_writer.is_seek_possible());
  ASSERT_TRUE(
      b_writer.start_file(SpanFromString("a.txt"), options).has_value());
  ASSERT_TRUE(b_writer.write_data(SpanFromString("a")).has_value());
  ASSERT_TRUE(b_writer.set_comment(SpanFromString("b comment")).has_value());
  ASSERT_TRUE(b_writer.flush().has_value());
  rs::Result<rs::Vec<uint8_t>, rust::ZipError> b_finish_res =
      b_writer.finish();
  ASSERT_TRUE(b_finish_res.has_value())
      << StringViewFromVecU8(std::move(b_finish_res).err().message);
  rs::Vec<uint8_t> b_archive_bytes = std::move(b_finish_res).value();
  rs::Result<rust::BufferedZipArchive, rust::ZipError>
      b_archive_res = rust::BufferedZipArchive::new_from_data(
          absl::MakeConstSpan(b_archive_bytes));
  ASSERT_TRUE(b_archive_res.has_value())
      << StringViewFromVecU8(std::move(b_archive_res).err().message);
  rust::BufferedZipArchive b_archive = std::move(b_archive_res).value();
  EXPECT_EQ(StringViewFromVecU8(b_archive.get_comment()), "b comment");

  // FsZipWriter: is_seek_possible is true and the comment round-trips.
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  rs::Result<rust::FsZipWriter, rust::ZipError> fs_writer_res =
      rust::FsZipWriter::new_from_path(SpanFromString(*temp_file_path),
                                              false);
  ASSERT_TRUE(fs_writer_res.has_value())
      << StringViewFromVecU8(std::move(fs_writer_res).err().message);
  rust::FsZipWriter fs_writer = std::move(fs_writer_res).value();
  EXPECT_TRUE(fs_writer.is_seek_possible());
  ASSERT_TRUE(
      fs_writer.start_file(SpanFromString("a.txt"), options).has_value());
  ASSERT_TRUE(fs_writer.write_data(SpanFromString("a")).has_value());
  ASSERT_TRUE(fs_writer.set_comment(SpanFromString("fs comment")).has_value());
  ASSERT_TRUE(fs_writer.flush().has_value());
  rs::Result<rs::unit_t, rust::ZipError> fs_finish_res =
      fs_writer.finish();
  ASSERT_TRUE(fs_finish_res.has_value())
      << StringViewFromVecU8(std::move(fs_finish_res).err().message);
  rs::Result<rust::FsZipArchive, rust::ZipError> fs_archive_res =
      rust::FsZipArchive::new_from_path(SpanFromString(*temp_file_path));
  ASSERT_TRUE(fs_archive_res.has_value())
      << StringViewFromVecU8(std::move(fs_archive_res).err().message);
  rust::FsZipArchive fs_archive = std::move(fs_archive_res).value();
  EXPECT_EQ(StringViewFromVecU8(fs_archive.get_comment()), "fs comment");
}

TEST(ZipWrapperBindingTest, SeekableWriterRejectsOverlongComment) {
  rs::Result<rust::BufferedZipWriter, rust::ZipError> writer_res =
      rust::BufferedZipWriter::new_from_data(absl::Span<const uint8_t>(),
                                                    false);
  ASSERT_TRUE(writer_res.has_value())
      << StringViewFromVecU8(std::move(writer_res).err().message);
  rust::BufferedZipWriter writer = std::move(writer_res).value();
  ASSERT_TRUE(writer.set_comment(SpanFromString("kept")).has_value());

  // 65536 bytes is one over the zip format's u16 limit: rejected up front, the
  // previous comment is not truncated over.
  const std::string too_long(65536, 'x');
  rs::Result<rs::unit_t, rust::ZipError> comment_res =
      writer.set_comment(SpanFromString(too_long));
  ASSERT_FALSE(comment_res.has_value());
  EXPECT_EQ(std::move(comment_res).err().code,
            rust::ZipErrorCode::MakeInvalidArgument());

  rs::Result<rs::Vec<uint8_t>, rust::ZipError> finish_res =
      writer.finish();
  ASSERT_TRUE(finish_res.has_value())
      << StringViewFromVecU8(std::move(finish_res).err().message);
  rs::Vec<uint8_t> archive_bytes = std::move(finish_res).value();
  rs::Result<rust::BufferedZipArchive, rust::ZipError>
      archive_res = rust::BufferedZipArchive::new_from_data(
          absl::MakeConstSpan(archive_bytes));
  ASSERT_TRUE(archive_res.has_value())
      << StringViewFromVecU8(std::move(archive_res).err().message);
  rust::BufferedZipArchive archive = std::move(archive_res).value();
  EXPECT_EQ(StringViewFromVecU8(archive.get_comment()), "kept");
}

TEST(ZipWrapperBindingTest, EntryMetadataBufferedAndFsArchives) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  rs::Result<rust::BufferedZipArchive, rust::ZipError>
      buffered_archive_result =
          rust::BufferedZipArchive::new_from_data(SpanFromString(*data));
  ASSERT_TRUE(buffered_archive_result.has_value())
      << StringViewFromVecU8(std::move(buffered_archive_result).err().message);
  rust::BufferedZipArchive buffered_archive =
      std::move(buffered_archive_result).value();

  std::string real_path = GetTestFilePath(kTestZipFile);
  rs::Result<rust::FsZipArchive, rust::ZipError>
      fs_archive_result =
          rust::FsZipArchive::new_from_path(SpanFromString(real_path));
  ASSERT_TRUE(fs_archive_result.has_value())
      << StringViewFromVecU8(std::move(fs_archive_result).err().message);
  rust::FsZipArchive fs_archive = std::move(fs_archive_result).value();

  const uintptr_t num_files = buffered_archive.get_length();
  ASSERT_EQ(num_files, fs_archive.get_length());
  ASSERT_GT(num_files, 0);

  for (uintptr_t i = 0; i < num_files; ++i) {
    rs::Result<rust::ZipEntryMetadata, rust::ZipError>
        buffered_meta_result = buffered_archive.get_entry_metadata(i);
    ASSERT_TRUE(buffered_meta_result.has_value())
        << StringViewFromVecU8(std::move(buffered_meta_result).err().message);
    rust::ZipEntryMetadata buffered_meta =
        std::move(buffered_meta_result).value();

    rs::Result<rust::ZipEntryMetadata, rust::ZipError>
        fs_meta_result = fs_archive.get_entry_metadata(i);
    ASSERT_TRUE(fs_meta_result.has_value())
        << StringViewFromVecU8(std::move(fs_meta_result).err().message);
    rust::ZipEntryMetadata fs_meta = std::move(fs_meta_result).value();

    EXPECT_FALSE(buffered_meta.is_none());
    EXPECT_FALSE(fs_meta.is_none());
    EXPECT_EQ(buffered_meta, fs_meta);

    rs::Result<rust::BufferedZipFile, rust::ZipError>
        file_result = buffered_archive.get_file_by_index(i);
    ASSERT_TRUE(file_result.has_value())
        << StringViewFromVecU8(std::move(file_result).err().message);
    rust::BufferedZipFile file = std::move(file_result).value();

    EXPECT_EQ(StringViewFromVecU8(buffered_meta.get_file_name()),
              StringViewFromVecU8(file.get_file_name()));
    EXPECT_EQ(buffered_meta.is_file(), file.is_file());
    EXPECT_EQ(buffered_meta.is_dir(), file.is_dir());
    EXPECT_FALSE(buffered_meta.is_encrypted());
    EXPECT_EQ(buffered_meta.get_compression_method(),
              file.get_compression_method());
    EXPECT_EQ(StringViewFromVecU8(buffered_meta.get_comment()),
              StringViewFromVecU8(file.get_comment()));
    EXPECT_EQ(buffered_meta.get_uncompressed_size(),
              file.get_uncompressed_size());
    EXPECT_EQ(buffered_meta.get_compressed_size(), file.get_compressed_size());
    EXPECT_EQ(buffered_meta.get_crc32(), file.get_crc32());
    EXPECT_EQ(buffered_meta.get_last_modified_date(),
              file.get_last_modified_date());
    EXPECT_EQ(buffered_meta.get_last_modified_time(),
              file.get_last_modified_time());
    EXPECT_EQ(buffered_meta.get_unix_mode(), file.get_unix_mode());
    EXPECT_EQ(buffered_meta.get_header_start(), file.get_header_start());

    // Verify Clone (copy) and Default/moved-from state across FFI.
    rust::ZipEntryMetadata copy = buffered_meta;
    EXPECT_EQ(copy, buffered_meta);
    // NOLINTBEGIN(bugprone-use-after-move)
    rust::ZipEntryMetadata moved = std::move(copy);
    EXPECT_FALSE(moved.is_none());
    EXPECT_TRUE(copy.is_none());
    EXPECT_EQ(copy.get_compression_method(),
              rust::CompressionMethod::MakeUnsupported());
    // NOLINTEND(bugprone-use-after-move)
  }

  // Out-of-bounds index returns OutOfRange on both backends.
  rs::Result<rust::ZipEntryMetadata, rust::ZipError>
      buffered_oob = buffered_archive.get_entry_metadata(num_files);
  ASSERT_FALSE(buffered_oob.has_value());
  EXPECT_EQ(std::move(buffered_oob).err().code,
            rust::ZipErrorCode::MakeOutOfRange());

  rs::Result<rust::ZipEntryMetadata, rust::ZipError> fs_oob =
      fs_archive.get_entry_metadata(num_files);
  ASSERT_FALSE(fs_oob.has_value());
  EXPECT_EQ(std::move(fs_oob).err().code,
            rust::ZipErrorCode::MakeOutOfRange());

  // Unopened / default archive returns FailedPrecondition on both backends.
  rust::BufferedZipArchive empty_buffered =
      rust::BufferedZipArchive::new_();
  rs::Result<rust::ZipEntryMetadata, rust::ZipError>
      empty_buffered_meta = empty_buffered.get_entry_metadata(0);
  ASSERT_FALSE(empty_buffered_meta.has_value());
  EXPECT_EQ(std::move(empty_buffered_meta).err().code,
            rust::ZipErrorCode::MakeFailedPrecondition());

  rust::FsZipArchive empty_fs = rust::FsZipArchive::new_();
  rs::Result<rust::ZipEntryMetadata, rust::ZipError>
      empty_fs_meta = empty_fs.get_entry_metadata(0);
  ASSERT_FALSE(empty_fs_meta.has_value());
  EXPECT_EQ(std::move(empty_fs_meta).err().code,
            rust::ZipErrorCode::MakeFailedPrecondition());
}

TEST(ZipWrapperBindingTest, EntryHeaderAndDataStartOffsets) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  std::string real_path = GetTestFilePath(kTestZipFile);

  rs::Result<rust::BufferedZipArchive, rust::ZipError>
      buffered_archive_result =
          rust::BufferedZipArchive::new_from_data(SpanFromString(*data));
  ASSERT_TRUE(buffered_archive_result.has_value())
      << StringViewFromVecU8(std::move(buffered_archive_result).err().message);
  rust::BufferedZipArchive buffered_archive =
      std::move(buffered_archive_result).value();

  rs::Result<rust::FsZipArchive, rust::ZipError>
      fs_archive_result =
          rust::FsZipArchive::new_from_path(SpanFromString(real_path));
  ASSERT_TRUE(fs_archive_result.has_value())
      << StringViewFromVecU8(std::move(fs_archive_result).err().message);
  rust::FsZipArchive fs_archive = std::move(fs_archive_result).value();

  uint64_t entry1_compressed_size = 0;
  for (uintptr_t i = 0; i < buffered_archive.get_length(); ++i) {
    uint64_t buffered_header_start = 0;
    uint64_t buffered_data_start = 0;
    uint64_t compressed_size = 0;
    {
      rs::Result<rust::BufferedZipFile, rust::ZipError>
          file_result = buffered_archive.get_file_by_index(i);
      ASSERT_TRUE(file_result.has_value())
          << StringViewFromVecU8(std::move(file_result).err().message);
      rust::BufferedZipFile file = std::move(file_result).value();
      buffered_header_start = file.get_header_start();
      buffered_data_start = file.get_data_start();
      compressed_size = file.get_compressed_size();
      if (i == 1) {
        entry1_compressed_size = compressed_size;
      }
      const size_t name_len = StringViewFromVecU8(file.get_file_name()).size();
      EXPECT_GE(buffered_data_start, buffered_header_start + 30 + name_len);
      EXPECT_LE(buffered_data_start + compressed_size, data->size());
    }
    {
      rs::Result<rust::FsZipFile, rust::ZipError> fs_file_result =
          fs_archive.get_file_by_index(i);
      ASSERT_TRUE(fs_file_result.has_value())
          << StringViewFromVecU8(std::move(fs_file_result).err().message);
      rust::FsZipFile fs_file = std::move(fs_file_result).value();
      EXPECT_EQ(fs_file.get_header_start(), buffered_header_start);
      EXPECT_EQ(fs_file.get_data_start(), buffered_data_start);
    }
    {
      rs::Result<rust::BufferedZipFile, rust::ZipError>
          raw_result = buffered_archive.get_file_by_index_raw(i);
      ASSERT_TRUE(raw_result.has_value())
          << StringViewFromVecU8(std::move(raw_result).err().message);
      rust::BufferedZipFile raw_file = std::move(raw_result).value();
      rs::Result<rs::Vec<uint8_t>, rust::ZipError> raw_data_result =
          raw_file.get_file_data();
      ASSERT_TRUE(raw_data_result.has_value())
          << StringViewFromVecU8(std::move(raw_data_result).err().message);
      EXPECT_EQ(StringViewFromVecU8(std::move(raw_data_result).value()),
                absl::string_view(*data).substr(buffered_data_start,
                                                compressed_size));
    }
  }

  // Stream reader entries report 0 for both header_start and data_start on both
  // BufferedZipStreamReader and FsZipStreamReader (even on entry 1 whose actual
  // archive offset is > 0).
  rs::Result<rust::BufferedZipStreamReader, rust::ZipError>
      buffered_stream_result =
          rust::BufferedZipStreamReader::new_from_data(
              SpanFromString(*data));
  ASSERT_TRUE(buffered_stream_result.has_value())
      << StringViewFromVecU8(std::move(buffered_stream_result).err().message);
  rust::BufferedZipStreamReader buffered_stream =
      std::move(buffered_stream_result).value();
  {
    rs::Result<rust::BufferedZipFile, rust::ZipError>
        entry0_result = buffered_stream.read_next_file();
    ASSERT_TRUE(entry0_result.has_value())
        << StringViewFromVecU8(std::move(entry0_result).err().message);
    rust::BufferedZipFile entry0 = std::move(entry0_result).value();
    EXPECT_EQ(entry0.get_header_start(), 0);
    EXPECT_EQ(entry0.get_data_start(), 0);
  }
  {
    rs::Result<rust::BufferedZipFile, rust::ZipError>
        entry1_result = buffered_stream.read_next_file_with_compressed_size(
            entry1_compressed_size);
    ASSERT_TRUE(entry1_result.has_value())
        << StringViewFromVecU8(std::move(entry1_result).err().message);
    rust::BufferedZipFile entry1 = std::move(entry1_result).value();
    EXPECT_EQ(entry1.get_header_start(), 0);
    EXPECT_EQ(entry1.get_data_start(), 0);
  }

  rs::Result<rust::FsZipStreamReader, rust::ZipError>
      fs_stream_result = rust::FsZipStreamReader::new_from_path(
          SpanFromString(real_path));
  ASSERT_TRUE(fs_stream_result.has_value())
      << StringViewFromVecU8(std::move(fs_stream_result).err().message);
  rust::FsZipStreamReader fs_stream =
      std::move(fs_stream_result).value();
  {
    rs::Result<rust::FsZipFile, rust::ZipError> entry0_result =
        fs_stream.read_next_file();
    ASSERT_TRUE(entry0_result.has_value())
        << StringViewFromVecU8(std::move(entry0_result).err().message);
    rust::FsZipFile entry0 = std::move(entry0_result).value();
    EXPECT_EQ(entry0.get_header_start(), 0);
    EXPECT_EQ(entry0.get_data_start(), 0);
  }
  {
    rs::Result<rust::FsZipFile, rust::ZipError> entry1_result =
        fs_stream.read_next_file_with_compressed_size(entry1_compressed_size);
    ASSERT_TRUE(entry1_result.has_value())
        << StringViewFromVecU8(std::move(entry1_result).err().message);
    rust::FsZipFile entry1 = std::move(entry1_result).value();
    EXPECT_EQ(entry1.get_header_start(), 0);
    EXPECT_EQ(entry1.get_data_start(), 0);
  }
}

struct BindingTestCallbackContext {
  std::string data;
  int* release_count;
};

int64_t BindingTestReadAt(uintptr_t context, uint64_t offset,
                          uintptr_t length) noexcept {
  const auto* state =
      reinterpret_cast<const BindingTestCallbackContext*>(context);
  if (offset >= state->data.size()) {
    return 0;
  }
  const size_t available = state->data.size() - static_cast<size_t>(offset);
  const size_t to_read = std::min<size_t>(available, length);
  if (to_read > 0) {
    rust::stage_callback_chunk(
        SpanFromString(absl::string_view(state->data).substr(offset, to_read)));
  }
  return static_cast<int64_t>(to_read);
}

int64_t BindingTestSize(uintptr_t context) noexcept {
  const auto* state =
      reinterpret_cast<const BindingTestCallbackContext*>(context);
  return static_cast<int64_t>(state->data.size());
}

void BindingTestRelease(uintptr_t context) noexcept {
  auto* state = reinterpret_cast<BindingTestCallbackContext*>(context);
  ++(*state->release_count);
  delete state;
}

TEST(ZipWrapperBindingTest, CallbackZipArchiveBindingsRoundTripAndClone) {
  const absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  int released1 = 0;
  int released2 = 0;

  {
    // Ownership of the context passes to the Rust archive, whose release
    // callback deletes it.
    BindingTestCallbackContext* ctx1 =
        std::make_unique<BindingTestCallbackContext>(*data, &released1)
            .release();
    rs::Result<rust::CallbackZipArchive, rust::ZipError>
        archive_result = rust::CallbackZipArchive::new_from_callbacks(
            BindingTestReadAt, BindingTestSize, BindingTestRelease,
            reinterpret_cast<uintptr_t>(ctx1));
    ASSERT_TRUE(archive_result.has_value())
        << StringViewFromVecU8(std::move(archive_result).err().message);
    rust::CallbackZipArchive archive = std::move(archive_result).value();
    EXPECT_EQ(archive.get_length(), kTestfileNames.size());

    rs::Result<rust::CallbackZipArchive, rust::ZipError>
        shared_clone_result = archive.try_clone();
    ASSERT_TRUE(shared_clone_result.has_value())
        << StringViewFromVecU8(std::move(shared_clone_result).err().message);
    rust::CallbackZipArchive shared_clone =
        std::move(shared_clone_result).value();

    BindingTestCallbackContext* ctx2 =
        std::make_unique<BindingTestCallbackContext>(*data, &released2)
            .release();
    rs::Result<rust::CallbackZipArchive, rust::ZipError>
        replaced_clone_result = archive.try_clone_with_callbacks(
            BindingTestReadAt, BindingTestSize, BindingTestRelease,
            reinterpret_cast<uintptr_t>(ctx2));
    ASSERT_TRUE(replaced_clone_result.has_value())
        << StringViewFromVecU8(std::move(replaced_clone_result).err().message);
    rust::CallbackZipArchive replaced_clone =
        std::move(replaced_clone_result).value();

    rs::Result<rust::CallbackZipFile, rust::ZipError>
        file0_result = shared_clone.get_file_by_index(0);
    ASSERT_TRUE(file0_result.has_value())
        << StringViewFromVecU8(std::move(file0_result).err().message);
    rust::CallbackZipFile file0 = std::move(file0_result).value();
    EXPECT_EQ(StringViewFromVecU8(file0.get_file_name()), kTestfileNames[0]);

    rs::Result<rust::CallbackZipFile, rust::ZipError>
        file1_result = replaced_clone.get_file_by_index(1);
    ASSERT_TRUE(file1_result.has_value())
        << StringViewFromVecU8(std::move(file1_result).err().message);
    rust::CallbackZipFile file1 = std::move(file1_result).value();
    EXPECT_EQ(StringViewFromVecU8(file1.get_file_name()), kTestfileNames[1]);
    rs::Result<rs::Vec<uint8_t>, rust::ZipError> data1_result =
        file1.get_file_data();
    ASSERT_TRUE(data1_result.has_value())
        << StringViewFromVecU8(std::move(data1_result).err().message);
    const absl::StatusOr<std::string> expected1 =
        ReadTestFile(kTestfileNames[1]);
    ASSERT_THAT(expected1, IsOk());
    EXPECT_EQ(StringViewFromVecU8(std::move(data1_result).value()), *expected1);

    EXPECT_EQ(released1, 0);
    EXPECT_EQ(released2, 0);
  }

  EXPECT_EQ(released1, 1);
  EXPECT_EQ(released2, 1);
}

}  // namespace
