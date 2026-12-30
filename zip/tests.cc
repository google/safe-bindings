#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <thread>  // NOLINT(build/c++11): Portable threading for OSS builds.
#include <tuple>
#include <utility>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/base/thread_annotations.h"
#include "absl/functional/function_ref.h"
#include "absl/log/absl_check.h"
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/synchronization/notification.h"
#include "absl/types/span.h"
#include "test_utils/file_utils.h"
#include "converters.h"
#include "file.h"
#include "read.h"
#include "reader.h"
#include "reader_status.h"
#include "write.h"

namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::security::safe_bindings::test_utils::GetTempFilePathWithRandomName;
using ::security::safe_bindings::test_utils::JoinPath;
using ::security::safe_bindings::test_utils::ReadFileBytes;
using ::security::safe_bindings::test_utils::WriteFileBytes;
using ::testing::Each;
using ::testing::Gt;
using ::testing::HasSubstr;
using ::testing::IsEmpty;

constexpr absl::string_view kZipTestdataDir = "zip/testdata";
constexpr absl::string_view kTestZipFile = "test_zip.zip";
constexpr absl::string_view kTestfileNotInZIP = "notinzip";
constexpr auto kTestfileNames =
    std::to_array<absl::string_view>({"binary", "text"});

std::string GetTestFilePath(absl::string_view filename) {
  return security::safe_bindings::test_utils::GetTestdataPath(kZipTestdataDir,
                                                              filename);
}

absl::StatusOr<std::string> ReadTestFile(absl::string_view filename) {
  return security::safe_bindings::test_utils::ReadTestdataFile(kZipTestdataDir,
                                                               filename);
}

absl::Status VerifyArchiveContents(security::zip::ZipArchive& archive,
                                   security::zip::ZipWriter* writer = nullptr) {
  ABSL_ASSIGN_OR_RETURN(uint64_t num_files, archive.GetLength());
  if (num_files != kTestfileNames.size()) {
    return absl::InternalError(
        absl::StrCat("Unexpected number of files: ", num_files));
  }
  security::zip::ZipWriterFileOptions options;
  for (size_t i = 0; i < kTestfileNames.size(); ++i) {
    ABSL_ASSIGN_OR_RETURN(security::zip::ZipFile file,
                          archive.GetFileByIndex(i));
    ABSL_ASSIGN_OR_RETURN(std::string file_name, file.GetFileName());
    if (file_name != kTestfileNames[i]) {
      return absl::InternalError(
          absl::StrCat("Unexpected file name: ", file_name));
    }
    ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper file_data,
                          file.GetFileData());
    ABSL_ASSIGN_OR_RETURN(std::string ref_file_data,
                          ReadTestFile(kTestfileNames[i]));
    if (file_data.AsStringView() != ref_file_data) {
      return absl::InternalError("File data mismatch.");
    }
    if (writer) {
      ABSL_RETURN_IF_ERROR(writer->StartFile(file_name, options));
      ABSL_RETURN_IF_ERROR(writer->WriteData(file_data.AsStringView()));
    }
  }
  return absl::OkStatus();
}

TEST(ReadWriteCcApiTest, ReadWriteZipFileSuccess) {
  // Read the test zip file.
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromFile(*temp_file_path,
                                         /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  // For each file in the archive, read the file name, file data and compare
  // with the original file.
  // Then write the file to a new zip file.
  ASSERT_THAT(VerifyArchiveContents(*archive, &*writer), IsOk());
  ASSERT_THAT(writer->Finish(), IsOk());
  // Read the written zip file back and check that it is identical to the
  // original zip file.
  absl::StatusOr<security::zip::ZipArchive> written_archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(written_archive, IsOk());
  EXPECT_THAT(VerifyArchiveContents(*written_archive), IsOk());
}

TEST(ReadCcApiTest, ReadZipFileSuccess) {
  // Read the test zip file.
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(VerifyArchiveContents(*archive), IsOk());
}

TEST(ReadCcApiTest, ReadZipFileFailure) {
  std::string real_path = GetTestFilePath(kTestfileNotInZIP);
  EXPECT_THAT(security::zip::ZipArchive::FromFile(real_path),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ReadCcApiTest, OpenMissingOrInvalidPathPropagatesError) {
  const std::string missing_path =
      JoinPath(testing::TempDir(), "nonexistent_archive_977770313.zip");
  // The OS error keeps its code and its text, prefixed with what was being
  // attempted, so a caller can tell which open failed.
  EXPECT_THAT(security::zip::ZipArchive::FromFile(missing_path),
              StatusIs(absl::StatusCode::kNotFound,
                       HasSubstr("Failed to open zip archive: No such file")));
  EXPECT_THAT(security::zip::FsZipArchive::NewFromPath(missing_path),
              StatusIs(absl::StatusCode::kNotFound,
                       HasSubstr("Failed to open zip archive: No such file")));
  EXPECT_THAT(security::zip::ZipStreamReader::FromFile(missing_path),
              StatusIs(absl::StatusCode::kNotFound,
                       HasSubstr("Failed to open zip stream: No such file")));
  EXPECT_THAT(security::zip::FsZipStreamReader::NewFromPath(missing_path),
              StatusIs(absl::StatusCode::kNotFound,
                       HasSubstr("Failed to open zip stream: No such file")));

  constexpr absl::string_view kInvalidUtf8("\xff\xfe", 2);
  EXPECT_THAT(security::zip::ZipArchive::FromFile(kInvalidUtf8),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::FsZipArchive::NewFromPath(kInvalidUtf8),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::ZipStreamReader::FromFile(kInvalidUtf8),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::FsZipStreamReader::NewFromPath(kInvalidUtf8),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ReadCcApiTest, GetFileByIndexPropagatesHeaderAndUnsupportedErrors) {
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());
  ASSERT_THAT(writer->StartFile("entry.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData("payload"), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> valid_zip = writer->Finish();
  ASSERT_THAT(valid_zip, IsOk());

  // Out-of-bounds index -> kOutOfRange.
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(valid_zip->AsStringView());
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetFileByIndex(1),
                StatusIs(absl::StatusCode::kOutOfRange));
    EXPECT_THAT(archive->GetFileByIndexRaw(1),
                StatusIs(absl::StatusCode::kOutOfRange));
  }

  // Corrupt local file header signature (central directory remains intact so
  // opening the archive succeeds, and GetFileByIndex* fail with
  // kInvalidArgument rather than kOutOfRange).
  {
    std::string corrupt_local_header(valid_zip->AsStringView());
    ASSERT_GE(corrupt_local_header.size(), 4);
    corrupt_local_header.replace(0, 4, "XXXX");

    absl::StatusOr<security::zip::ZipArchive> buf_archive =
        security::zip::ZipArchive::FromBuffer(corrupt_local_header);
    ASSERT_THAT(buf_archive, IsOk());
    EXPECT_THAT(buf_archive->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kInvalidArgument));
    EXPECT_THAT(buf_archive->GetFileByIndexRaw(0),
                StatusIs(absl::StatusCode::kInvalidArgument));

    absl::StatusOr<std::string> corrupt_path = GetTempFilePathWithRandomName();
    ASSERT_THAT(corrupt_path, IsOk());
    ASSERT_THAT(WriteFileBytes(*corrupt_path, corrupt_local_header), IsOk());
    absl::StatusOr<security::zip::ZipArchive> fs_archive =
        security::zip::ZipArchive::FromFile(*corrupt_path);
    ASSERT_THAT(fs_archive, IsOk());
    EXPECT_THAT(fs_archive->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kInvalidArgument));
    EXPECT_THAT(fs_archive->GetFileByIndexRaw(0),
                StatusIs(absl::StatusCode::kInvalidArgument));
  }

  // Encrypted entry (general-purpose bit 0 = 0x0001 in local & central
  // headers) -> kFailedPrecondition on GetFileByIndex.
  {
    std::string encrypted_zip(valid_zip->AsStringView());
    const size_t cd_pos =
        encrypted_zip.find(absl::string_view("\x50\x4b\x01\x02", 4));
    ASSERT_NE(cd_pos, std::string::npos);
    encrypted_zip[6] = 0x01;
    encrypted_zip[7] = 0x00;
    encrypted_zip[cd_pos + 8] = 0x01;
    encrypted_zip[cd_pos + 9] = 0x00;

    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(encrypted_zip);
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  }

  // Unsupported compression method (99 in local & central headers) ->
  // kUnimplemented on GetFileByIndex.
  {
    std::string unsupported_method_zip(valid_zip->AsStringView());
    const size_t cd_pos =
        unsupported_method_zip.find(absl::string_view("\x50\x4b\x01\x02", 4));
    ASSERT_NE(cd_pos, std::string::npos);
    unsupported_method_zip[8] = 99;
    unsupported_method_zip[9] = 0;
    unsupported_method_zip[cd_pos + 10] = 99;
    unsupported_method_zip[cd_pos + 11] = 0;

    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(unsupported_method_zip);
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kUnimplemented));
    // Opened raw, no decompressor is needed, so the entry opens and only
    // GetCompressionMethod() reports the unsupported method, with the same
    // code.
    absl::StatusOr<security::zip::ZipFile> raw_file =
        archive->GetFileByIndexRaw(0);
    ASSERT_THAT(raw_file, IsOk());
    EXPECT_THAT(raw_file->GetCompressionMethod(),
                StatusIs(absl::StatusCode::kUnimplemented));
  }
}

TEST(ReadCcApiTest, TryCloneSeesTheSameContents) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipArchive> clone = archive->TryClone();
  ASSERT_THAT(clone, IsOk());
  EXPECT_THAT(VerifyArchiveContents(*clone), IsOk());
}

TEST(ReadCcApiTest, ClonedArchivesCanHoldEntriesOpenSimultaneously) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipArchive> clone = archive->TryClone();
  ASSERT_THAT(clone, IsOk());

  // An entry keeps its archive borrowed, so reading two entries at once is only
  // possible with two handles. Interleave the reads to prove the handles do not
  // share a file position.
  absl::StatusOr<security::zip::ZipFile> first = archive->GetFileByIndex(0);
  ASSERT_THAT(first, IsOk());
  absl::StatusOr<security::zip::ZipFile> second = clone->GetFileByIndex(1);
  ASSERT_THAT(second, IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> second_data =
      second->GetFileData();
  ASSERT_THAT(second_data, IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> first_data =
      first->GetFileData();
  ASSERT_THAT(first_data, IsOk());

  absl::StatusOr<std::string> expected_first = ReadTestFile(kTestfileNames[0]);
  ASSERT_THAT(expected_first, IsOk());
  absl::StatusOr<std::string> expected_second = ReadTestFile(kTestfileNames[1]);
  ASSERT_THAT(expected_second, IsOk());
  EXPECT_EQ(first_data->AsStringView(), *expected_first);
  EXPECT_EQ(second_data->AsStringView(), *expected_second);
}

TEST(ReadCcApiTest, TryCloneIsUnsupportedForBufferBackedArchives) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(*data);
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(archive->TryClone(), StatusIs(absl::StatusCode::kUnimplemented));
}

TEST(ReadCcApiTest, FsZipArchiveTryCloneReadsSameEntriesIndependently) {
  const std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::FsZipArchive> archive =
      security::zip::FsZipArchive::NewFromPath(real_path);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::FsZipArchive> clone = archive->TryClone();
  ASSERT_THAT(clone, IsOk());
  EXPECT_FALSE(clone->IsNone());
  EXPECT_THAT(clone->GetLength(), IsOkAndHolds(kTestfileNames.size()));

  absl::StatusOr<security::zip::ZipFile> first = archive->GetFileByIndex(0);
  ASSERT_THAT(first, IsOk());
  absl::StatusOr<security::zip::ZipFile> second = clone->GetFileByIndex(1);
  ASSERT_THAT(second, IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> second_data =
      second->GetFileData();
  ASSERT_THAT(second_data, IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> first_data =
      first->GetFileData();
  ASSERT_THAT(first_data, IsOk());

  absl::StatusOr<std::string> expected_first = ReadTestFile(kTestfileNames[0]);
  ASSERT_THAT(expected_first, IsOk());
  absl::StatusOr<std::string> expected_second = ReadTestFile(kTestfileNames[1]);
  ASSERT_THAT(expected_second, IsOk());
  EXPECT_EQ(first_data->AsStringView(), *expected_first);
  EXPECT_EQ(second_data->AsStringView(), *expected_second);
}

TEST(ReadCcApiTest, TryCloneFailsWhenUnderlyingFileRemoved) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  ASSERT_THAT(WriteFileBytes(*temp_file_path, *data), IsOk());

  absl::StatusOr<security::zip::ZipArchive> facade_archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(facade_archive, IsOk());
  absl::StatusOr<security::zip::FsZipArchive> direct_archive =
      security::zip::FsZipArchive::NewFromPath(*temp_file_path);
  ASSERT_THAT(direct_archive, IsOk());

  ASSERT_EQ(std::remove(temp_file_path->c_str()), 0);

  EXPECT_THAT(facade_archive->TryClone(),
              StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(direct_archive->TryClone(),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST(ReadCcApiTest, TryCloneFailsWhenUnderlyingFileWasReplaced) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  ASSERT_THAT(WriteFileBytes(*temp_file_path, *data), IsOk());

  absl::StatusOr<security::zip::ZipArchive> facade_archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(facade_archive, IsOk());
  absl::StatusOr<security::zip::FsZipArchive> direct_archive =
      security::zip::FsZipArchive::NewFromPath(*temp_file_path);
  ASSERT_THAT(direct_archive, IsOk());
  // The file is still the one that was opened, so cloning works.
  EXPECT_THAT(facade_archive->TryClone(), IsOk());
  EXPECT_THAT(direct_archive->TryClone(), IsOk());

  // Overwrite the path with a different, shorter archive. The handles still
  // hold the old central directory, which no longer describes what is on disk,
  // so TryClone must refuse rather than hand out a handle onto the wrong bytes.
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  ASSERT_THAT(
      writer->StartFile("other.txt", security::zip::ZipWriterFileOptions()),
      IsOk());
  ASSERT_THAT(writer->WriteData("different contents"), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> other_zip = writer->Finish();
  ASSERT_THAT(other_zip, IsOk());
  ASSERT_NE(other_zip->AsStringView().size(), data->size());
  ASSERT_THAT(WriteFileBytes(*temp_file_path, other_zip->AsStringView()),
              IsOk());

  EXPECT_THAT(facade_archive->TryClone(),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("replaced or modified")));
  EXPECT_THAT(direct_archive->TryClone(),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("replaced or modified")));
}

TEST(ReadCcApiTest, TryCloneFailsWhenUnderlyingFileReplacedWithSameLength) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  ASSERT_THAT(WriteFileBytes(*temp_file_path, *data), IsOk());

  absl::StatusOr<security::zip::ZipArchive> facade_archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(facade_archive, IsOk());
  absl::StatusOr<security::zip::FsZipArchive> direct_archive =
      security::zip::FsZipArchive::NewFromPath(*temp_file_path);
  ASSERT_THAT(direct_archive, IsOk());

  // Atomically replace the file with an identical-length copy on a new inode.
  absl::StatusOr<std::string> replacement_path =
      GetTempFilePathWithRandomName();
  ASSERT_THAT(replacement_path, IsOk());
  ASSERT_THAT(WriteFileBytes(*replacement_path, *data), IsOk());
  ASSERT_EQ(std::rename(replacement_path->c_str(), temp_file_path->c_str()), 0);

  EXPECT_THAT(facade_archive->TryClone(),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("replaced or modified")));
  EXPECT_THAT(direct_archive->TryClone(),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("replaced or modified")));
}

TEST(ReadCcApiTest, TryCloneRefusesWhileAnEntryIsOpen) {
  const std::string real_path = GetTestFilePath(kTestZipFile);
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromFile(real_path);
    ASSERT_THAT(archive, IsOk());
    {
      absl::StatusOr<security::zip::ZipFile> entry = archive->GetFileByIndex(0);
      ASSERT_THAT(entry, IsOk());
      EXPECT_THAT(archive->TryClone(),
                  StatusIs(absl::StatusCode::kFailedPrecondition,
                           HasSubstr("still open")));
      absl::StatusOr<security::zip::RustVecU8Wrapper> entry_data =
          entry->GetFileData();
      ASSERT_THAT(entry_data, IsOk());
      absl::StatusOr<std::string> expected = ReadTestFile(kTestfileNames[0]);
      ASSERT_THAT(expected, IsOk());
      EXPECT_EQ(entry_data->AsStringView(), *expected);
    }
    absl::StatusOr<security::zip::ZipArchive> clone = archive->TryClone();
    ASSERT_THAT(clone, IsOk());
    EXPECT_THAT(VerifyArchiveContents(*clone), IsOk());
  }
  {
    absl::StatusOr<security::zip::FsZipArchive> archive =
        security::zip::FsZipArchive::NewFromPath(real_path);
    ASSERT_THAT(archive, IsOk());
    {
      absl::StatusOr<security::zip::ZipFile> entry =
          archive->GetFileByIndexRaw(0);
      ASSERT_THAT(entry, IsOk());
      EXPECT_THAT(archive->TryClone(),
                  StatusIs(absl::StatusCode::kFailedPrecondition,
                           HasSubstr("still open")));
    }
    EXPECT_THAT(archive->TryClone(), IsOk());
  }
}

TEST(ReadCcApiTest, ClonedArchiveOutlivesOriginalAndCanBeCloned) {
  const std::string real_path = GetTestFilePath(kTestZipFile);
  std::optional<security::zip::ZipArchive> archive;
  {
    absl::StatusOr<security::zip::ZipArchive> opened_archive =
        security::zip::ZipArchive::FromFile(real_path);
    ASSERT_THAT(opened_archive, IsOk());
    archive = std::move(*opened_archive);
  }
  absl::StatusOr<security::zip::ZipArchive> clone = archive->TryClone();
  ASSERT_THAT(clone, IsOk());
  archive.reset();

  absl::StatusOr<security::zip::ZipArchive> clone_of_clone = clone->TryClone();
  ASSERT_THAT(clone_of_clone, IsOk());
  EXPECT_THAT(VerifyArchiveContents(*clone), IsOk());
  EXPECT_THAT(VerifyArchiveContents(*clone_of_clone), IsOk());
}

absl::Status VerifyArchiveEntryOffsetsDelimitRawBytes(
    security::zip::ZipArchive& archive, absl::string_view raw_archive) {
  ABSL_ASSIGN_OR_RETURN(uint64_t num_files, archive.GetLength());
  for (uint64_t i = 0; i < num_files; ++i) {
    uint64_t data_start = 0;
    uint64_t compressed_size = 0;
    // Each entry borrows the archive for as long as it lives, so scope it
    // before opening another one from the same handle.
    {
      ABSL_ASSIGN_OR_RETURN(security::zip::ZipFile file,
                            archive.GetFileByIndex(i));
      ABSL_ASSIGN_OR_RETURN(uint64_t header_start, file.GetHeaderStart());
      ABSL_ASSIGN_OR_RETURN(data_start, file.GetDataStart());
      ABSL_ASSIGN_OR_RETURN(compressed_size, file.GetCompressedSize());
      ABSL_ASSIGN_OR_RETURN(std::string name, file.GetFileName());

      // The data follows the 30-byte fixed local header plus the name, and the
      // whole range must lie inside the archive.
      if (data_start < header_start + 30 + name.size()) {
        return absl::InternalError("data_start precedes end of local header");
      }
      if (data_start + compressed_size > raw_archive.size()) {
        return absl::InternalError("entry range exceeds archive size");
      }
    }

    // Reading that byte range directly must yield the same bytes the archive
    // produces when asked for the entry raw, which is what lets a caller skip
    // the archive entirely for stored entries.
    ABSL_ASSIGN_OR_RETURN(security::zip::ZipFile raw_file,
                          archive.GetFileByIndexRaw(i));
    ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper raw_data,
                          raw_file.GetFileData());
    if (raw_data.AsStringView() !=
        raw_archive.substr(data_start, compressed_size)) {
      return absl::InternalError("raw slice mismatch");
    }
  }
  return absl::OkStatus();
}

absl::Status VerifyStreamReaderEntryOffsetsAreZero(
    security::zip::ZipStreamReader& reader, uint64_t entry1_compressed_size) {
  {
    ABSL_ASSIGN_OR_RETURN(std::optional<security::zip::ZipFile> entry0,
                          reader.ReadNextFile());
    if (!entry0.has_value()) {
      return absl::InternalError("Expected first stream entry");
    }
    ABSL_ASSIGN_OR_RETURN(uint64_t header_start, entry0->GetHeaderStart());
    ABSL_ASSIGN_OR_RETURN(uint64_t data_start, entry0->GetDataStart());
    if (header_start != 0 || data_start != 0) {
      return absl::InternalError(
          absl::StrCat("Expected zero offsets on entry 0, got ", header_start,
                       "/", data_start));
    }
  }
  {
    ABSL_ASSIGN_OR_RETURN(
        std::optional<security::zip::ZipFile> entry1,
        reader.ReadNextFileWithCompressedSize(entry1_compressed_size));
    if (!entry1.has_value()) {
      return absl::InternalError("Expected second stream entry");
    }
    ABSL_ASSIGN_OR_RETURN(uint64_t header_start, entry1->GetHeaderStart());
    ABSL_ASSIGN_OR_RETURN(uint64_t data_start, entry1->GetDataStart());
    if (header_start != 0 || data_start != 0) {
      return absl::InternalError(
          absl::StrCat("Expected zero offsets on entry 1, got ", header_start,
                       "/", data_start));
    }
  }
  return absl::OkStatus();
}

TEST(ReadCcApiTest, EntryOffsetsDelimitTheRawBytes) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  const std::string real_path = GetTestFilePath(kTestZipFile);

  absl::StatusOr<security::zip::ZipArchive> buffered_archive =
      security::zip::ZipArchive::FromBuffer(*data);
  ASSERT_THAT(buffered_archive, IsOk());
  EXPECT_THAT(
      VerifyArchiveEntryOffsetsDelimitRawBytes(*buffered_archive, *data),
      IsOk());

  absl::StatusOr<security::zip::ZipArchive> fs_archive =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(fs_archive, IsOk());
  EXPECT_THAT(VerifyArchiveEntryOffsetsDelimitRawBytes(*fs_archive, *data),
              IsOk());

  // Entries opened from a ZipStreamReader report 0 for both GetHeaderStart()
  // and GetDataStart() on both backends (including entry 1 whose actual header
  // offset in the archive is non-zero).
  absl::StatusOr<security::zip::ZipEntryMetadata> entry1_metadata =
      buffered_archive->GetEntryMetadata(1);
  ASSERT_THAT(entry1_metadata, IsOk());
  ASSERT_THAT(entry1_metadata->GetHeaderStart(), IsOkAndHolds(Gt(0)));
  const absl::StatusOr<uint64_t> entry1_compressed_size =
      entry1_metadata->GetCompressedSize();
  ASSERT_THAT(entry1_compressed_size, IsOk());

  absl::StatusOr<security::zip::ZipStreamReader> buffered_stream =
      security::zip::ZipStreamReader::FromBuffer(*data);
  ASSERT_THAT(buffered_stream, IsOk());
  EXPECT_THAT(VerifyStreamReaderEntryOffsetsAreZero(*buffered_stream,
                                                    *entry1_compressed_size),
              IsOk());

  absl::StatusOr<security::zip::ZipStreamReader> fs_stream =
      security::zip::ZipStreamReader::FromFile(real_path);
  ASSERT_THAT(fs_stream, IsOk());
  EXPECT_THAT(VerifyStreamReaderEntryOffsetsAreZero(*fs_stream,
                                                    *entry1_compressed_size),
              IsOk());
}

// Knobs for StringReader, so that one helper can stand in for the ways a real
// reader misbehaves.
struct StringReaderOptions {
  // Largest number of bytes any single ReadAt serves, which exercises the
  // short-read path that a remote reader hits whenever it is asked for more
  // than one chunk.
  size_t max_read = std::numeric_limits<size_t>::max();
  // Overrides the byte count returned by Size() when set.
  std::optional<uint64_t> reported_size;
  // Simulates premature 0-byte reads starting at this offset while Size() still
  // reports the full archive length.
  std::optional<uint64_t> truncate_reads_at;
  bool fail_size = false;
  bool fail_reads = false;
  // Makes the ReadAt calls that start exactly at this offset fail with
  // kPermissionDenied while every other read is served normally, so that a
  // test can fail one specific read in the middle of an operation.
  std::optional<uint64_t> fail_read_at_offset;
  // Makes the ReadAt calls that start exactly at this offset return 0, as if
  // the input ended there, while every other read is served normally.
  std::optional<uint64_t> empty_read_at_offset;
  // Makes ReadAt claim it wrote more bytes than it was given room for.
  bool overreport = false;
};

// What a StringReader did, kept separately so that it survives the reader; the
// archive owns the reader and destroys it at a time the test does not control.
struct StringReaderState {
  uint64_t bytes_read = 0;
  int read_calls = 0;
  // How many ReadAt calls were failed because they started at
  // `fail_read_at_offset`.
  int reads_failed_at_offset = 0;
  // How many ReadAt calls returned 0 because they started at
  // `empty_read_at_offset`.
  int empty_reads_at_offset = 0;
  // How many ReadAt calls were made after one had been failed at
  // `fail_read_at_offset` or had returned 0 at `empty_read_at_offset`.
  int reads_after_bad_read = 0;
  int size_calls = 0;
  bool destroyed = false;
};

constexpr absl::string_view kSizeFailureMessage = "size unavailable";
constexpr absl::string_view kReadFailureMessage = "read denied";

// A reader over an in-memory string that records what it was asked for, so
// tests can assert on how much of an archive is actually transferred.
class StringReader : public security::zip::RandomAccessReader {
 public:
  StringReader(std::string data, StringReaderState* state,
               StringReaderOptions options = {})
      : data_(std::move(data)),
        state_(state),
        options_(options),
        truncate_reads_at_(options.truncate_reads_at) {}

  ~StringReader() override { state_->destroyed = true; }

  // Makes every later ReadAt fail, so that a test can let an archive open
  // before the reader starts failing.
  void StartFailing() { failing_ = true; }

  // Makes later ReadAt calls return 0 at or past `offset` even though Size()
  // reported more bytes.
  void TruncateReadsAt(uint64_t offset) { truncate_reads_at_ = offset; }

  // Makes every later ReadAt report that it filled its buffer without writing
  // anything to it, which no reader may do.
  void StartReportingUnwrittenBytes() { reporting_unwritten_bytes_ = true; }

  absl::StatusOr<uint64_t> Size() override {
    ++state_->size_calls;
    if (options_.fail_size) {
      return absl::UnavailableError(kSizeFailureMessage);
    }
    if (options_.reported_size.has_value()) {
      return *options_.reported_size;
    }
    return data_.size();
  }

  absl::StatusOr<size_t> ReadAt(uint64_t offset,
                                absl::Span<char> buffer) override {
    ++state_->read_calls;
    if (state_->reads_failed_at_offset > 0 ||
        state_->empty_reads_at_offset > 0) {
      ++state_->reads_after_bad_read;
    }
    if (options_.fail_reads || failing_) {
      return absl::PermissionDeniedError(kReadFailureMessage);
    }
    if (options_.fail_read_at_offset.has_value() &&
        offset == *options_.fail_read_at_offset) {
      ++state_->reads_failed_at_offset;
      return absl::PermissionDeniedError(kReadFailureMessage);
    }
    if (options_.empty_read_at_offset.has_value() &&
        offset == *options_.empty_read_at_offset) {
      ++state_->empty_reads_at_offset;
      return 0;
    }
    if (reporting_unwritten_bytes_) {
      return buffer.size();
    }
    if (options_.overreport) {
      return buffer.size() + 1;
    }
    const uint64_t effective_end =
        truncate_reads_at_.has_value()
            ? std::min<uint64_t>(data_.size(), *truncate_reads_at_)
            : data_.size();
    if (offset >= effective_end) {
      return 0;
    }
    size_t length = std::min<uint64_t>(buffer.size(), effective_end - offset);
    length = std::min(length, options_.max_read);
    std::memcpy(buffer.data(), data_.data() + offset, length);
    state_->bytes_read += length;
    return length;
  }

 private:
  const std::string data_;
  StringReaderState* const state_;
  const StringReaderOptions options_;
  std::optional<uint64_t> truncate_reads_at_;
  bool failing_ = false;
  bool reporting_unwritten_bytes_ = false;
};

std::unique_ptr<StringReader> MakeReader(std::string data,
                                         StringReaderState* state,
                                         StringReaderOptions options = {}) {
  return std::make_unique<StringReader>(std::move(data), state, options);
}

// Builds an archive of `num_entries` stored entries, each `entry_size` bytes of
// distinguishable filler. Stored, so that an entry occupies exactly
// `entry_size` bytes of the archive and the tests can locate and patch header
// fields without a compressor changing the layout.
absl::StatusOr<std::string> MakeStoredArchive(int num_entries,
                                              size_t entry_size) {
  ABSL_ASSIGN_OR_RETURN(security::zip::ZipWriter writer,
                        security::zip::ZipWriter::FromBuffer(
                            /*data=*/"", /*append=*/false));
  security::zip::ZipWriterFileOptions options;
  ABSL_RETURN_IF_ERROR(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored));
  for (int i = 0; i < num_entries; ++i) {
    ABSL_RETURN_IF_ERROR(writer.StartFile(absl::StrCat("entry", i), options));
    ABSL_RETURN_IF_ERROR(
        writer.WriteData(std::string(entry_size, 'a' + (i % 26))));
  }
  ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper archive,
                        writer.Finish());
  return std::string(archive.AsStringView());
}

// A valid ZIP archive containing:
// - Archive comment: "archive comment"
// - File "file1.txt" with:
//   - File comment: "file comment"
//   - Content: "hello world"
//   - Uncompressed size: 11
//   - Compressed size: 11
//   - CRC32: 0x0d4a1185
//   - Date: 2024-05-06 12:30:20 (date: 22694, time: 25546)
//   - Unix mode: 0100644
constexpr absl::string_view kZipWithComments(
    "\x50\x4b\x03\x04\x14\x00\x00\x00\x00\x00\xca\x63\xa6\x58\x85\x11\x4a"
    "\x0d\x0b\x00\x00\x00\x0b\x00\x00\x00\x09\x00\x00\x00\x66\x69\x6c\x65"
    "\x31\x2e\x74\x78\x74\x68\x65\x6c\x6c\x6f\x20\x77\x6f\x72\x6c\x64\x50"
    "\x4b\x01\x02\x14\x03\x14\x00\x00\x00\x00\x00\xca\x63\xa6\x58\x85\x11"
    "\x4a\x0d\x0b\x00\x00\x00\x0b\x00\x00\x00\x09\x00\x00\x00\x0c\x00\x00"
    "\x00\x00\x00\x00\x00\xa4\x81\x00\x00\x00\x00\x66\x69\x6c\x65\x31\x2e"
    "\x74\x78\x74\x66\x69\x6c\x65\x20\x63\x6f\x6d\x6d\x65\x6e\x74\x50\x4b"
    "\x05\x06\x00\x00\x00\x00\x01\x00\x01\x00\x43\x00\x00\x00\x32\x00\x00"
    "\x00\x0f\x00\x61\x72\x63\x68\x69\x76\x65\x20\x63\x6f\x6d\x6d\x65\x6e"
    "\x74",
    154);

// A valid DOS ZIP archive where `version_made_by` system is 0 (MS-DOS),
// `external_attributes` is 0, and `last_mod_date` / `last_mod_time` are 0
// (absent/invalid MS-DOS timestamp), so `GetUnixMode()`,
// `GetLastModifiedDate()`, and `GetLastModifiedTime()` all return 0.
constexpr absl::string_view kDosZipWithoutOptionalMetadata(
    "\x50\x4b\x03\x04\x14\x00\x00\x00\x00\x00\x00\x00\x00\x00\x85\x11\x4a"
    "\x0d\x0b\x00\x00\x00\x0b\x00\x00\x00\x09\x00\x00\x00\x66\x69\x6c\x65"
    "\x31\x2e\x74\x78\x74\x68\x65\x6c\x6c\x6f\x20\x77\x6f\x72\x6c\x64\x50"
    "\x4b\x01\x02\x14\x00\x14\x00\x00\x00\x00\x00\x00\x00\x00\x00\x85\x11"
    "\x4a\x0d\x0b\x00\x00\x00\x0b\x00\x00\x00\x09\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x66\x69\x6c\x65\x31\x2e"
    "\x74\x78\x74\x50\x4b\x05\x06\x00\x00\x00\x00\x01\x00\x01\x00\x37\x00"
    "\x00\x00\x32\x00\x00\x00\x00\x00",
    127);

TEST(CallbackReaderTest, ReadsTheSameContentsAsAFileBackedArchive) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(VerifyArchiveContents(*archive), IsOk());
}

TEST(CallbackReaderTest, OnlyReadsTheEntryThatWasAskedFor) {
  // This is the property the whole interface exists for: opening an archive and
  // reading one entry out of it must not transfer the rest.
  constexpr int kNumEntries = 16;
  constexpr size_t kEntrySize = 256 * 1024;
  absl::StatusOr<std::string> data = MakeStoredArchive(kNumEntries, kEntrySize);
  ASSERT_THAT(data, IsOk());
  ASSERT_GT(data->size(), kNumEntries * kEntrySize);

  StringReaderState state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());

  // Opening reads the end-of-central-directory record and the central
  // directory, which are proportional to the number of entries, not their size.
  const uint64_t bytes_to_open = state.bytes_read;
  EXPECT_LT(bytes_to_open, kEntrySize)
      << "opening the archive read " << bytes_to_open << " bytes";
  EXPECT_THAT(archive->GetLength(), IsOkAndHolds(kNumEntries));

  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(7);
  ASSERT_THAT(file, IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> entry = file->GetFileData();
  ASSERT_THAT(entry, IsOk());
  EXPECT_EQ(entry->AsStringView(), std::string(kEntrySize, 'a' + 7));

  // One entry plus its local header and a little read-ahead, and nothing like
  // the other fifteen.
  const uint64_t bytes_for_one_entry = state.bytes_read - bytes_to_open;
  EXPECT_LT(bytes_for_one_entry, 2 * kEntrySize)
      << "reading one entry read " << bytes_for_one_entry << " bytes";
}

TEST(CallbackReaderTest, ReaderLivesUntilTheLastCloneIsGone) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
    ASSERT_THAT(archive, IsOk());
    {
      absl::StatusOr<security::zip::ZipArchive> clone = archive->TryClone();
      ASSERT_THAT(clone, IsOk());
      EXPECT_THAT(VerifyArchiveContents(*clone), IsOk());
    }
    EXPECT_FALSE(state.destroyed)
        << "reader released while an archive was live";
  }
  EXPECT_TRUE(state.destroyed);
}

TEST(CallbackReaderTest, ClonesOutliveTheArchiveTheyWereMadeFrom) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState shared_state;
  StringReaderState fresh_state;
  {
    std::optional<security::zip::ZipArchive> archive;
    {
      absl::StatusOr<security::zip::ZipArchive> opened_archive =
          security::zip::ZipArchive::FromReader(
              MakeReader(*data, &shared_state));
      ASSERT_THAT(opened_archive, IsOk());
      archive = std::move(*opened_archive);
    }
    absl::StatusOr<security::zip::ZipArchive> shared_clone =
        archive->TryClone();
    ASSERT_THAT(shared_clone, IsOk());
    absl::StatusOr<security::zip::ZipArchive> fresh_clone =
        archive->TryCloneWithReader(MakeReader(*data, &fresh_state));
    ASSERT_THAT(fresh_clone, IsOk());
    archive.reset();

    // The clone that shares the original's reader keeps that reader alive.
    EXPECT_FALSE(shared_state.destroyed)
        << "reader released while a clone was live";
    EXPECT_THAT(VerifyArchiveContents(*shared_clone), IsOk());
    EXPECT_THAT(VerifyArchiveContents(*fresh_clone), IsOk());
    absl::StatusOr<security::zip::ZipArchive> clone_of_clone =
        shared_clone->TryClone();
    ASSERT_THAT(clone_of_clone, IsOk());
    EXPECT_THAT(VerifyArchiveContents(*clone_of_clone), IsOk());
  }
  EXPECT_TRUE(shared_state.destroyed);
  EXPECT_TRUE(fresh_state.destroyed);
}

TEST(CallbackReaderTest, ReaderIsReleasedWhenOpeningFails) {
  StringReaderState state;
  EXPECT_THAT(security::zip::ZipArchive::FromReader(
                  MakeReader("not a zip archive at all", &state)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  // Ownership transfers on the call, so a failed open must not leak the reader.
  EXPECT_TRUE(state.destroyed);
}

TEST(CallbackReaderTest, EmptyReaderIsRejected) {
  StringReaderState state;
  EXPECT_THAT(security::zip::ZipArchive::FromReader(MakeReader("", &state)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_TRUE(state.destroyed);
}

TEST(CallbackReaderTest, NullReaderIsRejected) {
  EXPECT_THAT(security::zip::ZipArchive::FromReader(nullptr),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(CallbackReaderTest, SizeFailureKeepsTheReadersOwnStatus) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  // A reader's status says which object could not be read and whether it is
  // worth retrying, so it must not be flattened into a generic bridge error.
  EXPECT_THAT(security::zip::ZipArchive::FromReader(
                  MakeReader(*data, &state, {.fail_size = true})),
              StatusIs(absl::StatusCode::kUnavailable, kSizeFailureMessage));
  EXPECT_TRUE(state.destroyed);
}

TEST(CallbackReaderTest, ReadFailureWhileOpeningKeepsTheReadersOwnStatus) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  EXPECT_THAT(
      security::zip::ZipArchive::FromReader(
          MakeReader(*data, &state, {.fail_reads = true})),
      StatusIs(absl::StatusCode::kPermissionDenied, kReadFailureMessage));
  EXPECT_TRUE(state.destroyed);
}

TEST(CallbackReaderTest, ReadFailureWhileReadingAnEntryIsReported) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  // Fail only once the archive is open, which is what a remote reader does when
  // a connection drops partway through serving a mount.
  //
  // Every way of pulling an entry's bytes through the reader hands the status
  // back separately, so each is tried, on a fresh archive and entry so that the
  // failure is first met by that very call.
  struct Operation {
    absl::string_view name;
    absl::Status (*run)(security::zip::ZipFile& file);
  };
  const Operation kOperations[] = {
      {"GetFileData",
       [](security::zip::ZipFile& file) {
         return file.GetFileData().status();
       }},
      {"GetFileData(max_size)",
       [](security::zip::ZipFile& file) {
         return file.GetFileData(/*max_size=*/1 << 20).status();
       }},
      {"ReadBytes",
       [](security::zip::ZipFile& file) {
         return file.ReadBytes(/*max_bytes=*/16).status();
       }},
      {"ReadInto",
       [](security::zip::ZipFile& file) {
         std::string buf(16, '\0');
         return file.ReadInto(absl::MakeSpan(buf)).status();
       }},
      {"Skip",
       [](security::zip::ZipFile& file) {
         return file.Skip(/*max_bytes=*/16).status();
       }},
  };
  for (const Operation& operation : kOperations) {
    SCOPED_TRACE(operation.name);
    StringReaderState state;
    std::unique_ptr<StringReader> reader = MakeReader(*data, &state);
    StringReader* unowned_reader = reader.get();
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromReader(std::move(reader));
    ASSERT_THAT(archive, IsOk());
    // Open the entry while the reader still works, so that the failure below
    // is first met while reading the entry's bytes and the status is handed
    // back through the ZipFile, not through the archive.
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    unowned_reader->StartFailing();
    EXPECT_THAT(operation.run(*file),
                StatusIs(absl::StatusCode::kPermissionDenied,
                         HasSubstr(kReadFailureMessage)));
  }

  // Opening an entry reads its local file header, so the archive meets the
  // failure itself and must report the reader's own status too, whichever way
  // the entry is opened.
  StringReaderState state;
  std::unique_ptr<StringReader> reader = MakeReader(*data, &state);
  StringReader* unowned_reader = reader.get();
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(std::move(reader));
  ASSERT_THAT(archive, IsOk());
  unowned_reader->StartFailing();
  EXPECT_THAT(archive->GetFileByIndex(1),
              StatusIs(absl::StatusCode::kPermissionDenied,
                       HasSubstr(kReadFailureMessage)));
  EXPECT_THAT(archive->GetFileByIndexRaw(1),
              StatusIs(absl::StatusCode::kPermissionDenied,
                       HasSubstr(kReadFailureMessage)));
}

TEST(CallbackReaderTest, ArchiveMustStartAtOffsetZero) {
  // A reader-backed archive is located from its end only, so data in front of
  // it (a self-extracting stub) is rejected rather than scanned past. The
  // buffer backend, which has all the bytes anyway, accepts the same input.
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  const std::string prefixed = absl::StrCat("self-extracting stub ", *data);

  EXPECT_THAT(security::zip::ZipArchive::FromBuffer(prefixed), IsOk());

  StringReaderState state;
  EXPECT_THAT(
      security::zip::ZipArchive::FromReader(MakeReader(prefixed, &state)),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_TRUE(state.destroyed);
  // And without the prefix the same bytes open fine.
  EXPECT_THAT(security::zip::ZipArchive::FromReader(MakeReader(*data, &state)),
              IsOk());
}

TEST(CallbackReaderTest, DataInFrontOfAnArchiveWithoutEntriesIsRejected) {
  // An archive without entries has no central directory header that could be
  // found missing at offset 0, so this case is checked on its own.
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer(/*data=*/"", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> empty_archive =
      writer->Finish();
  ASSERT_THAT(empty_archive, IsOk());
  const std::string data(empty_archive->AsStringView());
  const std::string prefixed = absl::StrCat("self-extracting stub ", data);

  StringReaderState state;
  EXPECT_THAT(
      security::zip::ZipArchive::FromReader(MakeReader(prefixed, &state)),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_TRUE(state.destroyed);

  // Without the prefix the same archive opens, with nothing in it.
  StringReaderState plain_state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(data, &plain_state));
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(archive->GetLength(), IsOkAndHolds(0u));
}

TEST(CallbackReaderTest, ShortReadsAreResumed) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  // A reader is allowed to serve less than it was asked for, which is what a
  // chunked remote reader does at every chunk boundary.
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(
          MakeReader(*data, &state, {.max_read = 7}));
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(VerifyArchiveContents(*archive), IsOk());
}

TEST(CallbackReaderTest, ReaderClaimingTooManyBytesIsRejected) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  // Believing this reader would hand the archive bytes nobody wrote. The Rust
  // side rejects such a count too, with the same code, so the message is what
  // shows that the bridge stopped it first, before copying that many bytes out
  // of its buffer.
  EXPECT_THAT(
      security::zip::ZipArchive::FromReader(
          MakeReader(*data, &state, {.overreport = true})),
      StatusIs(absl::StatusCode::kInternal,
               HasSubstr("RandomAccessReader::ReadAt reported reading")));
  EXPECT_TRUE(state.destroyed);
}

TEST(CallbackReaderTest, BytesTheReaderDidNotWriteReachTheArchiveAsZeros) {
  absl::StatusOr<std::string> data =
      MakeStoredArchive(/*num_entries=*/1, /*entry_size=*/16);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  std::unique_ptr<StringReader> reader = MakeReader(*data, &state);
  StringReader* unowned_reader = reader.get();
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(std::move(reader));
  ASSERT_THAT(archive, IsOk());
  // Raw, so that no checksum stands between the reader's bytes and the caller.
  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndexRaw(0);
  ASSERT_THAT(file, IsOk());

  // No reader may report bytes that it did not write. This pins down what the
  // archive sees of one that does: zeros, and not whatever the bridge's buffer
  // held from an earlier read.
  unowned_reader->StartReportingUnwrittenBytes();

  absl::StatusOr<security::zip::RustVecU8Wrapper> bytes = file->ReadBytes(16);
  ASSERT_THAT(bytes, IsOk());
  EXPECT_EQ(bytes->AsStringView(), std::string(16, '\0'));
}

TEST(CallbackReaderTest, ClonesShareTheReaderAndReadIndependently) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());
  const int reads_to_open = state.read_calls;
  absl::StatusOr<security::zip::ZipArchive> clone = archive->TryClone();
  ASSERT_THAT(clone, IsOk());
  // Cloning a callback-backed archive costs nothing, unlike reopening a path.
  EXPECT_EQ(state.read_calls, reads_to_open);

  // An entry keeps its archive borrowed, so two handles are what make two
  // simultaneously open entries possible. Interleave to prove the handles do
  // not share a read position.
  absl::StatusOr<security::zip::ZipFile> first = archive->GetFileByIndex(0);
  ASSERT_THAT(first, IsOk());
  absl::StatusOr<security::zip::ZipFile> second = clone->GetFileByIndex(1);
  ASSERT_THAT(second, IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> second_data =
      second->GetFileData();
  ASSERT_THAT(second_data, IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> first_data =
      first->GetFileData();
  ASSERT_THAT(first_data, IsOk());

  absl::StatusOr<std::string> expected_first = ReadTestFile(kTestfileNames[0]);
  ASSERT_THAT(expected_first, IsOk());
  absl::StatusOr<std::string> expected_second = ReadTestFile(kTestfileNames[1]);
  ASSERT_THAT(expected_second, IsOk());
  EXPECT_EQ(first_data->AsStringView(), *expected_first);
  EXPECT_EQ(second_data->AsStringView(), *expected_second);
}

// Identifies the calling thread, by the address of an object it alone has.
const void* CurrentThreadTag() {
  thread_local const char tag = 0;
  return &tag;
}

// How an ImmutableReader was read. Kept outside the reader, which the archive
// owns and destroys at a time the test does not control.
struct ReaderUse {
  absl::Mutex mutex;
  int read_calls ABSL_GUARDED_BY(mutex) = 0;
  // Whether ReadAt ran on a thread other than the one that made the reader.
  bool read_on_another_thread ABSL_GUARDED_BY(mutex) = false;
};

// A reader that holds no mutable state, so that archive handles on different
// threads may read through one instance at the same time. Given a `use`, which
// must outlive it, the reader records there how it is read.
class ImmutableReader : public security::zip::RandomAccessReader {
 public:
  explicit ImmutableReader(std::string data, ReaderUse* use = nullptr)
      : data_(std::move(data)), use_(use), made_on_(CurrentThreadTag()) {}

  absl::StatusOr<uint64_t> Size() override { return data_.size(); }

  absl::StatusOr<size_t> ReadAt(uint64_t offset,
                                absl::Span<char> buffer) override {
    if (use_ != nullptr) {
      absl::MutexLock lock(use_->mutex);
      ++use_->read_calls;
      if (CurrentThreadTag() != made_on_) {
        use_->read_on_another_thread = true;
      }
    }
    if (offset >= data_.size()) {
      return 0;
    }
    const size_t length =
        std::min<uint64_t>(buffer.size(), data_.size() - offset);
    std::memcpy(buffer.data(), data_.data() + offset, length);
    return length;
  }

 private:
  const std::string data_;
  ReaderUse* const use_;
  const void* const made_on_;
};

TEST(CallbackReaderTest, ClonesSharingAReaderCanBeReadOnDifferentThreads) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(
          std::make_unique<ImmutableReader>(*data));
  ASSERT_THAT(archive, IsOk());
  constexpr int kNumThreads = 4;
  constexpr int kRoundsPerThread = 10;
  std::vector<security::zip::ZipArchive> clones;
  for (int i = 0; i < kNumThreads; ++i) {
    absl::StatusOr<security::zip::ZipArchive> clone = archive->TryClone();
    ASSERT_THAT(clone, IsOk());
    clones.push_back(std::move(*clone));
  }

  // Every thread reads the whole archive through a handle of its own, and all
  // of the handles read through the one reader.
  std::vector<absl::Status> results(kNumThreads);
  std::vector<std::thread> threads;
  threads.reserve(kNumThreads);
  for (int i = 0; i < kNumThreads; ++i) {
    threads.emplace_back([&clone = clones[i], &result = results[i]] {
      for (int round = 0; round < kRoundsPerThread && result.ok(); ++round) {
        result = VerifyArchiveContents(clone);
      }
    });
  }
  for (std::thread& thread : threads) {
    thread.join();
  }

  EXPECT_THAT(results, Each(IsOk()));
}

TEST(CallbackReaderTest, ConcurrentTryCloneAndTryCloneWithReaderAreThreadSafe) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(
          std::make_unique<ImmutableReader>(*data));
  ASSERT_THAT(archive, IsOk());
  constexpr int kNumThreads = 4;
  constexpr int kRoundsPerThread = 10;
  absl::Notification start;
  // One for each reader that a thread makes a clone with. They outlive the
  // threads, and so every reader that may record into them.
  std::vector<ReaderUse> reader_uses(kNumThreads * kRoundsPerThread);

  std::vector<absl::Status> results(kNumThreads);
  std::vector<std::thread> threads;
  threads.reserve(kNumThreads);
  for (int i = 0; i < kNumThreads; ++i) {
    const bool replace_reader = (i % 2) == 1;
    const absl::Span<ReaderUse> uses =
        absl::MakeSpan(reader_uses)
            .subspan(i * kRoundsPerThread, kRoundsPerThread);
    threads.emplace_back([&archive, &data, replace_reader, uses, &start,
                          &result = results[i]] {
      start.WaitForNotification();
      for (int round = 0; round < kRoundsPerThread && result.ok(); ++round) {
        ReaderUse& use = uses[round];
        absl::StatusOr<security::zip::ZipArchive> clone =
            replace_reader ? archive->TryCloneWithReader(
                                 std::make_unique<ImmutableReader>(*data, &use))
                           : archive->TryClone();
        if (!clone.ok()) {
          result = std::move(clone).status();
          return;
        }
        result = VerifyArchiveContents(*clone);
        // Only this thread uses `clone`. Had a clone made on another
        // thread at the same time adopted the reader meant for this one,
        // this one would not have read through it, or the other one would
        // have.
        if (result.ok() && replace_reader) {
          absl::MutexLock lock(use.mutex);
          if (use.read_calls == 0 || use.read_on_another_thread) {
            result = absl::InternalError(
                "A clone did not read through the reader it was made with");
          }
        }
      }
    });
  }
  start.Notify();
  for (std::thread& thread : threads) {
    thread.join();
  }

  EXPECT_THAT(results, Each(IsOk()));
}

// A reader whose Size() fails with `failure`, and whose destructor signals
// `destroying` and then waits for `resume`. A failed open destroys its reader
// before it returns, so this holds a thread between its reader failing and the
// open reporting that failure.
class ReaderPausingInDestructor : public security::zip::RandomAccessReader {
 public:
  ReaderPausingInDestructor(absl::Status failure,
                            absl::Notification* destroying,
                            absl::Notification* resume)
      : failure_(std::move(failure)),
        destroying_(destroying),
        resume_(resume) {}

  ~ReaderPausingInDestructor() override {
    destroying_->Notify();
    resume_->WaitForNotification();
  }

  absl::StatusOr<uint64_t> Size() override { return failure_; }

  absl::StatusOr<size_t> ReadAt(uint64_t /*offset*/,
                                absl::Span<char> /*buffer*/) override {
    return failure_;
  }

 private:
  const absl::Status failure_;
  absl::Notification* const destroying_;
  absl::Notification* const resume_;
};

TEST(CallbackReaderTest, ReaderFailureIsNotOverwrittenFromAnotherThread) {
  constexpr absl::string_view kFirstFailureMessage = "first reader failed";
  absl::Notification first_reader_failed;
  absl::Notification second_open_done;
  absl::Status first_status;
  // The first thread's open fails in its reader, whose destructor then holds
  // that thread after the failure was recorded and before the open reports it.
  std::thread first_thread([&] {
    first_status = security::zip::ZipArchive::FromReader(
                       std::make_unique<ReaderPausingInDestructor>(
                           absl::UnavailableError(kFirstFailureMessage),
                           &first_reader_failed, &second_open_done))
                       .status();
  });
  first_reader_failed.WaitForNotification();

  // Meanwhile a whole open fails in another reader on this thread.
  StringReaderState state;
  absl::StatusOr<security::zip::ZipArchive> second_archive =
      security::zip::ZipArchive::FromReader(
          MakeReader("", &state, {.fail_size = true}));
  second_open_done.Notify();
  first_thread.join();

  // The status travels from the reader back to the caller through a per-thread
  // slot, so each thread gets back the failure of its own reader.
  EXPECT_THAT(second_archive,
              StatusIs(absl::StatusCode::kUnavailable, kSizeFailureMessage));
  EXPECT_THAT(first_status,
              StatusIs(absl::StatusCode::kUnavailable, kFirstFailureMessage));
}

TEST(CallbackReaderTest, CloningIsRefusedWhileAnEntryIsOpen) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  // An open entry borrows its archive handle, so that handle must not be cloned
  // until the entry is gone. Checked through the facade first and then on
  // CallbackZipArchive directly.
  {
    StringReaderState state;
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
    ASSERT_THAT(archive, IsOk());
    StringReaderState refused_state;
    {
      absl::StatusOr<security::zip::ZipFile> entry = archive->GetFileByIndex(0);
      ASSERT_THAT(entry, IsOk());
      EXPECT_THAT(archive->TryClone(),
                  StatusIs(absl::StatusCode::kFailedPrecondition,
                           HasSubstr("still open")));
      EXPECT_THAT(
          archive->TryCloneWithReader(MakeReader(*data, &refused_state)),
          StatusIs(absl::StatusCode::kFailedPrecondition,
                   HasSubstr("still open")));
      // The refused reader is never asked for anything, and the archive took
      // ownership of it all the same.
      EXPECT_EQ(refused_state.size_calls, 0);
      EXPECT_TRUE(refused_state.destroyed);
      // The open entry still reads correctly.
      absl::StatusOr<security::zip::RustVecU8Wrapper> entry_data =
          entry->GetFileData();
      ASSERT_THAT(entry_data, IsOk());
      absl::StatusOr<std::string> expected = ReadTestFile(kTestfileNames[0]);
      ASSERT_THAT(expected, IsOk());
      EXPECT_EQ(entry_data->AsStringView(), *expected);
    }
    // Once the entry is gone, both ways of cloning work again.
    absl::StatusOr<security::zip::ZipArchive> clone = archive->TryClone();
    ASSERT_THAT(clone, IsOk());
    EXPECT_THAT(VerifyArchiveContents(*clone), IsOk());
    StringReaderState accepted_state;
    absl::StatusOr<security::zip::ZipArchive> replaced_clone =
        archive->TryCloneWithReader(MakeReader(*data, &accepted_state));
    ASSERT_THAT(replaced_clone, IsOk());
    EXPECT_THAT(VerifyArchiveContents(*replaced_clone), IsOk());
  }
  {
    StringReaderState state;
    absl::StatusOr<security::zip::CallbackZipArchive> archive =
        security::zip::CallbackZipArchive::NewFromReader(
            MakeReader(*data, &state));
    ASSERT_THAT(archive, IsOk());
    StringReaderState refused_state;
    {
      absl::StatusOr<security::zip::ZipFile> entry =
          archive->GetFileByIndexRaw(0);
      ASSERT_THAT(entry, IsOk());
      EXPECT_THAT(archive->TryClone(),
                  StatusIs(absl::StatusCode::kFailedPrecondition,
                           HasSubstr("still open")));
      EXPECT_THAT(
          archive->TryCloneWithReader(MakeReader(*data, &refused_state)),
          StatusIs(absl::StatusCode::kFailedPrecondition,
                   HasSubstr("still open")));
      EXPECT_EQ(refused_state.size_calls, 0);
      EXPECT_TRUE(refused_state.destroyed);
    }
    EXPECT_THAT(archive->TryClone(), IsOk());
    StringReaderState accepted_state;
    EXPECT_THAT(archive->TryCloneWithReader(MakeReader(*data, &accepted_state)),
                IsOk());
  }
}

TEST(CallbackReaderTest, CloningWithAFreshReaderReusesTheParsedDirectory) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState first_state;
  StringReaderState second_state;
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromReader(MakeReader(*data, &first_state));
    ASSERT_THAT(archive, IsOk());
    const uint64_t bytes_to_open = first_state.bytes_read;

    absl::StatusOr<security::zip::ZipArchive> clone =
        archive->TryCloneWithReader(MakeReader(*data, &second_state));
    ASSERT_THAT(clone, IsOk());
    // The clone reads its own size but not the central directory again, and it
    // leaves the original's reader alone.
    EXPECT_EQ(first_state.bytes_read, bytes_to_open);
    EXPECT_EQ(second_state.bytes_read, 0);

    EXPECT_THAT(VerifyArchiveContents(*clone), IsOk());
    // Reading through the clone goes to the clone's own reader.
    EXPECT_GT(second_state.bytes_read, 0);
    EXPECT_EQ(first_state.bytes_read, bytes_to_open);
    EXPECT_FALSE(second_state.destroyed);
  }
  EXPECT_TRUE(first_state.destroyed);
  EXPECT_TRUE(second_state.destroyed);
}

TEST(CallbackReaderTest, CloningWithAReaderOfADifferentLengthIsRejected) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());

  // The clone reuses this archive's central directory, so a reader that does
  // not serve the same bytes would yield garbled entries. Whether it does
  // cannot be checked in full, but a different length is a sure sign, and the
  // archive takes ownership of the rejected reader all the same.
  StringReaderState longer_state;
  EXPECT_THAT(archive->TryCloneWithReader(
                  MakeReader(absl::StrCat(*data, "x"), &longer_state)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_TRUE(longer_state.destroyed);
  // The original is unaffected.
  EXPECT_THAT(VerifyArchiveContents(*archive), IsOk());
}

TEST(CallbackReaderTest, CloningWithAFailingReaderKeepsTheReadersOwnStatus) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());

  // Cloning asks the new reader for its size, and as everywhere else a failure
  // there must come back as the reader's own status, not a generic one.
  StringReaderState failing_state;
  EXPECT_THAT(archive->TryCloneWithReader(
                  MakeReader(*data, &failing_state, {.fail_size = true})),
              StatusIs(absl::StatusCode::kUnavailable, kSizeFailureMessage));
  EXPECT_TRUE(failing_state.destroyed);
}

TEST(CallbackReaderTest, CloningWithANullReaderIsRejected) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(archive->TryCloneWithReader(nullptr),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(CallbackReaderTest, CloningWithAReaderIsUnsupportedForOtherBackends) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(*data);
  ASSERT_THAT(archive, IsOk());
  StringReaderState state;
  EXPECT_THAT(archive->TryCloneWithReader(MakeReader(*data, &state)),
              StatusIs(absl::StatusCode::kUnimplemented));
}

TEST(CallbackReaderTest, EntriesCanBeCopiedIntoAWriter) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer(/*data=*/"",
                                           /*append=*/false);
  ASSERT_THAT(writer, IsOk());

  security::zip::ZipWriterFileOptions options;
  for (size_t i = 0; i < kTestfileNames.size(); ++i) {
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(i);
    ASSERT_THAT(file, IsOk());
    ASSERT_THAT(writer->StartFile(kTestfileNames[i], options), IsOk());
    // Copies the entry's bytes through the reader without the caller ever
    // holding them.
    ASSERT_THAT(writer->WriteZipFileContent(*file), IsOk());
  }
  absl::StatusOr<security::zip::RustVecU8Wrapper> written = writer->Finish();
  ASSERT_THAT(written, IsOk());

  absl::StatusOr<security::zip::ZipArchive> copy =
      security::zip::ZipArchive::FromBuffer(written->AsStringView());
  ASSERT_THAT(copy, IsOk());
  EXPECT_THAT(VerifyArchiveContents(*copy), IsOk());
}

TEST(CallbackReaderTest, ReadFailureWhileCopyingIntoAWriterIsReported) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  // Each writer flavour copies an entry through its own hand-off, so each is
  // tried: start an entry in a fresh writer and copy `file` into it.
  struct Writer {
    absl::string_view name;
    absl::Status (*copy)(security::zip::ZipFile& file);
  };
  const Writer kWriters[] = {
      {"ZipWriter::FromBuffer",
       [](security::zip::ZipFile& file) -> absl::Status {
         ABSL_ASSIGN_OR_RETURN(
             security::zip::ZipWriter writer,
             security::zip::ZipWriter::FromBuffer(/*data=*/"",
                                                  /*append=*/false));
         ABSL_RETURN_IF_ERROR(
             writer.StartFile("copy", security::zip::ZipWriterFileOptions()));
         return writer.WriteZipFileContent(file);
       }},
      {"ZipWriter::FromFile",
       [](security::zip::ZipFile& file) -> absl::Status {
         ABSL_ASSIGN_OR_RETURN(std::string path,
                               GetTempFilePathWithRandomName());
         ABSL_ASSIGN_OR_RETURN(
             security::zip::ZipWriter writer,
             security::zip::ZipWriter::FromFile(path, /*append=*/false));
         ABSL_RETURN_IF_ERROR(
             writer.StartFile("copy", security::zip::ZipWriterFileOptions()));
         return writer.WriteZipFileContent(file);
       }},
      {"ZipStreamWriter::FromBuffer",
       [](security::zip::ZipFile& file) -> absl::Status {
         ABSL_ASSIGN_OR_RETURN(security::zip::ZipStreamWriter writer,
                               security::zip::ZipStreamWriter::FromBuffer());
         ABSL_RETURN_IF_ERROR(
             writer.StartFile("copy", security::zip::ZipWriterFileOptions()));
         return writer.WriteZipFileContent(file);
       }},
      {"ZipStreamWriter::FromFile",
       [](security::zip::ZipFile& file) -> absl::Status {
         ABSL_ASSIGN_OR_RETURN(std::string path,
                               GetTempFilePathWithRandomName());
         ABSL_ASSIGN_OR_RETURN(security::zip::ZipStreamWriter writer,
                               security::zip::ZipStreamWriter::FromFile(path));
         ABSL_RETURN_IF_ERROR(
             writer.StartFile("copy", security::zip::ZipWriterFileOptions()));
         return writer.WriteZipFileContent(file);
       }},
  };
  for (const Writer& writer : kWriters) {
    SCOPED_TRACE(writer.name);
    StringReaderState state;
    std::unique_ptr<StringReader> reader = MakeReader(*data, &state);
    StringReader* unowned_reader = reader.get();
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromReader(std::move(reader));
    ASSERT_THAT(archive, IsOk());
    // Opening the entry reads its local header; the bytes themselves are only
    // pulled through the reader by the writer.
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    unowned_reader->StartFailing();
    EXPECT_THAT(writer.copy(*file),
                StatusIs(absl::StatusCode::kPermissionDenied,
                         HasSubstr(kReadFailureMessage)));
  }
}

TEST(CallbackReaderTest, EntryOffsetsAreReported) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());
  // A caller that only wants a stored entry can read this range straight from
  // its own reader instead of going through the archive.
  EXPECT_THAT(VerifyArchiveEntryOffsetsDelimitRawBytes(*archive, *data),
              IsOk());
}

TEST(CallbackReaderTest, SizeExceedingInt64MaxReturnsOutOfRange) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  constexpr uint64_t kFirstOverflow =
      static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1;

  for (const uint64_t bad_size :
       {kFirstOverflow, std::numeric_limits<uint64_t>::max()}) {
    SCOPED_TRACE(bad_size);
    StringReaderState open_state;
    EXPECT_THAT(security::zip::ZipArchive::FromReader(MakeReader(
                    *data, &open_state, {.reported_size = bad_size})),
                StatusIs(absl::StatusCode::kOutOfRange));
    EXPECT_TRUE(open_state.destroyed);

    StringReaderState valid_state;
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromReader(MakeReader(*data, &valid_state));
    ASSERT_THAT(archive, IsOk());
    StringReaderState clone_state;
    EXPECT_THAT(archive->TryCloneWithReader(MakeReader(
                    *data, &clone_state, {.reported_size = bad_size})),
                StatusIs(absl::StatusCode::kOutOfRange));
    EXPECT_TRUE(clone_state.destroyed);
  }
}

TEST(CallbackReaderTest, SizeOfExactlyInt64MaxIsNotOutOfRange) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  constexpr uint64_t kLargestSize =
      static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
  StringReaderState state;
  // The largest size that fits is accepted as a size, so the open goes on to
  // read. It still fails, because the reader has no bytes that far out, but as
  // an invalid archive rather than as a size that is out of range.
  EXPECT_THAT(security::zip::ZipArchive::FromReader(
                  MakeReader(*data, &state, {.reported_size = kLargestSize})),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_GT(state.read_calls, 0);
  EXPECT_TRUE(state.destroyed);
}

TEST(CallbackReaderTest, PrematureZeroByteReadReportsTruncatedArchiveOrEntry) {
  absl::StatusOr<std::string> data =
      MakeStoredArchive(/*num_entries=*/1, /*entry_size=*/16);
  ASSERT_THAT(data, IsOk());

  // Premature 0-byte ReadAt while opening fails and releases the reader. The
  // open itself reports that the input ended early, as kInvalidArgument like
  // any other input that is not a valid archive, rather than leaving it to
  // zip-rs to make something of the bytes it did get.
  {
    StringReaderState state;
    EXPECT_THAT(security::zip::ZipArchive::FromReader(
                    MakeReader(*data, &state, {.truncate_reads_at = 4})),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("returned no bytes")));
    EXPECT_TRUE(state.destroyed);
  }

  // Premature 0-byte ReadAt while reading the entry's local file header reports
  // InvalidArchive (kInvalidArgument), not kOutOfRange.
  {
    StringReaderState state;
    std::unique_ptr<StringReader> reader = MakeReader(*data, &state);
    StringReader* unowned_reader = reader.get();
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromReader(std::move(reader));
    ASSERT_THAT(archive, IsOk());
    unowned_reader->TruncateReadsAt(4);
    EXPECT_THAT(archive->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("Unexpected end")));
    EXPECT_THAT(archive->GetFileByIndexRaw(0),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("Unexpected end")));
  }

  // Premature 0-byte ReadAt partway through an opened entry's payload reports
  // truncation (kInternal) across all entry read/skip APIs. That holds for an
  // entry opened raw as well, which has no checksum that the missing bytes
  // would fail.
  struct EntryReadOp {
    absl::string_view name;
    absl::Status (*run)(security::zip::ZipFile& file);
  };
  const EntryReadOp kOps[] = {
      {"GetFileData",
       [](security::zip::ZipFile& file) {
         return file.GetFileData().status();
       }},
      {"GetFileData(max_size)",
       [](security::zip::ZipFile& file) {
         return file.GetFileData(/*max_size=*/1024).status();
       }},
      {"ReadBytes",
       [](security::zip::ZipFile& file) {
         ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper first,
                               file.ReadBytes(16));
         ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper second,
                               file.ReadBytes(16));
         return absl::OkStatus();
       }},
      {"ReadInto",
       [](security::zip::ZipFile& file) {
         char buf[16];
         return file.ReadInto(absl::MakeSpan(buf)).status();
       }},
      {"Skip",
       [](security::zip::ZipFile& file) { return file.Skip(16).status(); }},
  };
  for (const bool raw : {false, true}) {
    for (const EntryReadOp& op : kOps) {
      SCOPED_TRACE(absl::StrCat(op.name, raw ? " on a raw entry" : ""));
      StringReaderState state;
      std::unique_ptr<StringReader> reader = MakeReader(*data, &state);
      StringReader* unowned_reader = reader.get();
      absl::StatusOr<security::zip::ZipArchive> archive =
          security::zip::ZipArchive::FromReader(std::move(reader));
      ASSERT_THAT(archive, IsOk());
      absl::StatusOr<security::zip::ZipFile> file =
          raw ? archive->GetFileByIndexRaw(0) : archive->GetFileByIndex(0);
      ASSERT_THAT(file, IsOk());
      const absl::StatusOr<uint64_t> data_start = file->GetDataStart();
      ASSERT_THAT(data_start, IsOk());
      unowned_reader->TruncateReadsAt(*data_start + 4);
      EXPECT_THAT(op.run(*file), StatusIs(absl::StatusCode::kInternal));
    }
  }
}

TEST(CallbackReaderTest,
     GetFileByIndexDistinguishesArchiveErrorsFromOutOfRange) {
  const absl::StatusOr<std::string> base_data =
      MakeStoredArchive(/*num_entries=*/1, /*entry_size=*/16);
  ASSERT_THAT(base_data, IsOk());

  // Out-of-bounds index maps to kOutOfRange.
  {
    StringReaderState state;
    absl::StatusOr<security::zip::CallbackZipArchive> archive =
        security::zip::CallbackZipArchive::NewFromReader(
            MakeReader(*base_data, &state));
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetFileByIndex(1),
                StatusIs(absl::StatusCode::kOutOfRange));
    EXPECT_THAT(archive->GetFileByIndexRaw(1),
                StatusIs(absl::StatusCode::kOutOfRange));
  }

  // Corrupt local file header signature (at offset 0, untouched while opening
  // from the central directory) maps to kInvalidArgument, not kOutOfRange.
  {
    std::string corrupt_local = *base_data;
    corrupt_local[0] = 'X';
    StringReaderState state;
    absl::StatusOr<security::zip::CallbackZipArchive> archive =
        security::zip::CallbackZipArchive::NewFromReader(
            MakeReader(corrupt_local, &state));
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kInvalidArgument));
    EXPECT_THAT(archive->GetFileByIndexRaw(0),
                StatusIs(absl::StatusCode::kInvalidArgument));
  }

  // Encrypted entry (general purpose bit 0 in local + central headers) maps to
  // kFailedPrecondition (UnsupportedArchive), not kOutOfRange.
  {
    std::string encrypted = *base_data;
    constexpr absl::string_view kCentralHeaderSignature("PK\x01\x02", 4);
    constexpr size_t kLocalFlagsOffset = 6;
    constexpr size_t kCentralFlagsOffset = 8;
    const size_t central_header = encrypted.find(kCentralHeaderSignature);
    ASSERT_NE(central_header, std::string::npos);
    encrypted[kLocalFlagsOffset] |= 1;
    encrypted[central_header + kCentralFlagsOffset] |= 1;

    StringReaderState state;
    absl::StatusOr<security::zip::CallbackZipArchive> archive =
        security::zip::CallbackZipArchive::NewFromReader(
            MakeReader(encrypted, &state));
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  }
}

TEST(CallbackReaderTest, DirectCallbackZipArchiveApi) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState first_state;
  StringReaderState replacement_state;
  {
    absl::StatusOr<security::zip::CallbackZipArchive> archive =
        security::zip::CallbackZipArchive::NewFromReader(
            MakeReader(*data, &first_state));
    ASSERT_THAT(archive, IsOk());
    EXPECT_FALSE(archive->IsNone());
    EXPECT_THAT(archive->GetLength(), IsOkAndHolds(kTestfileNames.size()));
    EXPECT_THAT(archive->GetComment(), IsOkAndHolds(IsEmpty()));

    absl::StatusOr<security::zip::ZipEntryMetadata> metadata0 =
        archive->GetEntryMetadata(0);
    ASSERT_THAT(metadata0, IsOk());
    EXPECT_THAT(metadata0->GetFileName(), IsOkAndHolds(kTestfileNames[0]));

    // Exercise TryClone() and interleaved reading on CallbackZipArchive: the
    // clone is an independent handle, so its entry may be open alongside one
    // of `archive`'s.
    absl::StatusOr<security::zip::CallbackZipArchive> clone =
        archive->TryClone();
    ASSERT_THAT(clone, IsOk());
    EXPECT_FALSE(clone->IsNone());
    absl::StatusOr<std::string> expected0 = ReadTestFile(kTestfileNames[0]);
    ASSERT_THAT(expected0, IsOk());
    absl::StatusOr<std::string> expected1 = ReadTestFile(kTestfileNames[1]);
    ASSERT_THAT(expected1, IsOk());
    {
      absl::StatusOr<security::zip::ZipFile> entry0 =
          archive->GetFileByIndex(0);
      ASSERT_THAT(entry0, IsOk());
      absl::StatusOr<security::zip::ZipFile> entry1 = clone->GetFileByIndex(1);
      ASSERT_THAT(entry1, IsOk());
      absl::StatusOr<security::zip::RustVecU8Wrapper> entry1_bytes =
          entry1->GetFileData();
      ASSERT_THAT(entry1_bytes, IsOk());
      absl::StatusOr<security::zip::RustVecU8Wrapper> entry0_bytes =
          entry0->GetFileData();
      ASSERT_THAT(entry0_bytes, IsOk());
      EXPECT_EQ(entry0_bytes->AsStringView(), *expected0);
      EXPECT_EQ(entry1_bytes->AsStringView(), *expected1);
    }

    // Exercise GetFileByIndexRaw() directly on CallbackZipArchive (after the
    // entry above has been released: one entry per handle at a time). Scoped,
    // because the archive cannot be cloned below while this entry is open.
    {
      absl::StatusOr<security::zip::ZipFile> raw0 =
          archive->GetFileByIndexRaw(0);
      ASSERT_THAT(raw0, IsOk());
      absl::StatusOr<security::zip::RustVecU8Wrapper> raw0_bytes =
          raw0->GetFileData();
      ASSERT_THAT(raw0_bytes, IsOk());
      EXPECT_THAT(raw0->GetCompressedSize(), IsOkAndHolds(raw0_bytes->size()));
    }

    // Exercise TryCloneWithReader() directly on CallbackZipArchive.
    const uint64_t first_bytes_before = first_state.bytes_read;
    absl::StatusOr<security::zip::CallbackZipArchive> replacement_clone =
        archive->TryCloneWithReader(MakeReader(*data, &replacement_state));
    ASSERT_THAT(replacement_clone, IsOk());
    EXPECT_FALSE(replacement_clone->IsNone());
    EXPECT_EQ(replacement_state.bytes_read, 0);
    absl::StatusOr<security::zip::ZipFile> replacement_entry0 =
        replacement_clone->GetFileByIndex(0);
    ASSERT_THAT(replacement_entry0, IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> replacement_bytes0 =
        replacement_entry0->GetFileData();
    ASSERT_THAT(replacement_bytes0, IsOk());
    EXPECT_EQ(replacement_bytes0->AsStringView(), *expected0);
    EXPECT_GT(replacement_state.bytes_read, 0);
    EXPECT_EQ(first_state.bytes_read, first_bytes_before);
  }
  EXPECT_TRUE(first_state.destroyed);
  EXPECT_TRUE(replacement_state.destroyed);
}

TEST(CallbackReaderTest, CallbackZipFileExtraDataAndArchiveComment) {
  // The test archive's entries carry a Unix extra field; the reader backend
  // must hand it out exactly as the buffer backend does.
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> buffered =
      security::zip::ZipArchive::FromBuffer(*data);
  ASSERT_THAT(buffered, IsOk());
  StringReaderState state;
  absl::StatusOr<security::zip::CallbackZipArchive> archive =
      security::zip::CallbackZipArchive::NewFromReader(
          MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<uintptr_t> num_files = archive->GetLength();
  ASSERT_THAT(num_files, IsOk());
  ASSERT_GT(*num_files, 0);
  for (uintptr_t i = 0; i < *num_files; ++i) {
    SCOPED_TRACE(i);
    absl::StatusOr<security::zip::ZipFile> expected =
        buffered->GetFileByIndex(i);
    ASSERT_THAT(expected, IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> expected_extra =
        expected->GetExtraData();
    ASSERT_THAT(expected_extra, IsOk());
    ASSERT_FALSE(expected_extra->empty());
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(i);
    ASSERT_THAT(file, IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> extra =
        file->GetExtraData();
    ASSERT_THAT(extra, IsOk());
    EXPECT_EQ(extra->AsStringView(), expected_extra->AsStringView());
  }

  // An archive comment comes back verbatim through the reader backend.
  constexpr absl::string_view kComment = "read through a RandomAccessReader";
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  ASSERT_THAT(writer->StartFile("entry", security::zip::ZipWriterFileOptions()),
              IsOk());
  ASSERT_THAT(writer->WriteData("payload"), IsOk());
  ASSERT_THAT(writer->SetComment(kComment), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> commented = writer->Finish();
  ASSERT_THAT(commented, IsOk());
  StringReaderState commented_state;
  absl::StatusOr<security::zip::CallbackZipArchive> commented_archive =
      security::zip::CallbackZipArchive::NewFromReader(
          MakeReader(std::string(commented->AsStringView()), &commented_state));
  ASSERT_THAT(commented_archive, IsOk());
  EXPECT_THAT(commented_archive->GetComment(), IsOkAndHolds(kComment));
}

TEST(CallbackReaderTest,
     TryCloneWithReaderOnAFileArchiveIsUnimplementedWithoutTouchingTheReader) {
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(GetTestFilePath(kTestZipFile));
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  EXPECT_THAT(archive->TryCloneWithReader(MakeReader(*data, &state)),
              StatusIs(absl::StatusCode::kUnimplemented));
  // The reader is rejected before anything is asked of it, and the archive
  // took ownership of it all the same.
  EXPECT_EQ(state.size_calls, 0);
  EXPECT_EQ(state.read_calls, 0);
  EXPECT_TRUE(state.destroyed);
}

TEST(EntryMetadataTest, ListingAnArchiveReadsNothingBeyondOpeningIt) {
  // This is the property the metadata accessor exists for. Opening entries to
  // list them reads each one's local file header, which over a network is a
  // round trip per entry.
  constexpr int kNumEntries = 16;
  constexpr size_t kEntrySize = 256 * 1024;
  absl::StatusOr<std::string> data = MakeStoredArchive(kNumEntries, kEntrySize);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());
  const uint64_t bytes_to_open = state.bytes_read;

  for (int i = 0; i < kNumEntries; ++i) {
    absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
        archive->GetEntryMetadata(i);
    ASSERT_THAT(metadata, IsOk());
    EXPECT_THAT(metadata->GetFileName(),
                IsOkAndHolds(absl::StrCat("entry", i)));
    EXPECT_THAT(metadata->GetUncompressedSize(), IsOkAndHolds(kEntrySize));
  }
  EXPECT_EQ(state.bytes_read, bytes_to_open)
      << "listing " << kNumEntries << " entries read "
      << state.bytes_read - bytes_to_open << " bytes";
}

// Appends `value` to `out` as a little-endian integer of `width` bytes.
void AppendLittleEndian(uint64_t value, int width, std::string& out) {
  for (int i = 0; i < width; ++i) {
    out.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
  }
}

// A 22-byte end-of-central-directory record claiming one entry whose central
// directory starts at `cd_offset`, for grafting onto test archives.
std::string FakeEocd(uint64_t cd_offset) {
  std::string eocd("PK\x05\x06");
  AppendLittleEndian(0, 2, eocd);          // this disk
  AppendLittleEndian(0, 2, eocd);          // disk with the central directory
  AppendLittleEndian(1, 2, eocd);          // entries on this disk
  AppendLittleEndian(1, 2, eocd);          // entries in total
  AppendLittleEndian(46, 4, eocd);         // central directory size
  AppendLittleEndian(cd_offset, 4, eocd);  // central directory offset
  AppendLittleEndian(0, 2, eocd);          // comment length
  return eocd;
}

TEST(CallbackReaderTest, ReadFailureWhileOpeningACorruptArchiveIsReported) {
  // zip-rs swallows some failed reads and carries on. While locating the
  // central directory with ArchiveOffset::Known(0), which is what FromReader
  // uses, it probes each end-of-central-directory candidate found scanning
  // backwards by seeking to the candidate's central directory offset and
  // reading the four signature bytes there; an error on that read is treated
  // like a missing signature and the next candidate is tried. On an archive
  // this small the backward scan holds the whole archive in one in-memory
  // window, so once the probe fails no further callback runs before zip-rs
  // gives up and calls the archive invalid.
  //
  // Layout, so that the swallowed failure is the *last* callback of the open:
  // the real EOCD at the end is tried first and fails on a corrupted central
  // directory signature (its probe read succeeds); a fake EOCD grafted in just
  // before it is tried next and points its central directory at kProbeOffset,
  // where the reader fails. The archive is corrupt, but that is not something
  // zip-rs can tell of an archive it failed to read, so the reader's status
  // is what must be reported.
  absl::StatusOr<std::string> data =
      MakeStoredArchive(/*num_entries=*/1, /*entry_size=*/16);
  ASSERT_THAT(data, IsOk());
  const size_t cdfh_pos = data->find(absl::string_view("PK\x01\x02", 4));
  ASSERT_NE(cdfh_pos, std::string::npos);
  (*data)[cdfh_pos + 3] = '\x03';

  constexpr uint64_t kProbeOffset = 7;
  const size_t real_eocd_pos = data->rfind(absl::string_view("PK\x05\x06", 4));
  ASSERT_NE(real_eocd_pos, std::string::npos);
  ASSERT_LT(kProbeOffset + 4, real_eocd_pos);
  data->insert(real_eocd_pos, FakeEocd(kProbeOffset));
  ASSERT_LT(data->size(), 1024) << "must fit one backward-scan window";

  StringReaderState state;
  EXPECT_THAT(
      security::zip::ZipArchive::FromReader(
          MakeReader(*data, &state, {.fail_read_at_offset = kProbeOffset})),
      StatusIs(absl::StatusCode::kPermissionDenied, kReadFailureMessage));
  // The probe is the only read that starts at kProbeOffset: the backward scan
  // for EOCD candidates reads whole windows (from offset 0 on an archive this
  // small) and each candidate's record is read from its own offset.
  EXPECT_EQ(state.reads_failed_at_offset, 1);
  EXPECT_EQ(state.reads_after_bad_read, 0);
  EXPECT_TRUE(state.destroyed);

  // The mirror image, with the fake EOCD appended after the real one so that
  // it is tried first, must agree. Here zip-rs has the real EOCD left to try
  // once the probe has failed, which takes reading its record and probing its
  // central directory; the reader that just failed must not be asked for
  // either.
  absl::StatusOr<std::string> appended = MakeStoredArchive(
      /*num_entries=*/1,
      /*entry_size=*/16);
  ASSERT_THAT(appended, IsOk());
  const size_t appended_cdfh_pos =
      appended->find(absl::string_view("PK\x01\x02", 4));
  ASSERT_NE(appended_cdfh_pos, std::string::npos);
  (*appended)[appended_cdfh_pos + 3] = '\x03';
  absl::StrAppend(&*appended, FakeEocd(kProbeOffset));
  StringReaderState appended_state;
  EXPECT_THAT(
      security::zip::ZipArchive::FromReader(MakeReader(
          *appended, &appended_state, {.fail_read_at_offset = kProbeOffset})),
      StatusIs(absl::StatusCode::kPermissionDenied, kReadFailureMessage));
  EXPECT_EQ(appended_state.reads_failed_at_offset, 1);
  EXPECT_EQ(appended_state.reads_after_bad_read, 0);
}

// A failed read that zip-rs swallows must not make a valid archive look corrupt
// either. The probe of the central directory signature is such a read. Below
// 1 KiB the backward scan for the end-of-central-directory record holds the
// whole archive, so zip-rs has nothing left to read once the probe has failed;
// above that it would go on scanning, which the reader that just failed must
// not be asked for.
TEST(CallbackReaderTest,
     ReadFailureAtTheCentralDirectoryOfAValidArchiveIsReported) {
  for (const size_t entry_size : {size_t{16}, size_t{4096}}) {
    SCOPED_TRACE(absl::StrCat("entry_size ", entry_size));
    absl::StatusOr<std::string> data =
        MakeStoredArchive(/*num_entries=*/1, entry_size);
    ASSERT_THAT(data, IsOk());
    const size_t cdfh_pos = data->find(absl::string_view("PK\x01\x02", 4));
    ASSERT_NE(cdfh_pos, std::string::npos);

    StringReaderState state;
    EXPECT_THAT(
        security::zip::ZipArchive::FromReader(
            MakeReader(*data, &state, {.fail_read_at_offset = cdfh_pos})),
        StatusIs(absl::StatusCode::kPermissionDenied, kReadFailureMessage));
    EXPECT_EQ(state.reads_failed_at_offset, 1);
    EXPECT_EQ(state.reads_after_bad_read, 0);
    EXPECT_TRUE(state.destroyed);
  }
}

// One more entry than a 32-bit end-of-central-directory record can count.
constexpr int kNumEntriesNeedingZip64 = 65536;

// An archive that needs ZIP64 only to count its entries, and where its ZIP64
// end-of-central-directory locator is.
struct Zip64ByCountArchive {
  std::string data;
  size_t locator_pos = 0;
};

absl::StatusOr<Zip64ByCountArchive> MakeZip64ByCountArchive() {
  constexpr size_t kZip64LocatorSize = 20;
  Zip64ByCountArchive archive;
  ABSL_ASSIGN_OR_RETURN(archive.data, MakeStoredArchive(kNumEntriesNeedingZip64,
                                                        /*entry_size=*/0));
  const size_t eocd_pos =
      archive.data.rfind(absl::string_view("PK\x05\x06", 4));
  if (eocd_pos == std::string::npos || eocd_pos < kZip64LocatorSize) {
    return absl::InternalError(
        "No end-of-central-directory record with room for a locator before it");
  }
  // The locator immediately precedes the end-of-central-directory record.
  archive.locator_pos = eocd_pos - kZip64LocatorSize;
  if (absl::string_view(archive.data).substr(archive.locator_pos, 4) !=
      absl::string_view("PK\x06\x07", 4)) {
    return absl::InternalError(
        "No ZIP64 locator before the end-of-central-directory record");
  }
  return archive;
}

// Nor may a swallowed failure make zip-rs open less than the whole archive.
// When the ZIP64 end-of-central-directory locator cannot be read, zip-rs falls
// back to the 32-bit record. For an archive that needs ZIP64 only to count its
// entries, that record holds the real central directory offset and a count
// capped at 65535, so the archive would open with its last entry missing, after
// zip-rs has read all of that central directory through the reader that just
// failed.
TEST(CallbackReaderTest,
     ReadFailureAtTheZip64LocatorIsReportedInsteadOfTruncatingTheArchive) {
  const absl::StatusOr<Zip64ByCountArchive> zip64 = MakeZip64ByCountArchive();
  ASSERT_THAT(zip64, IsOk());

  {
    StringReaderState state;
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromReader(MakeReader(zip64->data, &state));
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetLength(), IsOkAndHolds(kNumEntriesNeedingZip64));
  }

  StringReaderState state;
  EXPECT_THAT(
      security::zip::ZipArchive::FromReader(MakeReader(
          zip64->data, &state, {.fail_read_at_offset = zip64->locator_pos})),
      StatusIs(absl::StatusCode::kPermissionDenied, kReadFailureMessage));
  EXPECT_EQ(state.reads_failed_at_offset, 1);
  EXPECT_EQ(state.reads_after_bad_read, 0);
  EXPECT_TRUE(state.destroyed);
}

// The same goes for a locator of which the reader returns no bytes, although
// its size says that they are there: zip-rs falls back to the 32-bit record
// from that as well.
TEST(CallbackReaderTest,
     EmptyReadAtTheZip64LocatorIsReportedInsteadOfTruncatingTheArchive) {
  const absl::StatusOr<Zip64ByCountArchive> zip64 = MakeZip64ByCountArchive();
  ASSERT_THAT(zip64, IsOk());

  StringReaderState state;
  EXPECT_THAT(
      security::zip::ZipArchive::FromReader(MakeReader(
          zip64->data, &state, {.empty_read_at_offset = zip64->locator_pos})),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("returned no bytes")));
  EXPECT_EQ(state.empty_reads_at_offset, 1);
  EXPECT_EQ(state.reads_after_bad_read, 0);
  EXPECT_TRUE(state.destroyed);
}

TEST(CallbackReaderTest, UnrecoveredCallbackFailureWhileOpeningIsReported) {
  // The counterpart of the tests above: a failed read that zip-rs does not
  // carry on from (here the backward scan's own window read) comes back as the
  // reader's status as well, not as the generic bridge error.
  absl::StatusOr<std::string> data =
      MakeStoredArchive(/*num_entries=*/1, /*entry_size=*/16);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  EXPECT_THAT(
      security::zip::ZipArchive::FromReader(
          MakeReader(*data, &state, {.fail_read_at_offset = 0})),
      StatusIs(absl::StatusCode::kPermissionDenied, kReadFailureMessage));
  EXPECT_EQ(state.reads_failed_at_offset, 1);
  EXPECT_TRUE(state.destroyed);
}

TEST(ReaderStatusTest, ThroughReaderSubstitutesOnlyForCallbackFailures) {
  namespace internal = security::zip::internal;
  constexpr absl::string_view kRecorded = "the reader's own status";

  // An error the archive raised on its own keeps its code even though a
  // callback failed (and was recovered from) during the operation.
  EXPECT_THAT(
      internal::ThroughReader([&] {
        internal::SetReaderStatus(absl::PermissionDeniedError(kRecorded));
        return absl::InvalidArgumentError("corrupt archive");
      }),
      StatusIs(absl::StatusCode::kInvalidArgument, "corrupt archive"));

  // An error marked as a failed callback is replaced by what was recorded...
  EXPECT_THAT(
      internal::ThroughReader([&] {
        internal::SetReaderStatus(absl::PermissionDeniedError(kRecorded));
        return internal::MarkReaderCallbackFailure(
            absl::InternalError("callback failed"));
      }),
      StatusIs(absl::StatusCode::kPermissionDenied, kRecorded));
  // ... and the same through a StatusOr.
  EXPECT_THAT(
      internal::ThroughReader([&]() -> absl::StatusOr<int> {
        internal::SetReaderStatus(absl::PermissionDeniedError(kRecorded));
        return internal::MarkReaderCallbackFailure(
            absl::InternalError("callback failed"));
      }),
      StatusIs(absl::StatusCode::kPermissionDenied, kRecorded));

  // Marked but nothing recorded: the bridge error, with the marker removed.
  absl::Status unrecorded = internal::ThroughReader([] {
    return internal::MarkReaderCallbackFailure(
        absl::InternalError("callback failed"));
  });
  EXPECT_THAT(unrecorded,
              StatusIs(absl::StatusCode::kInternal, "callback failed"));
  EXPECT_FALSE(internal::IsReaderCallbackFailure(unrecorded));
}

// What a failed callback that recorded nothing resolves to. Getting anything
// else back means that an earlier call left a status recorded on this thread.
// This calls ResolveReaderStatus directly: ThroughReader clears the recorded
// status itself before every operation, so asking through it would hide one
// that was left behind.
absl::Status ResolveUnrecordedCallbackFailure() {
  return security::zip::internal::ResolveReaderStatus(
      security::zip::internal::MarkReaderCallbackFailure(
          absl::InternalError("callback failed")));
}

TEST(ReaderStatusTest, ThroughReaderLeavesNothingRecordedAfterSuccess) {
  namespace internal = security::zip::internal;
  constexpr absl::string_view kRecorded = "the reader's own status";

  // A callback failed, and was recovered from, during an operation that
  // succeeded. What it recorded is gone afterwards...
  EXPECT_THAT(
      internal::ThroughReader([&] {
        internal::SetReaderStatus(absl::PermissionDeniedError(kRecorded));
        return absl::OkStatus();
      }),
      IsOk());
  EXPECT_THAT(ResolveUnrecordedCallbackFailure(),
              StatusIs(absl::StatusCode::kInternal, "callback failed"));

  // ... and the same through a StatusOr.
  EXPECT_THAT(
      internal::ThroughReader([&]() -> absl::StatusOr<int> {
        internal::SetReaderStatus(absl::PermissionDeniedError(kRecorded));
        return 1;
      }),
      IsOkAndHolds(1));
  EXPECT_THAT(ResolveUnrecordedCallbackFailure(),
              StatusIs(absl::StatusCode::kInternal, "callback failed"));
}

TEST(ReaderStatusTest, ResolveReaderStatusLeavesNothingRecorded) {
  namespace internal = security::zip::internal;

  // The recorded status is gone once it has been returned...
  internal::SetReaderStatus(absl::PermissionDeniedError("first failure"));
  EXPECT_THAT(internal::ResolveReaderStatus(internal::MarkReaderCallbackFailure(
                  absl::InternalError("callback failed"))),
              StatusIs(absl::StatusCode::kPermissionDenied, "first failure"));
  EXPECT_THAT(ResolveUnrecordedCallbackFailure(),
              StatusIs(absl::StatusCode::kInternal, "callback failed"));

  // ... and also when `status` is not a callback failure and is returned as is.
  internal::SetReaderStatus(absl::PermissionDeniedError("second failure"));
  EXPECT_THAT(
      internal::ResolveReaderStatus(absl::InvalidArgumentError("corrupt")),
      StatusIs(absl::StatusCode::kInvalidArgument, "corrupt"));
  EXPECT_THAT(ResolveUnrecordedCallbackFailure(),
              StatusIs(absl::StatusCode::kInternal, "callback failed"));
}

TEST(ReaderStatusTest, ThroughReaderIgnoresAStatusRecordedBeforeIt) {
  namespace internal = security::zip::internal;
  // Left behind by something that ran on this thread outside ThroughReader.
  internal::SetReaderStatus(absl::PermissionDeniedError("stale"));

  // A callback failure that recorded nothing of its own reports the bridge
  // error, not the stale status.
  EXPECT_THAT(internal::ThroughReader([] {
                return internal::MarkReaderCallbackFailure(
                    absl::InternalError("callback failed"));
              }),
              StatusIs(absl::StatusCode::kInternal, "callback failed"));
}

// The three ways of opening a ZipArchive, so that the tests below exercise
// BufferedZipArchive, FsZipArchive, and CallbackZipArchive behind the facade.
enum class ArchiveBackend { kBuffer, kFile, kReader };

std::string ArchiveBackendName(
    const testing::TestParamInfo<ArchiveBackend>& info) {
  switch (info.param) {
    case ArchiveBackend::kBuffer:
      return "Buffer";
    case ArchiveBackend::kFile:
      return "File";
    case ArchiveBackend::kReader:
      return "Reader";
  }
  return "Unknown";
}

class EntryMetadataBackendTest : public testing::TestWithParam<ArchiveBackend> {
 protected:
  // Opens `data` through the backend under test; the file backend writes it to
  // a temporary file first.
  absl::StatusOr<security::zip::ZipArchive> OpenArchive(
      absl::string_view data) {
    switch (GetParam()) {
      case ArchiveBackend::kBuffer:
        return security::zip::ZipArchive::FromBuffer(data);
      case ArchiveBackend::kFile: {
        ABSL_ASSIGN_OR_RETURN(std::string path,
                              GetTempFilePathWithRandomName());
        ABSL_RETURN_IF_ERROR(WriteFileBytes(path, data));
        return security::zip::ZipArchive::FromFile(path);
      }
      case ArchiveBackend::kReader: {
        reader_states_.push_back(std::make_unique<StringReaderState>());
        return security::zip::ZipArchive::FromReader(
            MakeReader(std::string(data), reader_states_.back().get()));
      }
    }
    return absl::InvalidArgumentError("Unknown archive backend");
  }

 private:
  std::vector<std::unique_ptr<StringReaderState>> reader_states_;
};

TEST_P(EntryMetadataBackendTest, AgreesWithAnOpenedEntry) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive = OpenArchive(*data);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<uint64_t> num_files = archive->GetLength();
  ASSERT_THAT(num_files, IsOk());
  ASSERT_GT(*num_files, 0);

  for (uint64_t i = 0; i < *num_files; ++i) {
    // Open the entry first: unlike GetFileByIndex, GetEntryMetadata does not
    // borrow the archive and must keep working while an entry is open.
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(i);
    ASSERT_THAT(file, IsOk());
    absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
        archive->GetEntryMetadata(i);
    ASSERT_THAT(metadata, IsOk());
    const absl::StatusOr<std::string> name = metadata->GetFileName();
    ASSERT_THAT(name, IsOk());
    EXPECT_THAT(file->GetFileName(), IsOkAndHolds(*name));
    const absl::StatusOr<std::string> comment = metadata->GetComment();
    ASSERT_THAT(comment, IsOk());
    EXPECT_THAT(file->GetComment(), IsOkAndHolds(*comment));
    const absl::StatusOr<uint64_t> uncompressed_size =
        metadata->GetUncompressedSize();
    ASSERT_THAT(uncompressed_size, IsOk());
    EXPECT_THAT(file->GetUncompressedSize(), IsOkAndHolds(*uncompressed_size));
    const absl::StatusOr<uint64_t> compressed_size =
        metadata->GetCompressedSize();
    ASSERT_THAT(compressed_size, IsOk());
    EXPECT_THAT(file->GetCompressedSize(), IsOkAndHolds(*compressed_size));
    const absl::StatusOr<uint32_t> crc32 = metadata->GetCrc32();
    ASSERT_THAT(crc32, IsOk());
    EXPECT_THAT(file->GetCrc32(), IsOkAndHolds(*crc32));
    const absl::StatusOr<uint32_t> unix_mode = metadata->GetUnixMode();
    ASSERT_THAT(unix_mode, IsOk());
    EXPECT_THAT(file->GetUnixMode(), IsOkAndHolds(*unix_mode));
    const absl::StatusOr<uint64_t> header_start = metadata->GetHeaderStart();
    ASSERT_THAT(header_start, IsOk());
    EXPECT_THAT(file->GetHeaderStart(), IsOkAndHolds(*header_start));
    const absl::StatusOr<uint16_t> last_modified_date =
        metadata->GetLastModifiedDate();
    ASSERT_THAT(last_modified_date, IsOk());
    EXPECT_THAT(file->GetLastModifiedDate(), IsOkAndHolds(*last_modified_date));
    const absl::StatusOr<uint16_t> last_modified_time =
        metadata->GetLastModifiedTime();
    ASSERT_THAT(last_modified_time, IsOk());
    EXPECT_THAT(file->GetLastModifiedTime(), IsOkAndHolds(*last_modified_time));
    const absl::StatusOr<bool> is_dir = metadata->IsDir();
    ASSERT_THAT(is_dir, IsOk());
    EXPECT_THAT(file->IsDir(), IsOkAndHolds(*is_dir));
    const absl::StatusOr<bool> is_file = metadata->IsFile();
    ASSERT_THAT(is_file, IsOk());
    EXPECT_THAT(file->IsFile(), IsOkAndHolds(*is_file));
    const absl::StatusOr<security::zip::CompressionMethod> method =
        metadata->GetCompressionMethod();
    ASSERT_THAT(method, IsOk());
    EXPECT_THAT(file->GetCompressionMethod(), IsOkAndHolds(*method));
  }
}

TEST_P(EntryMetadataBackendTest, DecodesANonUtf8NameLikeAnOpenedEntry) {
  // Build an archive whose single entry is named "entry0", then rewrite the
  // name in both headers to "\x82ntry0", which is not valid UTF-8, so zip-rs
  // decodes it as CP437 (0x82 is "e" with an acute accent); the UTF-8 flag
  // (bit 11 of the general purpose flags, APPNOTE.TXT 4.4.4) is cleared too so
  // the fixture is well-formed, although zip-rs falls back to CP437 for any
  // invalid UTF-8 name regardless of the flag. Both the listed and the opened
  // view of the entry must decode it, to the same UTF-8 string.
  absl::StatusOr<std::string> data =
      MakeStoredArchive(/*num_entries=*/1, /*entry_size=*/16);
  ASSERT_THAT(data, IsOk());
  constexpr absl::string_view kName = "entry0";
  constexpr absl::string_view kLocalHeaderSignature("PK\x03\x04", 4);
  constexpr absl::string_view kCentralHeaderSignature("PK\x01\x02", 4);
  constexpr size_t kLocalFlagsOffset = 6;
  constexpr size_t kCentralFlagsOffset = 8;
  const size_t local_header = data->find(kLocalHeaderSignature);
  const size_t central_header = data->find(kCentralHeaderSignature);
  ASSERT_EQ(local_header, 0);
  ASSERT_NE(central_header, std::string::npos);
  (*data)[local_header + kLocalFlagsOffset + 1] &= ~0x08;
  (*data)[central_header + kCentralFlagsOffset + 1] &= ~0x08;
  const size_t local_name = data->find(kName, local_header);
  const size_t central_name = data->find(kName, central_header);
  ASSERT_NE(local_name, std::string::npos);
  ASSERT_NE(central_name, std::string::npos);
  (*data)[local_name] = '\x82';
  (*data)[central_name] = '\x82';

  absl::StatusOr<security::zip::ZipArchive> archive = OpenArchive(*data);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
      archive->GetEntryMetadata(0);
  ASSERT_THAT(metadata, IsOk());
  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());
  EXPECT_THAT(metadata->GetFileName(), IsOkAndHolds("\xc3\xa9ntry0"));
  EXPECT_THAT(file->GetFileName(), IsOkAndHolds("\xc3\xa9ntry0"));
}

TEST_P(EntryMetadataBackendTest, OutlivesTheArchive) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  std::optional<security::zip::ZipEntryMetadata> metadata;
  std::string expected_name;
  {
    absl::StatusOr<security::zip::ZipArchive> archive = OpenArchive(*data);
    ASSERT_THAT(archive, IsOk());
    {
      absl::StatusOr<security::zip::ZipEntryMetadata> entry_metadata =
          archive->GetEntryMetadata(0);
      ASSERT_THAT(entry_metadata, IsOk());
      metadata = std::move(*entry_metadata);
    }
    {
      absl::StatusOr<std::string> entry_name = metadata->GetFileName();
      ASSERT_THAT(entry_name, IsOk());
      expected_name = std::move(*entry_name);
    }
  }
  // Unlike a ZipFile, this borrows nothing from the archive.
  EXPECT_THAT(metadata->GetFileName(), IsOkAndHolds(expected_name));
}

TEST_P(EntryMetadataBackendTest, RejectsAnIndexPastTheEnd) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive = OpenArchive(*data);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<uint64_t> num_files = archive->GetLength();
  ASSERT_THAT(num_files, IsOk());
  EXPECT_THAT(archive->GetEntryMetadata(*num_files),
              StatusIs(absl::StatusCode::kOutOfRange));
}

// kTestZipFile only has regular files with empty comments and populated Unix
// and DOS metadata; the three tests below cover the other values each field
// can take.
TEST_P(EntryMetadataBackendTest, ReportsANonEmptyComment) {
  absl::StatusOr<security::zip::ZipArchive> archive =
      OpenArchive(kZipWithComments);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
      archive->GetEntryMetadata(0);
  ASSERT_THAT(metadata, IsOk());
  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());
  EXPECT_THAT(metadata->GetFileName(), IsOkAndHolds("file1.txt"));
  EXPECT_THAT(metadata->GetComment(), IsOkAndHolds("file comment"));
  EXPECT_THAT(file->GetComment(), IsOkAndHolds("file comment"));
  EXPECT_THAT(metadata->GetCrc32(), IsOkAndHolds(0x0d4a1185));
  EXPECT_THAT(metadata->GetLastModifiedDate(), IsOkAndHolds(22694));
  EXPECT_THAT(metadata->GetLastModifiedTime(), IsOkAndHolds(25546));
  EXPECT_THAT(metadata->GetUnixMode(), IsOkAndHolds(0100644));
}

TEST_P(EntryMetadataBackendTest, ReportsAbsentOptionalMetadataAsZero) {
  absl::StatusOr<security::zip::ZipArchive> archive =
      OpenArchive(kDosZipWithoutOptionalMetadata);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
      archive->GetEntryMetadata(0);
  ASSERT_THAT(metadata, IsOk());
  EXPECT_THAT(metadata->GetUnixMode(), IsOkAndHolds(0));
  EXPECT_THAT(metadata->GetLastModifiedDate(), IsOkAndHolds(0));
  EXPECT_THAT(metadata->GetLastModifiedTime(), IsOkAndHolds(0));
  EXPECT_THAT(metadata->GetComment(), IsOkAndHolds(IsEmpty()));
}

TEST_P(EntryMetadataBackendTest, DistinguishesDirectoriesFromFiles) {
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(writer->AddDirectory("dir/", options), IsOk());
  ASSERT_THAT(writer->StartFile("dir/f.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData("f"), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> bytes = writer->Finish();
  ASSERT_THAT(bytes, IsOk());

  absl::StatusOr<security::zip::ZipArchive> archive =
      OpenArchive(bytes->AsStringView());
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipEntryMetadata> dir =
      archive->GetEntryMetadata(0);
  ASSERT_THAT(dir, IsOk());
  EXPECT_THAT(dir->GetFileName(), IsOkAndHolds("dir/"));
  EXPECT_THAT(dir->IsDir(), IsOkAndHolds(true));
  EXPECT_THAT(dir->IsFile(), IsOkAndHolds(false));
  EXPECT_THAT(dir->GetUncompressedSize(), IsOkAndHolds(0));
  absl::StatusOr<security::zip::ZipEntryMetadata> file =
      archive->GetEntryMetadata(1);
  ASSERT_THAT(file, IsOk());
  EXPECT_THAT(file->GetFileName(), IsOkAndHolds("dir/f.txt"));
  EXPECT_THAT(file->IsDir(), IsOkAndHolds(false));
  EXPECT_THAT(file->IsFile(), IsOkAndHolds(true));
  EXPECT_THAT(file->GetUncompressedSize(), IsOkAndHolds(1));
}

TEST_P(EntryMetadataBackendTest, ReportsEncryption) {
  absl::StatusOr<std::string> data =
      MakeStoredArchive(/*num_entries=*/1, /*entry_size=*/16);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> plain = OpenArchive(*data);
  ASSERT_THAT(plain, IsOk());
  absl::StatusOr<security::zip::ZipEntryMetadata> plain_metadata =
      plain->GetEntryMetadata(0);
  ASSERT_THAT(plain_metadata, IsOk());
  EXPECT_THAT(plain_metadata->IsEncrypted(), IsOkAndHolds(false));

  // Set bit 0 of the general purpose flags (APPNOTE.TXT 4.4.4) in the entry's
  // central directory record, which is all that listing an archive reads.
  constexpr absl::string_view kCentralHeaderSignature("PK\x01\x02", 4);
  constexpr size_t kCentralHeaderFlagsOffset = 8;
  const size_t central_header = data->find(kCentralHeaderSignature);
  ASSERT_NE(central_header, std::string::npos);
  (*data)[central_header + kCentralHeaderFlagsOffset] |= 1;
  absl::StatusOr<security::zip::ZipArchive> encrypted = OpenArchive(*data);
  ASSERT_THAT(encrypted, IsOk());
  absl::StatusOr<security::zip::ZipEntryMetadata> encrypted_metadata =
      encrypted->GetEntryMetadata(0);
  ASSERT_THAT(encrypted_metadata, IsOk());
  EXPECT_THAT(encrypted_metadata->IsEncrypted(), IsOkAndHolds(true));
}

TEST_P(EntryMetadataBackendTest, ListingStaysUsableWhileAnEntryIsOpen) {
  // GetLength(), GetComment() and GetEntryMetadata() are served from the
  // archive's own copy of the central directory, so they neither fail nor
  // disturb an entry that is open on the same handle.
  absl::StatusOr<security::zip::ZipArchive> archive =
      OpenArchive(kZipWithComments);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());

  EXPECT_THAT(archive->GetLength(), IsOkAndHolds(1));
  EXPECT_THAT(archive->GetComment(), IsOkAndHolds("archive comment"));
  absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
      archive->GetEntryMetadata(0);
  ASSERT_THAT(metadata, IsOk());
  EXPECT_THAT(metadata->GetFileName(), IsOkAndHolds("file1.txt"));
  // The entry opened before those calls still reads correctly after them.
  absl::StatusOr<security::zip::RustVecU8Wrapper> contents =
      file->GetFileData();
  ASSERT_THAT(contents, IsOk());
  EXPECT_EQ(contents->AsStringView(), "hello world");
}

// Patches the entry comment of `kZipWithComments` and its language-encoding
// flag (general purpose bit 11, APPNOTE.TXT 4.4.4) in place. The comment only
// exists in the central directory record; the flag is set in both headers so
// that the fixture stays consistent.
std::string ZipWithPatchedEntryComment(absl::string_view first_bytes,
                                       bool utf8_flag) {
  std::string data(kZipWithComments);
  constexpr absl::string_view kComment = "file comment";
  constexpr size_t kLocalFlagsOffset = 6;
  constexpr size_t kCentralFlagsOffset = 8;
  const size_t central_header = data.find(absl::string_view("PK\x01\x02", 4));
  ABSL_CHECK_NE(central_header, std::string::npos);
  const size_t comment = data.find(kComment, central_header);
  ABSL_CHECK_NE(comment, std::string::npos);
  ABSL_CHECK_LE(first_bytes.size(), kComment.size());
  data.replace(comment, first_bytes.size(), first_bytes);
  if (utf8_flag) {
    data[kLocalFlagsOffset + 1] |= 0x08;
    data[central_header + kCentralFlagsOffset + 1] |= 0x08;
  }
  return data;
}

TEST_P(EntryMetadataBackendTest, DecodesTheCommentByTheLanguageEncodingFlag) {
  // Flag clear: bytes are CP437, so 0x82 decodes to "e" with an acute accent.
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        OpenArchive(ZipWithPatchedEntryComment("\x82", /*utf8_flag=*/false));
    ASSERT_THAT(archive, IsOk());
    absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
        archive->GetEntryMetadata(0);
    ASSERT_THAT(metadata, IsOk());
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    EXPECT_THAT(metadata->GetComment(), IsOkAndHolds("\xc3\xa9ile comment"));
    EXPECT_THAT(file->GetComment(), IsOkAndHolds("\xc3\xa9ile comment"));
  }
  // Flag set: bytes are UTF-8 and pass through unchanged.
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        OpenArchive(ZipWithPatchedEntryComment("\xc3\xa9", /*utf8_flag=*/true));
    ASSERT_THAT(archive, IsOk());
    absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
        archive->GetEntryMetadata(0);
    ASSERT_THAT(metadata, IsOk());
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    EXPECT_THAT(metadata->GetComment(), IsOkAndHolds("\xc3\xa9le comment"));
    EXPECT_THAT(file->GetComment(), IsOkAndHolds("\xc3\xa9le comment"));
  }
  // Flag set but invalid UTF-8: the bad byte becomes U+FFFD rather than being
  // reinterpreted as CP437.
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        OpenArchive(ZipWithPatchedEntryComment("\x82", /*utf8_flag=*/true));
    ASSERT_THAT(archive, IsOk());
    absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
        archive->GetEntryMetadata(0);
    ASSERT_THAT(metadata, IsOk());
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    EXPECT_THAT(metadata->GetComment(),
                IsOkAndHolds("\xef\xbf\xbdile comment"));
    EXPECT_THAT(file->GetComment(), IsOkAndHolds("\xef\xbf\xbdile comment"));
  }
}

TEST_P(EntryMetadataBackendTest, ReportsASymlinkAsNeitherFileNorDirectory) {
  absl::StatusOr<std::string> data =
      MakeStoredArchive(/*num_entries=*/1, /*entry_size=*/16);
  ASSERT_THAT(data, IsOk());
  // The writer masks the file-type bits out of SetUnixPermissions(), so mark
  // the entry as a symbolic link by patching the external file attributes
  // (offset 38 of the central directory record, APPNOTE.TXT 4.4.15) whose high
  // 16 bits hold the Unix mode: 0120777 is S_IFLNK | 0777.
  constexpr absl::string_view kCentralHeaderSignature("PK\x01\x02", 4);
  constexpr size_t kExternalAttributesOffset = 38;
  constexpr uint32_t kSymlinkMode = 0120777;
  const size_t central_header = data->find(kCentralHeaderSignature);
  ASSERT_NE(central_header, std::string::npos);
  const uint32_t external_attributes = kSymlinkMode << 16;
  for (int i = 0; i < 4; ++i) {
    (*data)[central_header + kExternalAttributesOffset + i] =
        static_cast<char>((external_attributes >> (8 * i)) & 0xff);
  }

  absl::StatusOr<security::zip::ZipArchive> archive = OpenArchive(*data);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
      archive->GetEntryMetadata(0);
  ASSERT_THAT(metadata, IsOk());
  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());
  EXPECT_THAT(metadata->GetUnixMode(), IsOkAndHolds(kSymlinkMode));
  EXPECT_THAT(metadata->IsFile(), IsOkAndHolds(false));
  EXPECT_THAT(metadata->IsDir(), IsOkAndHolds(false));
  EXPECT_THAT(file->GetUnixMode(), IsOkAndHolds(kSymlinkMode));
  EXPECT_THAT(file->IsFile(), IsOkAndHolds(false));
  EXPECT_THAT(file->IsDir(), IsOkAndHolds(false));
}

INSTANTIATE_TEST_SUITE_P(AllBackends, EntryMetadataBackendTest,
                         testing::Values(ArchiveBackend::kBuffer,
                                         ArchiveBackend::kFile,
                                         ArchiveBackend::kReader),
                         ArchiveBackendName);

// NOLINTBEGIN(bugprone-use-after-move)
TEST(EntryMetadataTest, MovedFromDescribesNoEntry) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(*data);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
      archive->GetEntryMetadata(0);
  ASSERT_THAT(metadata, IsOk());
  EXPECT_FALSE(metadata->IsNone());
  const absl::StatusOr<std::string> name = metadata->GetFileName();
  ASSERT_THAT(name, IsOk());
  ASSERT_FALSE(name->empty());

  security::zip::ZipEntryMetadata moved = std::move(*metadata);
  EXPECT_FALSE(moved.IsNone());
  EXPECT_THAT(moved.GetFileName(), IsOkAndHolds(*name));

  security::zip::ZipEntryMetadata copied = moved;
  EXPECT_FALSE(copied.IsNone());
  EXPECT_THAT(copied.GetFileName(), IsOkAndHolds(*name));

  EXPECT_TRUE(metadata->IsNone());
  EXPECT_THAT(metadata->GetFileName(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->GetComment(),
              StatusIs(absl::StatusCode::kFailedPrecondition));

  // Move assignment over an engaged object also leaves the source empty
  // (Crubit's generated move assignment would merely swap the two values).
  absl::StatusOr<security::zip::ZipEntryMetadata> other =
      archive->GetEntryMetadata(1);
  ASSERT_THAT(other, IsOk());
  const absl::StatusOr<std::string> other_name = other->GetFileName();
  ASSERT_THAT(other_name, IsOk());
  copied = std::move(*other);
  EXPECT_TRUE(other->IsNone());
  EXPECT_THAT(copied.GetFileName(), IsOkAndHolds(*other_name));
  EXPECT_THAT(moved.GetFileName(), IsOkAndHolds(*name));

  // Copy assignment leaves the source intact.
  copied = moved;
  EXPECT_FALSE(moved.IsNone());
  EXPECT_THAT(copied.GetFileName(), IsOkAndHolds(*name));
  EXPECT_THAT(moved.GetFileName(), IsOkAndHolds(*name));
  EXPECT_THAT(metadata->GetUncompressedSize(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->GetCompressedSize(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->GetCrc32(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->GetLastModifiedDate(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->GetLastModifiedTime(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->GetUnixMode(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->GetHeaderStart(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->IsFile(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->IsDir(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->IsEncrypted(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(metadata->GetCompressionMethod(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}
// NOLINTEND(bugprone-use-after-move)

TEST(EntryMetadataTest, UnsupportedCompressionMethodReturnsUnimplemented) {
  absl::StatusOr<std::string> base_data =
      MakeStoredArchive(/*num_entries=*/1, /*entry_size=*/16);
  ASSERT_THAT(base_data, IsOk());
  // Patch the compression method field (offset 10, APPNOTE.TXT 4.4.5) in the
  // central directory record to unsupported methods: 9 (Deflate64) and 93
  // (Zstandard).
  constexpr absl::string_view kCentralHeaderSignature("PK\x01\x02", 4);
  constexpr size_t kCentralCompressionMethodOffset = 10;
  const size_t central_header = base_data->find(kCentralHeaderSignature);
  ASSERT_NE(central_header, std::string::npos);

  for (const uint8_t method : {9, 93}) {
    SCOPED_TRACE(absl::StrCat("compression method ", method));
    std::string data = *base_data;
    data[central_header + kCentralCompressionMethodOffset] =
        static_cast<char>(method);
    data[central_header + kCentralCompressionMethodOffset + 1] = 0;

    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(data);
    ASSERT_THAT(archive, IsOk());
    absl::StatusOr<security::zip::ZipEntryMetadata> metadata =
        archive->GetEntryMetadata(0);
    ASSERT_THAT(metadata, IsOk());
    EXPECT_FALSE(metadata->IsNone());
    // The same code GetFileByIndex returns for such an entry, see
    // ReadCcApiTest.GetFileByIndexPropagatesHeaderAndUnsupportedErrors.
    EXPECT_THAT(metadata->GetCompressionMethod(),
                StatusIs(absl::StatusCode::kUnimplemented));
  }
}

TEST(ReadWriteCcApiTest, ReadWriteZipBufferSuccess) {
  // Read the test zip file into a buffer.
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(*data);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer(std::string(), /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  // For each file in the archive, read the file name, file data and compare
  // with the original file.
  // Then write the file to a new zip buffer.
  ASSERT_THAT(VerifyArchiveContents(*archive, &*writer), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> finished_data =
      writer->Finish();
  ASSERT_THAT(finished_data, IsOk());
  // Read the written zip buffer back and check that it is identical to the
  // original zip buffer.
  absl::StatusOr<security::zip::ZipArchive> written_archive =
      security::zip::ZipArchive::FromBuffer(finished_data->AsStringView());
  ASSERT_THAT(written_archive, IsOk());
  EXPECT_THAT(VerifyArchiveContents(*written_archive), IsOk());
}

TEST(ReadCcApiTest, ReadZipBufferSuccess) {
  // Read the test zip file into a buffer.
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(*data);
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(VerifyArchiveContents(*archive), IsOk());
}

TEST(ReadCcApiTest, ReadZipBufferFailure) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestfileNotInZIP);
  ASSERT_THAT(data, IsOk());
  EXPECT_THAT(security::zip::ZipArchive::FromBuffer(*data),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ReadWriteCcApiTest, WriteWithStoredCompression) {
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromFile(*temp_file_path,
                                         /*append=*/false);
  ASSERT_THAT(writer, IsOk());

  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());

  absl::string_view file_name = "stored_file.txt";
  absl::string_view file_data = "This data should be stored uncompressed.";

  ASSERT_THAT(writer->StartFile(file_name, options), IsOk());
  ASSERT_THAT(writer->WriteData(file_data), IsOk());
  ASSERT_THAT(writer->Finish(), IsOk());

  // Read the written zip file back and verify contents.
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(archive, IsOk());
  ASSERT_THAT(archive->GetLength(), IsOkAndHolds(1));

  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());
  EXPECT_THAT(file->GetFileName(), IsOkAndHolds(file_name));

  absl::StatusOr<security::zip::RustVecU8Wrapper> read_file_data =
      file->GetFileData();
  ASSERT_THAT(read_file_data, IsOk());
  EXPECT_EQ(read_file_data->AsStringView(), file_data);
  EXPECT_THAT(file->GetCompressionMethod(),
              IsOkAndHolds(security::zip::CompressionMethod::kStored));
}

TEST(ReadWriteCcApiTest, ReadRawAndWrite) {
  // Read the test zip file.
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(archive, IsOk());

  // Create a new zip file writer.
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromFile(*temp_file_path,
                                         /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());

  absl::StatusOr<uint64_t> num_files = archive->GetLength();
  ASSERT_THAT(num_files, IsOk());
  ASSERT_EQ(*num_files, kTestfileNames.size());

  for (size_t i = 0; i < *num_files; ++i) {
    // Only one entry may be open per archive handle at a time, so read the raw
    // entry to completion and release it before opening the decompressed one.
    std::string file_name;
    std::string raw_file_data;
    {
      absl::StatusOr<security::zip::ZipFile> raw_file =
          archive->GetFileByIndexRaw(i);
      ASSERT_THAT(raw_file, IsOk());
      {
        absl::StatusOr<std::string> raw_file_name = raw_file->GetFileName();
        ASSERT_THAT(raw_file_name, IsOk());
        file_name = std::move(*raw_file_name);
      }
      absl::StatusOr<security::zip::RustVecU8Wrapper> raw_data =
          raw_file->GetFileData();
      ASSERT_THAT(raw_data, IsOk());
      raw_file_data = std::string(raw_data->AsStringView());
    }

    // Get decompressed file.
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(i);
    ASSERT_THAT(file, IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> file_data =
        file->GetFileData();
    ASSERT_THAT(file_data, IsOk());

    // Raw and decompressed data should be different for compressed files.
    EXPECT_NE(raw_file_data, file_data->AsStringView());

    // Write raw data to new archive.
    // This data will be treated as uncompressed and be compressed again using
    // the stored compression method.
    // Zip-rs writer does not support writing compressed data as-is.
    ASSERT_THAT(writer->StartFile(file_name, options), IsOk());
    ASSERT_THAT(writer->WriteData(raw_file_data), IsOk());
  }
  ASSERT_THAT(writer->Finish(), IsOk());

  // Read the written zip file and retrieve the original compressed data.
  // Compare with the original zip file data using get_file_by_index_raw.
  absl::StatusOr<security::zip::ZipArchive> written_archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(written_archive, IsOk());

  absl::StatusOr<security::zip::ZipArchive> archive2 =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(archive2, IsOk());

  ASSERT_THAT(written_archive->GetLength(), IsOkAndHolds(*num_files));
  for (size_t i = 0; i < *num_files; ++i) {
    absl::StatusOr<security::zip::ZipFile> written_file =
        written_archive->GetFileByIndex(i);
    ASSERT_THAT(written_file, IsOk());  // Decompressed
    absl::StatusOr<security::zip::RustVecU8Wrapper> written_file_data =
        written_file->GetFileData();
    ASSERT_THAT(written_file_data, IsOk());

    absl::StatusOr<security::zip::ZipFile> orig_file =
        archive2->GetFileByIndexRaw(i);
    ASSERT_THAT(orig_file, IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> orig_data =
        orig_file->GetFileData();
    ASSERT_THAT(orig_data, IsOk());

    EXPECT_EQ(written_file_data->AsStringView(), orig_data->AsStringView());
  }
}

TEST(ReadCcApiTest, GetFileDataWithMaxSize) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<std::string> zip_bytes = ReadTestFile(kTestZipFile);
  ASSERT_THAT(zip_bytes, IsOk());
  absl::StatusOr<std::string> ref_file_data = ReadTestFile(kTestfileNames[0]);
  ASSERT_THAT(ref_file_data, IsOk());
  ASSERT_GT(ref_file_data->size(), 0);

  // FsZipFile (FromFile):
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromFile(real_path);
    ASSERT_THAT(archive, IsOk());
    {
      absl::StatusOr<security::zip::ZipFile> file_ok =
          archive->GetFileByIndex(0);
      ASSERT_THAT(file_ok, IsOk());
      absl::StatusOr<security::zip::RustVecU8Wrapper> data_ok =
          file_ok->GetFileData(ref_file_data->size());
      ASSERT_THAT(data_ok, IsOk());
      EXPECT_EQ(data_ok->AsStringView(), *ref_file_data);
    }

    absl::StatusOr<security::zip::ZipFile> file_exceeded =
        archive->GetFileByIndex(0);
    ASSERT_THAT(file_exceeded, IsOk());
    EXPECT_THAT(file_exceeded->GetFileData(ref_file_data->size() - 1),
                StatusIs(absl::StatusCode::kOutOfRange));
  }

  // BufferedZipFile (FromBuffer):
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(*zip_bytes);
    ASSERT_THAT(archive, IsOk());
    {
      absl::StatusOr<security::zip::ZipFile> file_ok =
          archive->GetFileByIndex(0);
      ASSERT_THAT(file_ok, IsOk());
      absl::StatusOr<security::zip::RustVecU8Wrapper> data_ok =
          file_ok->GetFileData(ref_file_data->size());
      ASSERT_THAT(data_ok, IsOk());
      EXPECT_EQ(data_ok->AsStringView(), *ref_file_data);
    }

    absl::StatusOr<security::zip::ZipFile> file_exceeded =
        archive->GetFileByIndex(0);
    ASSERT_THAT(file_exceeded, IsOk());
    EXPECT_THAT(file_exceeded->GetFileData(ref_file_data->size() - 1),
                StatusIs(absl::StatusCode::kOutOfRange));
  }
}

template <typename T>
concept CanCallAsStringView =
    requires(T v) { std::forward<T>(v).AsStringView(); };

template <typename T>
concept CanCallData = requires(T v) { std::forward<T>(v).data(); };

template <typename T>
concept CanConvertToStringView =
    requires(T v) { static_cast<absl::string_view>(std::forward<T>(v)); };

template <typename T>
concept CanCallSizeAndEmpty = requires(T v) {
  std::forward<T>(v).size();
  std::forward<T>(v).empty();
};

static_assert(CanCallAsStringView<const security::zip::RustVecU8Wrapper&>);
static_assert(CanCallAsStringView<security::zip::RustVecU8Wrapper&>);
static_assert(!CanCallAsStringView<security::zip::RustVecU8Wrapper&&>);
static_assert(!CanCallAsStringView<const security::zip::RustVecU8Wrapper&&>);

static_assert(CanCallData<const security::zip::RustVecU8Wrapper&>);
static_assert(CanCallData<security::zip::RustVecU8Wrapper&>);
static_assert(!CanCallData<security::zip::RustVecU8Wrapper&&>);
static_assert(!CanCallData<const security::zip::RustVecU8Wrapper&&>);

static_assert(CanConvertToStringView<const security::zip::RustVecU8Wrapper&>);
static_assert(CanConvertToStringView<security::zip::RustVecU8Wrapper&>);
static_assert(!CanConvertToStringView<security::zip::RustVecU8Wrapper&&>);
static_assert(!CanConvertToStringView<const security::zip::RustVecU8Wrapper&&>);

static_assert(CanCallSizeAndEmpty<const security::zip::RustVecU8Wrapper&>);
static_assert(CanCallSizeAndEmpty<security::zip::RustVecU8Wrapper&&>);

// Expected metadata for the self-authored `testdata/test_zip.zip` fixture.
constexpr absl::string_view kExpectedTestZipExtraData(
    "\x75\x78\x0b\x00\x01\x04\x00\x00\x00\x00\x04\x00\x00\x00\x00", 15);
constexpr uint16_t kTestZipDosDate = 22561;  // 2024-01-01
constexpr uint16_t kTestZipDosTime = 25536;  // 12:30:00
constexpr uint32_t kTestZipUnixMode = 0100644;
constexpr uint64_t kTestZipBinaryUncompressedSize = 4096;
constexpr uint64_t kTestZipBinaryCompressedSize = 576;
constexpr uint32_t kTestZipBinaryCrc32 = 0x0a02cf43;
constexpr uint64_t kTestZipTextUncompressedSize = 2080;
constexpr uint64_t kTestZipTextCompressedSize = 155;
constexpr uint32_t kTestZipTextCrc32 = 0x40613e84;

void VerifyTestZipArchiveMetadata(security::zip::ZipArchive& archive) {
  const security::zip::ZipArchive& const_archive = archive;
  EXPECT_THAT(const_archive.GetLength(), IsOkAndHolds(2));
  EXPECT_THAT(const_archive.GetComment(), IsOkAndHolds(IsEmpty()));

  // Only one entry may be open per archive handle at a time, so each entry
  // gets its own scope.
  // Test file 0 ("binary").
  {
    absl::StatusOr<security::zip::ZipFile> file0 = archive.GetFileByIndex(0);
    ASSERT_THAT(file0, IsOk());
    const security::zip::ZipFile& const_file0 = *file0;
    EXPECT_THAT(const_file0.GetComment(), IsOkAndHolds(IsEmpty()));
    EXPECT_THAT(const_file0.GetUncompressedSize(),
                IsOkAndHolds(kTestZipBinaryUncompressedSize));
    EXPECT_THAT(const_file0.GetCompressedSize(),
                IsOkAndHolds(kTestZipBinaryCompressedSize));
    EXPECT_THAT(const_file0.GetCrc32(), IsOkAndHolds(kTestZipBinaryCrc32));
    EXPECT_THAT(const_file0.GetLastModifiedDate(),
                IsOkAndHolds(kTestZipDosDate));
    EXPECT_THAT(const_file0.GetLastModifiedTime(),
                IsOkAndHolds(kTestZipDosTime));
    EXPECT_THAT(const_file0.GetUnixMode(), IsOkAndHolds(kTestZipUnixMode));
    absl::StatusOr<security::zip::RustVecU8Wrapper> extra0 =
        const_file0.GetExtraData();
    ASSERT_THAT(extra0, IsOk());
    EXPECT_EQ(extra0->AsStringView(), kExpectedTestZipExtraData);
  }

  // Test file 1 ("text").
  {
    absl::StatusOr<security::zip::ZipFile> file1 = archive.GetFileByIndex(1);
    ASSERT_THAT(file1, IsOk());
    const security::zip::ZipFile& const_file1 = *file1;
    EXPECT_THAT(const_file1.GetComment(), IsOkAndHolds(IsEmpty()));
    EXPECT_THAT(const_file1.GetUncompressedSize(),
                IsOkAndHolds(kTestZipTextUncompressedSize));
    EXPECT_THAT(const_file1.GetCompressedSize(),
                IsOkAndHolds(kTestZipTextCompressedSize));
    EXPECT_THAT(const_file1.GetCrc32(), IsOkAndHolds(kTestZipTextCrc32));
    EXPECT_THAT(const_file1.GetLastModifiedDate(),
                IsOkAndHolds(kTestZipDosDate));
    EXPECT_THAT(const_file1.GetLastModifiedTime(),
                IsOkAndHolds(kTestZipDosTime));
    EXPECT_THAT(const_file1.GetUnixMode(), IsOkAndHolds(kTestZipUnixMode));
    absl::StatusOr<security::zip::RustVecU8Wrapper> extra1 =
        const_file1.GetExtraData();
    ASSERT_THAT(extra1, IsOk());
    EXPECT_EQ(extra1->AsStringView(), kExpectedTestZipExtraData);
  }
}

void VerifyZipWithComments(security::zip::ZipArchive& archive) {
  const security::zip::ZipArchive& const_archive = archive;
  EXPECT_THAT(const_archive.GetComment(), IsOkAndHolds("archive comment"));
  EXPECT_THAT(const_archive.GetLength(), IsOkAndHolds(1));

  absl::StatusOr<security::zip::ZipFile> file = archive.GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());
  const security::zip::ZipFile& const_file = *file;
  EXPECT_THAT(const_file.GetFileName(), IsOkAndHolds("file1.txt"));
  EXPECT_THAT(const_file.GetComment(), IsOkAndHolds("file comment"));
  EXPECT_THAT(const_file.GetUncompressedSize(), IsOkAndHolds(11));
  EXPECT_THAT(const_file.GetCompressedSize(), IsOkAndHolds(11));
  EXPECT_THAT(const_file.GetCrc32(), IsOkAndHolds(0x0d4a1185));
  EXPECT_THAT(const_file.GetLastModifiedDate(), IsOkAndHolds(22694));
  EXPECT_THAT(const_file.GetLastModifiedTime(), IsOkAndHolds(25546));
  EXPECT_THAT(const_file.GetUnixMode(), IsOkAndHolds(0100644));
  absl::StatusOr<security::zip::RustVecU8Wrapper> extra =
      const_file.GetExtraData();
  ASSERT_THAT(extra, IsOk());
  EXPECT_TRUE(extra->AsStringView().empty());
}

void VerifyMovedOutZipFile(security::zip::ZipFile& file) {
  EXPECT_TRUE(file.IsNone());
  EXPECT_THAT(file.GetComment(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetUncompressedSize(),
              StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetCompressedSize(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetCrc32(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetLastModifiedDate(),
              StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetLastModifiedTime(),
              StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetUnixMode(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetExtraData(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetHeaderStart(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetDataStart(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetFileName(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetCompressionMethod(),
              StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetFileData(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.GetFileData(1024), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.ReadBytes(16), StatusIs(absl::StatusCode::kInternal));
  char buf[16];
  EXPECT_THAT(file.ReadInto(absl::MakeSpan(buf)),
              StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.Skip(16), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.IsFile(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(file.IsDir(), StatusIs(absl::StatusCode::kInternal));
}

TEST(ReadCcApiTest, ReadZipFileMetadataSuccess) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(archive, IsOk());
  VerifyTestZipArchiveMetadata(*archive);
}

TEST(ReadCcApiTest, ReadZipBufferMetadataSuccess) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(*data);
  ASSERT_THAT(archive, IsOk());
  VerifyTestZipArchiveMetadata(*archive);
}

TEST(ReadCcApiTest, ReadZipWithCommentsSuccess) {
  // Test reading from buffer.
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(kZipWithComments);
    ASSERT_THAT(archive, IsOk());
    VerifyZipWithComments(*archive);
  }

  // Test reading from file.
  {
    absl::StatusOr<std::string> temp_file_path =
        GetTempFilePathWithRandomName();
    ASSERT_THAT(temp_file_path, IsOk());
    ASSERT_THAT(WriteFileBytes(*temp_file_path, kZipWithComments), IsOk());
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromFile(*temp_file_path);
    ASSERT_THAT(archive, IsOk());
    VerifyZipWithComments(*archive);
  }
}

TEST(ReadCcApiTest, DirectFsZipArchiveAndBufferedZipArchiveSuccess) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::FsZipArchive> fs_archive =
      security::zip::FsZipArchive::NewFromPath(real_path);
  ASSERT_THAT(fs_archive, IsOk());
  const security::zip::FsZipArchive& const_fs = *fs_archive;
  EXPECT_THAT(const_fs.GetLength(), IsOkAndHolds(2));
  EXPECT_THAT(const_fs.GetComment(), IsOkAndHolds(IsEmpty()));
  {
    absl::StatusOr<security::zip::ZipFile> fs_file =
        fs_archive->GetFileByIndex(0);
    ASSERT_THAT(fs_file, IsOk());
    EXPECT_THAT(fs_file->GetComment(), IsOkAndHolds(IsEmpty()));
    EXPECT_THAT(fs_file->GetUncompressedSize(),
                IsOkAndHolds(kTestZipBinaryUncompressedSize));
    EXPECT_THAT(fs_file->GetCompressedSize(),
                IsOkAndHolds(kTestZipBinaryCompressedSize));
    EXPECT_THAT(fs_file->GetCrc32(), IsOkAndHolds(kTestZipBinaryCrc32));
    EXPECT_THAT(fs_file->GetLastModifiedDate(), IsOkAndHolds(kTestZipDosDate));
    EXPECT_THAT(fs_file->GetLastModifiedTime(), IsOkAndHolds(kTestZipDosTime));
    EXPECT_THAT(fs_file->GetUnixMode(), IsOkAndHolds(kTestZipUnixMode));
    absl::StatusOr<security::zip::RustVecU8Wrapper> fs_extra =
        fs_file->GetExtraData();
    ASSERT_THAT(fs_extra, IsOk());
    EXPECT_EQ(fs_extra->AsStringView(), kExpectedTestZipExtraData);
  }

  // Also test GetFileByIndexRaw() metadata getters (after the decompressed
  // entry above has been released: one entry per handle at a time).
  absl::StatusOr<security::zip::ZipFile> raw_fs_file =
      fs_archive->GetFileByIndexRaw(0);
  ASSERT_THAT(raw_fs_file, IsOk());
  EXPECT_THAT(raw_fs_file->GetFileName(), IsOkAndHolds("binary"));
  EXPECT_THAT(raw_fs_file->GetComment(), IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(raw_fs_file->GetUncompressedSize(),
              IsOkAndHolds(kTestZipBinaryUncompressedSize));
  EXPECT_THAT(raw_fs_file->GetCompressedSize(),
              IsOkAndHolds(kTestZipBinaryCompressedSize));
  EXPECT_THAT(raw_fs_file->GetCrc32(), IsOkAndHolds(kTestZipBinaryCrc32));
  EXPECT_THAT(raw_fs_file->GetLastModifiedDate(),
              IsOkAndHolds(kTestZipDosDate));
  EXPECT_THAT(raw_fs_file->GetLastModifiedTime(),
              IsOkAndHolds(kTestZipDosTime));
  EXPECT_THAT(raw_fs_file->GetUnixMode(), IsOkAndHolds(kTestZipUnixMode));

  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::BufferedZipArchive> buf_archive =
      security::zip::BufferedZipArchive::NewFromData(*data);
  ASSERT_THAT(buf_archive, IsOk());
  const security::zip::BufferedZipArchive& const_buf = *buf_archive;
  EXPECT_THAT(const_buf.GetLength(), IsOkAndHolds(2));
  EXPECT_THAT(const_buf.GetComment(), IsOkAndHolds(IsEmpty()));
  absl::StatusOr<security::zip::ZipFile> buf_file =
      buf_archive->GetFileByIndex(0);
  ASSERT_THAT(buf_file, IsOk());
  EXPECT_THAT(buf_file->GetComment(), IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(buf_file->GetUncompressedSize(),
              IsOkAndHolds(kTestZipBinaryUncompressedSize));
  EXPECT_THAT(buf_file->GetCompressedSize(),
              IsOkAndHolds(kTestZipBinaryCompressedSize));
  EXPECT_THAT(buf_file->GetCrc32(), IsOkAndHolds(kTestZipBinaryCrc32));
  EXPECT_THAT(buf_file->GetLastModifiedDate(), IsOkAndHolds(kTestZipDosDate));
  EXPECT_THAT(buf_file->GetLastModifiedTime(), IsOkAndHolds(kTestZipDosTime));
  EXPECT_THAT(buf_file->GetUnixMode(), IsOkAndHolds(kTestZipUnixMode));
  absl::StatusOr<security::zip::RustVecU8Wrapper> buf_extra =
      buf_file->GetExtraData();
  ASSERT_THAT(buf_extra, IsOk());
  EXPECT_EQ(buf_extra->AsStringView(), kExpectedTestZipExtraData);
}

TEST(ReadCcApiTest, MovedOutZipFileReturnsError) {
  // NOLINTBEGIN(bugprone-use-after-move): Testing post-move contract of
  // ZipFile. Test with FsZipFile backend (FromFile).
  {
    std::string real_path = GetTestFilePath(kTestZipFile);
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromFile(real_path);
    ASSERT_THAT(archive, IsOk());
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    EXPECT_FALSE(file->IsNone());
    security::zip::ZipFile moved = std::move(*file);
    VerifyMovedOutZipFile(*file);
  }

  // Test with BufferedZipFile backend (FromBuffer).
  {
    absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
    ASSERT_THAT(data, IsOk());
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(*data);
    ASSERT_THAT(archive, IsOk());
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    EXPECT_FALSE(file->IsNone());
    security::zip::ZipFile moved = std::move(*file);
    VerifyMovedOutZipFile(*file);
  }

  // Test with CallbackZipFile backend (FromReader).
  {
    absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
    ASSERT_THAT(data, IsOk());
    StringReaderState reader_state;
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromReader(
            MakeReader(std::move(*data), &reader_state));
    ASSERT_THAT(archive, IsOk());
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    EXPECT_FALSE(file->IsNone());
    security::zip::ZipFile moved = std::move(*file);
    VerifyMovedOutZipFile(*file);
  }
  // NOLINTEND(bugprone-use-after-move)
}

TEST(ReadWriteCcApiTest, WriteAndReadMetadataRoundTrip) {
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromFile(*temp_file_path,
                                         /*append=*/false);
  ASSERT_THAT(writer, IsOk());

  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());
  options.SetUnixPermissions(0755);

  absl::string_view file_name = "test_script.sh";
  absl::string_view file_data = "#!/bin/sh\necho hello\n";

  ASSERT_THAT(writer->StartFile(file_name, options), IsOk());
  ASSERT_THAT(writer->WriteData(file_data), IsOk());
  ASSERT_THAT(writer->Finish(), IsOk());

  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(archive, IsOk());
  const security::zip::ZipArchive& const_archive = *archive;
  EXPECT_THAT(const_archive.GetLength(), IsOkAndHolds(1));
  EXPECT_THAT(const_archive.GetComment(), IsOkAndHolds(IsEmpty()));

  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());
  const security::zip::ZipFile& const_file = *file;
  EXPECT_THAT(const_file.GetFileName(), IsOkAndHolds(file_name));
  EXPECT_THAT(const_file.GetComment(), IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(const_file.GetUncompressedSize(), IsOkAndHolds(file_data.size()));
  EXPECT_THAT(const_file.GetCompressedSize(),
              IsOkAndHolds(file_data.size()));  // Stored
  absl::StatusOr<uint32_t> unix_mode = const_file.GetUnixMode();
  ASSERT_THAT(unix_mode, IsOk());
  EXPECT_EQ(*unix_mode & 0777, 0755);
}

TEST(ReadCcApiTest, ReadZipWithAbsentOptionalMetadataReturnsZero) {
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(kDosZipWithoutOptionalMetadata);
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());
  EXPECT_THAT(file->GetUnixMode(), IsOkAndHolds(0));
  EXPECT_THAT(file->GetLastModifiedDate(), IsOkAndHolds(0));
  EXPECT_THAT(file->GetLastModifiedTime(), IsOkAndHolds(0));
}

TEST(ReadWriteCcApiTest, DeflatedCompressionSizeAndRawMatch) {
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromFile(*temp_file_path,
                                         /*append=*/false);
  ASSERT_THAT(writer, IsOk());

  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kDeflated),
      IsOk());

  absl::string_view file_name = "deflated.txt";
  std::string file_data(10000, 'x');

  ASSERT_THAT(writer->StartFile(file_name, options), IsOk());
  ASSERT_THAT(writer->WriteData(file_data), IsOk());
  ASSERT_THAT(writer->Finish(), IsOk());

  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(archive, IsOk());
  // One entry per archive handle at a time, so each lookup gets its own scope.
  uint64_t compressed_before = 0;
  {
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());

    // Verify uncompressed size is 10000.
    absl::StatusOr<uint64_t> uncompressed = file->GetUncompressedSize();
    ASSERT_THAT(uncompressed, IsOk());
    EXPECT_EQ(*uncompressed, file_data.size());

    // Verify compressed size before reading data is much smaller than
    // uncompressed.
    {
      absl::StatusOr<uint64_t> compressed_size_before =
          file->GetCompressedSize();
      ASSERT_THAT(compressed_size_before, IsOk());
      compressed_before = *compressed_size_before;
    }
    EXPECT_LT(compressed_before, *uncompressed);
    EXPECT_GT(compressed_before, 0);

    // Read decompressed file data.
    absl::StatusOr<security::zip::RustVecU8Wrapper> decompressed_data =
        file->GetFileData();
    ASSERT_THAT(decompressed_data, IsOk());
    EXPECT_EQ(decompressed_data->AsStringView(), file_data);
  }

  // Read raw compressed bytes and verify size matches GetCompressedSize()
  // exactly.
  {
    absl::StatusOr<security::zip::ZipFile> raw_file =
        archive->GetFileByIndexRaw(0);
    ASSERT_THAT(raw_file, IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> raw_data =
        raw_file->GetFileData();
    ASSERT_THAT(raw_data, IsOk());
    EXPECT_EQ(raw_data->AsStringView().size(), compressed_before);
  }

  // Get file again to verify compressed size after reading data.
  absl::StatusOr<security::zip::ZipFile> file_after =
      archive->GetFileByIndex(0);
  ASSERT_THAT(file_after, IsOk());
  EXPECT_THAT(file_after->GetCompressedSize(), IsOkAndHolds(compressed_before));
}

// Compressible, but not so uniform that a codec could take a shortcut.
std::string CompressibleTestData() {
  std::string data;
  for (int i = 0; i < 4096; ++i) {
    absl::StrAppend(&data, "line ", i, "\n");
  }
  return data;
}

// Every codec the zip crate can write must read back what it wrote, so that
// dropping one of its crate features fails here rather than in a consumer that
// meets such an archive. LZMA is missing because the crate only decodes it.
class CompressionMethodRoundTripTest
    : public testing::TestWithParam<security::zip::CompressionMethod> {};

TEST_P(CompressionMethodRoundTripTest, ReadsBackWhatItWrote) {
  const security::zip::CompressionMethod method = GetParam();
  const std::string file_data = CompressibleTestData();
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer(std::string(), /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(options.SetCompressionMethod(method), IsOk());
  ASSERT_THAT(writer->StartFile("entry.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData(file_data), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> archive_data =
      writer->Finish();
  ASSERT_THAT(archive_data, IsOk());

  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(archive_data->AsStringView());
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());
  EXPECT_THAT(file->GetCompressionMethod(), IsOkAndHolds(method));
  absl::StatusOr<security::zip::RustVecU8Wrapper> read_data =
      file->GetFileData();
  ASSERT_THAT(read_data, IsOk());
  EXPECT_EQ(read_data->AsStringView(), file_data);
}

std::string CompressionMethodTestName(
    const testing::TestParamInfo<security::zip::CompressionMethod>& info) {
  switch (info.param) {
    case security::zip::CompressionMethod::kStored:
      return "Stored";
    case security::zip::CompressionMethod::kDeflated:
      return "Deflated";
    case security::zip::CompressionMethod::kBzip2:
      return "Bzip2";
    case security::zip::CompressionMethod::kLzma:
      return "Lzma";
    case security::zip::CompressionMethod::kXz:
      return "Xz";
  }
  return absl::StrCat("Unknown", static_cast<int>(info.param));
}

INSTANTIATE_TEST_SUITE_P(
    AllWritableCodecs, CompressionMethodRoundTripTest,
    testing::Values(security::zip::CompressionMethod::kStored,
                    security::zip::CompressionMethod::kDeflated,
                    security::zip::CompressionMethod::kBzip2,
                    security::zip::CompressionMethod::kXz),
    CompressionMethodTestName);

// Levels outside what zip-rs accepts for a method must be rejected up front
// with kInvalidArgument (zip-rs itself would report kFailedPrecondition), and
// AddDirectory goes through the same option conversion as StartFile.
struct CompressionLevelCase {
  security::zip::CompressionMethod method;
  int64_t level;
};

TEST(ZipWriterTest, OutOfRangeCompressionLevelsReturnInvalidArgument) {
  const CompressionLevelCase kRejected[] = {
      {security::zip::CompressionMethod::kDeflated, 0},
      {security::zip::CompressionMethod::kDeflated, 10},
      {security::zip::CompressionMethod::kBzip2, 0},
      {security::zip::CompressionMethod::kBzip2, 10},
      {security::zip::CompressionMethod::kXz, -1},
      {security::zip::CompressionMethod::kXz, 10},
      // Stored accepts no level at all, not even an in-range one.
      {security::zip::CompressionMethod::kStored, 0},
      {security::zip::CompressionMethod::kStored, 6},
  };
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer(std::string(), /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  for (const CompressionLevelCase& test_case : kRejected) {
    SCOPED_TRACE(absl::StrCat("method ", static_cast<int>(test_case.method),
                              " level ", test_case.level));
    security::zip::ZipWriterFileOptions options;
    ASSERT_THAT(options.SetCompressionMethod(test_case.method), IsOk());
    options.SetCompressionLevel(test_case.level);
    EXPECT_THAT(writer->StartFile("entry.txt", options),
                StatusIs(absl::StatusCode::kInvalidArgument));
    EXPECT_THAT(writer->AddDirectory("dir/", options),
                StatusIs(absl::StatusCode::kInvalidArgument));
  }
  // Without an explicit method the level is validated as kDeflated.
  security::zip::ZipWriterFileOptions default_method_options;
  default_method_options.SetCompressionLevel(0);
  EXPECT_THAT(writer->StartFile("entry.txt", default_method_options),
              StatusIs(absl::StatusCode::kInvalidArgument));
  // The rejected calls left the writer usable.
  EXPECT_THAT(
      writer->StartFile("ok.txt", security::zip::ZipWriterFileOptions()),
      IsOk());
}

TEST(ZipWriterTest, BoundaryCompressionLevelsRoundTrip) {
  const CompressionLevelCase kAccepted[] = {
      {security::zip::CompressionMethod::kDeflated, 1},
      {security::zip::CompressionMethod::kDeflated, 9},
      {security::zip::CompressionMethod::kBzip2, 1},
      {security::zip::CompressionMethod::kBzip2, 9},
      {security::zip::CompressionMethod::kXz, 0},
      {security::zip::CompressionMethod::kXz, 9},
  };
  const std::string file_data = CompressibleTestData();
  for (const CompressionLevelCase& test_case : kAccepted) {
    SCOPED_TRACE(absl::StrCat("method ", static_cast<int>(test_case.method),
                              " level ", test_case.level));
    absl::StatusOr<security::zip::ZipWriter> writer =
        security::zip::ZipWriter::FromBuffer(std::string(), /*append=*/false);
    ASSERT_THAT(writer, IsOk());
    security::zip::ZipWriterFileOptions options;
    ASSERT_THAT(options.SetCompressionMethod(test_case.method), IsOk());
    options.SetCompressionLevel(test_case.level);
    ASSERT_THAT(writer->StartFile("entry.txt", options), IsOk());
    ASSERT_THAT(writer->WriteData(file_data), IsOk());
    ASSERT_THAT(writer->AddDirectory("dir/", options), IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> archive_data =
        writer->Finish();
    ASSERT_THAT(archive_data, IsOk());

    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(archive_data->AsStringView());
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetLength(), IsOkAndHolds(2u));
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    EXPECT_THAT(file->GetCompressionMethod(), IsOkAndHolds(test_case.method));
    absl::StatusOr<security::zip::RustVecU8Wrapper> read_data =
        file->GetFileData();
    ASSERT_THAT(read_data, IsOk());
    EXPECT_EQ(read_data->AsStringView(), file_data);
  }
}

// The same validation applies to the streaming writers.
TEST(ZipStreamWriterTest, OutOfRangeCompressionLevelReturnsInvalidArgument) {
  absl::StatusOr<security::zip::ZipStreamWriter> writer =
      security::zip::ZipStreamWriter::FromBuffer();
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kDeflated),
      IsOk());
  options.SetCompressionLevel(0);
  EXPECT_THAT(writer->StartFile("entry.txt", options),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->AddDirectory("dir/", options),
              StatusIs(absl::StatusCode::kInvalidArgument));
  options.SetCompressionLevel(9);
  EXPECT_THAT(writer->StartFile("entry.txt", options), IsOk());
}

TEST(ZipStreamWriterTest, BufferStreamWriterCreatesValidArchive) {
  absl::StatusOr<security::zip::ZipStreamWriter> writer =
      security::zip::ZipStreamWriter::FromBuffer();
  ASSERT_THAT(writer, IsOk());
  EXPECT_FALSE(writer->IsNone());
  EXPECT_FALSE(writer->IsSeekPossible());

  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kDeflated),
      IsOk());

  ASSERT_THAT(writer->StartFile("stream_1.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData("streamed data content 1"), IsOk());
  ASSERT_THAT(writer->AddDirectory("subdir/", options), IsOk());
  // Comments need a seek on finish, which a stream writer cannot do. (On a
  // moved-from or finished writer the same code carries the "not open"
  // message instead; see VerifyMovedFromWriterReturnsFailedPrecondition.)
  EXPECT_THAT(writer->SetComment("test zip stream comment"),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("not supported")));
  ASSERT_THAT(writer->Flush(), IsOk());

  absl::StatusOr<security::zip::RustVecU8Wrapper> zip_buf = writer->Finish();
  ASSERT_THAT(zip_buf, IsOk());
  EXPECT_FALSE(zip_buf->AsStringView().empty());

  // Verify archive can be read back.
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(zip_buf->AsStringView());
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(archive->GetLength(), IsOkAndHolds(2));
  EXPECT_THAT(archive->GetComment(), IsOkAndHolds(IsEmpty()));

  {
    absl::StatusOr<security::zip::ZipFile> file0 = archive->GetFileByIndex(0);
    ASSERT_THAT(file0, IsOk());
    EXPECT_THAT(file0->GetFileName(), IsOkAndHolds("stream_1.txt"));
    absl::StatusOr<security::zip::RustVecU8Wrapper> data0 =
        file0->GetFileData();
    ASSERT_THAT(data0, IsOk());
    EXPECT_EQ(data0->AsStringView(), "streamed data content 1");
  }

  absl::StatusOr<security::zip::ZipFile> file1 = archive->GetFileByIndex(1);
  ASSERT_THAT(file1, IsOk());
  EXPECT_THAT(file1->IsDir(), IsOkAndHolds(true));
}

TEST(ZipStreamWriterTest, FileStreamWriterCreatesValidArchive) {
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipStreamWriter> writer =
      security::zip::ZipStreamWriter::FromFile(*temp_file_path);
  ASSERT_THAT(writer, IsOk());
  EXPECT_FALSE(writer->IsNone());
  EXPECT_FALSE(writer->IsSeekPossible());

  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());

  ASSERT_THAT(writer->StartFile("fs_entry.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData("fs content 98765"), IsOk());
  EXPECT_THAT(writer->SetComment("fs stream comment"),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       HasSubstr("not supported")));
  ASSERT_THAT(writer->Flush(), IsOk());
  ASSERT_THAT(writer->Finish(), IsOk());

  // Verify file on disk.
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(archive->GetLength(), IsOkAndHolds(1));
  EXPECT_THAT(archive->GetComment(), IsOkAndHolds(IsEmpty()));

  absl::StatusOr<security::zip::ZipFile> file0 = archive->GetFileByIndex(0);
  ASSERT_THAT(file0, IsOk());
  EXPECT_THAT(file0->GetFileName(), IsOkAndHolds("fs_entry.txt"));
  absl::StatusOr<security::zip::RustVecU8Wrapper> data0 = file0->GetFileData();
  ASSERT_THAT(data0, IsOk());
  EXPECT_EQ(data0->AsStringView(), "fs content 98765");
}

TEST(ZipStreamWriterTest, RejectsInvalidUtf8FilePathWithoutCreatingFile) {
  absl::StatusOr<std::string> base_prefix = GetTempFilePathWithRandomName();
  ASSERT_THAT(base_prefix, IsOk());
  const std::string invalid_path =
      absl::StrCat(*base_prefix, "_bad_\xff_name.zip");
  const std::string lossy_path =
      absl::StrCat(*base_prefix, "_bad_\xef\xbf\xbd_name.zip");

  EXPECT_THAT(security::zip::ZipStreamWriter::FromFile(invalid_path),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::FsZipStreamWriter::NewFromPath(invalid_path),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ReadFileBytes(lossy_path), StatusIs(absl::StatusCode::kNotFound));
}

TEST(ZipStreamWriterTest, WriteZipFileContentAndWriteFileContent) {
  // Test writing ZipFile content from an existing archive.
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::ZipArchive> orig_archive =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(orig_archive, IsOk());
  absl::StatusOr<security::zip::ZipFile> orig_file =
      orig_archive->GetFileByIndex(0);
  ASSERT_THAT(orig_file, IsOk());

  absl::StatusOr<security::zip::ZipStreamWriter> writer =
      security::zip::ZipStreamWriter::FromBuffer();
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());

  ASSERT_THAT(writer->StartFile("copied_binary", options), IsOk());
  ASSERT_THAT(writer->WriteZipFileContent(*orig_file), IsOk());

  // Also test WriteFileContent from a file path on disk.
  ASSERT_THAT(writer->StartFile("disk_binary", options), IsOk());
  ASSERT_THAT(writer->WriteFileContent(GetTestFilePath(kTestfileNames[0])),
              IsOk());

  absl::StatusOr<security::zip::RustVecU8Wrapper> zip_buf = writer->Finish();
  ASSERT_THAT(zip_buf, IsOk());

  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(zip_buf->AsStringView());
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(archive->GetLength(), IsOkAndHolds(2));

  absl::StatusOr<std::string> ref_binary = ReadTestFile(kTestfileNames[0]);
  ASSERT_THAT(ref_binary, IsOk());

  {
    absl::StatusOr<security::zip::ZipFile> file0 = archive->GetFileByIndex(0);
    ASSERT_THAT(file0, IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> data0 =
        file0->GetFileData();
    ASSERT_THAT(data0, IsOk());
    EXPECT_EQ(data0->AsStringView(), *ref_binary);
  }

  absl::StatusOr<security::zip::ZipFile> file1 = archive->GetFileByIndex(1);
  ASSERT_THAT(file1, IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> data1 = file1->GetFileData();
  ASSERT_THAT(data1, IsOk());
  EXPECT_EQ(data1->AsStringView(), *ref_binary);
}

// Reads `archive` back and checks both that `raw_archive` actually carries
// Zip64 headers/descriptors (rather than ordinary 32-bit ones) and that
// `archive` holds the two entries written by the SetIsLargeFile tests below.
absl::Status VerifyLargeFileStreamArchive(security::zip::ZipArchive& archive,
                                          absl::string_view raw_archive,
                                          absl::string_view payload) {
  // Local file header of entry 0 ("zip64_stored.bin", 16-byte name):
  // - [0..4]:   local file header signature 0x04034b50
  // - [4..6]:   version needed to extract = 45 (0x002d, Zip64; without
  //             SetIsLargeFile(true), Stored uses version 10)
  // - [46..50]: Zip64 Extended Information extra field tag 0x0001, size 16
  // - After the 30-byte fixed header + 16-byte name + 20-byte Zip64 extra
  //   field + stored payload: 24-byte Zip64 data descriptor starting with
  //   0x08074b50 and carrying 8-byte compressed/uncompressed sizes.
  constexpr size_t kEntry0HeaderEnd = 30 + 16;
  constexpr size_t kEntry0DescriptorOffset = kEntry0HeaderEnd + 20;
  if (raw_archive.size() < kEntry0DescriptorOffset + payload.size() + 24) {
    return absl::InternalError(
        absl::StrCat("Archive too small: ", raw_archive.size()));
  }
  if (raw_archive.substr(0, 4) != absl::string_view("\x50\x4b\x03\x04", 4)) {
    return absl::InternalError("Missing local file header signature");
  }
  if (raw_archive.substr(4, 2) != absl::string_view("\x2d\x00", 2)) {
    return absl::InternalError("Unexpected version needed to extract");
  }
  if (raw_archive.substr(kEntry0HeaderEnd, 4) !=
      absl::string_view("\x01\x00\x10\x00", 4)) {
    return absl::InternalError("Missing Zip64 extra field header");
  }
  const size_t desc_pos = kEntry0DescriptorOffset + payload.size();
  if (raw_archive.substr(desc_pos, 4) !=
      absl::string_view("\x50\x4b\x07\x08", 4)) {
    return absl::InternalError("Missing Zip64 data descriptor signature");
  }
  std::string expected_sizes;
  AppendLittleEndian(payload.size(), 8, expected_sizes);
  AppendLittleEndian(payload.size(), 8, expected_sizes);
  if (raw_archive.substr(desc_pos + 8, 16) != expected_sizes) {
    return absl::InternalError("Unexpected Zip64 data descriptor sizes");
  }

  ABSL_ASSIGN_OR_RETURN(uintptr_t num_files, archive.GetLength());
  if (num_files != 2) {
    return absl::InternalError(
        absl::StrCat("Unexpected number of files: ", num_files));
  }

  // One entry per archive handle at a time, so each entry gets its own scope.
  {
    ABSL_ASSIGN_OR_RETURN(security::zip::ZipFile file0,
                          archive.GetFileByIndex(0));
    ABSL_ASSIGN_OR_RETURN(std::string name0, file0.GetFileName());
    if (name0 != "zip64_stored.bin") {
      return absl::InternalError(
          absl::StrCat("Unexpected entry 0 name: ", name0));
    }
    ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper data0,
                          file0.GetFileData());
    if (data0.AsStringView() != payload) {
      return absl::InternalError("Entry 0 payload mismatch");
    }
  }

  ABSL_ASSIGN_OR_RETURN(security::zip::ZipFile file1,
                        archive.GetFileByIndex(1));
  ABSL_ASSIGN_OR_RETURN(std::string name1, file1.GetFileName());
  if (name1 != "zip64_deflated.bin") {
    return absl::InternalError(
        absl::StrCat("Unexpected entry 1 name: ", name1));
  }
  ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper data1,
                        file1.GetFileData());
  if (data1.AsStringView() != payload) {
    return absl::InternalError("Entry 1 payload mismatch");
  }
  return absl::OkStatus();
}

// With a non-seekable sink zip-rs cannot rewrite the local header once the
// entry exceeds 4 GiB, so `SetIsLargeFile(true)` must be set up front and the
// entry is finished with a Zip64 data descriptor. Exercise that path (with a
// small payload) on both backends.
TEST(ZipStreamWriterTest, BufferStreamWriterLargeFileOptionRoundTrip) {
  const std::string payload(64 * 1024, 'z');
  absl::StatusOr<security::zip::ZipStreamWriter> writer =
      security::zip::ZipStreamWriter::FromBuffer();
  ASSERT_THAT(writer, IsOk());

  security::zip::ZipWriterFileOptions stored;
  ASSERT_THAT(
      stored.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());
  stored.SetIsLargeFile(true);
  ASSERT_THAT(writer->StartFile("zip64_stored.bin", stored), IsOk());
  ASSERT_THAT(writer->WriteData(payload), IsOk());

  security::zip::ZipWriterFileOptions deflated;
  ASSERT_THAT(deflated.SetCompressionMethod(
                  security::zip::CompressionMethod::kDeflated),
              IsOk());
  deflated.SetIsLargeFile(true);
  ASSERT_THAT(writer->StartFile("zip64_deflated.bin", deflated), IsOk());
  ASSERT_THAT(writer->WriteData(payload), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> zip_buf = writer->Finish();
  ASSERT_THAT(zip_buf, IsOk());

  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(zip_buf->AsStringView());
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(
      VerifyLargeFileStreamArchive(*archive, zip_buf->AsStringView(), payload),
      IsOk());
}

TEST(ZipStreamWriterTest, FileStreamWriterLargeFileOptionRoundTrip) {
  const std::string payload(64 * 1024, 'z');
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipStreamWriter> writer =
      security::zip::ZipStreamWriter::FromFile(*temp_file_path);
  ASSERT_THAT(writer, IsOk());

  security::zip::ZipWriterFileOptions stored;
  ASSERT_THAT(
      stored.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());
  stored.SetIsLargeFile(true);
  ASSERT_THAT(writer->StartFile("zip64_stored.bin", stored), IsOk());
  ASSERT_THAT(writer->WriteData(payload), IsOk());

  security::zip::ZipWriterFileOptions deflated;
  ASSERT_THAT(deflated.SetCompressionMethod(
                  security::zip::CompressionMethod::kDeflated),
              IsOk());
  deflated.SetIsLargeFile(true);
  ASSERT_THAT(writer->StartFile("zip64_deflated.bin", deflated), IsOk());
  ASSERT_THAT(writer->WriteData(payload), IsOk());
  ASSERT_THAT(writer->Finish(), IsOk());

  absl::StatusOr<std::string> raw_file = ReadFileBytes(*temp_file_path);
  ASSERT_THAT(raw_file, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(VerifyLargeFileStreamArchive(*archive, *raw_file, payload),
              IsOk());
}

TEST(ZipStreamReaderTest, BufferStreamReaderSequentialAndChunkedRead) {
  // Create an archive in memory using ZipWriter.
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());

  ASSERT_THAT(writer->StartFile("alpha.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData("Alpha content chunked stream"), IsOk());
  ASSERT_THAT(writer->StartFile("beta.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData("Beta content all at once"), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> zip_buf = writer->Finish();
  ASSERT_THAT(zip_buf, IsOk());

  // Read back with ZipStreamReader::FromBuffer.
  absl::StatusOr<security::zip::ZipStreamReader> reader =
      security::zip::ZipStreamReader::FromBuffer(zip_buf->AsStringView());
  ASSERT_THAT(reader, IsOk());
  EXPECT_FALSE(reader->IsNone());
  EXPECT_FALSE(reader->IsFinished());

  // Read first file.
  {
    absl::StatusOr<std::optional<security::zip::ZipFile>> file1_opt =
        reader->ReadNextFile();
    ASSERT_THAT(file1_opt, IsOk());
    ASSERT_TRUE(file1_opt->has_value());
    security::zip::ZipFile& file1 = **file1_opt;
    EXPECT_THAT(file1.GetFileName(), IsOkAndHolds("alpha.txt"));

    // Read chunked via ReadBytes.
    std::string accumulated;
    while (true) {
      absl::StatusOr<security::zip::RustVecU8Wrapper> chunk =
          file1.ReadBytes(7);
      ASSERT_THAT(chunk, IsOk());
      if (chunk->AsStringView().empty()) break;
      accumulated.append(chunk->AsStringView());
    }
    EXPECT_EQ(accumulated, "Alpha content chunked stream");
  }

  // Read second file.
  {
    absl::StatusOr<std::optional<security::zip::ZipFile>> file2_opt =
        reader->ReadNextFile();
    ASSERT_THAT(file2_opt, IsOk());
    ASSERT_TRUE(file2_opt->has_value());
    security::zip::ZipFile& file2 = **file2_opt;
    EXPECT_THAT(file2.GetFileName(), IsOkAndHolds("beta.txt"));
    absl::StatusOr<security::zip::RustVecU8Wrapper> data2 = file2.GetFileData();
    ASSERT_THAT(data2, IsOk());
    EXPECT_EQ(data2->AsStringView(), "Beta content all at once");
  }

  // Reached end of archive.
  absl::StatusOr<std::optional<security::zip::ZipFile>> file3_opt =
      reader->ReadNextFile();
  ASSERT_THAT(file3_opt, IsOk());
  EXPECT_FALSE(file3_opt->has_value());
  EXPECT_TRUE(reader->IsFinished());
}

TEST(ZipStreamReaderTest, ReadBytesZeroMidEntryDoesNotAdvance) {
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kDeflated),
      IsOk());
  ASSERT_THAT(writer->StartFile("entry.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData("Hello, world!"), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> zip_buf = writer->Finish();
  ASSERT_THAT(zip_buf, IsOk());

  // Stream-reader entry: ReadBytes(0) at start, mid-entry, and EOF returns an
  // empty buffer without consuming remaining bytes.
  {
    absl::StatusOr<security::zip::ZipStreamReader> reader =
        security::zip::ZipStreamReader::FromBuffer(zip_buf->AsStringView());
    ASSERT_THAT(reader, IsOk());
    absl::StatusOr<std::optional<security::zip::ZipFile>> file =
        reader->ReadNextFile();
    ASSERT_THAT(file, IsOk());
    ASSERT_TRUE(file->has_value());

    absl::StatusOr<security::zip::RustVecU8Wrapper> empty_start =
        (*file)->ReadBytes(0);
    ASSERT_THAT(empty_start, IsOk());
    EXPECT_TRUE(empty_start->empty());

    absl::StatusOr<security::zip::RustVecU8Wrapper> prefix =
        (*file)->ReadBytes(7);
    ASSERT_THAT(prefix, IsOk());
    EXPECT_EQ(prefix->AsStringView(), "Hello, ");

    absl::StatusOr<security::zip::RustVecU8Wrapper> empty_mid =
        (*file)->ReadBytes(0);
    ASSERT_THAT(empty_mid, IsOk());
    EXPECT_TRUE(empty_mid->empty());

    absl::StatusOr<security::zip::RustVecU8Wrapper> suffix =
        (*file)->ReadBytes(64);
    ASSERT_THAT(suffix, IsOk());
    EXPECT_EQ(suffix->AsStringView(), "world!");

    absl::StatusOr<security::zip::RustVecU8Wrapper> empty_eof =
        (*file)->ReadBytes(0);
    ASSERT_THAT(empty_eof, IsOk());
    EXPECT_TRUE(empty_eof->empty());
  }

  // Seekable archive entry behaves identically.
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(zip_buf->AsStringView());
    ASSERT_THAT(archive, IsOk());
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());

    absl::StatusOr<security::zip::RustVecU8Wrapper> prefix = file->ReadBytes(5);
    ASSERT_THAT(prefix, IsOk());
    EXPECT_EQ(prefix->AsStringView(), "Hello");

    absl::StatusOr<security::zip::RustVecU8Wrapper> empty_mid =
        file->ReadBytes(0);
    ASSERT_THAT(empty_mid, IsOk());
    EXPECT_TRUE(empty_mid->empty());

    absl::StatusOr<security::zip::RustVecU8Wrapper> suffix =
        file->ReadBytes(64);
    ASSERT_THAT(suffix, IsOk());
    EXPECT_EQ(suffix->AsStringView(), ", world!");
  }
}

// The buffer backend's own ReadNextFileWithCompressedSize, on an open reader
// (FileStreamReaderOnTestZip covers the file backend).
TEST(ZipStreamReaderTest, BufferStreamReaderReadsWithCompressedSizeHint) {
  absl::StatusOr<std::string> zip_data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(zip_data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> ref_archive =
      security::zip::ZipArchive::FromBuffer(*zip_data);
  ASSERT_THAT(ref_archive, IsOk());
  absl::StatusOr<security::zip::ZipFile> ref_file1 =
      ref_archive->GetFileByIndex(1);
  ASSERT_THAT(ref_file1, IsOk());
  absl::StatusOr<uint64_t> file1_comp_size = ref_file1->GetCompressedSize();
  ASSERT_THAT(file1_comp_size, IsOk());

  absl::StatusOr<security::zip::BufferedZipStreamReader> reader =
      security::zip::BufferedZipStreamReader::NewFromData(*zip_data);
  ASSERT_THAT(reader, IsOk());
  // A streaming entry must be consumed and released before the next one is
  // read, since the stream has no way to seek past it.
  {
    absl::StatusOr<std::optional<security::zip::ZipFile>> file0_opt =
        reader->ReadNextFile();
    ASSERT_THAT(file0_opt, IsOk());
    ASSERT_TRUE(file0_opt->has_value());
    ASSERT_THAT((*file0_opt)->GetFileData().status(), IsOk());
  }

  absl::StatusOr<std::optional<security::zip::ZipFile>> file1_opt =
      reader->ReadNextFileWithCompressedSize(*file1_comp_size);
  ASSERT_THAT(file1_opt, IsOk());
  ASSERT_TRUE(file1_opt->has_value());
  EXPECT_THAT((*file1_opt)->GetFileName(), IsOkAndHolds(kTestfileNames[1]));
  absl::StatusOr<security::zip::RustVecU8Wrapper> data1 =
      (*file1_opt)->GetFileData();
  ASSERT_THAT(data1, IsOk());
  absl::StatusOr<std::string> ref_data1 = ReadTestFile(kTestfileNames[1]);
  ASSERT_THAT(ref_data1, IsOk());
  EXPECT_EQ(data1->AsStringView(), *ref_data1);
}

// Builds a single stored entry with general-purpose bit 3 set (sizes zeroed in
// the local header and written in the trailing data descriptor), while still
// recording `crc32` in the local header because zip-rs's
// `read_zipfile_from_stream_with_compressed_size` verifies the payload against
// the local header's CRC-32 rather than reading the trailing descriptor
// (conforming streaming writers such as `ZipStreamWriter` set local-header
// CRC-32 to 0 as well and append a data descriptor, so their output must be
// read with seekable `ZipArchive`).
std::string BuildStreamedStoredEntry(absl::string_view name,
                                     absl::string_view data, uint32_t crc32) {
  std::string out;
  out.append("\x50\x4b\x03\x04", 4);   // Local file header signature.
  AppendLittleEndian(20, 2, out);      // Version needed to extract.
  AppendLittleEndian(0x0008, 2, out);  // Flags: bit 3, data descriptor.
  AppendLittleEndian(0, 2, out);       // Compression method: stored.
  AppendLittleEndian(0, 2, out);       // Last modified time.
  AppendLittleEndian(0, 2, out);       // Last modified date.
  AppendLittleEndian(crc32, 4, out);   // CRC-32.
  AppendLittleEndian(0, 4, out);       // Compressed size: in the descriptor.
  AppendLittleEndian(0, 4, out);       // Uncompressed size: in the descriptor.
  AppendLittleEndian(name.size(), 2, out);
  AppendLittleEndian(0, 2, out);  // Extra field length.
  out.append(name);
  out.append(data);
  out.append("\x50\x4b\x07\x08", 4);  // Data descriptor signature.
  AppendLittleEndian(crc32, 4, out);
  AppendLittleEndian(data.size(), 4, out);
  AppendLittleEndian(data.size(), 4, out);
  return out;
}

// The compressed-size hint is what makes a data-descriptor entry readable from
// a stream at all, so these must behave differently with and without it.
TEST(ZipStreamReaderTest, CompressedSizeHintIsRequiredForDataDescriptorEntry) {
  constexpr absl::string_view kName = "file1.txt";
  constexpr absl::string_view kData = "hello world";
  constexpr uint32_t kCrc32 = 0x0d4a1185;  // CRC-32 of "hello world".
  const std::string entry = BuildStreamedStoredEntry(kName, kData, kCrc32);

  // Without the hint the local header carries no size, so the reader refuses
  // the entry rather than guessing.
  {
    absl::StatusOr<security::zip::ZipStreamReader> reader =
        security::zip::ZipStreamReader::FromBuffer(entry);
    ASSERT_THAT(reader, IsOk());
    EXPECT_THAT(reader->ReadNextFile(),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  }

  // With the right hint the entry reads back in full.
  {
    absl::StatusOr<security::zip::ZipStreamReader> reader =
        security::zip::ZipStreamReader::FromBuffer(entry);
    ASSERT_THAT(reader, IsOk());
    absl::StatusOr<std::optional<security::zip::ZipFile>> file =
        reader->ReadNextFileWithCompressedSize(kData.size());
    ASSERT_THAT(file, IsOk());
    ASSERT_TRUE(file->has_value());
    EXPECT_THAT((*file)->GetFileName(), IsOkAndHolds(kName));
    absl::StatusOr<security::zip::RustVecU8Wrapper> data =
        (*file)->GetFileData();
    ASSERT_THAT(data, IsOk());
    EXPECT_EQ(data->AsStringView(), kData);
  }

  // A wrong hint truncates the data, which the CRC check catches.
  {
    absl::StatusOr<security::zip::ZipStreamReader> reader =
        security::zip::ZipStreamReader::FromBuffer(entry);
    ASSERT_THAT(reader, IsOk());
    absl::StatusOr<std::optional<security::zip::ZipFile>> file =
        reader->ReadNextFileWithCompressedSize(kData.size() - 1);
    ASSERT_THAT(file, IsOk());
    ASSERT_TRUE(file->has_value());
    // The CRC mismatch surfaces as an I/O error from the decoder (kInternal).
    EXPECT_THAT((*file)->GetFileData(), StatusIs(absl::StatusCode::kInternal));
  }

  // The same, through the buffer backend directly.
  {
    absl::StatusOr<security::zip::BufferedZipStreamReader> reader =
        security::zip::BufferedZipStreamReader::NewFromData(entry);
    ASSERT_THAT(reader, IsOk());
    EXPECT_THAT(reader->ReadNextFile(),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  }
  {
    absl::StatusOr<security::zip::BufferedZipStreamReader> reader =
        security::zip::BufferedZipStreamReader::NewFromData(entry);
    ASSERT_THAT(reader, IsOk());
    absl::StatusOr<std::optional<security::zip::ZipFile>> file =
        reader->ReadNextFileWithCompressedSize(kData.size());
    ASSERT_THAT(file, IsOk());
    ASSERT_TRUE(file->has_value());
    absl::StatusOr<security::zip::RustVecU8Wrapper> data =
        (*file)->GetFileData();
    ASSERT_THAT(data, IsOk());
    EXPECT_EQ(data->AsStringView(), kData);
  }

  // And through the file backend.
  absl::StatusOr<std::string> path = GetTempFilePathWithRandomName();
  ASSERT_THAT(path, IsOk());
  ASSERT_THAT(WriteFileBytes(*path, entry), IsOk());
  {
    absl::StatusOr<security::zip::FsZipStreamReader> reader =
        security::zip::FsZipStreamReader::NewFromPath(*path);
    ASSERT_THAT(reader, IsOk());
    EXPECT_THAT(reader->ReadNextFile(),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  }
  {
    absl::StatusOr<security::zip::FsZipStreamReader> reader =
        security::zip::FsZipStreamReader::NewFromPath(*path);
    ASSERT_THAT(reader, IsOk());
    absl::StatusOr<std::optional<security::zip::ZipFile>> file =
        reader->ReadNextFileWithCompressedSize(kData.size());
    ASSERT_THAT(file, IsOk());
    ASSERT_TRUE(file->has_value());
    absl::StatusOr<security::zip::RustVecU8Wrapper> data =
        (*file)->GetFileData();
    ASSERT_THAT(data, IsOk());
    EXPECT_EQ(data->AsStringView(), kData);
  }
}

TEST(ZipStreamReaderTest, FileStreamReaderOnTestZip) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::ZipArchive> ref_archive =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(ref_archive, IsOk());
  absl::StatusOr<security::zip::ZipFile> ref_file1 =
      ref_archive->GetFileByIndex(1);
  ASSERT_THAT(ref_file1, IsOk());
  absl::StatusOr<uint64_t> file1_comp_size = ref_file1->GetCompressedSize();
  ASSERT_THAT(file1_comp_size, IsOk());

  absl::StatusOr<security::zip::ZipStreamReader> reader =
      security::zip::ZipStreamReader::FromFile(real_path);
  ASSERT_THAT(reader, IsOk());
  EXPECT_FALSE(reader->IsNone());
  EXPECT_FALSE(reader->IsFinished());

  // First file.
  {
    absl::StatusOr<std::optional<security::zip::ZipFile>> file0_opt =
        reader->ReadNextFile();
    ASSERT_THAT(file0_opt, IsOk());
    ASSERT_TRUE(file0_opt->has_value());
    EXPECT_THAT((*file0_opt)->GetFileName(), IsOkAndHolds(kTestfileNames[0]));
    absl::StatusOr<security::zip::RustVecU8Wrapper> data0 =
        (*file0_opt)->GetFileData();
    ASSERT_THAT(data0, IsOk());
    absl::StatusOr<std::string> ref_data0 = ReadTestFile(kTestfileNames[0]);
    ASSERT_THAT(ref_data0, IsOk());
    EXPECT_EQ(data0->AsStringView(), *ref_data0);
  }

  // Second file with compressed size hint.
  {
    absl::StatusOr<std::optional<security::zip::ZipFile>> file1_opt =
        reader->ReadNextFileWithCompressedSize(*file1_comp_size);
    ASSERT_THAT(file1_opt, IsOk());
    ASSERT_TRUE(file1_opt->has_value());
    EXPECT_THAT((*file1_opt)->GetFileName(), IsOkAndHolds(kTestfileNames[1]));

    std::string accumulated;
    while (true) {
      absl::StatusOr<security::zip::RustVecU8Wrapper> chunk =
          (*file1_opt)->ReadBytes(16);
      ASSERT_THAT(chunk, IsOk());
      if (chunk->AsStringView().empty()) break;
      accumulated.append(chunk->AsStringView());
    }
    absl::StatusOr<std::string> ref_data1 = ReadTestFile(kTestfileNames[1]);
    ASSERT_THAT(ref_data1, IsOk());
    EXPECT_EQ(accumulated, *ref_data1);
  }

  // EOF.
  absl::StatusOr<std::optional<security::zip::ZipFile>> eof_opt =
      reader->ReadNextFile();
  ASSERT_THAT(eof_opt, IsOk());
  EXPECT_FALSE(eof_opt->has_value());
  EXPECT_TRUE(reader->IsFinished());
}

TEST(ZipWriterTest, SeekableWriterSetCommentRoundTrip) {
  // Buffer backend: the comment set before Finish() is in the archive.
  absl::StatusOr<security::zip::ZipWriter> b_writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(b_writer, IsOk());
  EXPECT_TRUE(b_writer->IsSeekPossible());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(b_writer->StartFile("a.txt", options), IsOk());
  ASSERT_THAT(b_writer->WriteData("a"), IsOk());
  ASSERT_THAT(b_writer->SetComment("seekable comment"), IsOk());
  ASSERT_THAT(b_writer->Flush(), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> b_bytes = b_writer->Finish();
  ASSERT_THAT(b_bytes, IsOk());
  absl::StatusOr<security::zip::ZipArchive> b_archive =
      security::zip::ZipArchive::FromBuffer(b_bytes->AsStringView());
  ASSERT_THAT(b_archive, IsOk());
  EXPECT_THAT(b_archive->GetComment(), IsOkAndHolds("seekable comment"));

  // File backend.
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipWriter> fs_writer =
      security::zip::ZipWriter::FromFile(*temp_file_path, /*append=*/false);
  ASSERT_THAT(fs_writer, IsOk());
  EXPECT_TRUE(fs_writer->IsSeekPossible());
  ASSERT_THAT(fs_writer->StartFile("a.txt", options), IsOk());
  ASSERT_THAT(fs_writer->WriteData("a"), IsOk());
  ASSERT_THAT(fs_writer->SetComment("fs seekable comment"), IsOk());
  ASSERT_THAT(fs_writer->Flush(), IsOk());
  ASSERT_THAT(fs_writer->Finish(), IsOk());
  absl::StatusOr<security::zip::ZipArchive> fs_archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(fs_archive, IsOk());
  EXPECT_THAT(fs_archive->GetComment(), IsOkAndHolds("fs seekable comment"));
}

TEST(ZipWriterTest, SeekableWriterRejectsOverlongCommentWithoutTruncating) {
  // zip-rs's set_raw_comment truncates to 65535 bytes and then errors; the
  // wrapper must reject up front so the previous comment survives.
  const std::string too_long(65536, 'x');
  security::zip::ZipWriterFileOptions options;

  absl::StatusOr<security::zip::ZipWriter> b_writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(b_writer, IsOk());
  ASSERT_THAT(b_writer->StartFile("a.txt", options), IsOk());
  ASSERT_THAT(b_writer->WriteData("a"), IsOk());
  ASSERT_THAT(b_writer->SetComment("kept"), IsOk());
  EXPECT_THAT(b_writer->SetComment(too_long),
              StatusIs(absl::StatusCode::kInvalidArgument));
  absl::StatusOr<security::zip::RustVecU8Wrapper> b_bytes = b_writer->Finish();
  ASSERT_THAT(b_bytes, IsOk());
  absl::StatusOr<security::zip::ZipArchive> b_archive =
      security::zip::ZipArchive::FromBuffer(b_bytes->AsStringView());
  ASSERT_THAT(b_archive, IsOk());
  EXPECT_THAT(b_archive->GetComment(), IsOkAndHolds("kept"));

  // File backend, with no previous comment: the archive comment stays empty.
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipWriter> fs_writer =
      security::zip::ZipWriter::FromFile(*temp_file_path, /*append=*/false);
  ASSERT_THAT(fs_writer, IsOk());
  ASSERT_THAT(fs_writer->StartFile("a.txt", options), IsOk());
  ASSERT_THAT(fs_writer->WriteData("a"), IsOk());
  EXPECT_THAT(fs_writer->SetComment(too_long),
              StatusIs(absl::StatusCode::kInvalidArgument));
  ASSERT_THAT(fs_writer->Finish(), IsOk());
  absl::StatusOr<security::zip::ZipArchive> fs_archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(fs_archive, IsOk());
  EXPECT_THAT(fs_archive->GetComment(), IsOkAndHolds(IsEmpty()));
}

TEST(ZipWriterTest, WriterRejectsPathsWithEmbeddedNul) {
  // A path with an embedded NUL must fail with kInvalidArgument instead of
  // being silently truncated at the NUL (which would create a file named "a").
  absl::StatusOr<std::string> prefix = GetTempFilePathWithRandomName();
  ASSERT_THAT(prefix, IsOk());
  std::string nul_path = *prefix;
  nul_path.push_back('\0');
  nul_path += "b.zip";

  EXPECT_THAT(security::zip::ZipWriter::FromFile(nul_path, /*append=*/false),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::FsZipWriter::NewFromPath(nul_path,
                                                      /*append=*/false),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::ZipStreamWriter::FromFile(nul_path),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::FsZipStreamWriter::NewFromPath(nul_path),
              StatusIs(absl::StatusCode::kInvalidArgument));

  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  ASSERT_THAT(
      writer->StartFile("entry.txt", security::zip::ZipWriterFileOptions()),
      IsOk());
  EXPECT_THAT(writer->WriteFileContent(absl::string_view("a\0b", 3)),
              StatusIs(absl::StatusCode::kInvalidArgument));

  EXPECT_THAT(ReadFileBytes(*prefix), StatusIs(absl::StatusCode::kNotFound));
}

TEST(ZipWriterTest, WriterPropagatesPathEntryAndOptionErrors) {
  // Invalid UTF-8 and empty paths fail with kInvalidArgument without creating a
  // mangled U+FFFD file on disk.
  absl::StatusOr<std::string> base_prefix = GetTempFilePathWithRandomName();
  ASSERT_THAT(base_prefix, IsOk());
  const std::string invalid_path =
      absl::StrCat(*base_prefix, "_bad_\xff_seekable.zip");
  const std::string lossy_path =
      absl::StrCat(*base_prefix, "_bad_\xef\xbf\xbd_seekable.zip");
  EXPECT_THAT(security::zip::ZipWriter::FromFile(invalid_path,
                                                 /*append=*/false),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::FsZipWriter::NewFromPath(invalid_path,
                                                      /*append=*/false),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::ZipWriter::FromFile("", /*append=*/false),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::ZipStreamWriter::FromFile(""),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ReadFileBytes(lossy_path), StatusIs(absl::StatusCode::kNotFound));

  // Missing parent directory propagates OS NotFound.
  absl::StatusOr<std::string> missing_parent_dir =
      GetTempFilePathWithRandomName();
  ASSERT_THAT(missing_parent_dir, IsOk());
  const std::string missing_parent_path =
      JoinPath(*missing_parent_dir, "out.zip");
  EXPECT_THAT(security::zip::ZipWriter::FromFile(missing_parent_path,
                                                 /*append=*/false),
              StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(security::zip::ZipWriter::FromFile(missing_parent_path,
                                                 /*append=*/true),
              StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(security::zip::ZipStreamWriter::FromFile(missing_parent_path),
              StatusIs(absl::StatusCode::kNotFound));

  // Out-of-range CompressionMethod discriminant returns kInvalidArgument.
  security::zip::ZipWriterFileOptions bad_options;
  EXPECT_THAT(bad_options.SetCompressionMethod(
                  static_cast<security::zip::CompressionMethod>(99)),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // kLzma is decode-only in zip-rs, so StartFile rejects it with
  // kFailedPrecondition.
  security::zip::ZipWriterFileOptions lzma_options;
  ASSERT_THAT(lzma_options.SetCompressionMethod(
                  security::zip::CompressionMethod::kLzma),
              IsOk());
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  EXPECT_THAT(writer->StartFile("lzma.bin", lzma_options),
              StatusIs(absl::StatusCode::kFailedPrecondition));

  // Invalid UTF-8, duplicate, and overlong (>= 64 KiB) entry names return
  // kInvalidArgument on both StartFile and AddDirectory.
  security::zip::ZipWriterFileOptions options;
  constexpr absl::string_view kInvalidUtf8Name("bad_\xff.txt", 9);
  const std::string overlong_name(65536, 'a');
  EXPECT_THAT(writer->StartFile(kInvalidUtf8Name, options),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->AddDirectory(kInvalidUtf8Name, options),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->StartFile(overlong_name, options),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->AddDirectory(overlong_name, options),
              StatusIs(absl::StatusCode::kInvalidArgument));
  ASSERT_THAT(writer->StartFile("dup.txt", options), IsOk());
  EXPECT_THAT(writer->StartFile("dup.txt", options),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // WriteFileContent propagates kNotFound on missing source file and
  // kInvalidArgument on empty or non-UTF-8 path.
  absl::StatusOr<std::string> missing_src = GetTempFilePathWithRandomName();
  ASSERT_THAT(missing_src, IsOk());
  EXPECT_THAT(writer->WriteFileContent(*missing_src),
              StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(writer->WriteFileContent(""),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(writer->WriteFileContent(kInvalidUtf8Name),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

// Appending to an archive that does not exist (in an existing directory) is
// kNotFound and must not leave an empty file behind; the missing-parent case
// above would pass even if the open created the file.
TEST(ZipWriterTest, AppendToMissingFileReturnsNotFoundWithoutCreatingIt) {
  absl::StatusOr<std::string> missing_zip = GetTempFilePathWithRandomName();
  ASSERT_THAT(missing_zip, IsOk());
  EXPECT_THAT(security::zip::ZipWriter::FromFile(*missing_zip, /*append=*/true),
              StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(
      security::zip::FsZipWriter::NewFromPath(*missing_zip, /*append=*/true),
      StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(ReadFileBytes(*missing_zip),
              StatusIs(absl::StatusCode::kNotFound));
}

// Appending keeps the existing entries and adds the new ones, on both the
// buffer and the file backend; appending to empty data is kInvalidArgument
// (there is no archive to append to).
TEST(ZipWriterTest, AppendAddsEntriesToAnExistingArchive) {
  security::zip::ZipWriterFileOptions options;
  std::string original;
  {
    absl::StatusOr<security::zip::ZipWriter> writer =
        security::zip::ZipWriter::FromBuffer("", /*append=*/false);
    ASSERT_THAT(writer, IsOk());
    ASSERT_THAT(writer->StartFile("first.txt", options), IsOk());
    ASSERT_THAT(writer->WriteData("first"), IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> bytes = writer->Finish();
    ASSERT_THAT(bytes, IsOk());
    original = std::string(bytes->AsStringView());
  }

  const auto verify_two_entries = [&](security::zip::ZipArchive archive) {
    EXPECT_THAT(archive.GetLength(), IsOkAndHolds(2));
    for (const auto& [index, name, data] :
         {std::tuple{0, "first.txt", "first"},
          std::tuple{1, "second.txt", "second"}}) {
      absl::StatusOr<security::zip::ZipFile> file =
          archive.GetFileByIndex(index);
      ASSERT_THAT(file, IsOk());
      EXPECT_THAT(file->GetFileName(), IsOkAndHolds(name));
      absl::StatusOr<security::zip::RustVecU8Wrapper> contents =
          file->GetFileData(/*max_size=*/1 << 20);
      ASSERT_THAT(contents, IsOk());
      EXPECT_EQ(contents->AsStringView(), data);
    }
  };

  {
    absl::StatusOr<security::zip::ZipWriter> writer =
        security::zip::ZipWriter::FromBuffer(original, /*append=*/true);
    ASSERT_THAT(writer, IsOk());
    ASSERT_THAT(writer->StartFile("second.txt", options), IsOk());
    ASSERT_THAT(writer->WriteData("second"), IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> appended = writer->Finish();
    ASSERT_THAT(appended, IsOk());
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(appended->AsStringView());
    ASSERT_THAT(archive, IsOk());
    verify_two_entries(std::move(*archive));
  }
  {
    absl::StatusOr<std::string> path = GetTempFilePathWithRandomName();
    ASSERT_THAT(path, IsOk());
    ASSERT_THAT(WriteFileBytes(*path, original), IsOk());
    absl::StatusOr<security::zip::FsZipWriter> writer =
        security::zip::FsZipWriter::NewFromPath(*path, /*append=*/true);
    ASSERT_THAT(writer, IsOk());
    ASSERT_THAT(writer->StartFile("second.txt", options), IsOk());
    ASSERT_THAT(writer->WriteData("second"), IsOk());
    ASSERT_THAT(writer->Finish(), IsOk());
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromFile(*path);
    ASSERT_THAT(archive, IsOk());
    verify_two_entries(std::move(*archive));
  }

  EXPECT_THAT(security::zip::ZipWriter::FromBuffer("", /*append=*/true),
              StatusIs(absl::StatusCode::kInvalidArgument));
  {
    absl::StatusOr<std::string> empty_path = GetTempFilePathWithRandomName();
    ASSERT_THAT(empty_path, IsOk());
    ASSERT_THAT(WriteFileBytes(*empty_path, ""), IsOk());
    EXPECT_THAT(
        security::zip::FsZipWriter::NewFromPath(*empty_path, /*append=*/true),
        StatusIs(absl::StatusCode::kInvalidArgument));
  }
}

constexpr absl::string_view kFullEntryContent = "full content";

// Builds an in-memory archive holding a 0-byte entry (index 0) and an entry
// with `kFullEntryContent` (index 1) for the no-open-entry tests below.
absl::StatusOr<std::string> BuildEmptyAndFullEntryArchive() {
  ABSL_ASSIGN_OR_RETURN(
      security::zip::ZipWriter writer,
      security::zip::ZipWriter::FromBuffer("", /*append=*/false));
  security::zip::ZipWriterFileOptions options;
  ABSL_RETURN_IF_ERROR(writer.StartFile("empty.txt", options));
  ABSL_RETURN_IF_ERROR(writer.StartFile("full.txt", options));
  ABSL_RETURN_IF_ERROR(writer.WriteData(kFullEntryContent));
  ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper bytes, writer.Finish());
  return std::string(bytes.AsStringView());
}

// Checks that every Write* method of `writer` returns kInternal while no file
// entry is open (before any StartFile() and right after AddDirectory()), also
// for empty data and 0-byte sources (for which zip-rs alone would never fail,
// since nothing is ever written to it), that a non-empty source entry is not
// consumed by the failed call, and that WriteFileContent() keeps its path/open
// error precedence. Returns an error only if the setup steps fail.
template <typename Writer>
absl::Status CheckWritesWithoutOpenEntryReturnInternal(
    Writer& writer, security::zip::ZipArchive& source,
    absl::string_view empty_file_path, absl::string_view missing_file_path) {
  // Before any StartFile().
  EXPECT_THAT(writer.WriteData(""), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(writer.WriteData("data"), StatusIs(absl::StatusCode::kInternal));
  {
    ABSL_ASSIGN_OR_RETURN(security::zip::ZipFile empty_entry,
                          source.GetFileByIndex(0));
    EXPECT_THAT(writer.WriteZipFileContent(empty_entry),
                StatusIs(absl::StatusCode::kInternal));
  }
  {
    ABSL_ASSIGN_OR_RETURN(security::zip::ZipFile full_entry,
                          source.GetFileByIndex(1));
    EXPECT_THAT(writer.WriteZipFileContent(full_entry),
                StatusIs(absl::StatusCode::kInternal));
    // The failed call did not consume the source entry.
    ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper data,
                          full_entry.GetFileData());
    EXPECT_EQ(data.AsStringView(), kFullEntryContent);
  }
  // WriteFileContent: an existing 0-byte file reaches the check, whereas path
  // and open errors keep precedence over it.
  EXPECT_THAT(writer.WriteFileContent(empty_file_path),
              StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(writer.WriteFileContent(missing_file_path),
              StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(writer.WriteFileContent(""),
              StatusIs(absl::StatusCode::kInvalidArgument));
  // Right after AddDirectory().
  security::zip::ZipWriterFileOptions options;
  ABSL_RETURN_IF_ERROR(writer.AddDirectory("d/", options));
  EXPECT_THAT(writer.WriteData(""), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(writer.WriteData("data"), StatusIs(absl::StatusCode::kInternal));
  // With an entry open, the same calls succeed.
  ABSL_RETURN_IF_ERROR(writer.StartFile("f.txt", options));
  ABSL_RETURN_IF_ERROR(writer.WriteData(""));
  ABSL_RETURN_IF_ERROR(writer.WriteFileContent(empty_file_path));
  {
    ABSL_ASSIGN_OR_RETURN(security::zip::ZipFile full_entry,
                          source.GetFileByIndex(1));
    ABSL_RETURN_IF_ERROR(writer.WriteZipFileContent(full_entry));
  }
  return absl::OkStatus();
}

TEST(ZipWriterTest, WritesWithoutAnOpenEntryReturnInternal) {
  absl::StatusOr<std::string> source_bytes = BuildEmptyAndFullEntryArchive();
  ASSERT_THAT(source_bytes, IsOk());
  absl::StatusOr<security::zip::ZipArchive> source =
      security::zip::ZipArchive::FromBuffer(*source_bytes);
  ASSERT_THAT(source, IsOk());
  absl::StatusOr<std::string> empty_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(empty_file_path, IsOk());
  ASSERT_THAT(WriteFileBytes(*empty_file_path, ""), IsOk());
  absl::StatusOr<std::string> missing_file_path =
      GetTempFilePathWithRandomName();
  ASSERT_THAT(missing_file_path, IsOk());

  {
    absl::StatusOr<security::zip::ZipWriter> writer =
        security::zip::ZipWriter::FromBuffer("", /*append=*/false);
    ASSERT_THAT(writer, IsOk());
    EXPECT_THAT(CheckWritesWithoutOpenEntryReturnInternal(
                    *writer, *source, *empty_file_path, *missing_file_path),
                IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> bytes = writer->Finish();
    ASSERT_THAT(bytes, IsOk());
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(bytes->AsStringView());
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetLength(), IsOkAndHolds(2));
  }
  {
    absl::StatusOr<std::string> zip_path = GetTempFilePathWithRandomName();
    ASSERT_THAT(zip_path, IsOk());
    absl::StatusOr<security::zip::ZipWriter> writer =
        security::zip::ZipWriter::FromFile(*zip_path, /*append=*/false);
    ASSERT_THAT(writer, IsOk());
    EXPECT_THAT(CheckWritesWithoutOpenEntryReturnInternal(
                    *writer, *source, *empty_file_path, *missing_file_path),
                IsOk());
    ASSERT_THAT(writer->Finish(), IsOk());
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromFile(*zip_path);
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetLength(), IsOkAndHolds(2));
  }
}

TEST(ZipStreamWriterTest, WritesWithoutAnOpenEntryReturnInternal) {
  absl::StatusOr<std::string> source_bytes = BuildEmptyAndFullEntryArchive();
  ASSERT_THAT(source_bytes, IsOk());
  absl::StatusOr<security::zip::ZipArchive> source =
      security::zip::ZipArchive::FromBuffer(*source_bytes);
  ASSERT_THAT(source, IsOk());
  absl::StatusOr<std::string> empty_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(empty_file_path, IsOk());
  ASSERT_THAT(WriteFileBytes(*empty_file_path, ""), IsOk());
  absl::StatusOr<std::string> missing_file_path =
      GetTempFilePathWithRandomName();
  ASSERT_THAT(missing_file_path, IsOk());

  {
    absl::StatusOr<security::zip::ZipStreamWriter> writer =
        security::zip::ZipStreamWriter::FromBuffer();
    ASSERT_THAT(writer, IsOk());
    EXPECT_THAT(CheckWritesWithoutOpenEntryReturnInternal(
                    *writer, *source, *empty_file_path, *missing_file_path),
                IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> bytes = writer->Finish();
    ASSERT_THAT(bytes, IsOk());
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(bytes->AsStringView());
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetLength(), IsOkAndHolds(2));
  }
  {
    absl::StatusOr<std::string> zip_path = GetTempFilePathWithRandomName();
    ASSERT_THAT(zip_path, IsOk());
    absl::StatusOr<security::zip::ZipStreamWriter> writer =
        security::zip::ZipStreamWriter::FromFile(*zip_path);
    ASSERT_THAT(writer, IsOk());
    EXPECT_THAT(CheckWritesWithoutOpenEntryReturnInternal(
                    *writer, *source, *empty_file_path, *missing_file_path),
                IsOk());
    ASSERT_THAT(writer->Finish(), IsOk());
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromFile(*zip_path);
    ASSERT_THAT(archive, IsOk());
    EXPECT_THAT(archive->GetLength(), IsOkAndHolds(2));
  }
}

// Every stream-reader type exposes the same two entry-reading member functions;
// exercise them on each backend and on the facade.
TEST(ZipStreamReaderTest, ReadNextFileMembersOnEveryReaderType) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<std::string> zip_data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(zip_data, IsOk());
  absl::StatusOr<std::string> ref_data0 = ReadTestFile(kTestfileNames[0]);
  ASSERT_THAT(ref_data0, IsOk());
  absl::StatusOr<std::string> ref_data1 = ReadTestFile(kTestfileNames[1]);
  ASSERT_THAT(ref_data1, IsOk());
  absl::StatusOr<security::zip::ZipArchive> ref_archive =
      security::zip::ZipArchive::FromBuffer(*zip_data);
  ASSERT_THAT(ref_archive, IsOk());
  absl::StatusOr<security::zip::ZipFile> ref_file1 =
      ref_archive->GetFileByIndex(1);
  ASSERT_THAT(ref_file1, IsOk());
  absl::StatusOr<uint64_t> file1_comp_size = ref_file1->GetCompressedSize();
  ASSERT_THAT(file1_comp_size, IsOk());

  auto verify_both_members = [&](auto& stream_reader) -> absl::Status {
    {
      ABSL_ASSIGN_OR_RETURN(std::optional<security::zip::ZipFile> file0,
                            stream_reader.ReadNextFile());
      if (!file0.has_value()) {
        return absl::InternalError("Expected first stream entry");
      }
      ABSL_ASSIGN_OR_RETURN(std::string name0, file0->GetFileName());
      if (name0 != kTestfileNames[0]) {
        return absl::InternalError(
            absl::StrCat("Unexpected first entry name: ", name0));
      }
      ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper data0,
                            file0->GetFileData());
      if (data0.AsStringView() != *ref_data0) {
        return absl::InternalError("First entry content mismatch");
      }
    }
    {
      ABSL_ASSIGN_OR_RETURN(
          std::optional<security::zip::ZipFile> file1,
          stream_reader.ReadNextFileWithCompressedSize(*file1_comp_size));
      if (!file1.has_value()) {
        return absl::InternalError("Expected second stream entry");
      }
      ABSL_ASSIGN_OR_RETURN(std::string name1, file1->GetFileName());
      if (name1 != kTestfileNames[1]) {
        return absl::InternalError(
            absl::StrCat("Unexpected second entry name: ", name1));
      }
      ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper data1,
                            file1->GetFileData());
      if (data1.AsStringView() != *ref_data1) {
        return absl::InternalError("Second entry content mismatch");
      }
    }
    ABSL_ASSIGN_OR_RETURN(std::optional<security::zip::ZipFile> eof,
                          stream_reader.ReadNextFile());
    if (eof.has_value()) {
      return absl::InternalError("Expected EOF after second entry");
    }
    return absl::OkStatus();
  };

  absl::StatusOr<security::zip::FsZipStreamReader> fs_stream_reader =
      security::zip::FsZipStreamReader::NewFromPath(real_path);
  ASSERT_THAT(fs_stream_reader, IsOk());
  EXPECT_THAT(verify_both_members(*fs_stream_reader), IsOk());

  absl::StatusOr<security::zip::BufferedZipStreamReader>
      buffered_stream_reader =
          security::zip::BufferedZipStreamReader::NewFromData(*zip_data);
  ASSERT_THAT(buffered_stream_reader, IsOk());
  EXPECT_THAT(verify_both_members(*buffered_stream_reader), IsOk());

  absl::StatusOr<security::zip::ZipStreamReader> facade_stream_reader =
      security::zip::ZipStreamReader::FromBuffer(*zip_data);
  ASSERT_THAT(facade_stream_reader, IsOk());
  EXPECT_THAT(verify_both_members(*facade_stream_reader), IsOk());
}

TEST(RustVecU8WrapperTest, ContainerInterfaceMethods) {
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());
  ASSERT_THAT(writer->StartFile("hello.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData("Hello, World!"), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> zip_buf = writer->Finish();
  ASSERT_THAT(zip_buf, IsOk());

  // Test RustVecU8Wrapper container-like methods
  EXPECT_FALSE(zip_buf->empty());
  EXPECT_GT(zip_buf->size(), 0);
  EXPECT_NE(zip_buf->data(), nullptr);

  // Test explicit conversion to absl::string_view
  absl::string_view sv(*zip_buf);
  EXPECT_EQ(sv.size(), zip_buf->size());
  EXPECT_EQ(sv.data(), zip_buf->data());

  // Read back and test file data container methods
  absl::StatusOr<security::zip::ZipStreamReader> reader =
      security::zip::ZipStreamReader::FromBuffer(sv);
  ASSERT_THAT(reader, IsOk());
  absl::StatusOr<std::optional<security::zip::ZipFile>> file_opt =
      reader->ReadNextFile();
  ASSERT_THAT(file_opt, IsOk());
  ASSERT_TRUE(file_opt->has_value());
  absl::StatusOr<security::zip::RustVecU8Wrapper> file_data =
      (*file_opt)->GetFileData();
  ASSERT_THAT(file_data, IsOk());
  EXPECT_FALSE(file_data->empty());
  EXPECT_EQ(file_data->size(), 13);
  EXPECT_EQ(std::string(file_data->data(), file_data->size()), "Hello, World!");
  absl::string_view content_sv(*file_data);
  EXPECT_EQ(content_sv, "Hello, World!");
}

TEST(ZipStreamWriterTest, DirectoryAndLargePayloadStreamingRoundtrip) {
  // ZipStreamWriter writes non-seekable archives with data descriptors.
  // The resulting archive has full directory and central directory information
  // readable by ZipArchive.
  absl::StatusOr<security::zip::ZipStreamWriter> writer =
      security::zip::ZipStreamWriter::FromBuffer();
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kDeflated),
      IsOk());

  // Add directory entry
  ASSERT_THAT(writer->AddDirectory("nested_dir/", options), IsOk());

  // Add large file (128 KB)
  std::string large_payload;
  large_payload.resize(128 * 1024);
  for (size_t i = 0; i < large_payload.size(); ++i) {
    large_payload[i] = static_cast<char>((i * 97 + 13) % 256);
  }
  ASSERT_THAT(writer->StartFile("nested_dir/large.bin", options), IsOk());
  ASSERT_THAT(writer->WriteData(large_payload), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> archive_bytes =
      writer->Finish();
  ASSERT_THAT(archive_bytes, IsOk());

  // Verify that ZipArchive reads the central directory written by
  // ZipStreamWriter
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(archive_bytes->AsStringView());
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(archive->GetLength(), IsOkAndHolds(2));

  // First entry: directory
  {
    absl::StatusOr<security::zip::ZipFile> dir_entry =
        archive->GetFileByIndex(0);
    ASSERT_THAT(dir_entry, IsOk());
    EXPECT_THAT(dir_entry->GetFileName(), IsOkAndHolds("nested_dir/"));
    EXPECT_THAT(dir_entry->IsDir(), IsOkAndHolds(true));
  }

  // Second entry: large file
  absl::StatusOr<security::zip::ZipFile> file_entry =
      archive->GetFileByIndex(1);
  ASSERT_THAT(file_entry, IsOk());
  EXPECT_THAT(file_entry->GetFileName(), IsOkAndHolds("nested_dir/large.bin"));
  EXPECT_THAT(file_entry->IsFile(), IsOkAndHolds(true));

  // Read in 16KB chunks
  std::string read_back;
  read_back.reserve(large_payload.size());
  while (true) {
    absl::StatusOr<security::zip::RustVecU8Wrapper> chunk =
        file_entry->ReadBytes(16384);
    ASSERT_THAT(chunk, IsOk());
    if (chunk->empty()) break;
    read_back.append(chunk->data(), chunk->size());
  }
  EXPECT_EQ(read_back, large_payload);
}

TEST(ZipStreamWriterTest,
     StreamingWriterUsesDataDescriptorUnsupportedByStreamReader) {
  // ZipStreamWriter writes non-seekable streams with zeroed local-header
  // CRC-32/sizes and trailing data descriptors.
  // zip-rs's read_zipfile_from_stream explicitly returns UnsupportedArchive
  // (mapped to FAILED_PRECONDITION) when encountering data descriptors, and
  // even read_zipfile_from_stream_with_compressed_size rejects the entry on
  // read because it checks the payload against the zeroed local-header CRC-32.
  absl::StatusOr<security::zip::ZipStreamWriter> writer =
      security::zip::ZipStreamWriter::FromBuffer();
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());
  ASSERT_THAT(writer->StartFile("entry.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData("Streaming data"), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> archive = writer->Finish();
  ASSERT_THAT(archive, IsOk());

  // Reading via ZipStreamReader::ReadNextFile returns FAILED_PRECONDITION.
  absl::StatusOr<security::zip::ZipStreamReader> reader =
      security::zip::ZipStreamReader::FromBuffer(archive->AsStringView());
  ASSERT_THAT(reader, IsOk());
  EXPECT_THAT(reader->ReadNextFile(),
              StatusIs(absl::StatusCode::kFailedPrecondition));

  // The stream can however be read completely via ZipArchive (central
  // directory).
  absl::StatusOr<security::zip::ZipArchive> seekable_reader =
      security::zip::ZipArchive::FromBuffer(archive->AsStringView());
  ASSERT_THAT(seekable_reader, IsOk());
  EXPECT_THAT(seekable_reader->GetLength(), IsOkAndHolds(1));
  absl::StatusOr<security::zip::ZipFile> file =
      seekable_reader->GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());
  absl::StatusOr<uint64_t> comp_size = file->GetCompressedSize();
  ASSERT_THAT(comp_size, IsOk());
  EXPECT_THAT(file->GetFileName(), IsOkAndHolds("entry.txt"));
  absl::StatusOr<security::zip::RustVecU8Wrapper> content = file->GetFileData();
  ASSERT_THAT(content, IsOk());
  EXPECT_EQ(content->AsStringView(), "Streaming data");

  // Even given the exact compressed size, ZipStreamReader cannot read a
  // ZipStreamWriter entry because local-header CRC-32 is 0.
  absl::StatusOr<security::zip::ZipStreamReader> hinted_reader =
      security::zip::ZipStreamReader::FromBuffer(archive->AsStringView());
  ASSERT_THAT(hinted_reader, IsOk());
  absl::StatusOr<std::optional<security::zip::ZipFile>> stream_file =
      hinted_reader->ReadNextFileWithCompressedSize(*comp_size);
  ASSERT_THAT(stream_file, IsOk());
  ASSERT_TRUE(stream_file->has_value());
  EXPECT_THAT((*stream_file)->GetFileData(),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ZipStreamReaderTest, ReadPastEofReturnsNulloptRepeatedly) {
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(writer->StartFile("test.txt", options), IsOk());
  ASSERT_THAT(writer->WriteData("data"), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> archive = writer->Finish();
  ASSERT_THAT(archive, IsOk());

  absl::StatusOr<security::zip::ZipStreamReader> reader =
      security::zip::ZipStreamReader::FromBuffer(archive->AsStringView());
  ASSERT_THAT(reader, IsOk());

  // Read the only file. Dropping f1 advances the stream to the next header.
  {
    absl::StatusOr<std::optional<security::zip::ZipFile>> f1 =
        reader->ReadNextFile();
    ASSERT_THAT(f1, IsOk());
    ASSERT_TRUE(f1->has_value());
    absl::StatusOr<security::zip::RustVecU8Wrapper> data = (*f1)->GetFileData();
    ASSERT_THAT(data, IsOk());
    EXPECT_EQ(data->AsStringView(), "data");
  }

  // Read at EOF returns std::nullopt and sets finished flag.
  absl::StatusOr<std::optional<security::zip::ZipFile>> f2 =
      reader->ReadNextFile();
  ASSERT_THAT(f2, IsOk());
  EXPECT_FALSE(f2->has_value());
  EXPECT_TRUE(reader->IsFinished());

  // Subsequent reads at EOF must return nullopt repeatedly without error.
  absl::StatusOr<std::optional<security::zip::ZipFile>> f3 =
      reader->ReadNextFile();
  ASSERT_THAT(f3, IsOk());
  EXPECT_FALSE(f3->has_value());
  EXPECT_TRUE(reader->IsFinished());
}

TEST(ZipStreamReaderTest, DefaultConstructedStringViewIsHandledSafely) {
  const absl::string_view empty;
  ASSERT_EQ(empty.data(), nullptr);

  EXPECT_THAT(security::zip::ZipArchive::FromBuffer(empty),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::ZipArchive::FromFile(empty),
              StatusIs(absl::StatusCode::kInvalidArgument));

  absl::StatusOr<security::zip::ZipStreamReader> reader =
      security::zip::ZipStreamReader::FromBuffer(empty);
  ASSERT_THAT(reader, IsOk());
  EXPECT_THAT(reader->ReadNextFile(), StatusIs(absl::StatusCode::kInternal));

  EXPECT_THAT(security::zip::ZipStreamReader::FromFile(empty),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ZipStreamReaderTest, PathWithEmbeddedNulIsRejected) {
  const absl::string_view nul_path("a\0b.zip", 7);
  ASSERT_EQ(nul_path.size(), 7);

  EXPECT_THAT(security::zip::ZipArchive::FromFile(nul_path),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::FsZipArchive::NewFromPath(nul_path),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::ZipStreamReader::FromFile(nul_path),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(security::zip::FsZipStreamReader::NewFromPath(nul_path),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

// Helpers shared by the single-active-entry and stream-reader edge-case tests
// below. They return a Status so that the tests themselves do the asserting.

absl::StatusOr<std::string> WriteTempFile(absl::string_view contents) {
  ABSL_ASSIGN_OR_RETURN(std::string path, GetTempFilePathWithRandomName());
  ABSL_RETURN_IF_ERROR(WriteFileBytes(path, contents));
  return path;
}

// Opens `zip_data` over a buffer, or over a temp file holding the same bytes
// when `from_file` is set, so that each test runs against both backends.
absl::StatusOr<security::zip::ZipStreamReader> OpenStreamReader(
    absl::string_view zip_data, bool from_file) {
  if (!from_file) return security::zip::ZipStreamReader::FromBuffer(zip_data);
  ABSL_ASSIGN_OR_RETURN(std::string path, WriteTempFile(zip_data));
  return security::zip::ZipStreamReader::FromFile(path);
}

absl::StatusOr<security::zip::ZipArchive> OpenArchive(
    absl::string_view zip_data, bool from_file) {
  if (!from_file) return security::zip::ZipArchive::FromBuffer(zip_data);
  ABSL_ASSIGN_OR_RETURN(std::string path, WriteTempFile(zip_data));
  return security::zip::ZipArchive::FromFile(path);
}

absl::string_view BackendName(bool from_file) {
  return from_file ? "file backend" : "buffer backend";
}

// Builds an in-memory archive with entries ("entry0", `data0`) and
// ("entry1", `data1`), both written with `method`.
absl::StatusOr<std::string> BuildTwoEntryArchive(
    security::zip::CompressionMethod method, absl::string_view data0,
    absl::string_view data1) {
  ABSL_ASSIGN_OR_RETURN(
      security::zip::ZipWriter writer,
      security::zip::ZipWriter::FromBuffer("", /*append=*/false));
  security::zip::ZipWriterFileOptions options;
  ABSL_RETURN_IF_ERROR(options.SetCompressionMethod(method));
  ABSL_RETURN_IF_ERROR(writer.StartFile("entry0", options));
  ABSL_RETURN_IF_ERROR(writer.WriteData(data0));
  ABSL_RETURN_IF_ERROR(writer.StartFile("entry1", options));
  ABSL_RETURN_IF_ERROR(writer.WriteData(data1));
  ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper bytes, writer.Finish());
  return std::string(bytes.AsStringView());
}

// Returns the offset of the first local entry's payload in `zip_data`: the
// 30-byte local file header followed by the file name and the extra field.
size_t FirstLocalPayloadOffset(absl::string_view zip_data) {
  ABSL_CHECK_GE(zip_data.size(), 30);
  ABSL_CHECK_EQ(zip_data.substr(0, 4),
                absl::string_view("\x50\x4b\x03\x04", 4));
  auto u16 = [zip_data](size_t pos) {
    return static_cast<size_t>(static_cast<uint8_t>(zip_data[pos])) |
           (static_cast<size_t>(static_cast<uint8_t>(zip_data[pos + 1])) << 8);
  };
  return 30 + u16(26) + u16(28);
}

// Builds a two-entry stored archive ("first.bin", "second.txt") whose
// "first.bin" payload is itself a complete local file entry named
// "smuggled.txt". zip-rs rejects a bad entry only after consuming its local
// header, so a stream reader that kept going after such an error would parse
// the smuggled entry as if it were a top-level one. Callers patch the first
// local header (flags at offset 6, compression method at offset 8) to make
// zip-rs reject it.
absl::StatusOr<std::string> BuildArchiveWithSmuggledFirstEntry() {
  std::string smuggled_entry;
  {
    ABSL_ASSIGN_OR_RETURN(
        security::zip::ZipWriter writer,
        security::zip::ZipWriter::FromBuffer("", /*append=*/false));
    security::zip::ZipWriterFileOptions options;
    ABSL_RETURN_IF_ERROR(options.SetCompressionMethod(
        security::zip::CompressionMethod::kStored));
    ABSL_RETURN_IF_ERROR(writer.StartFile("smuggled.txt", options));
    ABSL_RETURN_IF_ERROR(writer.WriteData("smuggled"));
    ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper bytes,
                          writer.Finish());
    const absl::string_view inner = bytes.AsStringView();
    // Keep the local entry (header + name + payload), drop the central
    // directory.
    const size_t cd_pos = inner.find(absl::string_view("\x50\x4b\x01\x02", 4));
    if (cd_pos == absl::string_view::npos) {
      return absl::InternalError("No central directory in inner archive");
    }
    smuggled_entry = std::string(inner.substr(0, cd_pos));
  }

  ABSL_ASSIGN_OR_RETURN(
      security::zip::ZipWriter writer,
      security::zip::ZipWriter::FromBuffer("", /*append=*/false));
  security::zip::ZipWriterFileOptions options;
  ABSL_RETURN_IF_ERROR(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored));
  ABSL_RETURN_IF_ERROR(writer.StartFile("first.bin", options));
  ABSL_RETURN_IF_ERROR(writer.WriteData(smuggled_entry));
  ABSL_RETURN_IF_ERROR(writer.StartFile("second.txt", options));
  ABSL_RETURN_IF_ERROR(writer.WriteData("second"));
  ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper bytes, writer.Finish());
  std::string outer(bytes.AsStringView());
  // The smuggled local header must sit exactly where the stream reader would
  // look for the next header after a rejected "first.bin".
  if (outer.compare(FirstLocalPayloadOffset(outer), 4, "\x50\x4b\x03\x04", 4) !=
      0) {
    return absl::InternalError("Smuggled entry does not start at the payload");
  }
  return outer;
}

// Reads `entry` to the end in `chunk_size` pieces, returning the concatenated
// data or the first error.
absl::StatusOr<std::string> ReadAllInChunks(security::zip::ZipFile& entry,
                                            size_t chunk_size) {
  std::string out;
  while (true) {
    ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper chunk,
                          entry.ReadBytes(chunk_size));
    if (chunk.empty()) return out;
    out.append(chunk.AsStringView());
  }
}

TEST(ZipActiveEntryTest, ArchiveRefusesSecondEntryWhileOneIsOpen) {
  absl::StatusOr<std::string> zip_data = BuildTwoEntryArchive(
      security::zip::CompressionMethod::kStored, "zero", "one");
  ASSERT_THAT(zip_data, IsOk());
  for (bool from_file : {false, true}) {
    SCOPED_TRACE(BackendName(from_file));
    absl::StatusOr<security::zip::ZipArchive> archive =
        OpenArchive(*zip_data, from_file);
    ASSERT_THAT(archive, IsOk());
    {
      absl::StatusOr<security::zip::ZipFile> file0 = archive->GetFileByIndex(0);
      ASSERT_THAT(file0, IsOk());
      EXPECT_THAT(archive->GetFileByIndex(1),
                  StatusIs(absl::StatusCode::kFailedPrecondition,
                           HasSubstr("still open")));
      EXPECT_THAT(archive->GetFileByIndexRaw(1),
                  StatusIs(absl::StatusCode::kFailedPrecondition));
      // Re-opening the same index is refused as well.
      EXPECT_THAT(archive->GetFileByIndex(0),
                  StatusIs(absl::StatusCode::kFailedPrecondition));
      // Accessors that do not open an entry are unaffected, and so is the
      // entry that is already open.
      EXPECT_THAT(archive->GetLength(), IsOkAndHolds(2));
      absl::StatusOr<security::zip::RustVecU8Wrapper> data0 =
          file0->GetFileData();
      ASSERT_THAT(data0, IsOk());
      EXPECT_EQ(data0->AsStringView(), "zero");
    }
    // Once the first entry is destroyed the next one opens normally.
    absl::StatusOr<security::zip::ZipFile> file1 = archive->GetFileByIndex(1);
    ASSERT_THAT(file1, IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> data1 =
        file1->GetFileData();
    ASSERT_THAT(data1, IsOk());
    EXPECT_EQ(data1->AsStringView(), "one");
  }
}

// The facade delegates to the backends; make sure the backends enforce the
// rule when used directly too.
TEST(ZipActiveEntryTest, BackendArchivesRefuseSecondEntryWhileOneIsOpen) {
  absl::StatusOr<std::string> zip_data = BuildTwoEntryArchive(
      security::zip::CompressionMethod::kStored, "zero", "one");
  ASSERT_THAT(zip_data, IsOk());
  {
    absl::StatusOr<security::zip::BufferedZipArchive> archive =
        security::zip::BufferedZipArchive::NewFromData(*zip_data);
    ASSERT_THAT(archive, IsOk());
    absl::StatusOr<security::zip::ZipFile> file0 = archive->GetFileByIndex(0);
    ASSERT_THAT(file0, IsOk());
    EXPECT_THAT(archive->GetFileByIndex(1),
                StatusIs(absl::StatusCode::kFailedPrecondition));
    EXPECT_THAT(archive->GetFileByIndexRaw(1),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  }
  {
    absl::StatusOr<std::string> path = WriteTempFile(*zip_data);
    ASSERT_THAT(path, IsOk());
    absl::StatusOr<security::zip::FsZipArchive> archive =
        security::zip::FsZipArchive::NewFromPath(*path);
    ASSERT_THAT(archive, IsOk());
    absl::StatusOr<security::zip::ZipFile> file0 =
        archive->GetFileByIndexRaw(0);
    ASSERT_THAT(file0, IsOk());
    EXPECT_THAT(archive->GetFileByIndex(1),
                StatusIs(absl::StatusCode::kFailedPrecondition));
    EXPECT_THAT(archive->GetFileByIndexRaw(1),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  }
}

TEST(ZipActiveEntryTest, StreamReaderRefusesSecondEntryWhileOneIsOpen) {
  absl::StatusOr<std::string> zip_data =
      BuildTwoEntryArchive(security::zip::CompressionMethod::kDeflated,
                           "zero zero zero", "one one one");
  ASSERT_THAT(zip_data, IsOk());
  for (bool from_file : {false, true}) {
    SCOPED_TRACE(BackendName(from_file));
    absl::StatusOr<security::zip::ZipStreamReader> reader =
        OpenStreamReader(*zip_data, from_file);
    ASSERT_THAT(reader, IsOk());
    absl::StatusOr<std::optional<security::zip::ZipFile>> entry =
        reader->ReadNextFile();
    ASSERT_THAT(entry, IsOk());
    ASSERT_TRUE(entry->has_value());
    EXPECT_THAT((*entry)->GetFileName(), IsOkAndHolds("entry0"));

    // `entry = reader.ReadNextFile()` evaluates the call while the previous
    // entry is still alive, so it is refused and the stream is left intact.
    absl::StatusOr<std::optional<security::zip::ZipFile>> overlapping =
        reader->ReadNextFile();
    EXPECT_THAT(overlapping, StatusIs(absl::StatusCode::kFailedPrecondition,
                                      HasSubstr("still open")));
    EXPECT_THAT(reader->ReadNextFileWithCompressedSize(1),
                StatusIs(absl::StatusCode::kFailedPrecondition));
    EXPECT_FALSE(reader->IsFinished());
    EXPECT_FALSE(reader->IsNone());

    // Releasing the first entry (unread, so its bytes are drained on
    // destruction) lets the next one through with its content intact.
    entry->reset();
    entry = reader->ReadNextFile();
    ASSERT_THAT(entry, IsOk());
    ASSERT_TRUE(entry->has_value());
    EXPECT_THAT((*entry)->GetFileName(), IsOkAndHolds("entry1"));
    absl::StatusOr<security::zip::RustVecU8Wrapper> data1 =
        (*entry)->GetFileData();
    ASSERT_THAT(data1, IsOk());
    EXPECT_EQ(data1->AsStringView(), "one one one");

    entry->reset();
    entry = reader->ReadNextFile();
    ASSERT_THAT(entry, IsOk());
    EXPECT_FALSE(entry->has_value());
    EXPECT_TRUE(reader->IsFinished());
  }
}

TEST(ZipActiveEntryTest, MovingAnEntryMovesTheGuardWithIt) {
  absl::StatusOr<std::string> zip_data = BuildTwoEntryArchive(
      security::zip::CompressionMethod::kStored, "zero", "one");
  ASSERT_THAT(zip_data, IsOk());

  // Move construction: destroying the moved-from object does not unblock the
  // archive; destroying the moved-to object does.
  {
    absl::StatusOr<security::zip::ZipArchive> archive =
        security::zip::ZipArchive::FromBuffer(*zip_data);
    ASSERT_THAT(archive, IsOk());
    std::optional<security::zip::ZipFile> moved_to;
    {
      absl::StatusOr<security::zip::ZipFile> moved_from =
          archive->GetFileByIndex(0);
      ASSERT_THAT(moved_from, IsOk());
      moved_to.emplace(std::move(*moved_from));
    }
    EXPECT_THAT(archive->GetFileByIndex(1),
                StatusIs(absl::StatusCode::kFailedPrecondition));
    EXPECT_THAT(moved_to->GetFileName(), IsOkAndHolds("entry0"));
    moved_to.reset();
    EXPECT_THAT(archive->GetFileByIndex(1).status(), IsOk());
  }

  // Move assignment over an engaged entry releases the destination's archive
  // and keeps the source's archive blocked. The source must be left empty:
  // Crubit's generated move assignment swaps the two Rust values, so a
  // defaulted operator= would leave `entry_b` holding `entry_a`'s old entry
  // (a live `&mut` borrow of `archive_a`) with no guard.
  for (bool from_file : {false, true}) {
    SCOPED_TRACE(BackendName(from_file));
    absl::StatusOr<security::zip::ZipArchive> archive_a =
        OpenArchive(*zip_data, from_file);
    ASSERT_THAT(archive_a, IsOk());
    absl::StatusOr<security::zip::ZipArchive> archive_b =
        OpenArchive(*zip_data, from_file);
    ASSERT_THAT(archive_b, IsOk());
    absl::StatusOr<security::zip::ZipFile> entry_a =
        archive_a->GetFileByIndex(0);
    ASSERT_THAT(entry_a, IsOk());
    absl::StatusOr<security::zip::ZipFile> entry_b =
        archive_b->GetFileByIndex(1);
    ASSERT_THAT(entry_b, IsOk());
    *entry_a = std::move(*entry_b);
    // NOLINTBEGIN(bugprone-use-after-move): testing the post-move contract.
    EXPECT_TRUE(entry_b->IsNone());
    EXPECT_THAT(entry_b->GetFileName(), StatusIs(absl::StatusCode::kInternal));
    // NOLINTEND(bugprone-use-after-move)
    EXPECT_THAT(archive_a->GetFileByIndex(1).status(), IsOk());
    EXPECT_THAT(archive_b->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kFailedPrecondition));
    EXPECT_THAT(entry_a->GetFileName(), IsOkAndHolds("entry1"));
    // Self-move-assignment keeps the entry intact.
    security::zip::ZipFile& entry_a_alias = *entry_a;
    *entry_a = std::move(entry_a_alias);
    EXPECT_THAT(entry_a->GetFileName(), IsOkAndHolds("entry1"));
    EXPECT_THAT(archive_b->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  }
}

TEST(ZipActiveEntryTest, MoveAssigningAStreamEntryDrainsTheOverwrittenEntry) {
  absl::StatusOr<std::string> zip_data =
      BuildTwoEntryArchive(security::zip::CompressionMethod::kDeflated,
                           std::string(100000, 'a'), std::string(100000, 'b'));
  ASSERT_THAT(zip_data, IsOk());
  for (bool from_file : {false, true}) {
    SCOPED_TRACE(BackendName(from_file));
    absl::StatusOr<security::zip::ZipStreamReader> reader_a =
        OpenStreamReader(*zip_data, from_file);
    ASSERT_THAT(reader_a, IsOk());
    absl::StatusOr<security::zip::ZipStreamReader> reader_b =
        OpenStreamReader(*zip_data, from_file);
    ASSERT_THAT(reader_b, IsOk());
    absl::StatusOr<std::optional<security::zip::ZipFile>> entry_a =
        reader_a->ReadNextFile();
    ASSERT_THAT(entry_a, IsOk());
    absl::StatusOr<std::optional<security::zip::ZipFile>> entry_b =
        reader_b->ReadNextFile();
    ASSERT_THAT(entry_b, IsOk());
    ASSERT_TRUE(entry_a->has_value());
    ASSERT_TRUE(entry_b->has_value());
    // Overwriting the unread `entry_a` must drop it, which drains its
    // compressed bytes from `reader_a` before `reader_a` is marked free.
    **entry_a = std::move(**entry_b);
    EXPECT_TRUE((*entry_b)->IsNone());  // NOLINT(bugprone-use-after-move)
    EXPECT_THAT((*entry_a)->GetFileName(), IsOkAndHolds("entry0"));
    absl::StatusOr<std::optional<security::zip::ZipFile>> next_a =
        reader_a->ReadNextFile();
    ASSERT_THAT(next_a, IsOk());
    ASSERT_TRUE(next_a->has_value());
    EXPECT_THAT((*next_a)->GetFileName(), IsOkAndHolds("entry1"));
    EXPECT_THAT(reader_b->ReadNextFile(),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  }
}

TEST(ZipPreconditionTest, MoveAssigningOverAnOpenHandleLeavesTheSourceEmpty) {
  absl::StatusOr<std::string> zip_data = BuildTwoEntryArchive(
      security::zip::CompressionMethod::kStored, "zero", "one");
  ASSERT_THAT(zip_data, IsOk());
  {
    SCOPED_TRACE("reader backend");
    StringReaderState state_a;
    StringReaderState state_b;
    absl::StatusOr<security::zip::ZipArchive> archive_a =
        security::zip::ZipArchive::FromReader(MakeReader(*zip_data, &state_a));
    ASSERT_THAT(archive_a, IsOk());
    absl::StatusOr<security::zip::ZipArchive> archive_b =
        security::zip::ZipArchive::FromReader(MakeReader(*zip_data, &state_b));
    ASSERT_THAT(archive_b, IsOk());
    absl::StatusOr<security::zip::ZipFile> entry_a =
        archive_a->GetFileByIndex(0);
    ASSERT_THAT(entry_a, IsOk());
    absl::StatusOr<security::zip::ZipFile> entry_b =
        archive_b->GetFileByIndex(1);
    ASSERT_THAT(entry_b, IsOk());
    *entry_a = std::move(*entry_b);
    EXPECT_TRUE(entry_b->IsNone());  // NOLINT(bugprone-use-after-move)
    EXPECT_THAT(archive_a->GetFileByIndex(1).status(), IsOk());
    EXPECT_THAT(archive_b->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kFailedPrecondition));
    EXPECT_THAT(entry_a->GetFileName(), IsOkAndHolds("entry1"));

    *archive_a = std::move(*archive_b);
    // NOLINTBEGIN(bugprone-use-after-move): testing the post-move contract.
    EXPECT_TRUE(archive_b->IsNone());
    EXPECT_THAT(archive_b->GetLength(),
                StatusIs(absl::StatusCode::kFailedPrecondition));
    // NOLINTEND(bugprone-use-after-move)
    EXPECT_THAT(archive_a->GetLength(), IsOkAndHolds(2));
    // `archive_a` now owns `archive_b`'s entry slot, which `entry_a` holds.
    EXPECT_THAT(archive_a->GetFileByIndex(0),
                StatusIs(absl::StatusCode::kFailedPrecondition));
  }
  for (bool from_file : {false, true}) {
    SCOPED_TRACE(BackendName(from_file));
    {
      absl::StatusOr<security::zip::ZipArchive> archive_a =
          OpenArchive(*zip_data, from_file);
      ASSERT_THAT(archive_a, IsOk());
      absl::StatusOr<security::zip::ZipArchive> archive_b =
          OpenArchive(*zip_data, from_file);
      ASSERT_THAT(archive_b, IsOk());
      *archive_a = std::move(*archive_b);
      // NOLINTBEGIN(bugprone-use-after-move): testing the post-move contract.
      EXPECT_TRUE(archive_b->IsNone());
      EXPECT_THAT(archive_b->GetLength(),
                  StatusIs(absl::StatusCode::kFailedPrecondition));
      // NOLINTEND(bugprone-use-after-move)
      EXPECT_THAT(archive_a->GetLength(), IsOkAndHolds(2));
      // The moved-to archive keeps enforcing entry exclusivity.
      absl::StatusOr<security::zip::ZipFile> entry =
          archive_a->GetFileByIndex(0);
      ASSERT_THAT(entry, IsOk());
      EXPECT_THAT(archive_a->GetFileByIndex(1),
                  StatusIs(absl::StatusCode::kFailedPrecondition));
    }
    {
      absl::StatusOr<security::zip::ZipStreamReader> reader_a =
          OpenStreamReader(*zip_data, from_file);
      ASSERT_THAT(reader_a, IsOk());
      absl::StatusOr<security::zip::ZipStreamReader> reader_b =
          OpenStreamReader(*zip_data, from_file);
      ASSERT_THAT(reader_b, IsOk());
      *reader_a = std::move(*reader_b);
      // NOLINTBEGIN(bugprone-use-after-move): testing the post-move contract.
      EXPECT_TRUE(reader_b->IsNone());
      EXPECT_THAT(reader_b->ReadNextFile(),
                  StatusIs(absl::StatusCode::kFailedPrecondition));
      // NOLINTEND(bugprone-use-after-move)
      absl::StatusOr<std::optional<security::zip::ZipFile>> entry =
          reader_a->ReadNextFile();
      ASSERT_THAT(entry, IsOk());
      ASSERT_TRUE(entry->has_value());
      EXPECT_THAT((*entry)->GetFileName(), IsOkAndHolds("entry0"));
      EXPECT_THAT(reader_a->ReadNextFile(),
                  StatusIs(absl::StatusCode::kFailedPrecondition));
    }
  }
}

TEST(ZipStreamReaderTest, EndOfStreamResultDoesNotBlockTheReader) {
  absl::StatusOr<std::string> zip_data = BuildTwoEntryArchive(
      security::zip::CompressionMethod::kStored, "zero", "one");
  ASSERT_THAT(zip_data, IsOk());
  for (bool from_file : {false, true}) {
    SCOPED_TRACE(BackendName(from_file));
    absl::StatusOr<security::zip::ZipStreamReader> reader =
        OpenStreamReader(*zip_data, from_file);
    ASSERT_THAT(reader, IsOk());
    for (absl::string_view expected_name : {"entry0", "entry1"}) {
      absl::StatusOr<std::optional<security::zip::ZipFile>> entry =
          reader->ReadNextFile();
      ASSERT_THAT(entry, IsOk());
      ASSERT_TRUE(entry->has_value());
      EXPECT_THAT((*entry)->GetFileName(), IsOkAndHolds(expected_name));
    }
    // A std::nullopt result holds no entry, so it must not count as an open
    // one: later calls keep returning std::nullopt rather than
    // kFailedPrecondition, even while the optional is still in scope.
    absl::StatusOr<std::optional<security::zip::ZipFile>> eof =
        reader->ReadNextFile();
    ASSERT_THAT(eof, IsOk());
    EXPECT_FALSE(eof->has_value());
    EXPECT_TRUE(reader->IsFinished());
    absl::StatusOr<std::optional<security::zip::ZipFile>> eof_again =
        reader->ReadNextFile();
    ASSERT_THAT(eof_again, IsOk());
    EXPECT_FALSE(eof_again->has_value());
  }
}

TEST(ZipStreamReaderTest, EmptyArchiveYieldsNulloptImmediately) {
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> empty_zip = writer->Finish();
  ASSERT_THAT(empty_zip, IsOk());
  ASSERT_FALSE(
      empty_zip->empty());  // Just the end-of-central-directory record.

  for (bool from_file : {false, true}) {
    SCOPED_TRACE(BackendName(from_file));
    absl::StatusOr<security::zip::ZipStreamReader> reader =
        OpenStreamReader(empty_zip->AsStringView(), from_file);
    ASSERT_THAT(reader, IsOk());
    EXPECT_FALSE(reader->IsFinished());
    absl::StatusOr<std::optional<security::zip::ZipFile>> first =
        reader->ReadNextFile();
    ASSERT_THAT(first, IsOk());
    EXPECT_FALSE(first->has_value());
    EXPECT_TRUE(reader->IsFinished());
    absl::StatusOr<std::optional<security::zip::ZipFile>> second =
        reader->ReadNextFile();
    ASSERT_THAT(second, IsOk());
    EXPECT_FALSE(second->has_value());
    EXPECT_TRUE(reader->IsFinished());
  }
}

TEST(ZipStreamReaderTest, DroppingUnreadOrPartiallyReadEntryAdvancesToNext) {
  std::string data0;
  for (int i = 0; i < 50; ++i) data0 += "0123456789";
  constexpr absl::string_view kData1 = "second entry payload";
  for (security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    SCOPED_TRACE(absl::StrCat("method ", static_cast<int>(method)));
    absl::StatusOr<std::string> zip_data =
        BuildTwoEntryArchive(method, data0, kData1);
    ASSERT_THAT(zip_data, IsOk());
    for (bool from_file : {false, true}) {
      SCOPED_TRACE(BackendName(from_file));

      // Entry 0 destroyed without reading a single byte.
      {
        absl::StatusOr<security::zip::ZipStreamReader> reader =
            OpenStreamReader(*zip_data, from_file);
        ASSERT_THAT(reader, IsOk());
        {
          absl::StatusOr<std::optional<security::zip::ZipFile>> entry0 =
              reader->ReadNextFile();
          ASSERT_THAT(entry0, IsOk());
          ASSERT_TRUE(entry0->has_value());
          EXPECT_THAT((*entry0)->GetFileName(), IsOkAndHolds("entry0"));
        }
        absl::StatusOr<std::optional<security::zip::ZipFile>> entry1 =
            reader->ReadNextFile();
        ASSERT_THAT(entry1, IsOk());
        ASSERT_TRUE(entry1->has_value());
        EXPECT_THAT((*entry1)->GetFileName(), IsOkAndHolds("entry1"));
        absl::StatusOr<security::zip::RustVecU8Wrapper> data1 =
            (*entry1)->GetFileData();
        ASSERT_THAT(data1, IsOk());
        EXPECT_EQ(data1->AsStringView(), kData1);
      }

      // Entry 0 destroyed after a partial ReadBytes(5).
      {
        absl::StatusOr<security::zip::ZipStreamReader> reader =
            OpenStreamReader(*zip_data, from_file);
        ASSERT_THAT(reader, IsOk());
        {
          absl::StatusOr<std::optional<security::zip::ZipFile>> entry0 =
              reader->ReadNextFile();
          ASSERT_THAT(entry0, IsOk());
          ASSERT_TRUE(entry0->has_value());
          absl::StatusOr<security::zip::RustVecU8Wrapper> prefix =
              (*entry0)->ReadBytes(5);
          ASSERT_THAT(prefix, IsOk());
          EXPECT_EQ(prefix->AsStringView(), "01234");
        }
        absl::StatusOr<std::optional<security::zip::ZipFile>> entry1 =
            reader->ReadNextFile();
        ASSERT_THAT(entry1, IsOk());
        ASSERT_TRUE(entry1->has_value());
        EXPECT_THAT((*entry1)->GetFileName(), IsOkAndHolds("entry1"));
        EXPECT_THAT(ReadAllInChunks(**entry1, 7), IsOkAndHolds(kData1));
        entry1->reset();
        absl::StatusOr<std::optional<security::zip::ZipFile>> eof =
            reader->ReadNextFile();
        ASSERT_THAT(eof, IsOk());
        EXPECT_FALSE(eof->has_value());
      }
    }
  }
}

TEST(ZipStreamReaderTest, ReadErrorIsStickyAfterEncryptedOrUnsupportedEntry) {
  absl::StatusOr<std::string> base = BuildArchiveWithSmuggledFirstEntry();
  ASSERT_THAT(base, IsOk());

  // The unpatched archive is well-formed: both entries read back.
  {
    absl::StatusOr<security::zip::ZipStreamReader> reader =
        security::zip::ZipStreamReader::FromBuffer(*base);
    ASSERT_THAT(reader, IsOk());
    for (absl::string_view expected_name : {"first.bin", "second.txt"}) {
      absl::StatusOr<std::optional<security::zip::ZipFile>> entry =
          reader->ReadNextFile();
      ASSERT_THAT(entry, IsOk());
      ASSERT_TRUE(entry->has_value());
      EXPECT_THAT((*entry)->GetFileName(), IsOkAndHolds(expected_name));
    }
  }

  struct PatchCase {
    absl::string_view name;
    size_t offset;  // In the first local file header.
    char value;
    absl::StatusCode first_error;
  };
  const PatchCase kCases[] = {
      // General-purpose bit 0: encrypted.
      {"encrypted", 6, 0x01, absl::StatusCode::kFailedPrecondition},
      // Compression method 99 (unsupported).
      {"unsupported method", 8, 99, absl::StatusCode::kUnimplemented},
  };
  for (const PatchCase& patch : kCases) {
    SCOPED_TRACE(patch.name);
    std::string zip_data = *base;
    zip_data[patch.offset] = patch.value;
    for (bool from_file : {false, true}) {
      SCOPED_TRACE(BackendName(from_file));
      absl::StatusOr<security::zip::ZipStreamReader> reader =
          OpenStreamReader(zip_data, from_file);
      ASSERT_THAT(reader, IsOk());
      EXPECT_THAT(reader->ReadNextFile(), StatusIs(patch.first_error));
      EXPECT_FALSE(reader->IsFinished());
      EXPECT_FALSE(reader->IsNone());

      // zip-rs has consumed "first.bin"'s local header and left the stream at
      // its payload, which starts with the smuggled local header. A reader
      // that kept going would now return "smuggled.txt"; instead every later
      // call is refused.
      EXPECT_THAT(reader->ReadNextFile(),
                  StatusIs(absl::StatusCode::kFailedPrecondition,
                           HasSubstr("unusable after an earlier read error")));
      EXPECT_THAT(reader->ReadNextFileWithCompressedSize(8),
                  StatusIs(absl::StatusCode::kFailedPrecondition));
      EXPECT_FALSE(reader->IsFinished());
      EXPECT_FALSE(reader->IsNone());
    }
  }
}

TEST(ZipStreamReaderTest, CorruptedPayloadByteIsReportedAsInternal) {
  std::string data0;
  for (int i = 0; i < 50; ++i) data0 += "0123456789";
  for (security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    SCOPED_TRACE(absl::StrCat("method ", static_cast<int>(method)));
    absl::StatusOr<std::string> zip_data =
        BuildTwoEntryArchive(method, data0, "one");
    ASSERT_THAT(zip_data, IsOk());
    // Flip a byte inside entry 0's payload; the local header stays intact so
    // ReadNextFile() succeeds and the damage only shows while reading data.
    (*zip_data)[FirstLocalPayloadOffset(*zip_data) + 3] ^= 0x55;

    for (bool from_file : {false, true}) {
      SCOPED_TRACE(BackendName(from_file));
      // Chunked reads: the loop ends with kInternal (CRC-32 mismatch at end
      // of entry for stored data, a decoder error or CRC-32 mismatch for
      // deflated data) rather than with an empty chunk.
      {
        absl::StatusOr<security::zip::ZipStreamReader> reader =
            OpenStreamReader(*zip_data, from_file);
        ASSERT_THAT(reader, IsOk());
        absl::StatusOr<std::optional<security::zip::ZipFile>> entry =
            reader->ReadNextFile();
        ASSERT_THAT(entry, IsOk());
        ASSERT_TRUE(entry->has_value());
        EXPECT_THAT(ReadAllInChunks(**entry, 7),
                    StatusIs(absl::StatusCode::kInternal));
      }
      // Whole-entry read.
      {
        absl::StatusOr<security::zip::ZipStreamReader> reader =
            OpenStreamReader(*zip_data, from_file);
        ASSERT_THAT(reader, IsOk());
        absl::StatusOr<std::optional<security::zip::ZipFile>> entry =
            reader->ReadNextFile();
        ASSERT_THAT(entry, IsOk());
        ASSERT_TRUE(entry->has_value());
        EXPECT_THAT((*entry)->GetFileData(),
                    StatusIs(absl::StatusCode::kInternal));
      }
    }
  }
}

// NOLINTBEGIN(bugprone-use-after-move)
TEST(ZipPreconditionTest, MovedFromZipStreamReaderReturnsFailedPrecondition) {
  absl::StatusOr<security::zip::ZipStreamReader> reader =
      security::zip::ZipStreamReader::FromBuffer("");
  ASSERT_THAT(reader, IsOk());
  EXPECT_FALSE(reader->IsNone());

  security::zip::ZipStreamReader moved_reader = std::move(*reader);
  EXPECT_TRUE(reader->IsNone());
  EXPECT_FALSE(moved_reader.IsNone());

  EXPECT_THAT(reader->ReadNextFile(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(reader->ReadNextFileWithCompressedSize(10),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}

// `ZipStreamReader` delegates to the backend, so also exercise each backend's
// own guard directly.
TEST(ZipPreconditionTest,
     MovedFromBufferedZipStreamReaderReturnsFailedPrecondition) {
  absl::StatusOr<security::zip::BufferedZipStreamReader> reader =
      security::zip::BufferedZipStreamReader::NewFromData("");
  ASSERT_THAT(reader, IsOk());
  EXPECT_FALSE(reader->IsNone());

  security::zip::BufferedZipStreamReader moved_reader = std::move(*reader);
  EXPECT_TRUE(reader->IsNone());
  EXPECT_FALSE(moved_reader.IsNone());

  EXPECT_THAT(reader->ReadNextFile(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(reader->ReadNextFileWithCompressedSize(10),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}

TEST(ZipPreconditionTest, MovedFromFsZipStreamReaderReturnsFailedPrecondition) {
  absl::StatusOr<security::zip::FsZipStreamReader> reader =
      security::zip::FsZipStreamReader::NewFromPath(
          GetTestFilePath(kTestZipFile));
  ASSERT_THAT(reader, IsOk());
  EXPECT_FALSE(reader->IsNone());

  security::zip::FsZipStreamReader moved_reader = std::move(*reader);
  EXPECT_TRUE(reader->IsNone());
  EXPECT_FALSE(moved_reader.IsNone());

  EXPECT_THAT(reader->ReadNextFile(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_THAT(reader->ReadNextFileWithCompressedSize(10),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}

// Moves `archive` out and checks the post-move contract of every accessor on
// the moved-from object, for all three archive types. Returns the first
// violated expectation (naming the offending accessor) so that call sites can
// simply check the result with `EXPECT_THAT(..., IsOk())`.
template <typename ArchiveT>
absl::Status VerifyMovedFromArchiveReturnsFailedPrecondition(ArchiveT archive) {
  if (archive.IsNone()) {
    return absl::InternalError("Archive is none before being moved from");
  }

  ArchiveT moved_archive = std::move(archive);
  if (!archive.IsNone()) {
    return absl::InternalError("Moved-from archive is not none");
  }
  if (moved_archive.IsNone()) {
    return absl::InternalError("Move-constructed archive is none");
  }

  const std::pair<absl::string_view, absl::Status> moved_from_results[] = {
      {"GetLength", archive.GetLength().status()},
      {"GetComment", archive.GetComment().status()},
      {"GetFileByIndex", archive.GetFileByIndex(0).status()},
      {"GetFileByIndexRaw", archive.GetFileByIndexRaw(0).status()},
      {"GetEntryMetadata", archive.GetEntryMetadata(0).status()},
  };
  for (const auto& [accessor, status] : moved_from_results) {
    if (status.code() != absl::StatusCode::kFailedPrecondition) {
      return absl::InternalError(
          absl::StrCat(accessor, " on a moved-from archive returned ",
                       status.ToString(), " instead of kFailedPrecondition"));
    }
  }

  // moved_archive should still work.
  ABSL_RETURN_IF_ERROR(moved_archive.GetLength().status());
  ABSL_RETURN_IF_ERROR(moved_archive.GetFileByIndex(0).status());
  ABSL_RETURN_IF_ERROR(moved_archive.GetEntryMetadata(0).status());
  return absl::OkStatus();
}

TEST(ZipPreconditionTest, MovedFromZipArchiveReturnsFailedPrecondition) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(real_path);
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(
      VerifyMovedFromArchiveReturnsFailedPrecondition(std::move(*archive)),
      IsOk());
  // Only the file-backed archives offer TryClone, so it is checked here rather
  // than in the shared helper.
  EXPECT_THAT(archive->TryClone(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}

TEST(ZipPreconditionTest,
     MovedFromBufferedZipArchiveViaFacadeReturnsFailedPrecondition) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromBuffer(*data);
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(
      VerifyMovedFromArchiveReturnsFailedPrecondition(std::move(*archive)),
      IsOk());
  // A buffer-backed archive reports TryClone as unsupported before it looks at
  // whether it was moved from.
  EXPECT_THAT(archive->TryClone(), StatusIs(absl::StatusCode::kUnimplemented));
}

TEST(ZipPreconditionTest,
     MovedFromBufferedZipArchiveReturnsFailedPrecondition) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  absl::StatusOr<security::zip::BufferedZipArchive> archive =
      security::zip::BufferedZipArchive::NewFromData(*data);
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(
      VerifyMovedFromArchiveReturnsFailedPrecondition(std::move(*archive)),
      IsOk());
}

TEST(ZipPreconditionTest, MovedFromFsZipArchiveReturnsFailedPrecondition) {
  std::string real_path = GetTestFilePath(kTestZipFile);
  absl::StatusOr<security::zip::FsZipArchive> archive =
      security::zip::FsZipArchive::NewFromPath(real_path);
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(
      VerifyMovedFromArchiveReturnsFailedPrecondition(std::move(*archive)),
      IsOk());
  EXPECT_THAT(archive->TryClone(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}

TEST(ZipPreconditionTest,
     MovedFromCallbackZipArchiveReturnsFailedPrecondition) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState reader_state;
  absl::StatusOr<security::zip::CallbackZipArchive> archive =
      security::zip::CallbackZipArchive::NewFromReader(
          MakeReader(*data, &reader_state));
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(
      VerifyMovedFromArchiveReturnsFailedPrecondition(std::move(*archive)),
      IsOk());
  EXPECT_THAT(archive->TryClone(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  StringReaderState clone_reader_state;
  EXPECT_THAT(archive->TryCloneWithReader(
                  MakeReader(*data, &clone_reader_state, {.fail_size = true})),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_EQ(clone_reader_state.size_calls, 0);
  EXPECT_TRUE(clone_reader_state.destroyed);
}

TEST(ZipPreconditionTest,
     MovedFromCallbackZipArchiveViaFacadeReturnsFailedPrecondition) {
  absl::StatusOr<std::string> data = ReadTestFile(kTestZipFile);
  ASSERT_THAT(data, IsOk());
  StringReaderState reader_state;
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(MakeReader(*data, &reader_state));
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(
      VerifyMovedFromArchiveReturnsFailedPrecondition(std::move(*archive)),
      IsOk());
  EXPECT_THAT(archive->TryClone(),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  StringReaderState clone_reader_state;
  EXPECT_THAT(archive->TryCloneWithReader(
                  MakeReader(*data, &clone_reader_state, {.fail_size = true})),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  EXPECT_EQ(clone_reader_state.size_calls, 0);
  EXPECT_TRUE(clone_reader_state.destroyed);
}

absl::Status ToStatus(absl::Status s) { return s; }

template <typename T>
absl::Status ToStatus(const absl::StatusOr<T>& s) {
  return s.status();
}

// Moves `writer` out and checks that every mutating method returns
// kFailedPrecondition both on the moved-from writer and on `moved_writer` after
// Finish().
//
// `SetComment` needs special care: streaming writers also reject it with
// kFailedPrecondition when open ("not supported"), so for them a bare code
// check would pass even without a moved-from guard. The helper therefore also
// checks that the message is the "not open" guard's, which every writer must
// report once moved from or finished.
template <typename WriterT>
absl::Status VerifyMovedFromWriterReturnsFailedPrecondition(WriterT writer) {
  if (writer.IsNone()) {
    return absl::InternalError("Expected open writer before move");
  }

  WriterT moved_writer = std::move(writer);
  if (!writer.IsNone()) {
    return absl::InternalError("Expected moved-from writer to be none");
  }
  if (moved_writer.IsNone()) {
    return absl::InternalError("Expected destination writer to remain open");
  }

  const std::string sample_path = GetTestFilePath(kTestfileNames[0]);
  ABSL_ASSIGN_OR_RETURN(
      security::zip::ZipArchive sample_archive,
      security::zip::ZipArchive::FromFile(GetTestFilePath(kTestZipFile)));
  ABSL_ASSIGN_OR_RETURN(security::zip::ZipFile sample_file,
                        sample_archive.GetFileByIndex(0));

  security::zip::ZipWriterFileOptions options;
  auto check_all_methods_fail = [&](WriterT& target,
                                    absl::string_view label) -> absl::Status {
    auto expect_failed_precondition =
        [&](const absl::Status& status,
            absl::string_view method) -> absl::Status {
      if (status.code() != absl::StatusCode::kFailedPrecondition) {
        return absl::InternalError(
            absl::StrCat(label, " ", method, " returned ", status.ToString(),
                         ", expected FAILED_PRECONDITION"));
      }
      return absl::OkStatus();
    };
    ABSL_RETURN_IF_ERROR(expect_failed_precondition(
        target.StartFile("test.txt", options), "StartFile"));
    ABSL_RETURN_IF_ERROR(expect_failed_precondition(
        target.AddDirectory("dir/", options), "AddDirectory"));
    ABSL_RETURN_IF_ERROR(
        expect_failed_precondition(target.WriteData("data"), "WriteData"));
    ABSL_RETURN_IF_ERROR(expect_failed_precondition(
        target.WriteZipFileContent(sample_file), "WriteZipFileContent"));
    ABSL_RETURN_IF_ERROR(expect_failed_precondition(
        target.WriteFileContent(sample_path), "WriteFileContent"));

    const absl::Status set_comment_status = target.SetComment("comment");
    ABSL_RETURN_IF_ERROR(
        expect_failed_precondition(set_comment_status, "SetComment"));
    if (!absl::StrContains(set_comment_status.message(),
                           "writer is not open")) {
      return absl::InternalError(absl::StrCat(
          label, " SetComment returned \"", set_comment_status.message(),
          "\", expected message containing \"writer is not open\""));
    }

    ABSL_RETURN_IF_ERROR(expect_failed_precondition(target.Flush(), "Flush"));
    ABSL_RETURN_IF_ERROR(
        expect_failed_precondition(ToStatus(target.Finish()), "Finish"));
    return absl::OkStatus();
  };

  ABSL_RETURN_IF_ERROR(check_all_methods_fail(writer, "moved-from"));

  ABSL_RETURN_IF_ERROR(moved_writer.StartFile("test.txt", options));
  ABSL_RETURN_IF_ERROR(moved_writer.WriteData("data"));
  ABSL_RETURN_IF_ERROR(ToStatus(moved_writer.Finish()));
  if (!moved_writer.IsNone()) {
    return absl::InternalError("Expected writer to be none after Finish()");
  }

  return check_all_methods_fail(moved_writer, "finished");
}

TEST(ZipPreconditionTest, MovedFromZipWriterReturnsFailedPrecondition) {
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer("", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  EXPECT_THAT(
      VerifyMovedFromWriterReturnsFailedPrecondition(std::move(*writer)),
      IsOk());

  absl::StatusOr<security::zip::BufferedZipWriter> buffered_writer =
      security::zip::BufferedZipWriter::NewFromData("", /*append=*/false);
  ASSERT_THAT(buffered_writer, IsOk());
  EXPECT_THAT(VerifyMovedFromWriterReturnsFailedPrecondition(
                  std::move(*buffered_writer)),
              IsOk());
}

TEST(ZipPreconditionTest, MovedFromZipStreamWriterReturnsFailedPrecondition) {
  absl::StatusOr<security::zip::ZipStreamWriter> writer =
      security::zip::ZipStreamWriter::FromBuffer();
  ASSERT_THAT(writer, IsOk());
  EXPECT_THAT(
      VerifyMovedFromWriterReturnsFailedPrecondition(std::move(*writer)),
      IsOk());

  absl::StatusOr<security::zip::BufferedZipStreamWriter> buffered_writer =
      security::zip::BufferedZipStreamWriter::New();
  ASSERT_THAT(buffered_writer, IsOk());
  EXPECT_THAT(VerifyMovedFromWriterReturnsFailedPrecondition(
                  std::move(*buffered_writer)),
              IsOk());
}

// The file backends are separate C++ classes and Rust types, so exercise their
// guards too.
TEST(ZipPreconditionTest, MovedFromFsZipWriterReturnsFailedPrecondition) {
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromFile(*temp_file_path, /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  EXPECT_THAT(
      VerifyMovedFromWriterReturnsFailedPrecondition(std::move(*writer)),
      IsOk());

  absl::StatusOr<std::string> direct_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(direct_path, IsOk());
  absl::StatusOr<security::zip::FsZipWriter> fs_writer =
      security::zip::FsZipWriter::NewFromPath(*direct_path, /*append=*/false);
  ASSERT_THAT(fs_writer, IsOk());
  EXPECT_THAT(
      VerifyMovedFromWriterReturnsFailedPrecondition(std::move(*fs_writer)),
      IsOk());
}

TEST(ZipPreconditionTest, MovedFromFsZipStreamWriterReturnsFailedPrecondition) {
  absl::StatusOr<std::string> temp_file_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(temp_file_path, IsOk());
  absl::StatusOr<security::zip::ZipStreamWriter> writer =
      security::zip::ZipStreamWriter::FromFile(*temp_file_path);
  ASSERT_THAT(writer, IsOk());
  EXPECT_FALSE(writer->IsSeekPossible());
  EXPECT_THAT(
      VerifyMovedFromWriterReturnsFailedPrecondition(std::move(*writer)),
      IsOk());

  // The archive finished before the failing post-Finish calls is intact.
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromFile(*temp_file_path);
  ASSERT_THAT(archive, IsOk());
  EXPECT_THAT(archive->GetLength(), IsOkAndHolds(1u));

  absl::StatusOr<std::string> direct_path = GetTempFilePathWithRandomName();
  ASSERT_THAT(direct_path, IsOk());
  absl::StatusOr<security::zip::FsZipStreamWriter> fs_writer =
      security::zip::FsZipStreamWriter::NewFromPath(*direct_path);
  ASSERT_THAT(fs_writer, IsOk());
  EXPECT_THAT(
      VerifyMovedFromWriterReturnsFailedPrecondition(std::move(*fs_writer)),
      IsOk());
}

// Move-assigning over an open writer must leave the source empty: Crubit's
// generated move assignment swaps the two Rust values, so a defaulted
// operator= would leave `writer_b` holding `writer_a`'s old (still open)
// writer, contradicting the documented `IsNone()` contract. The overwritten
// writer is dropped at the assignment, which finalizes it; `verify_a_dropped`
// checks that (for file backends, that `path_a` already holds a finished
// archive) right after the assignment.
template <typename WriterT>
absl::Status VerifyMoveAssignedWriterLeavesSourceEmpty(
    WriterT writer_a, WriterT writer_b,
    absl::FunctionRef<absl::Status()> verify_a_dropped) {
  security::zip::ZipWriterFileOptions options;
  ABSL_RETURN_IF_ERROR(writer_a.StartFile("a.txt", options));
  ABSL_RETURN_IF_ERROR(writer_a.WriteData("from a"));
  ABSL_RETURN_IF_ERROR(writer_b.StartFile("b.txt", options));
  ABSL_RETURN_IF_ERROR(writer_b.WriteData("from b"));

  writer_a = std::move(writer_b);
  ABSL_RETURN_IF_ERROR(verify_a_dropped());
  // NOLINTBEGIN(bugprone-use-after-move): testing the post-move contract.
  if (!writer_b.IsNone()) {
    return absl::InternalError("Expected move-assigned-from writer to be none");
  }
  if (writer_b.StartFile("c.txt", options).code() !=
      absl::StatusCode::kFailedPrecondition) {
    return absl::InternalError(
        "Expected moved-from writer methods to fail with FAILED_PRECONDITION");
  }
  // NOLINTEND(bugprone-use-after-move)
  if (writer_a.IsNone()) {
    return absl::InternalError("Expected move-assigned writer to be open");
  }
  // `writer_a` now continues `writer_b`'s open entry.
  ABSL_RETURN_IF_ERROR(writer_a.WriteData(" and more"));

  // Self-move-assignment is a no-op.
  WriterT& writer_a_alias = writer_a;
  writer_a = std::move(writer_a_alias);
  if (writer_a.IsNone()) {
    return absl::InternalError("Expected self-move-assigned writer to be open");
  }
  return ToStatus(writer_a.Finish());
}

// Opens the archive at `path` and checks it holds exactly `name` with `data`.
absl::Status VerifySingleEntryArchive(absl::string_view path,
                                      absl::string_view name,
                                      absl::string_view data) {
  ABSL_ASSIGN_OR_RETURN(security::zip::ZipArchive archive,
                        security::zip::ZipArchive::FromFile(path));
  ABSL_ASSIGN_OR_RETURN(uint64_t length, archive.GetLength());
  if (length != 1) {
    return absl::InternalError(
        absl::StrCat(path, ": expected 1 entry, got ", length));
  }
  ABSL_ASSIGN_OR_RETURN(security::zip::ZipFile file, archive.GetFileByIndex(0));
  ABSL_ASSIGN_OR_RETURN(std::string file_name, file.GetFileName());
  if (file_name != name) {
    return absl::InternalError(
        absl::StrCat(path, ": expected entry ", name, ", got ", file_name));
  }
  ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper contents,
                        file.GetFileData(/*max_size=*/1 << 20));
  if (contents.AsStringView() != data) {
    return absl::InternalError(absl::StrCat(path, ": unexpected contents"));
  }
  return absl::OkStatus();
}

TEST(ZipPreconditionTest, MoveAssigningOverAnOpenWriterLeavesTheSourceEmpty) {
  const auto nothing_to_verify = [] { return absl::OkStatus(); };
  {
    absl::StatusOr<security::zip::ZipWriter> writer_a =
        security::zip::ZipWriter::FromBuffer("", /*append=*/false);
    ASSERT_THAT(writer_a, IsOk());
    absl::StatusOr<security::zip::ZipWriter> writer_b =
        security::zip::ZipWriter::FromBuffer("", /*append=*/false);
    ASSERT_THAT(writer_b, IsOk());
    ASSERT_THAT(
        VerifyMoveAssignedWriterLeavesSourceEmpty(
            std::move(*writer_a), std::move(*writer_b), nothing_to_verify),
        IsOk());
  }
  {
    absl::StatusOr<security::zip::ZipStreamWriter> writer_a =
        security::zip::ZipStreamWriter::FromBuffer();
    ASSERT_THAT(writer_a, IsOk());
    absl::StatusOr<security::zip::ZipStreamWriter> writer_b =
        security::zip::ZipStreamWriter::FromBuffer();
    ASSERT_THAT(writer_b, IsOk());
    ASSERT_THAT(
        VerifyMoveAssignedWriterLeavesSourceEmpty(
            std::move(*writer_a), std::move(*writer_b), nothing_to_verify),
        IsOk());
  }
  {
    absl::StatusOr<std::string> path_a = GetTempFilePathWithRandomName();
    ASSERT_THAT(path_a, IsOk());
    absl::StatusOr<std::string> path_b = GetTempFilePathWithRandomName();
    ASSERT_THAT(path_b, IsOk());
    absl::StatusOr<security::zip::FsZipWriter> writer_a =
        security::zip::FsZipWriter::NewFromPath(*path_a, /*append=*/false);
    ASSERT_THAT(writer_a, IsOk());
    absl::StatusOr<security::zip::FsZipWriter> writer_b =
        security::zip::FsZipWriter::NewFromPath(*path_b, /*append=*/false);
    ASSERT_THAT(writer_b, IsOk());
    ASSERT_THAT(VerifyMoveAssignedWriterLeavesSourceEmpty(
                    std::move(*writer_a), std::move(*writer_b),
                    [&] {
                      return VerifySingleEntryArchive(*path_a, "a.txt",
                                                      "from a");
                    }),
                IsOk());
    EXPECT_THAT(VerifySingleEntryArchive(*path_b, "b.txt", "from b and more"),
                IsOk());
  }
  {
    absl::StatusOr<std::string> path_a = GetTempFilePathWithRandomName();
    ASSERT_THAT(path_a, IsOk());
    absl::StatusOr<std::string> path_b = GetTempFilePathWithRandomName();
    ASSERT_THAT(path_b, IsOk());
    absl::StatusOr<security::zip::FsZipStreamWriter> writer_a =
        security::zip::FsZipStreamWriter::NewFromPath(*path_a);
    ASSERT_THAT(writer_a, IsOk());
    absl::StatusOr<security::zip::FsZipStreamWriter> writer_b =
        security::zip::FsZipStreamWriter::NewFromPath(*path_b);
    ASSERT_THAT(writer_b, IsOk());
    ASSERT_THAT(VerifyMoveAssignedWriterLeavesSourceEmpty(
                    std::move(*writer_a), std::move(*writer_b),
                    [&] {
                      return VerifySingleEntryArchive(*path_a, "a.txt",
                                                      "from a");
                    }),
                IsOk());
    EXPECT_THAT(VerifySingleEntryArchive(*path_b, "b.txt", "from b and more"),
                IsOk());
  }
}
// NOLINTEND(bugprone-use-after-move)

// Bytes that deflate cannot shrink much, so that inflating them takes several
// reads from the archive rather than one.
std::string PatternedBytes(size_t size) {
  std::string out(size, '\0');
  uint32_t x = 2463534242u;
  for (char& c : out) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    c = static_cast<char>(x);
  }
  return out;
}

absl::StatusOr<std::string> MakeSingleEntryArchive(
    security::zip::CompressionMethod method, absl::string_view content) {
  ABSL_ASSIGN_OR_RETURN(security::zip::ZipWriter writer,
                        security::zip::ZipWriter::FromBuffer(
                            /*data=*/"", /*append=*/false));
  security::zip::ZipWriterFileOptions options;
  ABSL_RETURN_IF_ERROR(options.SetCompressionMethod(method));
  ABSL_RETURN_IF_ERROR(writer.StartFile("entry", options));
  ABSL_RETURN_IF_ERROR(writer.WriteData(content));
  ABSL_ASSIGN_OR_RETURN(security::zip::RustVecU8Wrapper archive,
                        writer.Finish());
  return std::string(archive.AsStringView());
}

// Opens `data` through each backend that ReadInto and Skip are offered on: the
// buffer-backed archive, the file-backed one via a temporary file, and the
// reader-backed one.
std::vector<std::pair<std::string, absl::StatusOr<security::zip::ZipArchive>>>
OpenThroughEachBackend(absl::string_view data, StringReaderState* state) {
  std::vector<std::pair<std::string, absl::StatusOr<security::zip::ZipArchive>>>
      archives;
  archives.emplace_back("buffer", security::zip::ZipArchive::FromBuffer(data));
  archives.emplace_back("reader", security::zip::ZipArchive::FromReader(
                                      MakeReader(std::string(data), state)));
  absl::StatusOr<std::string> path = GetTempFilePathWithRandomName();
  if (!path.ok()) {
    archives.emplace_back("file", path.status());
    return archives;
  }
  if (absl::Status status = WriteFileBytes(*path, data); !status.ok()) {
    archives.emplace_back("file", status);
    return archives;
  }
  archives.emplace_back("file", security::zip::ZipArchive::FromFile(*path));
  return archives;
}

TEST(ZipFileReadIntoTest, FillsTheBufferAndReportsTheEndAsAShortRead) {
  constexpr size_t kSize = 100000;
  const std::string content = PatternedBytes(kSize);
  for (const security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    absl::StatusOr<std::string> data = MakeSingleEntryArchive(method, content);
    ASSERT_THAT(data, IsOk());
    StringReaderState state;
    for (auto& [backend, archive] : OpenThroughEachBackend(*data, &state)) {
      SCOPED_TRACE(
          absl::StrCat(backend, ", method ", static_cast<int>(method)));
      ASSERT_THAT(archive, IsOk());
      absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
      ASSERT_THAT(file, IsOk());

      // Inflating yields a block at a time; ReadInto still fills the buffer.
      std::string head(30000, '\0');
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(head)),
                  IsOkAndHolds(head.size()));
      EXPECT_EQ(head, content.substr(0, head.size()));

      // Asking for more than is left returns what is left: the only way a
      // caller can tell a finished entry from a truncated one.
      std::string rest(kSize, '\0');
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(rest)),
                  IsOkAndHolds(kSize - head.size()));
      EXPECT_EQ(rest.substr(0, kSize - head.size()),
                content.substr(head.size()));

      EXPECT_THAT(file->ReadInto(absl::MakeSpan(rest)), IsOkAndHolds(0));
    }
  }
}

TEST(ZipFileSkipTest, DiscardsUpToTheEndAndReportsHowMuch) {
  constexpr size_t kSize = 100000;
  constexpr size_t kSkip = 40000;
  const std::string content = PatternedBytes(kSize);
  for (const security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    absl::StatusOr<std::string> data = MakeSingleEntryArchive(method, content);
    ASSERT_THAT(data, IsOk());
    StringReaderState state;
    for (auto& [backend, archive] : OpenThroughEachBackend(*data, &state)) {
      SCOPED_TRACE(
          absl::StrCat(backend, ", method ", static_cast<int>(method)));
      ASSERT_THAT(archive, IsOk());
      absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
      ASSERT_THAT(file, IsOk());

      EXPECT_THAT(file->Skip(kSkip), IsOkAndHolds(kSkip));
      // The next read starts exactly where the skip stopped.
      std::string next(16, '\0');
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(next)),
                  IsOkAndHolds(next.size()));
      EXPECT_EQ(next, content.substr(kSkip, next.size()));

      // Skipping past the end stops at it, and says so.
      EXPECT_THAT(file->Skip(uint64_t{1} << 40),
                  IsOkAndHolds(kSize - kSkip - next.size()));
      EXPECT_THAT(file->Skip(1), IsOkAndHolds(0));
    }
  }
}

TEST(ZipFileReadIntoTest, EmptyRequestsConsumeNothing) {
  constexpr size_t kSize = 100000;
  const std::string content = PatternedBytes(kSize);
  for (const security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    absl::StatusOr<std::string> data = MakeSingleEntryArchive(method, content);
    ASSERT_THAT(data, IsOk());
    StringReaderState state;
    for (auto& [backend, archive] : OpenThroughEachBackend(*data, &state)) {
      SCOPED_TRACE(
          absl::StrCat(backend, ", method ", static_cast<int>(method)));
      ASSERT_THAT(archive, IsOk());
      absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
      ASSERT_THAT(file, IsOk());

      // Mid-entry, a zero-length span and a zero-length skip are no-ops that
      // neither error nor move the position.
      std::string head(100, '\0');
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(head)),
                  IsOkAndHolds(head.size()));
      EXPECT_THAT(file->ReadInto(absl::Span<char>()), IsOkAndHolds(0));
      EXPECT_THAT(file->Skip(0), IsOkAndHolds(0));
      std::string next(16, '\0');
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(next)),
                  IsOkAndHolds(next.size()));
      EXPECT_EQ(next, content.substr(head.size(), next.size()));
    }
  }
}

TEST(ZipFileReadIntoTest, EmptyEntryReturnsZero) {
  for (const security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    absl::StatusOr<std::string> data = MakeSingleEntryArchive(method, "");
    ASSERT_THAT(data, IsOk());
    StringReaderState state;
    for (auto& [backend, archive] : OpenThroughEachBackend(*data, &state)) {
      SCOPED_TRACE(
          absl::StrCat(backend, ", method ", static_cast<int>(method)));
      ASSERT_THAT(archive, IsOk());
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        char buf[16];
        EXPECT_THAT(file->ReadInto(absl::MakeSpan(buf)), IsOkAndHolds(0));
        EXPECT_THAT(file->Skip(16), IsOkAndHolds(0));
      }
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->Skip(16), IsOkAndHolds(0));
      }
    }
  }
}

TEST(ZipFileReadIntoTest, ChecksCrcOnlyWhenReachingEndOfEntry) {
  constexpr size_t kSize = 1024;
  const std::string content = PatternedBytes(kSize);
  constexpr absl::string_view kCentralHeaderSignature("PK\x01\x02", 4);
  constexpr size_t kLocalCrcOffset = 14;
  constexpr size_t kCentralCrcOffset = 16;

  for (const security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    absl::StatusOr<std::string> data = MakeSingleEntryArchive(method, content);
    ASSERT_THAT(data, IsOk());
    const size_t central_header = data->find(kCentralHeaderSignature);
    ASSERT_NE(central_header, std::string::npos);
    (*data)[kLocalCrcOffset] ^= '\xff';
    (*data)[central_header + kCentralCrcOffset] ^= '\xff';

    StringReaderState state;
    for (auto& [backend, archive] : OpenThroughEachBackend(*data, &state)) {
      SCOPED_TRACE(
          absl::StrCat(backend, ", method ", static_cast<int>(method)));
      ASSERT_THAT(archive, IsOk());

      // Reading exact uncompressed_size stops just before EOF without checking
      // CRC-32; reading one more byte reaches EOF and surfaces the bad CRC.
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        std::string exact(kSize, '\0');
        EXPECT_THAT(file->ReadInto(absl::MakeSpan(exact)), IsOkAndHolds(kSize));
        EXPECT_EQ(exact, content);
        char extra = '\0';
        EXPECT_THAT(file->ReadInto(absl::MakeSpan(&extra, 1)),
                    StatusIs(absl::StatusCode::kInternal));
      }

      // Asking for more than uncompressed_size reaches EOF in the same call.
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        std::string over(kSize + 1, '\0');
        EXPECT_THAT(file->ReadInto(absl::MakeSpan(over)),
                    StatusIs(absl::StatusCode::kInternal));
      }

      // Skipping exact uncompressed_size likewise stops before EOF; skipping
      // past the end checks the CRC and fails.
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->Skip(kSize), IsOkAndHolds(kSize));
        EXPECT_THAT(file->Skip(1), StatusIs(absl::StatusCode::kInternal));
      }
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->Skip(kSize + 1),
                    StatusIs(absl::StatusCode::kInternal));
      }
    }
  }
}

TEST(ZipFileReadIntoTest, CorruptDeflateStreamReturnsInternalError) {
  const std::string content = PatternedBytes(4096);
  absl::StatusOr<std::string> data = MakeSingleEntryArchive(
      security::zip::CompressionMethod::kDeflated, content);
  ASSERT_THAT(data, IsOk());
  uint64_t data_start = 0;
  uint64_t compressed_size = 0;
  {
    absl::StatusOr<security::zip::ZipArchive> probe =
        security::zip::ZipArchive::FromBuffer(*data);
    ASSERT_THAT(probe, IsOk());
    absl::StatusOr<security::zip::ZipFile> entry = probe->GetFileByIndex(0);
    ASSERT_THAT(entry, IsOk());
    {
      absl::StatusOr<uint64_t> entry_data_start = entry->GetDataStart();
      ASSERT_THAT(entry_data_start, IsOk());
      data_start = *entry_data_start;
    }
    {
      absl::StatusOr<uint64_t> entry_compressed_size =
          entry->GetCompressedSize();
      ASSERT_THAT(entry_compressed_size, IsOk());
      compressed_size = *entry_compressed_size;
    }
  }
  ASSERT_GT(compressed_size, 0);
  // Deflate block header 0xff uses reserved BTYPE=0b11, failing inflate.
  std::fill_n(data->begin() + data_start, compressed_size, '\xff');

  StringReaderState state;
  for (auto& [backend, archive] : OpenThroughEachBackend(*data, &state)) {
    SCOPED_TRACE(backend);
    ASSERT_THAT(archive, IsOk());
    {
      absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
      ASSERT_THAT(file, IsOk());
      char buf[64];
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(buf)),
                  StatusIs(absl::StatusCode::kInternal));
    }
    {
      absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
      ASSERT_THAT(file, IsOk());
      EXPECT_THAT(file->Skip(64), StatusIs(absl::StatusCode::kInternal));
    }
  }
}

// Entries opened raw yield the stored (here: deflated) bytes untouched and are
// never CRC-checked, so a corrupted CRC-32 in the headers goes unnoticed where
// the checked read above fails with kInternal.
TEST(ZipFileReadIntoTest, RawEntryReadsCompressedBytesWithoutCrcCheck) {
  constexpr size_t kSize = 4096;
  // Compressible, so that the raw bytes visibly differ from the contents.
  std::string content;
  while (content.size() < kSize) {
    content += "The quick brown fox jumps over the lazy dog. ";
  }
  content.resize(kSize);
  constexpr absl::string_view kCentralHeaderSignature("PK\x01\x02", 4);
  constexpr size_t kLocalCrcOffset = 14;
  constexpr size_t kCentralCrcOffset = 16;

  absl::StatusOr<std::string> data = MakeSingleEntryArchive(
      security::zip::CompressionMethod::kDeflated, content);
  ASSERT_THAT(data, IsOk());
  uint64_t data_start = 0;
  uint64_t compressed_size = 0;
  {
    absl::StatusOr<security::zip::ZipArchive> probe =
        security::zip::ZipArchive::FromBuffer(*data);
    ASSERT_THAT(probe, IsOk());
    absl::StatusOr<security::zip::ZipFile> entry = probe->GetFileByIndex(0);
    ASSERT_THAT(entry, IsOk());
    {
      absl::StatusOr<uint64_t> entry_data_start = entry->GetDataStart();
      ASSERT_THAT(entry_data_start, IsOk());
      data_start = *entry_data_start;
    }
    {
      absl::StatusOr<uint64_t> entry_compressed_size =
          entry->GetCompressedSize();
      ASSERT_THAT(entry_compressed_size, IsOk());
      compressed_size = *entry_compressed_size;
    }
  }
  ASSERT_GT(compressed_size, 16);     // Enough for the partial reads below.
  ASSERT_LT(compressed_size, kSize);  // Deflate did compress the entry.
  const std::string compressed = data->substr(data_start, compressed_size);
  ASSERT_NE(compressed, content.substr(0, compressed_size));

  const size_t central_header = data->find(kCentralHeaderSignature);
  ASSERT_NE(central_header, std::string::npos);
  (*data)[kLocalCrcOffset] ^= '\xff';
  (*data)[central_header + kCentralCrcOffset] ^= '\xff';

  StringReaderState state;
  for (auto& [backend, archive] : OpenThroughEachBackend(*data, &state)) {
    SCOPED_TRACE(backend);
    ASSERT_THAT(archive, IsOk());

    // The checked read notices the corrupt CRC at end of entry.
    {
      absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
      ASSERT_THAT(file, IsOk());
      std::string buf(kSize + 1, '\0');
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(buf)),
                  StatusIs(absl::StatusCode::kInternal));
    }

    // The raw read hands out the compressed bytes and reaches the end with a
    // short count, never consulting the CRC.
    {
      absl::StatusOr<security::zip::ZipFile> file =
          archive->GetFileByIndexRaw(0);
      ASSERT_THAT(file, IsOk());
      std::string head(compressed_size / 2, '\0');
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(head)),
                  IsOkAndHolds(head.size()));
      EXPECT_EQ(head, compressed.substr(0, head.size()));
      std::string rest(compressed_size, '\0');
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(rest)),
                  IsOkAndHolds(compressed_size - head.size()));
      EXPECT_EQ(rest.substr(0, compressed_size - head.size()),
                compressed.substr(head.size()));
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(rest)), IsOkAndHolds(0));
    }

    // Likewise Skip counts compressed bytes and stops at their end.
    {
      absl::StatusOr<security::zip::ZipFile> file =
          archive->GetFileByIndexRaw(0);
      ASSERT_THAT(file, IsOk());
      EXPECT_THAT(file->Skip(1), IsOkAndHolds(1));
      std::string next(8, '\0');
      EXPECT_THAT(file->ReadInto(absl::MakeSpan(next)),
                  IsOkAndHolds(next.size()));
      EXPECT_EQ(next, compressed.substr(1, next.size()));
      EXPECT_THAT(file->Skip(uint64_t{1} << 40),
                  IsOkAndHolds(compressed_size - 1 - next.size()));
      EXPECT_THAT(file->Skip(1), IsOkAndHolds(0));
    }
  }
}

// Overwrites the 4 bytes of `data` at `pos` with `value` in little-endian byte
// order, which is how zip headers store their 32-bit fields.
void OverwriteLittleEndian32(std::string& data, size_t pos, uint32_t value) {
  ABSL_CHECK_LE(pos + 4, data.size());
  for (int i = 0; i < 4; ++i) {
    data[pos + i] = static_cast<char>((value >> (8 * i)) & 0xff);
  }
}

// Makes the central directory header of the single-entry `archive` declare
// `declared_size` as the entry's `uncompressed_size`.
absl::Status PatchCentralUncompressedSize(std::string& archive,
                                          uint32_t declared_size) {
  constexpr absl::string_view kCentralHeaderSignature("PK\x01\x02", 4);
  constexpr size_t kCentralUncompressedSizeOffset = 24;
  const size_t central_header = archive.find(kCentralHeaderSignature);
  if (central_header == std::string::npos) {
    return absl::InternalError("No central directory header found");
  }
  OverwriteLittleEndian32(
      archive, central_header + kCentralUncompressedSizeOffset, declared_size);
  return absl::OkStatus();
}

// Makes the entry of the single-entry `archive` declare `declared_size` as its
// `uncompressed_size`, in both its local file header (the first thing in the
// archive) and its central directory header. The payload and its CRC-32 are
// left as written, so the declared size is the only thing wrong with the entry.
absl::Status PatchDeclaredUncompressedSize(std::string& archive,
                                           uint32_t declared_size) {
  constexpr size_t kLocalUncompressedSizeOffset = 22;
  OverwriteLittleEndian32(archive, kLocalUncompressedSizeOffset, declared_size);
  return PatchCentralUncompressedSize(archive, declared_size);
}

// Matches what a read or skip returns when it finds that an entry decoded to
// fewer bytes than it declares. A bad CRC-32 is kInternal as well, so the
// message is what tells the two apart.
auto IsShortEntryError() {
  return StatusIs(absl::StatusCode::kInternal, HasSubstr("but declares"));
}

// An entry that decodes to fewer bytes than it declares (an overstated
// `uncompressed_size` with a CRC-32 that matches the shorter payload) is
// rejected by the read or skip that reaches the end of the entry, like a bad
// CRC-32. zip-rs on its own only rejects entries that exceed the declared size.
TEST(ZipFileReadIntoTest, OverstatedUncompressedSizeIsRejectedAtEndOfEntry) {
  constexpr size_t kSize = 1024;
  constexpr uint32_t kDeclaredSize = kSize + 7;
  const std::string content = PatternedBytes(kSize);

  for (const security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    absl::StatusOr<std::string> data = MakeSingleEntryArchive(method, content);
    ASSERT_THAT(data, IsOk());
    ASSERT_THAT(PatchDeclaredUncompressedSize(*data, kDeclaredSize), IsOk());

    StringReaderState state;
    for (auto& [backend, archive] : OpenThroughEachBackend(*data, &state)) {
      SCOPED_TRACE(
          absl::StrCat(backend, ", method ", static_cast<int>(method)));
      ASSERT_THAT(archive, IsOk());

      // The bytes themselves arrive intact; the short entry is only detected
      // by the read that observes its end.
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->GetUncompressedSize(), IsOkAndHolds(kDeclaredSize));
        std::string exact(kSize, '\0');
        EXPECT_THAT(file->ReadInto(absl::MakeSpan(exact)), IsOkAndHolds(kSize));
        EXPECT_EQ(exact, content);
        char extra = '\0';
        EXPECT_THAT(file->ReadInto(absl::MakeSpan(&extra, 1)),
                    IsShortEntryError());
      }

      // Asking for the declared size reaches the end in the same call.
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        std::string over(kDeclaredSize, '\0');
        EXPECT_THAT(file->ReadInto(absl::MakeSpan(over)), IsShortEntryError());
      }

      // Skipped bytes count as decoded, so Skip behaves the same way.
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->Skip(kSize), IsOkAndHolds(kSize));
        EXPECT_THAT(file->Skip(1), IsShortEntryError());
      }
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->Skip(kDeclaredSize), IsShortEntryError());
      }

      // ReadBytes hands out a chunk that ends on the last byte, and an empty
      // request does not look for the end; the next read finds it.
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        absl::StatusOr<security::zip::RustVecU8Wrapper> chunk =
            file->ReadBytes(kSize);
        ASSERT_THAT(chunk, IsOk());
        EXPECT_EQ(chunk->AsStringView(), content);
        absl::StatusOr<security::zip::RustVecU8Wrapper> nothing =
            file->ReadBytes(0);
        ASSERT_THAT(nothing, IsOk());
        EXPECT_THAT(nothing->AsStringView(), IsEmpty());
        EXPECT_THAT(file->ReadBytes(kSize), IsShortEntryError());
      }
    }
  }
}

// The calls that read an entry in one go reach its end, so they reject such an
// entry too.
TEST(ZipFileReadIntoTest,
     OverstatedUncompressedSizeIsRejectedByWholeEntryReads) {
  constexpr size_t kSize = 1024;
  constexpr uint32_t kDeclaredSize = kSize + 7;
  const std::string content = PatternedBytes(kSize);

  for (const security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    absl::StatusOr<std::string> data = MakeSingleEntryArchive(method, content);
    ASSERT_THAT(data, IsOk());
    ASSERT_THAT(PatchDeclaredUncompressedSize(*data, kDeclaredSize), IsOk());

    StringReaderState state;
    for (auto& [backend, archive] : OpenThroughEachBackend(*data, &state)) {
      SCOPED_TRACE(
          absl::StrCat(backend, ", method ", static_cast<int>(method)));
      ASSERT_THAT(archive, IsOk());
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->GetFileData(), IsShortEntryError());
      }
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->GetFileData(/*max_size=*/1 << 20),
                    IsShortEntryError());
      }

      // A cap of exactly the decoded size still lets the read see the end of
      // the entry, whereas a smaller cap is hit before the end is reached.
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->GetFileData(/*max_size=*/kSize), IsShortEntryError());
      }
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->GetFileData(/*max_size=*/kSize - 1),
                    StatusIs(absl::StatusCode::kOutOfRange));
      }

      // Copying the entry into another archive reads it to its end as well.
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        absl::StatusOr<security::zip::ZipWriter> writer =
            security::zip::ZipWriter::FromBuffer(
                /*data=*/"", /*append=*/false);
        ASSERT_THAT(writer, IsOk());
        security::zip::ZipWriterFileOptions options;
        ASSERT_THAT(options.SetCompressionMethod(
                        security::zip::CompressionMethod::kStored),
                    IsOk());
        ASSERT_THAT(writer->StartFile("copy", options), IsOk());
        EXPECT_THAT(writer->WriteZipFileContent(*file), IsShortEntryError());
      }
    }

    // Stream readers take the declared size from the local file header instead.
    for (bool from_file : {false, true}) {
      SCOPED_TRACE(absl::StrCat(BackendName(from_file), ", method ",
                                static_cast<int>(method)));
      {
        absl::StatusOr<security::zip::ZipStreamReader> reader =
            OpenStreamReader(*data, from_file);
        ASSERT_THAT(reader, IsOk());
        absl::StatusOr<std::optional<security::zip::ZipFile>> entry =
            reader->ReadNextFile();
        ASSERT_THAT(entry, IsOk());
        ASSERT_TRUE(entry->has_value());
        EXPECT_THAT((*entry)->GetUncompressedSize(),
                    IsOkAndHolds(kDeclaredSize));
        EXPECT_THAT((*entry)->GetFileData(), IsShortEntryError());
      }
      {
        absl::StatusOr<security::zip::ZipStreamReader> reader =
            OpenStreamReader(*data, from_file);
        ASSERT_THAT(reader, IsOk());
        absl::StatusOr<std::optional<security::zip::ZipFile>> entry =
            reader->ReadNextFile();
        ASSERT_THAT(entry, IsOk());
        ASSERT_TRUE(entry->has_value());
        EXPECT_THAT((*entry)->GetFileData(/*max_size=*/1 << 20),
                    IsShortEntryError());
      }
    }
  }
}

// An entry opened raw yields its stored bytes, which the declared
// `uncompressed_size` does not describe, so it is not held to that size.
TEST(ZipFileReadIntoTest, OverstatedUncompressedSizeIsIgnoredForRawEntries) {
  constexpr size_t kSize = 1024;
  constexpr uint32_t kDeclaredSize = kSize + 7;
  const std::string content = PatternedBytes(kSize);

  for (const security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    absl::StatusOr<std::string> data = MakeSingleEntryArchive(method, content);
    ASSERT_THAT(data, IsOk());
    ASSERT_THAT(PatchDeclaredUncompressedSize(*data, kDeclaredSize), IsOk());

    StringReaderState state;
    for (auto& [backend, archive] : OpenThroughEachBackend(*data, &state)) {
      SCOPED_TRACE(
          absl::StrCat(backend, ", method ", static_cast<int>(method)));
      ASSERT_THAT(archive, IsOk());
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndexRaw(0);
        ASSERT_THAT(file, IsOk());
        const absl::StatusOr<uint64_t> compressed_size =
            file->GetCompressedSize();
        ASSERT_THAT(compressed_size, IsOk());
        // Were the two sizes equal, a checked read would succeed as well.
        ASSERT_NE(*compressed_size, kDeclaredSize);
        absl::StatusOr<security::zip::RustVecU8Wrapper> raw =
            file->GetFileData();
        ASSERT_THAT(raw, IsOk());
        EXPECT_EQ(raw->size(), *compressed_size);
      }
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndexRaw(0);
        ASSERT_THAT(file, IsOk());
        const absl::StatusOr<uint64_t> compressed_size =
            file->GetCompressedSize();
        ASSERT_THAT(compressed_size, IsOk());
        absl::StatusOr<security::zip::RustVecU8Wrapper> raw =
            file->GetFileData(/*max_size=*/1 << 20);
        ASSERT_THAT(raw, IsOk());
        EXPECT_EQ(raw->size(), *compressed_size);
      }
    }
  }
}

// A seekable archive records an entry's sizes in its central directory even
// when the entry's local header defers them to a data descriptor (general
// purpose bit 3), as every ZipStreamWriter entry does. Such an entry is held to
// its declared size like any other: only a stream reader, which never sees the
// central directory, cannot know that size.
TEST(ZipFileReadIntoTest,
     OverstatedUncompressedSizeIsRejectedForArchiveEntryWithDataDescriptor) {
  constexpr size_t kSize = 1024;
  constexpr uint32_t kDeclaredSize = kSize + 7;
  constexpr size_t kLocalFlagsOffset = 6;
  constexpr int kDataDescriptorFlag = 0x08;
  const std::string content = PatternedBytes(kSize);

  for (const security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated}) {
    absl::StatusOr<security::zip::ZipStreamWriter> writer =
        security::zip::ZipStreamWriter::FromBuffer();
    ASSERT_THAT(writer, IsOk());
    security::zip::ZipWriterFileOptions options;
    ASSERT_THAT(options.SetCompressionMethod(method), IsOk());
    ASSERT_THAT(writer->StartFile("entry", options), IsOk());
    ASSERT_THAT(writer->WriteData(content), IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> written = writer->Finish();
    ASSERT_THAT(written, IsOk());
    std::string data(written->AsStringView());
    ASSERT_NE(data[kLocalFlagsOffset] & kDataDescriptorFlag, 0);
    ASSERT_THAT(PatchCentralUncompressedSize(data, kDeclaredSize), IsOk());

    StringReaderState state;
    for (auto& [backend, archive] : OpenThroughEachBackend(data, &state)) {
      SCOPED_TRACE(
          absl::StrCat(backend, ", method ", static_cast<int>(method)));
      ASSERT_THAT(archive, IsOk());
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        EXPECT_THAT(file->GetUncompressedSize(), IsOkAndHolds(kDeclaredSize));
        EXPECT_THAT(file->GetFileData(), IsShortEntryError());
      }
      {
        absl::StatusOr<security::zip::ZipFile> file =
            archive->GetFileByIndex(0);
        ASSERT_THAT(file, IsOk());
        std::string over(kDeclaredSize, '\0');
        EXPECT_THAT(file->ReadInto(absl::MakeSpan(over)), IsShortEntryError());
      }
    }
  }
}

// ReadInto and Skip work the same on entries a ZipStreamReader yields, which
// are decompressed from a forward-only stream rather than a seekable archive.
TEST(ZipFileReadIntoTest, WorksOnStreamReaderEntries) {
  constexpr size_t kSize = 100000;
  constexpr size_t kSkip = 40000;
  const std::string first = PatternedBytes(kSize);
  const std::string second = "second entry";

  absl::StatusOr<security::zip::ZipWriter> writer =
      security::zip::ZipWriter::FromBuffer(/*data=*/"", /*append=*/false);
  ASSERT_THAT(writer, IsOk());
  security::zip::ZipWriterFileOptions options;
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kDeflated),
      IsOk());
  ASSERT_THAT(writer->StartFile("first", options), IsOk());
  ASSERT_THAT(writer->WriteData(first), IsOk());
  ASSERT_THAT(
      options.SetCompressionMethod(security::zip::CompressionMethod::kStored),
      IsOk());
  ASSERT_THAT(writer->StartFile("second", options), IsOk());
  ASSERT_THAT(writer->WriteData(second), IsOk());
  absl::StatusOr<security::zip::RustVecU8Wrapper> archive = writer->Finish();
  ASSERT_THAT(archive, IsOk());
  const std::string data(archive->AsStringView());

  absl::StatusOr<std::string> path = GetTempFilePathWithRandomName();
  ASSERT_THAT(path, IsOk());
  ASSERT_THAT(WriteFileBytes(*path, data), IsOk());
  std::vector<
      std::pair<std::string, absl::StatusOr<security::zip::ZipStreamReader>>>
      readers;
  readers.emplace_back("buffer",
                       security::zip::ZipStreamReader::FromBuffer(data));
  readers.emplace_back("file", security::zip::ZipStreamReader::FromFile(*path));

  for (auto& [backend, reader] : readers) {
    SCOPED_TRACE(backend);
    ASSERT_THAT(reader, IsOk());
    {
      absl::StatusOr<std::optional<security::zip::ZipFile>> file =
          reader->ReadNextFile();
      ASSERT_THAT(file, IsOk());
      ASSERT_TRUE(file->has_value());
      // Skip, read a little, then ask for more than is left: the short count
      // marks the end, after which reads return 0.
      EXPECT_THAT((*file)->Skip(kSkip), IsOkAndHolds(kSkip));
      std::string next(16, '\0');
      EXPECT_THAT((*file)->ReadInto(absl::MakeSpan(next)),
                  IsOkAndHolds(next.size()));
      EXPECT_EQ(next, first.substr(kSkip, next.size()));
      std::string rest(kSize, '\0');
      EXPECT_THAT((*file)->ReadInto(absl::MakeSpan(rest)),
                  IsOkAndHolds(kSize - kSkip - next.size()));
      EXPECT_EQ(rest.substr(0, kSize - kSkip - next.size()),
                first.substr(kSkip + next.size()));
      EXPECT_THAT((*file)->ReadInto(absl::MakeSpan(rest)), IsOkAndHolds(0));
      EXPECT_THAT((*file)->Skip(1), IsOkAndHolds(0));
    }
    // Draining the first entry leaves the stream positioned on the second.
    {
      absl::StatusOr<std::optional<security::zip::ZipFile>> file =
          reader->ReadNextFile();
      ASSERT_THAT(file, IsOk());
      ASSERT_TRUE(file->has_value());
      EXPECT_THAT((*file)->GetFileName(), IsOkAndHolds("second"));
      std::string buf(second.size() + 1, '\0');
      EXPECT_THAT((*file)->ReadInto(absl::MakeSpan(buf)),
                  IsOkAndHolds(second.size()));
      EXPECT_EQ(buf.substr(0, second.size()), second);
    }
    absl::StatusOr<std::optional<security::zip::ZipFile>> end =
        reader->ReadNextFile();
    ASSERT_THAT(end, IsOk());
    EXPECT_FALSE(end->has_value());
  }
}

// Each decoder passes a failed read of its input on in its own way, and the
// caller is to get the reader's own status whichever one sits in between, so
// every method that zip-rs can write is tried. The one it cannot write, LZMA,
// follows below.
TEST(ZipFileReadIntoTest, ReaderFailureKeepsTheReadersOwnStatus) {
  // Bytes that no method can shrink, and more than two bzip2 blocks of them (a
  // block holds at most 900 kB and is decoded as a whole): whichever the
  // method, the decoder still has input to read once the first bytes of the
  // entry are out.
  const std::string content = PatternedBytes(2 << 20);
  // Where an entry is after a failed read is unspecified, so each way of
  // reading on gets an archive and an entry of its own.
  struct Operation {
    absl::string_view name;
    absl::Status (*read_rest)(security::zip::ZipFile& file, size_t size);
  };
  const Operation kOperations[] = {
      {"ReadInto",
       [](security::zip::ZipFile& file, size_t size) {
         std::string rest(size, '\0');
         return file.ReadInto(absl::MakeSpan(rest)).status();
       }},
      {"Skip", [](security::zip::ZipFile& file,
                  size_t size) { return file.Skip(size).status(); }},
  };
  for (const security::zip::CompressionMethod method :
       {security::zip::CompressionMethod::kStored,
        security::zip::CompressionMethod::kDeflated,
        security::zip::CompressionMethod::kBzip2,
        security::zip::CompressionMethod::kXz}) {
    SCOPED_TRACE(absl::StrCat("method ", static_cast<int>(method)));
    absl::StatusOr<std::string> data = MakeSingleEntryArchive(method, content);
    ASSERT_THAT(data, IsOk());
    for (const Operation& operation : kOperations) {
      SCOPED_TRACE(operation.name);
      StringReaderState state;
      std::unique_ptr<StringReader> reader = MakeReader(*data, &state);
      StringReader* unowned_reader = reader.get();
      absl::StatusOr<security::zip::ZipArchive> archive =
          security::zip::ZipArchive::FromReader(std::move(reader));
      ASSERT_THAT(archive, IsOk());
      absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
      ASSERT_THAT(file, IsOk());

      // A small read succeeds and gets the decoder going; from then on the
      // reader fails, so the decoder meets the failure in the middle of the
      // entry.
      std::string head(16, '\0');
      ASSERT_THAT(file->ReadInto(absl::MakeSpan(head)),
                  IsOkAndHolds(head.size()));
      const int read_calls_after_head = state.read_calls;
      unowned_reader->StartFailing();

      EXPECT_THAT(
          operation.read_rest(*file, content.size()),
          StatusIs(absl::StatusCode::kPermissionDenied, kReadFailureMessage));
      EXPECT_GT(state.read_calls, read_calls_after_head);
    }
  }
}

// Same as above for an LZMA entry, where the reader's failure takes a
// different route: once past the decoder's first input buffer fill,
// `lzma_rust2` holds a read error as a `StickyError` that re-raises it as
// `io::Error::new(kind, message)`, which drops the `CallbackFailed` payload
// `CallbackReader` attached. `ZipError::from_io_error` must then still
// recognise the error by its message so that the reader's own status, not a
// generic kInternal, reaches the caller. The entry is 96 KiB of hex text that
// compresses to ~50 KiB, so there is plenty of compressed input left after the
// first fill. zip-rs cannot write LZMA; see testdata/README.md for how the
// archive is generated.
TEST(ZipFileReadIntoTest, ReaderFailureKeepsTheReadersOwnStatusForLzma) {
  constexpr size_t kUncompressedSize = 96 * 1024;
  absl::StatusOr<std::string> data = ReadTestFile("lzma_large_entry.zip");
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  std::unique_ptr<StringReader> reader = MakeReader(*data, &state);
  StringReader* unowned_reader = reader.get();
  absl::StatusOr<security::zip::ZipArchive> archive =
      security::zip::ZipArchive::FromReader(std::move(reader));
  ASSERT_THAT(archive, IsOk());
  absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
  ASSERT_THAT(file, IsOk());
  EXPECT_THAT(file->GetCompressionMethod(),
              IsOkAndHolds(security::zip::CompressionMethod::kLzma));
  ASSERT_THAT(file->GetCompressedSize(), IsOkAndHolds(Gt(16 * 1024)));

  // A small read succeeds and makes the decoder fill its input buffer (served
  // by the first 8 KiB read of entry data); every later read of entry data
  // fails and reaches the decoder past that first fill.
  std::string head(16, '\0');
  ASSERT_THAT(file->ReadInto(absl::MakeSpan(head)), IsOkAndHolds(head.size()));
  const int read_calls_after_head = state.read_calls;
  unowned_reader->StartFailing();

  std::string rest(kUncompressedSize, '\0');
  EXPECT_THAT(
      file->ReadInto(absl::MakeSpan(rest)),
      StatusIs(absl::StatusCode::kPermissionDenied, kReadFailureMessage));
  EXPECT_GT(state.read_calls, read_calls_after_head);
}

TEST(CallbackReaderTest, CallbackZipFileReadsAreBoundedAndChunked) {
  constexpr size_t kSize = 10000;
  const std::string content = PatternedBytes(kSize);
  absl::StatusOr<std::string> data = MakeSingleEntryArchive(
      security::zip::CompressionMethod::kDeflated, content);
  ASSERT_THAT(data, IsOk());
  StringReaderState state;
  absl::StatusOr<security::zip::CallbackZipArchive> archive =
      security::zip::CallbackZipArchive::NewFromReader(
          MakeReader(*data, &state));
  ASSERT_THAT(archive, IsOk());

  // GetFileData(max_size): the exact size fits, one byte less does not.
  {
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    absl::StatusOr<security::zip::RustVecU8Wrapper> exact =
        file->GetFileData(/*max_size=*/kSize);
    ASSERT_THAT(exact, IsOk());
    EXPECT_EQ(exact->AsStringView(), content);
  }
  {
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    EXPECT_THAT(file->GetFileData(/*max_size=*/kSize - 1),
                StatusIs(absl::StatusCode::kOutOfRange));
  }

  // ReadBytes: chunks add up to the entry, and ReadBytes(0) mid-entry neither
  // fails nor moves the position.
  {
    absl::StatusOr<security::zip::ZipFile> file = archive->GetFileByIndex(0);
    ASSERT_THAT(file, IsOk());
    constexpr size_t kChunk = 3000;
    std::string accumulated;
    absl::StatusOr<security::zip::RustVecU8Wrapper> first =
        file->ReadBytes(kChunk);
    ASSERT_THAT(first, IsOk());
    EXPECT_EQ(first->size(), kChunk);
    absl::StrAppend(&accumulated, first->AsStringView());
    absl::StatusOr<security::zip::RustVecU8Wrapper> none = file->ReadBytes(0);
    ASSERT_THAT(none, IsOk());
    EXPECT_THAT(none->AsStringView(), IsEmpty());
    while (true) {
      absl::StatusOr<security::zip::RustVecU8Wrapper> chunk =
          file->ReadBytes(kChunk);
      ASSERT_THAT(chunk, IsOk());
      if (chunk->empty()) break;
      EXPECT_LE(chunk->size(), kChunk);
      absl::StrAppend(&accumulated, chunk->AsStringView());
    }
    EXPECT_EQ(accumulated, content);
  }
}

}  // namespace
