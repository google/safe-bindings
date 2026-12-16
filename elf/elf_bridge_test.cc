#include "elf_bridge.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <ios>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "dump.h"
#include "crubit/elf_cpp_bindings.h"

namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::ContainsRegex;
using ::testing::Eq;
using ::testing::HasSubstr;
using ::testing::Not;

constexpr std::string_view kElfCcPath = "elf_cc.elf";
constexpr std::string_view kElfCc32Path = "elf_cc_32.elf";
constexpr std::string_view kElfCcSysvPath = "elf_cc_sysv.elf";

// ELF machine constants (from the elf crate's abi module).
// These are marked [[maybe_unused]] because only one will be used depending
// on the architecture being built for.
[[maybe_unused]] constexpr uint16_t kEm386 = 3;
[[maybe_unused]] constexpr uint16_t kEmX8664 = 62;
[[maybe_unused]] constexpr uint16_t kEmAArch64 = 183;

// Joins a directory prefix and child path component with a path separator.
std::string JoinPath(std::string_view base, std::string_view child) {
  if (base.empty()) {
    return std::string(child);
  }
  if (base.back() == '/') {
    return absl::StrCat(base, child);
  }
  return absl::StrCat(base, "/", child);
}

// Resolves a fixture filename under the `elf/testdata` directory.
std::string GetTestdataPath(std::string_view filename) {
#ifdef ELF_TESTDATA_DIR
  return JoinPath(ELF_TESTDATA_DIR, filename);
#else
  return JoinPath("testdata", filename);
#endif
}

// Reads the entire contents of `path` in binary mode.
absl::StatusOr<std::string> ReadFileBytes(const std::string& path) {
  std::unique_ptr<std::FILE, int (*)(std::FILE*)> file(
      std::fopen(path.c_str(), "rb"), &std::fclose);
  if (file == nullptr) {
    return absl::NotFoundError(absl::StrCat("Could not open ", path));
  }
  std::string contents;
  char buffer[4096];
  while (size_t n = std::fread(buffer, 1, sizeof(buffer), file.get())) {
    contents.append(buffer, n);
  }
  if (std::ferror(file.get()) != 0) {
    return absl::InternalError(absl::StrCat("Failed to read ", path));
  }
  return contents;
}

// Writes `content` to `path` in binary mode, verifying flush and close.
absl::Status WriteFileBytes(const std::string& path, std::string_view content) {
  std::ofstream file(path, std::ios::binary);
  if (!file.is_open()) {
    return absl::InternalError(absl::StrCat("Could not open ", path));
  }
  if (!content.empty()) {
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
  }
  file.close();
  if (!file) {
    return absl::InternalError(absl::StrCat("Failed to write ", path));
  }
  return absl::OkStatus();
}

struct ElfTestParam {
  std::string_view elf_path;
  elf_bridge::ElfClass expected_class;
  elf_bridge::ElfMachine expected_machine;
  uint16_t expected_machine_code;
  std::string_view expected_osabi;
  // readelf -d <elf_file> | grep HASH
  bool has_sysv_hash;
  // readelf -d <elf_file> | grep GNU_HASH
  bool has_gnu_hash;
  // readelf --dyn-syms -V <elf_file>
  bool has_version_req;
  bool has_version_def;
  // readelf -r <elf_file>
  std::string_view rel_section_name;
  int expected_rel_count;
  // readelf -r <elf_file>
  std::string_view rela_section_name;
  int expected_rela_count;
  // .dynsym or .symtab properties
  std::string_view symtab_section_name;
  std::string_view strtab_section_name;
  uint64_t symtab_entsize;
  uint64_t symtab_flags;
  uint64_t symtab_offset;
  uint64_t symtab_addr;
  uint32_t symtab_link;
  uint32_t symtab_info;
  uint64_t symtab_align;
  // compression
  uint32_t expected_compression_type;
  bool has_note_gnu_build_id_section;
  bool has_segments;
};

class ElfBridgeTest : public testing::TestWithParam<ElfTestParam> {
 protected:
  void SetUp() override {
    std::string path = GetTestdataPath(GetParam().elf_path);
    absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
    ASSERT_THAT(elf_contents, IsOk());
    elf_contents_ = std::move(*elf_contents);
    elf_bytes_ = elf_bridge::ElfBytes::Parse(elf_contents_);
  }

  std::string elf_contents_;
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes_;
};

absl::StatusOr<std::vector<elf_bridge::ProgramHeader>> FindProgramHeaders(
    const elf_bridge::SegmentTable& segments,
    elf_cpp_bindings::constants::ProgramHeaderType target_type) {
  std::vector<elf_bridge::ProgramHeader> headers;
  for (size_t i = 0; i < segments.size(); ++i) {
    ABSL_ASSIGN_OR_RETURN(elf_bridge::ProgramHeader header,
                          segments.GetProgramHeader(i));
    ABSL_ASSIGN_OR_RETURN(elf_cpp_bindings::constants::ProgramHeaderType type,
                          header.GetType());
    if (type == target_type) {
      headers.push_back(header);
    }
  }
  return headers;
}

absl::StatusOr<std::optional<elf_bridge::ProgramHeader>> FindProgramHeader(
    const elf_bridge::SegmentTable& segments,
    elf_cpp_bindings::constants::ProgramHeaderType target_type) {
  ABSL_ASSIGN_OR_RETURN(std::vector<elf_bridge::ProgramHeader> headers,
                        FindProgramHeaders(segments, target_type));
  if (headers.empty()) {
    return std::nullopt;
  }
  return headers.front();
}

absl::StatusOr<std::optional<elf_bridge::Dyn>> FindDynByTag(
    const elf_bridge::DynTable& dyn_table, elf_bridge::DynamicTag target_tag) {
  for (size_t i = 0; i < dyn_table.size(); ++i) {
    ABSL_ASSIGN_OR_RETURN(elf_bridge::Dyn dyn, dyn_table.GetDyn(i));
    if (dyn.GetTag() == target_tag) {
      return dyn;
    }
  }
  return std::nullopt;
}

absl::StatusOr<std::optional<elf_bridge::Symbol>> LookupSymbol(
    const elf_bridge::SymbolTableWithStrings& symbol_table,
    std::string_view symbol_name) {
  for (size_t i = 0; i < symbol_table.GetSymbolTable().size(); ++i) {
    ABSL_ASSIGN_OR_RETURN(elf_bridge::Symbol symbol,
                          symbol_table.GetSymbolTable().GetSymbol(i));
    ABSL_ASSIGN_OR_RETURN(std::string current_symbol_name,
                          symbol_table.GetStringTable().Get(symbol.GetName()));
    if (current_symbol_name == symbol_name) {
      return symbol;
    }
  }
  return std::nullopt;
}

template <typename T>
absl::StatusOr<std::optional<elf_bridge::Note>> FindNote(
    T& elf_parser, const elf_bridge::SegmentTable& segments,
    elf_cpp_bindings::note::NoteType note_type) {
  ABSL_ASSIGN_OR_RETURN(
      std::vector<elf_bridge::ProgramHeader> note_headers,
      FindProgramHeaders(segments,
                         elf_cpp_bindings::constants::ProgramHeaderType::kNote));
  for (const auto& header : note_headers) {
    ABSL_ASSIGN_OR_RETURN(elf_bridge::NoteTable note_table,
                          elf_parser.GetSegmentDataAsNotes(header));
    for (size_t j = 0; j < note_table.size(); ++j) {
      ABSL_ASSIGN_OR_RETURN(elf_bridge::Note note, note_table.Get(j));
      if (note.GetType() == note_type) {
        return note;
      }
    }
  }
  return std::nullopt;
}

INSTANTIATE_TEST_SUITE_P(
    ElfCc, ElfBridgeTest,
    testing::Values(
        ElfTestParam{
            .elf_path = kElfCcPath,
            .expected_class = elf_bridge::ElfClass::kElf64,
            .expected_machine = static_cast<elf_bridge::ElfMachine>(kEmX8664),
            .expected_machine_code = kEmX8664,
            .expected_osabi = "ELFOSABI_SYSV",
            .has_sysv_hash = false,
            .has_gnu_hash = true,
            .has_version_req = true,
            .has_version_def = true,
            .rel_section_name = "",
            .expected_rel_count = 0,
            .rela_section_name = ".rela.dyn",
            .expected_rela_count = 8,
            .symtab_section_name = ".dynsym",
            .strtab_section_name = ".dynstr",
            .symtab_entsize = 24,
            .symtab_flags = 2,
            .symtab_offset = 1008,
            .symtab_addr = 1008,
            .symtab_link = 5,
            .symtab_info = 1,
            .symtab_align = 8,
            .expected_compression_type = 2,  // zstd
            .has_note_gnu_build_id_section = false,
            .has_segments = true,
        },
        ElfTestParam{
            .elf_path = kElfCc32Path,
            .expected_class = elf_bridge::ElfClass::kElf32,
            .expected_machine = static_cast<elf_bridge::ElfMachine>(kEm386),
            .expected_machine_code = kEm386,
            .expected_osabi = "ELFOSABI_SYSV",
            .has_sysv_hash = false,
            .has_gnu_hash = false,
            .has_version_req = false,
            .has_version_def = false,
            .rel_section_name = ".rel.text",
            .expected_rel_count = 5,
            .rela_section_name = "",
            .expected_rela_count = 0,
            .symtab_section_name = ".symtab",
            .strtab_section_name = ".strtab",
            .symtab_entsize = 16,
            .symtab_flags = 0,
            .symtab_offset = 296,
            .symtab_addr = 0,
            .symtab_link = 12,
            .symtab_info = 4,
            .symtab_align = 4,
            .expected_compression_type = 0,  // Not compressed
            .has_note_gnu_build_id_section = false,
            .has_segments = false,
        },
        ElfTestParam{
            .elf_path = kElfCcSysvPath,
            .expected_class = elf_bridge::ElfClass::kElf64,
            .expected_machine = static_cast<elf_bridge::ElfMachine>(kEmX8664),
            .expected_machine_code = kEmX8664,
            .expected_osabi = "ELFOSABI_SYSV",
            .has_sysv_hash = true,
            .has_gnu_hash = false,
            .has_version_req = true,
            .has_version_def = true,
            .rel_section_name = "",
            .expected_rel_count = 0,
            .rela_section_name = ".rela.dyn",
            .expected_rela_count = 8,
            .symtab_section_name = ".dynsym",
            .strtab_section_name = ".dynstr",
            .symtab_entsize = 24,
            .symtab_flags = 2,
            .symtab_offset = 1000,
            .symtab_addr = 1000,
            .symtab_link = 5,
            .symtab_info = 1,
            .symtab_align = 8,
            .expected_compression_type = 2,  // zstd
            .has_note_gnu_build_id_section = false,
            .has_segments = true,
        }));

TEST_P(ElfBridgeTest, Header) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<elf_bridge::FileHeader> header = elf_bytes_->GetFileHeader();
  ASSERT_THAT(header, IsOk());

  EXPECT_THAT(header->GetClass(), Eq(GetParam().expected_class));
  EXPECT_THAT(header->GetMachine(), IsOkAndHolds(GetParam().expected_machine));
}

TEST_P(ElfBridgeTest, Segments) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SegmentTable>> segments =
      elf_bytes_->GetSegments();
  ASSERT_THAT(segments, IsOk());
  if (!segments->has_value()) {
    GTEST_SKIP() << "No segments in this ELF file.";
  }
  EXPECT_GT((*segments)->size(), 0);
  for (size_t i = 0; i < (*segments)->size(); ++i) {
    ASSERT_THAT((*segments)->GetProgramHeader(i), IsOk());
  }
}

TEST_P(ElfBridgeTest, SegmentTableFailsOnInvalidIndex) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SegmentTable>> segments =
      elf_bytes_->GetSegments();
  ASSERT_THAT(segments, IsOk());
  if (!segments->has_value()) {
    GTEST_SKIP() << "No segments in this ELF file.";
  }
  EXPECT_THAT((*segments)->GetProgramHeader((*segments)->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_P(ElfBridgeTest, GetSegmentData) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SegmentTable>> segments =
      elf_bytes_->GetSegments();
  ASSERT_THAT(segments, IsOk());
  if (!segments->has_value()) {
    GTEST_SKIP() << "No segments in this ELF file.";
  }
  ASSERT_TRUE(segments->has_value());
  ASSERT_GT((*segments)->size(), 0);

  absl::StatusOr<elf_bridge::ProgramHeader> header =
      (*segments)->GetProgramHeader(0);
  ASSERT_THAT(header, IsOk());
  absl::StatusOr<std::string> segment_data =
      elf_bytes_->GetSegmentData(*header);
  ASSERT_THAT(segment_data, IsOk());
  EXPECT_FALSE(segment_data->empty());
}

TEST_P(ElfBridgeTest, ProgramHeaderGetType) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SegmentTable>> segments =
      elf_bytes_->GetSegments();
  ASSERT_THAT(segments, IsOk());
  if (!segments->has_value()) {
    GTEST_SKIP() << "No segments in this ELF file.";
  }
  ASSERT_GT((*segments)->size(), 0);

  absl::StatusOr<elf_bridge::ProgramHeader> header =
      (*segments)->GetProgramHeader(0);
  ASSERT_THAT(header, IsOk());
  EXPECT_THAT(header->GetType(),
              IsOkAndHolds(elf_bridge::ProgramHeaderType::kPhdr));
}

TEST_P(ElfBridgeTest, GetSymbolTable) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_bytes_->GetSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());
  EXPECT_GT((*symbol_table)->GetSymbolTable().size(), 0);
  for (size_t i = 0; i < (*symbol_table)->GetSymbolTable().size(); ++i) {
    absl::StatusOr<elf_bridge::Symbol> symbol =
        (*symbol_table)->GetSymbolTable().GetSymbol(i);
    ASSERT_THAT(symbol, IsOk());
    ASSERT_THAT((*symbol_table)->GetStringTable().Get(symbol->GetName()),
                IsOk());
  }
}

TEST_P(ElfBridgeTest, UndefinedSymbolProperties) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_bytes_->GetSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());

  // Check symbol 0 - the undefined symbol.
  absl::StatusOr<elf_bridge::Symbol> symbol0 =
      (*symbol_table)->GetSymbolTable().GetSymbol(0);
  ASSERT_THAT(symbol0, IsOk());
  EXPECT_EQ(symbol0->GetName(), 0);
  absl::StatusOr<std::string> symbol0_name =
      (*symbol_table)->GetStringTable().Get(symbol0->GetName());
  ASSERT_THAT(symbol0_name, IsOk());
  EXPECT_TRUE(symbol0_name->empty());
  EXPECT_TRUE(symbol0->IsUndefined());
  EXPECT_EQ(symbol0->GetSectionHeaderIndex(), 0);
  EXPECT_EQ(symbol0->GetValue(), 0);
  EXPECT_EQ(symbol0->GetSize(), 0);
  EXPECT_THAT(symbol0->GetType(),
              IsOkAndHolds(elf_bridge::SymbolType::kNoType));
  EXPECT_THAT(symbol0->GetBinding(),
              IsOkAndHolds(elf_bridge::SymbolBind::kLocal));
  EXPECT_THAT(symbol0->GetVisibility(),
              IsOkAndHolds(elf_bridge::SymbolVisibility::kDefault));
}

TEST_P(ElfBridgeTest, ChdirSymbolProperties) {
  if (GetParam().expected_class == elf_bridge::ElfClass::kElf32) {
    GTEST_SKIP() << "chdir symbol not present in 32-bit object file.";
  }
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_bytes_->GetSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());

  absl::StatusOr<std::optional<elf_bridge::Symbol>> chdir_symbol =
      LookupSymbol(**symbol_table, "chdir");
  ASSERT_THAT(chdir_symbol, IsOk());
  ASSERT_TRUE(chdir_symbol->has_value())
      << "Symbol 'chdir' not found in ELF file";

  EXPECT_FALSE((*chdir_symbol)->IsUndefined());
  EXPECT_NE((*chdir_symbol)->GetSectionHeaderIndex(), 0);
  EXPECT_GT((*chdir_symbol)->GetValue(), 0);
  EXPECT_GT((*chdir_symbol)->GetSize(), 0);
  EXPECT_THAT((*chdir_symbol)->GetType(),
              IsOkAndHolds(elf_bridge::SymbolType::kFunc));
  EXPECT_THAT((*chdir_symbol)->GetBinding(),
              IsOkAndHolds(elf_bridge::SymbolBind::kWeak));
}

TEST_P(ElfBridgeTest, SymbolTableFailsOnInvalidIndex) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_bytes_->GetSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());
  EXPECT_THAT((*symbol_table)
                  ->GetSymbolTable()
                  .GetSymbol((*symbol_table)->GetSymbolTable().size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_P(ElfBridgeTest, SectionHeaders) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeaderTable>>
      section_headers = elf_bytes_->GetSectionHeaders();
  ASSERT_THAT(section_headers, IsOk());
  ASSERT_TRUE(section_headers->has_value());
  EXPECT_GT((*section_headers)->size(), 0);
  for (size_t i = 0; i < (*section_headers)->size(); ++i) {
    ASSERT_THAT((*section_headers)->GetSectionHeader(i), IsOk());
  }
}

TEST_P(ElfBridgeTest, SectionHeadersFailsOnInvalidIndex) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeaderTable>>
      section_headers = elf_bytes_->GetSectionHeaders();
  ASSERT_THAT(section_headers, IsOk());
  ASSERT_TRUE(section_headers->has_value());
  EXPECT_THAT((*section_headers)->GetSectionHeader((*section_headers)->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_P(ElfBridgeTest, SectionHeaderByName) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> header =
      elf_bytes_->GetSectionHeaderByName(GetParam().symtab_section_name);
  ASSERT_THAT(header, IsOk());
  ASSERT_TRUE(header->has_value());
  EXPECT_EQ((*header)->GetEntrySize(), GetParam().symtab_entsize);
  EXPECT_EQ((*header)->GetFlags(), GetParam().symtab_flags);
  EXPECT_EQ((*header)->GetOffset(), GetParam().symtab_offset);
  EXPECT_EQ((*header)->GetAddress(), GetParam().symtab_addr);
  EXPECT_GT((*header)->GetSize(), 0);
  EXPECT_EQ((*header)->GetSize() % (*header)->GetEntrySize(), 0);
  EXPECT_EQ((*header)->GetLink(), GetParam().symtab_link);
  EXPECT_EQ((*header)->GetInfo(), GetParam().symtab_info);
  EXPECT_EQ((*header)->GetAddressAlign(), GetParam().symtab_align);
}

TEST_P(ElfBridgeTest, SectionHeadersWithStrTab) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<elf_bridge::SectionHeaderTableWithStrings>
      section_headers_with_strings = elf_bytes_->GetSectionHeadersWithStrTab();
  ASSERT_THAT(section_headers_with_strings, IsOk());
  EXPECT_TRUE(
      section_headers_with_strings->GetSectionHeaderTable().has_value());
  EXPECT_TRUE(section_headers_with_strings->GetStringTable().has_value());
}

TEST_P(ElfBridgeTest, GetSectionData) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> header =
      elf_bytes_->GetSectionHeaderByName(GetParam().symtab_section_name);
  ASSERT_THAT(header, IsOk());
  ASSERT_TRUE(header->has_value());

  absl::StatusOr<elf_bridge::SectionData> section_data =
      elf_bytes_->GetSectionData(**header);
  ASSERT_THAT(section_data, IsOk());
  EXPECT_FALSE(section_data->GetData().empty());
  EXPECT_FALSE(section_data->GetCompression().has_value());
}

TEST_P(ElfBridgeTest, GetSectionDataCompressed) {
  ASSERT_THAT(elf_bytes_, IsOk());
  std::vector<std::string> sections = {".debug_info", ".debug_line",
                                       ".debug_abbrev", ".debug_str"};
  bool compressed_section_found = false;
  for (const auto& section_name : sections) {
    absl::StatusOr<std::optional<elf_bridge::SectionHeader>> header =
        elf_bytes_->GetSectionHeaderByName(section_name);
    ASSERT_THAT(header, IsOk());
    if (header->has_value()) {
      absl::StatusOr<elf_bridge::SectionData> section_data =
          elf_bytes_->GetSectionData(**header);
      ASSERT_THAT(section_data, IsOk());
      if (section_data->GetCompression().has_value()) {
        compressed_section_found = true;
        EXPECT_FALSE(section_data->GetData().empty());
        EXPECT_EQ(section_data->GetCompression()->GetType(),
                  GetParam().expected_compression_type);
        EXPECT_GT(section_data->GetCompression()->GetSize(), 0);
        EXPECT_EQ(section_data->GetCompression()->GetAddressAlign(), 1);
        break;
      }
    }
  }
  if (!compressed_section_found) {
    GTEST_SKIP() << "No compressed debug section in test ELF, skipping "
                    "compression test.";
  }
}

TEST_P(ElfBridgeTest, GetSectionDataAsStrTab) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> header =
      elf_bytes_->GetSectionHeaderByName(GetParam().strtab_section_name);
  ASSERT_THAT(header, IsOk());
  ASSERT_TRUE(header->has_value());

  absl::StatusOr<elf_bridge::StringTable> string_table =
      elf_bytes_->GetSectionDataAsStrTab(**header);
  ASSERT_THAT(string_table, IsOk());
  // The first entry is always an empty string.
  EXPECT_THAT(string_table->Get(0), IsOkAndHolds(Eq("")));
}

TEST_P(ElfBridgeTest, DynamicSymbolTable) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_bytes_->GetDynamicSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  if (!symbol_table->has_value()) {
    GTEST_SKIP() << "No dynamic symbol table in this ELF file.";
  }
  ASSERT_TRUE(symbol_table->has_value());
  EXPECT_GT((*symbol_table)->GetSymbolTable().size(), 0);
  for (size_t i = 0; i < (*symbol_table)->GetSymbolTable().size(); ++i) {
    absl::StatusOr<elf_bridge::Symbol> symbol =
        (*symbol_table)->GetSymbolTable().GetSymbol(i);
    ASSERT_THAT(symbol, IsOk());
    ASSERT_THAT((*symbol_table)->GetStringTable().Get(symbol->GetName()),
                IsOk());
  }
}

TEST_P(ElfBridgeTest, GetDynamic) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::DynTable>> dynamic_table =
      elf_bytes_->GetDynamic();
  ASSERT_THAT(dynamic_table, IsOk());
  if (!dynamic_table->has_value()) {
    GTEST_SKIP() << "No dynamic table in this ELF file.";
  }
  ASSERT_TRUE(dynamic_table->has_value());
  EXPECT_GT((*dynamic_table)->size(), 0);
  for (size_t i = 0; i < (*dynamic_table)->size(); ++i) {
    ASSERT_THAT((*dynamic_table)->GetDyn(i), IsOk());
  }
}

TEST_P(ElfBridgeTest, DynTableFailsOnInvalidIndex) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::DynTable>> dynamic_table =
      elf_bytes_->GetDynamic();
  ASSERT_THAT(dynamic_table, IsOk());
  if (!dynamic_table->has_value()) {
    GTEST_SKIP() << "No dynamic table in this ELF file.";
  }
  EXPECT_THAT((*dynamic_table)->GetDyn((*dynamic_table)->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_P(ElfBridgeTest, DynProperties) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<std::optional<elf_bridge::DynTable>> dynamic_table =
      elf_bytes_->GetDynamic();
  ASSERT_THAT(dynamic_table, IsOk());
  if (!dynamic_table->has_value()) {
    if (GetParam().has_gnu_hash) {
      ADD_FAILURE() << "Expected GNU_HASH but no dynamic table found.";
    }
    GTEST_SKIP() << "No dynamic table in this ELF file.";
  }

  bool gnu_hash_found = false;
  absl::StatusOr<std::optional<elf_bridge::Dyn>> gnu_hash_dyn =
      FindDynByTag(**dynamic_table, elf_bridge::DynamicTag::kGnuHash);
  ASSERT_THAT(gnu_hash_dyn, IsOk());
  if (gnu_hash_dyn->has_value()) {
    gnu_hash_found = true;
    EXPECT_GT((*gnu_hash_dyn)->GetValue(), 0);
    EXPECT_EQ((*gnu_hash_dyn)->GetPtr(), (*gnu_hash_dyn)->GetValue());
  }
  EXPECT_EQ(gnu_hash_found, GetParam().has_gnu_hash);
}

TEST_P(ElfBridgeTest, StringTableGet) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<elf_bridge::SectionHeaderTableWithStrings>
      section_headers_with_strings = elf_bytes_->GetSectionHeadersWithStrTab();
  ASSERT_THAT(section_headers_with_strings, IsOk());
  const std::optional<elf_bridge::StringTable>& string_table =
      section_headers_with_strings->GetStringTable();
  ASSERT_TRUE(string_table.has_value());
  // The first entry in a string table is always an empty string.
  EXPECT_THAT(string_table->Get(0), IsOkAndHolds(Eq("")));

  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> header =
      elf_bytes_->GetSectionHeaderByName(GetParam().symtab_section_name);
  ASSERT_THAT(header, IsOk());
  ASSERT_TRUE(header->has_value());

  EXPECT_THAT(string_table->Get((*header)->GetName()),
              IsOkAndHolds(Eq(GetParam().symtab_section_name)));
}

TEST_P(ElfBridgeTest, GetSectionDataAsRels) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (GetParam().rel_section_name.empty()) {
    GTEST_SKIP() << "No relevant .rel section in this ELF file.";
  }

  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> rel_section_header =
      elf_bytes_->GetSectionHeaderByName(GetParam().rel_section_name);
  ASSERT_THAT(rel_section_header, IsOk());
  ASSERT_TRUE(rel_section_header->has_value());

  absl::StatusOr<elf_bridge::RelTable> rel_table =
      elf_bytes_->GetSectionDataAsRels(**rel_section_header);
  ASSERT_THAT(rel_table, IsOk());
  EXPECT_EQ(!rel_table->empty(), GetParam().expected_rel_count > 0);
  EXPECT_EQ(rel_table->empty(), GetParam().expected_rel_count == 0);
  if (!rel_table->empty()) {
    absl::StatusOr<elf_bridge::Rel> rel0 = rel_table->GetRel(0);
    ASSERT_THAT(rel0, IsOk());
    EXPECT_GT(rel0->GetOffset(), 0);
    // In our 32-bit golden file, the first relocation is R_386_PC32 (type 2)
    // pointing to symbol index 5.
    EXPECT_EQ(rel0->GetSym(), 5);
    EXPECT_EQ(rel0->GetType(), 2);
  }
}

TEST_P(ElfBridgeTest, RelTableFailsOnInvalidIndex) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (GetParam().rel_section_name.empty()) {
    GTEST_SKIP() << "No relevant .rel section in this ELF file.";
  }

  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> rel_section_header =
      elf_bytes_->GetSectionHeaderByName(GetParam().rel_section_name);
  ASSERT_THAT(rel_section_header, IsOk());
  ASSERT_TRUE(rel_section_header->has_value());

  absl::StatusOr<elf_bridge::RelTable> rel_table =
      elf_bytes_->GetSectionDataAsRels(**rel_section_header);
  ASSERT_THAT(rel_table, IsOk());
  EXPECT_THAT(rel_table->GetRel(rel_table->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_P(ElfBridgeTest, GetSectionDataAsRelas) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (GetParam().rela_section_name.empty()) {
    GTEST_SKIP() << "No relevant .rela section in this ELF file.";
  }
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> rela_section_header =
      elf_bytes_->GetSectionHeaderByName(GetParam().rela_section_name);
  ASSERT_THAT(rela_section_header, IsOk());
  ASSERT_TRUE(rela_section_header->has_value());

  absl::StatusOr<elf_bridge::RelaTable> rela_table =
      elf_bytes_->GetSectionDataAsRelas(**rela_section_header);
  ASSERT_THAT(rela_table, IsOk());
  EXPECT_EQ(!rela_table->empty(), GetParam().expected_rela_count > 0);
  EXPECT_EQ(rela_table->empty(), GetParam().expected_rela_count == 0);
  if (!rela_table->empty()) {
    absl::StatusOr<elf_bridge::Rela> rela0 = rela_table->GetRela(0);
    ASSERT_THAT(rela0, IsOk());
    EXPECT_GT(rela0->GetOffset(), 0);

    // In our 64-bit golden files, the first relocation is R_X86_64_RELATIVE
    // (type 8), which does not reference a symbol (index 0).
    EXPECT_EQ(rela0->GetSym(), 0);
    EXPECT_EQ(rela0->GetType(), 8);

    // To verify non-zero symbol index parsing, we check the fourth relocation
    // which is R_X86_64_GLOB_DAT (type 6) and points to symbol index 1.
    ASSERT_GE(rela_table->size(), 4);
    absl::StatusOr<elf_bridge::Rela> rela3 = rela_table->GetRela(3);
    ASSERT_THAT(rela3, IsOk());
    EXPECT_GT(rela3->GetOffset(), 0);
    EXPECT_EQ(rela3->GetSym(), 1);
    EXPECT_EQ(rela3->GetType(), 6);
  }
}

TEST_P(ElfBridgeTest, RelaTableFailsOnInvalidIndex) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (GetParam().rela_section_name.empty()) {
    GTEST_SKIP() << "No relevant .rela section in this ELF file.";
  }
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> rela_section_header =
      elf_bytes_->GetSectionHeaderByName(GetParam().rela_section_name);
  ASSERT_THAT(rela_section_header, IsOk());
  ASSERT_TRUE(rela_section_header->has_value());

  absl::StatusOr<elf_bridge::RelaTable> rela_table =
      elf_bytes_->GetSectionDataAsRelas(**rela_section_header);
  ASSERT_THAT(rela_table, IsOk());
  EXPECT_THAT(rela_table->GetRela(rela_table->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_P(ElfBridgeTest, SectionNoteTablePropertiesAndGnuBuildId) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (!GetParam().has_note_gnu_build_id_section) {
    GTEST_SKIP() << "No .note.gnu.build-id section in this ELF file.";
  }
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> header =
      elf_bytes_->GetSectionHeaderByName(".note.gnu.build-id");
  ASSERT_THAT(header, IsOk());
  ASSERT_TRUE(header->has_value());

  absl::StatusOr<elf_bridge::NoteTable> note_table =
      elf_bytes_->GetSectionDataAsNotes(**header);
  ASSERT_THAT(note_table, IsOk());
  EXPECT_EQ(note_table->size(), 1);
  absl::StatusOr<elf_bridge::Note> note = note_table->Get(0);
  ASSERT_THAT(note, IsOk());
  EXPECT_EQ(note->GetType(), elf_cpp_bindings::note::NoteType::kGnuBuildId);
  absl::StatusOr<elf_bridge::NoteGnuBuildId> build_id = note->GetAsGnuBuildId();
  ASSERT_THAT(build_id, IsOk());
  EXPECT_GT(build_id->GetBuildId().size(), 0);
  EXPECT_THAT(note->GetAsGnuAbiTag(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(note->GetAsUnknown(), StatusIs(absl::StatusCode::kInternal));
}

TEST_P(ElfBridgeTest, SectionNoteTableFailsOnInvalidIndex) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (!GetParam().has_note_gnu_build_id_section) {
    GTEST_SKIP() << "No .note.gnu.build-id section in this ELF file.";
  }
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> header =
      elf_bytes_->GetSectionHeaderByName(".note.gnu.build-id");
  ASSERT_THAT(header, IsOk());
  ASSERT_TRUE(header->has_value());

  absl::StatusOr<elf_bridge::NoteTable> note_table =
      elf_bytes_->GetSectionDataAsNotes(**header);
  ASSERT_THAT(note_table, IsOk());
  EXPECT_THAT(note_table->Get(note_table->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_P(ElfBridgeTest, SegmentNoteTablePropertiesAndNotes) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (!GetParam().has_segments) {
    GTEST_SKIP() << "No segments in this ELF file.";
  }
  absl::StatusOr<std::optional<elf_bridge::SegmentTable>> segments =
      elf_bytes_->GetSegments();
  ASSERT_THAT(segments, IsOk());
  ASSERT_TRUE(segments->has_value());

  absl::StatusOr<std::optional<elf_bridge::Note>> abi_tag_note = FindNote(
      *elf_bytes_, **segments, elf_cpp_bindings::note::NoteType::kGnuAbiTag);
  ASSERT_THAT(abi_tag_note, IsOk());
  ASSERT_TRUE(abi_tag_note->has_value());
  absl::StatusOr<elf_bridge::NoteGnuAbiTag> abi_tag =
      (*abi_tag_note)->GetAsGnuAbiTag();
  ASSERT_THAT(abi_tag, IsOk());
  EXPECT_EQ(abi_tag->GetOs(), 0);
  EXPECT_EQ(abi_tag->GetMajor(), 3);
  EXPECT_EQ(abi_tag->GetMinor(), 2);
  EXPECT_EQ(abi_tag->GetSubminor(), 0);
  EXPECT_THAT((*abi_tag_note)->GetAsGnuBuildId(),
              StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT((*abi_tag_note)->GetAsUnknown(),
              StatusIs(absl::StatusCode::kInternal));

  absl::StatusOr<std::optional<elf_bridge::Note>> build_id_note = FindNote(
      *elf_bytes_, **segments, elf_cpp_bindings::note::NoteType::kGnuBuildId);
  ASSERT_THAT(build_id_note, IsOk());
  ASSERT_TRUE(build_id_note->has_value());
  absl::StatusOr<elf_bridge::NoteGnuBuildId> build_id =
      (*build_id_note)->GetAsGnuBuildId();
  ASSERT_THAT(build_id, IsOk());
  EXPECT_GT(build_id->GetBuildId().size(), 0);
  EXPECT_THAT((*build_id_note)->GetAsGnuAbiTag(),
              StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT((*build_id_note)->GetAsUnknown(),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_P(ElfBridgeTest, SegmentNoteTableFailsOnInvalidIndex) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (!GetParam().has_segments) {
    GTEST_SKIP() << "No segments in this ELF file.";
  }
  absl::StatusOr<std::optional<elf_bridge::SegmentTable>> segments =
      elf_bytes_->GetSegments();
  ASSERT_THAT(segments, IsOk());
  ASSERT_TRUE(segments->has_value());

  absl::StatusOr<std::optional<elf_bridge::ProgramHeader>> note_header =
      FindProgramHeader(**segments,
                        elf_cpp_bindings::constants::ProgramHeaderType::kNote);
  ASSERT_THAT(note_header, IsOk());
  ASSERT_TRUE(note_header->has_value());

  absl::StatusOr<elf_bridge::NoteTable> note_table =
      elf_bytes_->GetSegmentDataAsNotes(**note_header);
  ASSERT_THAT(note_table, IsOk());
  EXPECT_THAT(note_table->Get(note_table->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_P(ElfBridgeTest, CommonDataLoadsCorrectly) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<elf_bridge::CommonElfData> common_data =
      elf_bytes_->GetCommonData();
  ASSERT_THAT(common_data, IsOk());
  EXPECT_TRUE(common_data->GetSymbolTable().has_value());
  EXPECT_TRUE(common_data->GetSymbolTableStrings().has_value());
  if (GetParam().expected_class == elf_bridge::ElfClass::kElf64) {
    EXPECT_TRUE(common_data->GetDynamicSymbolTable().has_value());
    EXPECT_TRUE(common_data->GetDynamicSymbolTableStrings().has_value());
    EXPECT_TRUE(common_data->GetDynamicTable().has_value());
  }
  EXPECT_EQ(common_data->GetSysVHashTable().has_value(),
            GetParam().has_sysv_hash);
  EXPECT_EQ(common_data->GetGnuHashTable().has_value(),
            GetParam().has_gnu_hash);
}

TEST_P(ElfBridgeTest, HashTableFindExistingSymbol) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<elf_bridge::CommonElfData> common_data =
      elf_bytes_->GetCommonData();
  ASSERT_THAT(common_data, IsOk());

  if (!common_data->GetGnuHashTable().has_value() &&
      !common_data->GetSysVHashTable().has_value()) {
    GTEST_SKIP() << "No hash table in this ELF file.";
  }

  ASSERT_TRUE(common_data->GetDynamicSymbolTable().has_value());
  ASSERT_TRUE(common_data->GetDynamicSymbolTableStrings().has_value());
  const elf_bridge::SymbolTable& dynamic_symbols =
      *common_data->GetDynamicSymbolTable();
  const elf_bridge::StringTable& dynamic_symbol_strings =
      *common_data->GetDynamicSymbolTableStrings();

  absl::StatusOr<std::optional<elf_bridge::SymbolVersionTable>> version_table =
      elf_bytes_->GetSymbolVersionTable();
  ASSERT_THAT(version_table, IsOk());
  ASSERT_TRUE(version_table->has_value());

  std::string symbol_to_find = "foo";

  absl::StatusOr<std::optional<elf_bridge::SymbolFindResult>> find_result =
      common_data->GetGnuHashTable().has_value()
          ? common_data->GetGnuHashTable()->Find(
                symbol_to_find, dynamic_symbols, dynamic_symbol_strings)
          : common_data->GetSysVHashTable()->Find(
                symbol_to_find, dynamic_symbols, dynamic_symbol_strings);
  ASSERT_THAT(find_result, IsOk());

  // We expect symbol to be found via hash table in elf_cc.elf.
  ASSERT_TRUE(find_result->has_value());
  EXPECT_GT((*find_result)->GetIndex(), 0);
  const elf_bridge::Symbol& symbol = (*find_result)->GetSymbol();
  EXPECT_THAT(dynamic_symbol_strings.Get(symbol.GetName()),
              IsOkAndHolds(Eq(symbol_to_find)));
}

TEST_P(ElfBridgeTest, HashTableFindNonExistingSymbol) {
  ASSERT_THAT(elf_bytes_, IsOk());
  absl::StatusOr<elf_bridge::CommonElfData> common_data =
      elf_bytes_->GetCommonData();
  ASSERT_THAT(common_data, IsOk());

  if (!common_data->GetGnuHashTable().has_value() &&
      !common_data->GetSysVHashTable().has_value()) {
    GTEST_SKIP() << "No hash table in this ELF file.";
  }

  ASSERT_TRUE(common_data->GetDynamicSymbolTable().has_value());
  ASSERT_TRUE(common_data->GetDynamicSymbolTableStrings().has_value());
  const elf_bridge::SymbolTable& dynamic_symbols =
      *common_data->GetDynamicSymbolTable();
  const elf_bridge::StringTable& dynamic_symbol_strings =
      *common_data->GetDynamicSymbolTableStrings();

  if (common_data->GetGnuHashTable().has_value()) {
    EXPECT_THAT(common_data->GetGnuHashTable()->Find(
                    "surely_this_symbol_does_not_exist", dynamic_symbols,
                    dynamic_symbol_strings),
                IsOkAndHolds(Eq(std::nullopt)));
  } else {
    EXPECT_THAT(common_data->GetSysVHashTable()->Find(
                    "surely_this_symbol_does_not_exist", dynamic_symbols,
                    dynamic_symbol_strings),
                IsOkAndHolds(Eq(std::nullopt)));
  }
}

TEST_P(ElfBridgeTest, SymbolVersionTable) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (!GetParam().has_version_req && !GetParam().has_version_def) {
    GTEST_SKIP() << "No symbol version table in this ELF file.";
  }
  absl::StatusOr<std::optional<elf_bridge::SymbolVersionTable>> version_table =
      elf_bytes_->GetSymbolVersionTable();
  ASSERT_THAT(version_table, IsOk());
  ASSERT_TRUE(version_table->has_value());

  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      dynamic_symbols = elf_bytes_->GetDynamicSymbolTable();
  ASSERT_THAT(dynamic_symbols, IsOk());
  ASSERT_TRUE(dynamic_symbols->has_value());

  bool found_req = false;
  bool found_def = false;
  for (size_t i = 0; i < (*dynamic_symbols)->GetSymbolTable().size(); ++i) {
    absl::StatusOr<std::optional<elf_bridge::SymbolRequirement>> req =
        (*version_table)->GetRequirement(i);
    ASSERT_THAT(req, IsOk());
    if (req->has_value()) {
      found_req = true;
      EXPECT_EQ((*req)->GetFile(), "libc.so.6");
      // The libc.so.6 requirement has no special flags (e.g. not VER_FLG_WEAK)
      EXPECT_EQ((*req)->GetFlags(), 0);
      EXPECT_FALSE((*req)->IsHidden());
      if ((*req)->GetName() == "GLIBC_2.34") {
        EXPECT_EQ((*req)->GetHash(), 110530996);
      } else if ((*req)->GetName() == "GLIBC_2.2.5") {
        EXPECT_EQ((*req)->GetHash(), 157882997);
      } else {
        ADD_FAILURE() << "Unexpected symbol requirement: " << (*req)->GetName();
      }
    }

    absl::StatusOr<std::optional<elf_bridge::SymbolDefinition>> def =
        (*version_table)->GetDefinition(i);
    ASSERT_THAT(def, IsOk());
    if (def->has_value()) {
      found_def = true;
      EXPECT_GT((*def)->GetNameCount(), 0);
      EXPECT_FALSE((*def)->IsHidden());
      for (size_t j = 0; j < (*def)->GetNameCount(); ++j) {
        absl::StatusOr<std::string> name = (*def)->GetName(j);
        ASSERT_THAT(name, IsOk());
        EXPECT_FALSE(name->empty());
        if (*name == "elf_cc.elf" || *name == "elf_cc_sysv.elf") {
          EXPECT_EQ((*def)->GetFlags(), 1);  // 1 = VER_FLG_BASE
        } else if (*name == "MY_VERSION_1.0") {
          EXPECT_EQ((*def)->GetFlags(), 0);  // 0 = no flags
        }
      }
    }
  }

  EXPECT_EQ(found_req, GetParam().has_version_req);
  EXPECT_EQ(found_def, GetParam().has_version_def);
}

TEST_P(ElfBridgeTest, SymbolVersionTableReturnsNulloptForMissingEntry) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (!GetParam().has_version_req && !GetParam().has_version_def) {
    GTEST_SKIP() << "No symbol version table in this ELF file.";
  }
  absl::StatusOr<std::optional<elf_bridge::SymbolVersionTable>> version_table =
      elf_bytes_->GetSymbolVersionTable();
  ASSERT_THAT(version_table, IsOk());
  ASSERT_TRUE(version_table->has_value());

  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      dynamic_symbols = elf_bytes_->GetDynamicSymbolTable();
  ASSERT_THAT(dynamic_symbols, IsOk());
  ASSERT_TRUE(dynamic_symbols->has_value());

  EXPECT_THAT(
      (*version_table)
          ->GetRequirement((*dynamic_symbols)->GetSymbolTable().size() + 1),
      IsOkAndHolds(Eq(std::nullopt)));
  EXPECT_THAT(
      (*version_table)
          ->GetDefinition((*dynamic_symbols)->GetSymbolTable().size() + 1),
      IsOkAndHolds(Eq(std::nullopt)));
}

TEST_P(ElfBridgeTest, SymbolDefinitionFailsOnInvalidNameIndex) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (!GetParam().has_version_req && !GetParam().has_version_def) {
    GTEST_SKIP() << "No symbol version table in this ELF file.";
  }
  absl::StatusOr<std::optional<elf_bridge::SymbolVersionTable>> version_table =
      elf_bytes_->GetSymbolVersionTable();
  ASSERT_THAT(version_table, IsOk());
  ASSERT_TRUE(version_table->has_value());

  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      dynamic_symbols = elf_bytes_->GetDynamicSymbolTable();
  ASSERT_THAT(dynamic_symbols, IsOk());
  ASSERT_TRUE(dynamic_symbols->has_value());

  bool found_def = false;
  for (size_t i = 0; i < (*dynamic_symbols)->GetSymbolTable().size(); ++i) {
    absl::StatusOr<std::optional<elf_bridge::SymbolDefinition>> def =
        (*version_table)->GetDefinition(i);
    ASSERT_THAT(def, IsOk());
    if (def->has_value()) {
      found_def = true;
      EXPECT_THAT((*def)->GetName((*def)->GetNameCount()),
                  StatusIs(absl::StatusCode::kInternal));
      break;
    }
  }
  EXPECT_EQ(found_def, GetParam().has_version_def);
}

TEST_P(ElfBridgeTest, DumpFileHeader) {
  ASSERT_THAT(elf_bytes_, IsOk());
  std::stringstream ss;
  elf_bridge::DumpFileHeader(ss, *elf_bytes_);
  std::string output = ss.str();
  EXPECT_THAT(output, HasSubstr("ELF Header"));

  std::string expected_class_str =
      GetParam().expected_class == elf_bridge::ElfClass::kElf64 ? "ELF64"
                                                                : "ELF32";
  EXPECT_THAT(output, HasSubstr("Class:      " + expected_class_str));
  EXPECT_THAT(output, HasSubstr("Encoding:   Little endian"));
  EXPECT_THAT(output, HasSubstr("OS/ABI:     " +
                                std::string(GetParam().expected_osabi)));
  std::string expected_machine_str;
  if (GetParam().expected_machine_code == kEmX8664) {
    expected_machine_str = "AMD x86-64 architecture";
  } else if (GetParam().expected_machine_code == kEm386) {
    expected_machine_str = "Intel 80386";
  }
  if (!expected_machine_str.empty()) {
    EXPECT_THAT(output, HasSubstr("Machine:    " + expected_machine_str));
  }
}

TEST_P(ElfBridgeTest, DumpSectionHeaders) {
  ASSERT_THAT(elf_bytes_, IsOk());
  std::stringstream ss;
  elf_bridge::DumpSectionHeaders(ss, *elf_bytes_);
  std::string output = ss.str();
  EXPECT_THAT(output, HasSubstr("Section Headers:"));

  std::string expected_section_type;
  if (GetParam().symtab_section_name == ".dynsym") {
    expected_section_type = "SHT_DYNSYM";
  } else if (GetParam().symtab_section_name == ".symtab") {
    expected_section_type = "SHT_SYMTAB";
  }

  if (!expected_section_type.empty()) {
    EXPECT_THAT(output, HasSubstr(std::string(GetParam().symtab_section_name) +
                                  ", type: " + expected_section_type));
  }
}

TEST_P(ElfBridgeTest, DumpSegmentHeaders) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (!GetParam().has_segments) {
    GTEST_SKIP() << "No segments in this ELF file.";
  }
  std::stringstream ss;
  elf_bridge::DumpSegmentHeaders(ss, *elf_bytes_);
  std::string output = ss.str();
  EXPECT_THAT(output, HasSubstr("Segment Headers:"));
  EXPECT_THAT(output, HasSubstr("type: PT_PHDR"));
  EXPECT_THAT(output, HasSubstr("type: PT_LOAD"));
  EXPECT_THAT(output, HasSubstr("type: PT_NOTE"));
}

TEST_P(ElfBridgeTest, DumpNotes) {
  ASSERT_THAT(elf_bytes_, IsOk());
  std::stringstream ss;
  elf_bridge::DumpNotes(ss, *elf_bytes_);
  std::string output = ss.str();
  if (GetParam().has_segments) {
    if (GetParam().elf_path == kElfCcPath ||
        GetParam().elf_path == kElfCcSysvPath) {
      EXPECT_THAT(output, HasSubstr("Note segment"));
      EXPECT_THAT(output, HasSubstr("GNU ABI tag. OS: 0, major: 3, minor: 2, "
                                    "subminor: 0"));
    }
  }
}

TEST_P(ElfBridgeTest, DumpSymbolTables) {
  ASSERT_THAT(elf_bytes_, IsOk());
  std::stringstream ss;
  elf_bridge::DumpSymbolTables(ss, *elf_bytes_);
  std::string output = ss.str();

  EXPECT_FALSE(output.empty());

  if (GetParam().elf_path == kElfCcPath ||
      GetParam().elf_path == kElfCcSysvPath) {
    EXPECT_THAT(output, HasSubstr("Symbol table (.symtab):"));
    EXPECT_THAT(output, HasSubstr("Dynamic symbol table (.dynsym):"));
  } else if (GetParam().elf_path == kElfCc32Path) {
    EXPECT_THAT(output, HasSubstr("Symbol table (.symtab):"));
  }

  if (GetParam().expected_class == elf_bridge::ElfClass::kElf64) {
    EXPECT_THAT(output,
                ContainsRegex("chdir, value: 0x[0-9a-f]+, size: 0x[0-9a-f]+, "
                              "type: STT_FUNC, bind: STB_WEAK, "
                              "visibility: STV_DEFAULT"));
  }
}

TEST_P(ElfBridgeTest, DumpDynamicTags) {
  ASSERT_THAT(elf_bytes_, IsOk());
  std::stringstream ss;
  elf_bridge::DumpDynamicTags(ss, *elf_bytes_);
  std::string output = ss.str();

  if (GetParam().elf_path == kElfCcPath ||
      GetParam().elf_path == kElfCcSysvPath) {
    EXPECT_THAT(output, HasSubstr("Dynamic section:"));
    EXPECT_THAT(output, HasSubstr("tag: DT_NEEDED, value: libc.so.6"));
    EXPECT_THAT(output, HasSubstr("tag: DT_INIT"));
    EXPECT_THAT(output, HasSubstr("tag: DT_NULL"));
    if (GetParam().has_gnu_hash) {
      EXPECT_THAT(output, HasSubstr("tag: DT_GNU_HASH"));
    }
  } else if (GetParam().elf_path == kElfCc32Path) {
    EXPECT_TRUE(output.empty());
  }
}

TEST_P(ElfBridgeTest, DumpSectionDatas) {
  ASSERT_THAT(elf_bytes_, IsOk());
  std::stringstream ss;
  elf_bridge::DumpSectionDatas(ss, *elf_bytes_);
  std::string output = ss.str();
  EXPECT_THAT(output, HasSubstr("Section Data:"));
  EXPECT_THAT(output, HasSubstr(".text\n"));
  EXPECT_THAT(output, HasSubstr("[0x00000000]"));
}

TEST_P(ElfBridgeTest, DumpSegmentDatas) {
  ASSERT_THAT(elf_bytes_, IsOk());
  if (!GetParam().has_segments) {
    GTEST_SKIP() << "No segments in this ELF file.";
  }
  std::stringstream ss;
  elf_bridge::DumpSegmentDatas(ss, *elf_bytes_);
  std::string output = ss.str();
  EXPECT_THAT(output, HasSubstr("Segment Data:"));
  EXPECT_THAT(output, HasSubstr("Segment # 0"));
  EXPECT_THAT(output, HasSubstr("[0x00000000]"));
}

TEST(ElfStreamTest, OpenSuccess) {
  std::string path = GetTestdataPath(kElfCcPath);
  ASSERT_THAT(elf_bridge::ElfStream::Open(path), IsOk());
}

TEST(ElfStreamTest, OpenFailsOnInvalidPath) {
  EXPECT_THAT(elf_bridge::ElfStream::Open("/invalid/path"),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ElfStreamTest, OpenFailsOnNonElfFile) {
  std::string bad_elf_path = JoinPath(testing::TempDir(), "bad_elf.txt");
  ASSERT_THAT(WriteFileBytes(bad_elf_path, "this is not an elf file"), IsOk());
  EXPECT_THAT(elf_bridge::ElfStream::Open(bad_elf_path),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ElfStreamTest, FileHeaderProperties) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());
  absl::StatusOr<elf_bridge::FileHeader> bytes_header =
      elf_bytes->GetFileHeader();
  ASSERT_THAT(bytes_header, IsOk());
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<elf_bridge::FileHeader> stream_header =
      elf_stream->GetFileHeader();
  ASSERT_THAT(stream_header, IsOk());

  EXPECT_EQ(stream_header->GetClass(), bytes_header->GetClass());
  EXPECT_EQ(stream_header->GetEndianness(), bytes_header->GetEndianness());
  absl::StatusOr<elf_bridge::ElfMachine> stream_machine =
      stream_header->GetMachine();
  ASSERT_THAT(stream_machine, IsOk());
  absl::StatusOr<elf_bridge::ElfMachine> bytes_machine =
      bytes_header->GetMachine();
  ASSERT_THAT(bytes_machine, IsOk());
  EXPECT_EQ(*stream_machine, *bytes_machine);
  EXPECT_EQ(stream_header->GetType(), bytes_header->GetType());
  EXPECT_EQ(stream_header->GetVersion(), bytes_header->GetVersion());
  EXPECT_EQ(stream_header->GetEntry(), bytes_header->GetEntry());
  EXPECT_EQ(stream_header->GetOsAbi(), bytes_header->GetOsAbi());
  EXPECT_EQ(stream_header->GetAbiVersion(), bytes_header->GetAbiVersion());
  EXPECT_EQ(stream_header->GetProgramHeaderOffset(),
            bytes_header->GetProgramHeaderOffset());
  EXPECT_EQ(stream_header->GetSectionHeaderOffset(),
            bytes_header->GetSectionHeaderOffset());
  EXPECT_EQ(stream_header->GetFlags(), bytes_header->GetFlags());
  EXPECT_EQ(stream_header->GetElfHeaderSize(),
            bytes_header->GetElfHeaderSize());
  EXPECT_EQ(stream_header->GetProgramHeaderEntrySize(),
            bytes_header->GetProgramHeaderEntrySize());
  EXPECT_EQ(stream_header->GetProgramHeaderNum(),
            bytes_header->GetProgramHeaderNum());
  EXPECT_EQ(stream_header->GetSectionHeaderEntrySize(),
            bytes_header->GetSectionHeaderEntrySize());
  EXPECT_EQ(stream_header->GetSectionHeaderNum(),
            bytes_header->GetSectionHeaderNum());
  EXPECT_EQ(stream_header->GetSectionHeaderStringTableIndex(),
            bytes_header->GetSectionHeaderStringTableIndex());
}

TEST(ElfStreamTest, SegmentsMatchElfBytesSegments) {
  std::string path = GetTestdataPath(kElfCcPath);
  // Get ElfBytes segments
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SegmentTable>> bytes_segments =
      elf_bytes->GetSegments();
  ASSERT_THAT(bytes_segments, IsOk());
  ASSERT_TRUE(bytes_segments->has_value());

  // Get ElfStream segments
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<elf_bridge::SegmentTable> stream_segments =
      elf_stream->GetSegments();
  ASSERT_THAT(stream_segments, IsOk());

  // Compare
  ASSERT_EQ((*bytes_segments)->size(), stream_segments->size());
  EXPECT_GT(stream_segments->size(), 0);

  for (size_t i = 0; i < stream_segments->size(); ++i) {
    absl::StatusOr<elf_bridge::ProgramHeader> ph_bytes =
        (*bytes_segments)->GetProgramHeader(i);
    ASSERT_THAT(ph_bytes, IsOk());
    absl::StatusOr<elf_bridge::ProgramHeader> ph_stream =
        stream_segments->GetProgramHeader(i);
    ASSERT_THAT(ph_stream, IsOk());

    absl::StatusOr<elf_bridge::ProgramHeaderType> type_bytes =
        ph_bytes->GetType();
    ASSERT_THAT(type_bytes, IsOk());
    absl::StatusOr<elf_bridge::ProgramHeaderType> type_stream =
        ph_stream->GetType();
    ASSERT_THAT(type_stream, IsOk());
    EXPECT_EQ(*type_bytes, *type_stream);
    EXPECT_EQ(ph_bytes->GetFlags(), ph_stream->GetFlags());
    EXPECT_EQ(ph_bytes->GetOffset(), ph_stream->GetOffset());
    EXPECT_EQ(ph_bytes->GetVirtualAddress(), ph_stream->GetVirtualAddress());
    EXPECT_EQ(ph_bytes->GetPhysicalAddress(), ph_stream->GetPhysicalAddress());
    EXPECT_EQ(ph_bytes->GetFileSize(), ph_stream->GetFileSize());
    EXPECT_EQ(ph_bytes->GetMemorySize(), ph_stream->GetMemorySize());
    EXPECT_EQ(ph_bytes->GetAlignment(), ph_stream->GetAlignment());
  }
}

TEST(ElfStreamTest, SegmentTableFailsOnInvalidIndex) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<elf_bridge::SegmentTable> stream_segments =
      elf_stream->GetSegments();
  ASSERT_THAT(stream_segments, IsOk());
  EXPECT_THAT(stream_segments->GetProgramHeader(stream_segments->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, SectionHeadersMatchElfBytesSectionHeaders) {
  std::string path = GetTestdataPath(kElfCcPath);
  // Get ElfBytes section headers
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeaderTable>> bytes_sections =
      elf_bytes->GetSectionHeaders();
  ASSERT_THAT(bytes_sections, IsOk());
  ASSERT_TRUE(bytes_sections->has_value());

  // Get ElfStream section headers
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<elf_bridge::SectionHeaderTable> stream_sections =
      elf_stream->GetSectionHeaders();
  ASSERT_THAT(stream_sections, IsOk());

  // Compare
  ASSERT_EQ((*bytes_sections)->size(), stream_sections->size());
  EXPECT_GT(stream_sections->size(), 0);

  // Check section 0 properties.
  absl::StatusOr<elf_bridge::SectionHeader> stream_section_header_0 =
      stream_sections->GetSectionHeader(0);
  ASSERT_THAT(stream_section_header_0, IsOk());
  EXPECT_EQ(stream_section_header_0->GetName(), 0);
  EXPECT_THAT(stream_section_header_0->GetType(),
              IsOkAndHolds(elf_bridge::SectionType::kNull));
  EXPECT_EQ(stream_section_header_0->GetFlags(), 0);
  EXPECT_EQ(stream_section_header_0->GetAddress(), 0);
  EXPECT_EQ(stream_section_header_0->GetOffset(), 0);
  EXPECT_EQ(stream_section_header_0->GetSize(), 0);
  EXPECT_EQ(stream_section_header_0->GetLink(), 0);
  EXPECT_EQ(stream_section_header_0->GetInfo(), 0);
  EXPECT_EQ(stream_section_header_0->GetAddressAlign(), 0);
  EXPECT_EQ(stream_section_header_0->GetEntrySize(), 0);

  for (size_t i = 0; i < stream_sections->size(); ++i) {
    absl::StatusOr<elf_bridge::SectionHeader> bytes_section_header =
        (*bytes_sections)->GetSectionHeader(i);
    ASSERT_THAT(bytes_section_header, IsOk());
    absl::StatusOr<elf_bridge::SectionHeader> stream_section_header =
        stream_sections->GetSectionHeader(i);
    ASSERT_THAT(stream_section_header, IsOk());

    EXPECT_EQ(bytes_section_header->GetName(),
              stream_section_header->GetName());
    absl::StatusOr<elf_bridge::SectionType> type_bytes =
        bytes_section_header->GetType();
    ASSERT_THAT(type_bytes, IsOk());
    absl::StatusOr<elf_bridge::SectionType> type_stream =
        stream_section_header->GetType();
    ASSERT_THAT(type_stream, IsOk());
    EXPECT_EQ(*type_bytes, *type_stream);
    EXPECT_EQ(bytes_section_header->GetFlags(),
              stream_section_header->GetFlags());
    EXPECT_EQ(bytes_section_header->GetAddress(),
              stream_section_header->GetAddress());
    EXPECT_EQ(bytes_section_header->GetOffset(),
              stream_section_header->GetOffset());
    EXPECT_EQ(bytes_section_header->GetSize(),
              stream_section_header->GetSize());
    EXPECT_EQ(bytes_section_header->GetLink(),
              stream_section_header->GetLink());
    EXPECT_EQ(bytes_section_header->GetInfo(),
              stream_section_header->GetInfo());
    EXPECT_EQ(bytes_section_header->GetAddressAlign(),
              stream_section_header->GetAddressAlign());
    EXPECT_EQ(bytes_section_header->GetEntrySize(),
              stream_section_header->GetEntrySize());
  }
}

TEST(ElfStreamTest, SectionHeaderTableFailsOnInvalidIndex) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<elf_bridge::SectionHeaderTable> stream_sections =
      elf_stream->GetSectionHeaders();
  ASSERT_THAT(stream_sections, IsOk());
  EXPECT_THAT(stream_sections->GetSectionHeader(stream_sections->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, SectionHeader0Properties) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<elf_bridge::SectionHeaderTable> stream_sections =
      elf_stream->GetSectionHeaders();
  ASSERT_THAT(stream_sections, IsOk());
  ASSERT_GT(stream_sections->size(), 0);
  // Check section 0 properties.
  absl::StatusOr<elf_bridge::SectionHeader> stream_section_header_0 =
      stream_sections->GetSectionHeader(0);
  ASSERT_THAT(stream_section_header_0, IsOk());
  EXPECT_EQ(stream_section_header_0->GetName(), 0);
  EXPECT_THAT(stream_section_header_0->GetType(),
              IsOkAndHolds(elf_bridge::SectionType::kNull));
  EXPECT_EQ(stream_section_header_0->GetFlags(), 0);
  EXPECT_EQ(stream_section_header_0->GetAddress(), 0);
  EXPECT_EQ(stream_section_header_0->GetOffset(), 0);
  EXPECT_EQ(stream_section_header_0->GetSize(), 0);
  EXPECT_EQ(stream_section_header_0->GetLink(), 0);
  EXPECT_EQ(stream_section_header_0->GetInfo(), 0);
  EXPECT_EQ(stream_section_header_0->GetAddressAlign(), 0);
  EXPECT_EQ(stream_section_header_0->GetEntrySize(), 0);
}

TEST(ElfStreamTest, SectionHeadersWithStrTabMatchElfBytes) {
  std::string path = GetTestdataPath(kElfCcPath);
  // Get ElfBytes section headers
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());
  absl::StatusOr<elf_bridge::SectionHeaderTableWithStrings>
      bytes_section_headers_with_string_table =
          elf_bytes->GetSectionHeadersWithStrTab();
  ASSERT_THAT(bytes_section_headers_with_string_table, IsOk());
  const std::optional<elf_bridge::SectionHeaderTable>& bytes_section_headers =
      bytes_section_headers_with_string_table->GetSectionHeaderTable();
  ASSERT_TRUE(bytes_section_headers.has_value());
  const std::optional<elf_bridge::StringTable>& bytes_string_table =
      bytes_section_headers_with_string_table->GetStringTable();
  ASSERT_TRUE(bytes_string_table.has_value());

  // Get ElfStream section headers
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<elf_bridge::SectionHeaderTableWithStrings>
      stream_section_headers_with_string_table =
          elf_stream->GetSectionHeadersWithStrTab();
  ASSERT_THAT(stream_section_headers_with_string_table, IsOk());
  const std::optional<elf_bridge::SectionHeaderTable>& stream_section_headers =
      stream_section_headers_with_string_table->GetSectionHeaderTable();
  ASSERT_TRUE(stream_section_headers.has_value());
  const std::optional<elf_bridge::StringTable>& stream_string_table =
      stream_section_headers_with_string_table->GetStringTable();
  ASSERT_TRUE(stream_string_table.has_value());

  // Compare
  ASSERT_EQ(bytes_section_headers->size(), stream_section_headers->size());
  EXPECT_GT(stream_section_headers->size(), 0);

  absl::StatusOr<elf_bridge::SectionHeader> stream_section_header_0 =
      stream_section_headers->GetSectionHeader(0);
  ASSERT_THAT(stream_section_header_0, IsOk());
  EXPECT_THAT(stream_string_table->Get(stream_section_header_0->GetName()),
              IsOkAndHolds(Eq("")));

  for (size_t i = 0; i < bytes_section_headers->size(); ++i) {
    absl::StatusOr<elf_bridge::SectionHeader> bytes_section_header =
        bytes_section_headers->GetSectionHeader(i);
    ASSERT_THAT(bytes_section_header, IsOk());
    absl::StatusOr<elf_bridge::SectionHeader> stream_section_header =
        stream_section_headers->GetSectionHeader(i);
    ASSERT_THAT(stream_section_header, IsOk());
    absl::StatusOr<std::string> name_bytes =
        bytes_string_table->Get(bytes_section_header->GetName());
    ASSERT_THAT(name_bytes, IsOk());
    absl::StatusOr<std::string> name_stream =
        stream_string_table->Get(stream_section_header->GetName());
    ASSERT_THAT(name_stream, IsOk());
    EXPECT_EQ(*name_bytes, *name_stream);
  }

  // Test getting string with invalid index fails.
  absl::StatusOr<elf_bridge::FileHeader> header = elf_bytes->GetFileHeader();
  ASSERT_THAT(header, IsOk());
  uint16_t shstrndx = header->GetSectionHeaderStringTableIndex();
  absl::StatusOr<elf_bridge::SectionHeader> shstrtab_header =
      bytes_section_headers->GetSectionHeader(shstrndx);
  ASSERT_THAT(shstrtab_header, IsOk());
  EXPECT_THAT(stream_string_table->Get(shstrtab_header->GetSize()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, SectionHeaderByNameMatchesElfBytes) {
  std::string path = GetTestdataPath(kElfCcPath);
  // Get ElfBytes section header
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>>
      bytes_section_header = elf_bytes->GetSectionHeaderByName(".dynsym");
  ASSERT_THAT(bytes_section_header, IsOk());
  ASSERT_TRUE(bytes_section_header->has_value());

  // Get ElfStream section header
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>>
      stream_section_header = elf_stream->GetSectionHeaderByName(".dynsym");
  ASSERT_THAT(stream_section_header, IsOk());
  ASSERT_TRUE(stream_section_header->has_value());

  // Compare
  EXPECT_EQ((*bytes_section_header)->GetName(),
            (*stream_section_header)->GetName());
  absl::StatusOr<elf_bridge::SectionType> type_bytes =
      (*bytes_section_header)->GetType();
  ASSERT_THAT(type_bytes, IsOk());
  absl::StatusOr<elf_bridge::SectionType> type_stream =
      (*stream_section_header)->GetType();
  ASSERT_THAT(type_stream, IsOk());
  EXPECT_EQ(*type_bytes, *type_stream);
  EXPECT_EQ((*bytes_section_header)->GetFlags(),
            (*stream_section_header)->GetFlags());
  EXPECT_EQ((*bytes_section_header)->GetAddress(),
            (*stream_section_header)->GetAddress());
  EXPECT_EQ((*bytes_section_header)->GetOffset(),
            (*stream_section_header)->GetOffset());
  EXPECT_EQ((*bytes_section_header)->GetSize(),
            (*stream_section_header)->GetSize());
  EXPECT_EQ((*bytes_section_header)->GetLink(),
            (*stream_section_header)->GetLink());
  EXPECT_EQ((*bytes_section_header)->GetInfo(),
            (*stream_section_header)->GetInfo());
  EXPECT_EQ((*bytes_section_header)->GetAddressAlign(),
            (*stream_section_header)->GetAddressAlign());
  EXPECT_EQ((*bytes_section_header)->GetEntrySize(),
            (*stream_section_header)->GetEntrySize());

  // Test non-existent section
  EXPECT_THAT(elf_stream->GetSectionHeaderByName(".does_not_exist"),
              IsOkAndHolds(Eq(std::nullopt)));
}

TEST(ElfStreamTest, GetSectionDataMatchesElfBytes) {
  std::string path = GetTestdataPath(kElfCcPath);
  // Get ElfBytes section data
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>>
      bytes_section_header = elf_bytes->GetSectionHeaderByName(".dynsym");
  ASSERT_THAT(bytes_section_header, IsOk());
  ASSERT_TRUE(bytes_section_header->has_value());
  absl::StatusOr<elf_bridge::SectionData> bytes_section_data =
      elf_bytes->GetSectionData(**bytes_section_header);
  ASSERT_THAT(bytes_section_data, IsOk());

  // Get ElfStream section data
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>>
      stream_section_header = elf_stream->GetSectionHeaderByName(".dynsym");
  ASSERT_THAT(stream_section_header, IsOk());
  ASSERT_TRUE(stream_section_header->has_value());
  absl::StatusOr<elf_bridge::SectionData> stream_section_data =
      elf_stream->GetSectionData(**stream_section_header);
  ASSERT_THAT(stream_section_data, IsOk());

  // Compare
  EXPECT_EQ(bytes_section_data->GetData(), stream_section_data->GetData());
  EXPECT_EQ(bytes_section_data->GetCompression().has_value(),
            stream_section_data->GetCompression().has_value());
}

TEST(ElfStreamTest, GetSectionDataCompressedMatchesElfBytes) {
  std::string path = GetTestdataPath(kElfCcPath);
  // Get ElfBytes section data
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());

  // Get ElfStream
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());

  std::vector<std::string> sections = {".debug_info", ".debug_line",
                                       ".debug_abbrev", ".debug_str"};
  bool compressed_section_found = false;
  for (const auto& section_name : sections) {
    absl::StatusOr<std::optional<elf_bridge::SectionHeader>>
        bytes_section_header = elf_bytes->GetSectionHeaderByName(section_name);
    ASSERT_THAT(bytes_section_header, IsOk());
    if (!bytes_section_header->has_value()) {
      continue;
    }
    absl::StatusOr<elf_bridge::SectionData> bytes_section_data =
        elf_bytes->GetSectionData(**bytes_section_header);
    ASSERT_THAT(bytes_section_data, IsOk());

    if (bytes_section_data->GetCompression().has_value()) {
      compressed_section_found = true;
      absl::StatusOr<std::optional<elf_bridge::SectionHeader>>
          stream_section_header =
              elf_stream->GetSectionHeaderByName(section_name);
      ASSERT_THAT(stream_section_header, IsOk());
      ASSERT_TRUE(stream_section_header->has_value());
      absl::StatusOr<elf_bridge::SectionData> stream_section_data =
          elf_stream->GetSectionData(**stream_section_header);
      ASSERT_THAT(stream_section_data, IsOk());

      EXPECT_EQ(bytes_section_data->GetData(), stream_section_data->GetData());
      ASSERT_EQ(bytes_section_data->GetCompression().has_value(),
                stream_section_data->GetCompression().has_value());
      EXPECT_EQ(bytes_section_data->GetCompression()->GetType(),
                stream_section_data->GetCompression()->GetType());
      EXPECT_EQ(bytes_section_data->GetCompression()->GetSize(),
                stream_section_data->GetCompression()->GetSize());
      EXPECT_EQ(bytes_section_data->GetCompression()->GetAddressAlign(),
                stream_section_data->GetCompression()->GetAddressAlign());
      break;
    }
  }
  EXPECT_TRUE(compressed_section_found)
      << "No compressed debug section found in " << kElfCcPath;
}

TEST(ElfStreamTest, GetSectionDataAsStrTabMatchesElfBytes) {
  std::string path = GetTestdataPath(kElfCcPath);
  // Get ElfBytes section data
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>>
      bytes_section_header = elf_bytes->GetSectionHeaderByName(".dynstr");
  ASSERT_THAT(bytes_section_header, IsOk());
  ASSERT_TRUE(bytes_section_header->has_value());
  absl::StatusOr<elf_bridge::StringTable> bytes_string_table =
      elf_bytes->GetSectionDataAsStrTab(**bytes_section_header);
  ASSERT_THAT(bytes_string_table, IsOk());
  absl::StatusOr<elf_bridge::SectionData> bytes_section_data =
      elf_bytes->GetSectionData(**bytes_section_header);
  ASSERT_THAT(bytes_section_data, IsOk());

  // Get ElfStream section data
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>>
      stream_section_header = elf_stream->GetSectionHeaderByName(".dynstr");
  ASSERT_THAT(stream_section_header, IsOk());
  ASSERT_TRUE(stream_section_header->has_value());
  absl::StatusOr<elf_bridge::StringTable> stream_string_table =
      elf_stream->GetSectionDataAsStrTab(**stream_section_header);
  ASSERT_THAT(stream_string_table, IsOk());
  absl::StatusOr<elf_bridge::SectionData> stream_section_data =
      elf_stream->GetSectionData(**stream_section_header);
  ASSERT_THAT(stream_section_data, IsOk());

  // If raw section data matches, StringTables should be equivalent.
  EXPECT_EQ(bytes_section_data->GetData(), stream_section_data->GetData());

  // Iterate through the raw section data to find all valid string offsets,
  // and compare the results of Get() for every string in the table.
  size_t offset = 0;
  std::string_view raw_data = bytes_section_data->GetData();
  while (offset < raw_data.size()) {
    absl::StatusOr<std::string> bytes_name = bytes_string_table->Get(offset);
    ASSERT_THAT(bytes_name, IsOk());
    absl::StatusOr<std::string> stream_name = stream_string_table->Get(offset);
    ASSERT_THAT(stream_name, IsOk());
    EXPECT_EQ(*bytes_name, *stream_name);
    // The first entry in an ELF string table is always empty.
    if (offset == 0) {
      EXPECT_TRUE(bytes_name->empty());
    }
    offset += bytes_name->size() + 1;
  }
}

TEST(ElfStreamTest, GetSymbolTable) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_stream->GetSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());
  EXPECT_GT((*symbol_table)->GetSymbolTable().size(), 0);
  EXPECT_FALSE((*symbol_table)->GetSymbolTable().empty());
  for (size_t i = 0; i < (*symbol_table)->GetSymbolTable().size(); ++i) {
    absl::StatusOr<elf_bridge::Symbol> symbol =
        (*symbol_table)->GetSymbolTable().GetSymbol(i);
    ASSERT_THAT(symbol, IsOk());
    ASSERT_THAT((*symbol_table)->GetStringTable().Get(symbol->GetName()),
                IsOk());
  }
}

TEST(ElfStreamTest, SymbolTableUndefinedSymbolProperties) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_stream->GetSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());

  // Check symbol 0 - the undefined symbol.
  absl::StatusOr<elf_bridge::Symbol> symbol0 =
      (*symbol_table)->GetSymbolTable().GetSymbol(0);
  ASSERT_THAT(symbol0, IsOk());
  EXPECT_EQ(symbol0->GetName(), 0);
  absl::StatusOr<std::string> symbol0_name =
      (*symbol_table)->GetStringTable().Get(symbol0->GetName());
  ASSERT_THAT(symbol0_name, IsOk());
  EXPECT_TRUE(symbol0_name->empty());
  EXPECT_TRUE(symbol0->IsUndefined());
  EXPECT_EQ(symbol0->GetSectionHeaderIndex(), 0);
  EXPECT_EQ(symbol0->GetValue(), 0);
  EXPECT_EQ(symbol0->GetSize(), 0);
  EXPECT_THAT(symbol0->GetType(),
              IsOkAndHolds(elf_bridge::SymbolType::kNoType));
  EXPECT_THAT(symbol0->GetBinding(),
              IsOkAndHolds(elf_bridge::SymbolBind::kLocal));
  EXPECT_THAT(symbol0->GetVisibility(),
              IsOkAndHolds(elf_bridge::SymbolVisibility::kDefault));
}

TEST(ElfStreamTest, SymbolTableChdirSymbolProperties) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_stream->GetSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());

  absl::StatusOr<std::optional<elf_bridge::Symbol>> chdir_symbol =
      LookupSymbol(**symbol_table, "chdir");
  ASSERT_THAT(chdir_symbol, IsOk());
  ASSERT_TRUE(chdir_symbol->has_value())
      << "Symbol 'chdir' not found in ELF file";

  EXPECT_FALSE((*chdir_symbol)->IsUndefined());
  EXPECT_NE((*chdir_symbol)->GetSectionHeaderIndex(), 0);
  EXPECT_GT((*chdir_symbol)->GetValue(), 0);
  EXPECT_GT((*chdir_symbol)->GetSize(), 0);
  EXPECT_THAT((*chdir_symbol)->GetType(),
              IsOkAndHolds(elf_bridge::SymbolType::kFunc));
  EXPECT_THAT((*chdir_symbol)->GetBinding(),
              IsOkAndHolds(elf_bridge::SymbolBind::kWeak));
}

TEST(ElfStreamTest, SymbolTableFailsOnInvalidIndex) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_stream->GetSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());
  EXPECT_THAT((*symbol_table)
                  ->GetSymbolTable()
                  .GetSymbol((*symbol_table)->GetSymbolTable().size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, GetDynamicSymbolTable) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_stream->GetDynamicSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());
  EXPECT_GT((*symbol_table)->GetSymbolTable().size(), 0);
  EXPECT_FALSE((*symbol_table)->GetSymbolTable().empty());
  for (size_t i = 0; i < (*symbol_table)->GetSymbolTable().size(); ++i) {
    absl::StatusOr<elf_bridge::Symbol> symbol =
        (*symbol_table)->GetSymbolTable().GetSymbol(i);
    ASSERT_THAT(symbol, IsOk());
    ASSERT_THAT((*symbol_table)->GetStringTable().Get(symbol->GetName()),
                IsOk());
  }
}

TEST(ElfStreamTest, DynamicSymbolTableUndefinedSymbolProperties) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_stream->GetDynamicSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());

  // Check symbol 0 - the undefined symbol.
  absl::StatusOr<elf_bridge::Symbol> symbol0 =
      (*symbol_table)->GetSymbolTable().GetSymbol(0);
  ASSERT_THAT(symbol0, IsOk());
  EXPECT_EQ(symbol0->GetName(), 0);
  absl::StatusOr<std::string> symbol0_name =
      (*symbol_table)->GetStringTable().Get(symbol0->GetName());
  ASSERT_THAT(symbol0_name, IsOk());
  EXPECT_TRUE(symbol0_name->empty());
  EXPECT_TRUE(symbol0->IsUndefined());
  EXPECT_EQ(symbol0->GetSectionHeaderIndex(), 0);
  EXPECT_EQ(symbol0->GetValue(), 0);
  EXPECT_EQ(symbol0->GetSize(), 0);
  EXPECT_THAT(symbol0->GetType(),
              IsOkAndHolds(elf_bridge::SymbolType::kNoType));
  EXPECT_THAT(symbol0->GetBinding(),
              IsOkAndHolds(elf_bridge::SymbolBind::kLocal));
  EXPECT_THAT(symbol0->GetVisibility(),
              IsOkAndHolds(elf_bridge::SymbolVisibility::kDefault));
}

TEST(ElfStreamTest, DynamicSymbolTableChdirSymbolProperties) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_stream->GetDynamicSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());

  absl::StatusOr<std::optional<elf_bridge::Symbol>> chdir_symbol =
      LookupSymbol(**symbol_table, "chdir");
  ASSERT_THAT(chdir_symbol, IsOk());
  ASSERT_TRUE(chdir_symbol->has_value())
      << "Symbol 'chdir' not found in ELF file";

  EXPECT_FALSE((*chdir_symbol)->IsUndefined());
  EXPECT_NE((*chdir_symbol)->GetSectionHeaderIndex(), 0);
  EXPECT_GT((*chdir_symbol)->GetValue(), 0);
  EXPECT_GT((*chdir_symbol)->GetSize(), 0);
  EXPECT_THAT((*chdir_symbol)->GetType(),
              IsOkAndHolds(elf_bridge::SymbolType::kFunc));
  EXPECT_THAT((*chdir_symbol)->GetBinding(),
              IsOkAndHolds(elf_bridge::SymbolBind::kWeak));
}

TEST(ElfStreamTest, DynamicSymbolTableFailsOnInvalidIndex) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>>
      symbol_table = elf_stream->GetDynamicSymbolTable();
  ASSERT_THAT(symbol_table, IsOk());
  ASSERT_TRUE(symbol_table->has_value());
  EXPECT_THAT((*symbol_table)
                  ->GetSymbolTable()
                  .GetSymbol((*symbol_table)->GetSymbolTable().size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, GetDynamicMatchesElfBytes) {
  std::string path = GetTestdataPath(kElfCcPath);
  // Get ElfBytes section data
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());
  absl::StatusOr<std::optional<elf_bridge::DynTable>> bytes_dyn_opt =
      elf_bytes->GetDynamic();
  ASSERT_THAT(bytes_dyn_opt, IsOk());
  ASSERT_TRUE(bytes_dyn_opt->has_value());

  // Get ElfStream section data
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::DynTable>> stream_dyn_opt =
      elf_stream->GetDynamic();
  ASSERT_THAT(stream_dyn_opt, IsOk());
  ASSERT_TRUE(stream_dyn_opt->has_value());

  // Compare
  ASSERT_EQ((*bytes_dyn_opt)->size(), (*stream_dyn_opt)->size());
  EXPECT_GT((*bytes_dyn_opt)->size(), 0);
  for (size_t i = 0; i < (*bytes_dyn_opt)->size(); ++i) {
    absl::StatusOr<elf_bridge::Dyn> bytes_dyn = (*bytes_dyn_opt)->GetDyn(i);
    ASSERT_THAT(bytes_dyn, IsOk());
    absl::StatusOr<elf_bridge::Dyn> stream_dyn = (*stream_dyn_opt)->GetDyn(i);
    ASSERT_THAT(stream_dyn, IsOk());
    EXPECT_EQ(bytes_dyn->GetTag(), stream_dyn->GetTag());
    EXPECT_EQ(bytes_dyn->GetValue(), stream_dyn->GetValue());
    EXPECT_EQ(bytes_dyn->GetPtr(), stream_dyn->GetPtr());
  }
}

TEST(ElfStreamTest, DynTableFailsOnInvalidIndex) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::DynTable>> stream_dyn_opt =
      elf_stream->GetDynamic();
  ASSERT_THAT(stream_dyn_opt, IsOk());
  ASSERT_TRUE(stream_dyn_opt->has_value());
  EXPECT_THAT((*stream_dyn_opt)->GetDyn((*stream_dyn_opt)->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, GetSectionDataAsRelsFailsWithWrongSectionType) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> section_header =
      elf_stream->GetSectionHeaderByName(".rela.dyn");
  ASSERT_THAT(section_header, IsOk());
  ASSERT_TRUE(section_header->has_value());

  EXPECT_THAT(elf_stream->GetSectionDataAsRels(**section_header), Not(IsOk()));
}

TEST(ElfStreamTest, GetSectionDataAsRelasMatchesElfBytes) {
  std::string path = GetTestdataPath(kElfCcPath);
  // Get ElfBytes section data
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>>
      bytes_section_header = elf_bytes->GetSectionHeaderByName(".rela.dyn");
  ASSERT_THAT(bytes_section_header, IsOk());
  ASSERT_TRUE(bytes_section_header->has_value());
  absl::StatusOr<elf_bridge::RelaTable> bytes_rela_table =
      elf_bytes->GetSectionDataAsRelas(**bytes_section_header);
  ASSERT_THAT(bytes_rela_table, IsOk());

  // Get ElfStream section data
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>>
      stream_section_header = elf_stream->GetSectionHeaderByName(".rela.dyn");
  ASSERT_THAT(stream_section_header, IsOk());
  ASSERT_TRUE(stream_section_header->has_value());
  absl::StatusOr<elf_bridge::RelaTable> stream_rela_table =
      elf_stream->GetSectionDataAsRelas(**stream_section_header);
  ASSERT_THAT(stream_rela_table, IsOk());

  // Compare
  ASSERT_EQ(bytes_rela_table->size(), stream_rela_table->size());
  EXPECT_FALSE(stream_rela_table->empty());
  EXPECT_GT(bytes_rela_table->size(), 0);
  absl::StatusOr<elf_bridge::Rela> bytes_rela = bytes_rela_table->GetRela(0);
  ASSERT_THAT(bytes_rela, IsOk());
  absl::StatusOr<elf_bridge::Rela> stream_rela = stream_rela_table->GetRela(0);
  ASSERT_THAT(stream_rela, IsOk());
  EXPECT_EQ(bytes_rela->GetOffset(), stream_rela->GetOffset());
  EXPECT_EQ(bytes_rela->GetSym(), stream_rela->GetSym());
  EXPECT_EQ(bytes_rela->GetType(), stream_rela->GetType());
  EXPECT_EQ(bytes_rela->GetAddend(), stream_rela->GetAddend());
}

TEST(ElfStreamTest, RelaTableFailsOnInvalidIndex) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> section_header =
      elf_stream->GetSectionHeaderByName(".rela.dyn");
  ASSERT_THAT(section_header, IsOk());
  ASSERT_TRUE(section_header->has_value());
  absl::StatusOr<elf_bridge::RelaTable> rela_table =
      elf_stream->GetSectionDataAsRelas(**section_header);
  ASSERT_THAT(rela_table, IsOk());
  EXPECT_THAT(rela_table->GetRela(rela_table->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, GetSectionDataAsRelasFailsWithWrongSectionType) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> section_header =
      elf_stream->GetSectionHeaderByName(".dynsym");
  ASSERT_THAT(section_header, IsOk());
  ASSERT_TRUE(section_header->has_value());

  EXPECT_THAT(elf_stream->GetSectionDataAsRelas(**section_header), Not(IsOk()));
}

TEST(ElfStreamTest, SectionNoteTablePropertiesAndGnuBuildId) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> header =
      elf_stream->GetSectionHeaderByName(".note.gnu.build-id");
  ASSERT_THAT(header, IsOk());
  ASSERT_TRUE(header->has_value());

  absl::StatusOr<elf_bridge::NoteTable> note_table =
      elf_stream->GetSectionDataAsNotes(**header);
  ASSERT_THAT(note_table, IsOk());
  EXPECT_EQ(note_table->size(), 1);
  EXPECT_FALSE(note_table->empty());
  absl::StatusOr<elf_bridge::Note> note = note_table->Get(0);
  ASSERT_THAT(note, IsOk());
  EXPECT_EQ(note->GetType(), elf_cpp_bindings::note::NoteType::kGnuBuildId);
  absl::StatusOr<elf_bridge::NoteGnuBuildId> build_id = note->GetAsGnuBuildId();
  ASSERT_THAT(build_id, IsOk());
  EXPECT_GT(build_id->GetBuildId().size(), 0);
  EXPECT_THAT(note->GetAsGnuAbiTag(), StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(note->GetAsUnknown(), StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, SectionNoteTableFailsOnInvalidIndex) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SectionHeader>> header =
      elf_stream->GetSectionHeaderByName(".note.gnu.build-id");
  ASSERT_THAT(header, IsOk());
  ASSERT_TRUE(header->has_value());

  absl::StatusOr<elf_bridge::NoteTable> note_table =
      elf_stream->GetSectionDataAsNotes(**header);
  ASSERT_THAT(note_table, IsOk());
  EXPECT_THAT(note_table->Get(note_table->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, SegmentNoteTablePropertiesAndNotes) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<elf_bridge::SegmentTable> segments = elf_stream->GetSegments();
  ASSERT_THAT(segments, IsOk());

  absl::StatusOr<std::optional<elf_bridge::Note>> abi_tag_note =
      FindNote(*elf_stream, *segments, elf_cpp_bindings::note::NoteType::kGnuAbiTag);
  ASSERT_THAT(abi_tag_note, IsOk());
  ASSERT_TRUE(abi_tag_note->has_value());
  absl::StatusOr<elf_bridge::NoteGnuAbiTag> abi_tag =
      (*abi_tag_note)->GetAsGnuAbiTag();
  ASSERT_THAT(abi_tag, IsOk());
  EXPECT_EQ(abi_tag->GetOs(), 0);
  EXPECT_EQ(abi_tag->GetMajor(), 3);
  EXPECT_EQ(abi_tag->GetMinor(), 2);
  EXPECT_EQ(abi_tag->GetSubminor(), 0);
  EXPECT_THAT((*abi_tag_note)->GetAsGnuBuildId(),
              StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT((*abi_tag_note)->GetAsUnknown(),
              StatusIs(absl::StatusCode::kInternal));

  absl::StatusOr<std::optional<elf_bridge::Note>> build_id_note = FindNote(
      *elf_stream, *segments, elf_cpp_bindings::note::NoteType::kGnuBuildId);
  ASSERT_THAT(build_id_note, IsOk());
  ASSERT_TRUE(build_id_note->has_value());
  absl::StatusOr<elf_bridge::NoteGnuBuildId> build_id =
      (*build_id_note)->GetAsGnuBuildId();
  ASSERT_THAT(build_id, IsOk());
  EXPECT_GT(build_id->GetBuildId().size(), 0);
  EXPECT_THAT((*build_id_note)->GetAsGnuAbiTag(),
              StatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT((*build_id_note)->GetAsUnknown(),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, SegmentNoteTableFailsOnInvalidIndex) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<elf_bridge::SegmentTable> segments = elf_stream->GetSegments();
  ASSERT_THAT(segments, IsOk());

  absl::StatusOr<std::optional<elf_bridge::ProgramHeader>> note_header =
      FindProgramHeader(*segments,
                        elf_cpp_bindings::constants::ProgramHeaderType::kNote);
  ASSERT_THAT(note_header, IsOk());
  ASSERT_TRUE(note_header->has_value());

  absl::StatusOr<elf_bridge::NoteTable> note_table =
      elf_stream->GetSegmentDataAsNotes(**note_header);
  ASSERT_THAT(note_table, IsOk());
  EXPECT_THAT(note_table->Get(note_table->size()),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(ElfStreamTest, SymbolVersionTableProperties) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolVersionTable>> version_table =
      elf_stream->GetSymbolVersionTable();
  ASSERT_THAT(version_table, IsOk());
  ASSERT_TRUE(version_table->has_value());

  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>> dyn_syms =
      elf_stream->GetDynamicSymbolTable();
  ASSERT_THAT(dyn_syms, IsOk());
  ASSERT_TRUE(dyn_syms->has_value());

  bool found_req = false;
  bool found_def = false;
  for (size_t i = 0; i < (*dyn_syms)->GetSymbolTable().size(); ++i) {
    absl::StatusOr<std::optional<elf_bridge::SymbolRequirement>> req =
        (*version_table)->GetRequirement(i);
    ASSERT_THAT(req, IsOk());
    if (req->has_value()) {
      found_req = true;
      EXPECT_EQ((*req)->GetFile(), "libc.so.6");
      // The libc.so.6 requirement has no special flags (e.g. not VER_FLG_WEAK)
      EXPECT_EQ((*req)->GetFlags(), 0);
      EXPECT_FALSE((*req)->IsHidden());
      if ((*req)->GetName() == "GLIBC_2.34") {
        EXPECT_EQ((*req)->GetHash(), 110530996);
      } else if ((*req)->GetName() == "GLIBC_2.2.5") {
        EXPECT_EQ((*req)->GetHash(), 157882997);
      } else {
        ADD_FAILURE() << "Unexpected symbol requirement: " << (*req)->GetName();
      }
    }

    absl::StatusOr<std::optional<elf_bridge::SymbolDefinition>> def =
        (*version_table)->GetDefinition(i);
    ASSERT_THAT(def, IsOk());
    if (def->has_value()) {
      found_def = true;
      EXPECT_GT((*def)->GetNameCount(), 0);
      EXPECT_FALSE((*def)->IsHidden());
      for (size_t j = 0; j < (*def)->GetNameCount(); ++j) {
        absl::StatusOr<std::string> name = (*def)->GetName(j);
        ASSERT_THAT(name, IsOk());
        EXPECT_FALSE(name->empty());
        if (*name == "elf_cc.elf" || *name == "elf_cc_sysv.elf") {
          EXPECT_EQ((*def)->GetFlags(), 1);  // 1 = VER_FLG_BASE
        } else if (*name == "MY_VERSION_1.0") {
          EXPECT_EQ((*def)->GetFlags(), 0);  // 0 = no flags
        }
      }
    }
  }

  EXPECT_TRUE(found_req);
  EXPECT_TRUE(found_def);
}

TEST(ElfStreamTest, SymbolVersionTableReturnsNulloptForMissingEntry) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolVersionTable>> version_table =
      elf_stream->GetSymbolVersionTable();
  ASSERT_THAT(version_table, IsOk());
  ASSERT_TRUE(version_table->has_value());

  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>> dyn_syms =
      elf_stream->GetDynamicSymbolTable();
  ASSERT_THAT(dyn_syms, IsOk());
  ASSERT_TRUE(dyn_syms->has_value());

  EXPECT_THAT((*version_table)
                  ->GetRequirement((*dyn_syms)->GetSymbolTable().size() + 1),
              IsOkAndHolds(Eq(std::nullopt)));
  EXPECT_THAT(
      (*version_table)->GetDefinition((*dyn_syms)->GetSymbolTable().size() + 1),
      IsOkAndHolds(Eq(std::nullopt)));
}

TEST(ElfStreamTest, SymbolDefinitionFailsOnInvalidNameIndex) {
  std::string path = GetTestdataPath(kElfCcPath);
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolVersionTable>> version_table =
      elf_stream->GetSymbolVersionTable();
  ASSERT_THAT(version_table, IsOk());
  ASSERT_TRUE(version_table->has_value());

  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>> dyn_syms =
      elf_stream->GetDynamicSymbolTable();
  ASSERT_THAT(dyn_syms, IsOk());
  ASSERT_TRUE(dyn_syms->has_value());

  bool found_def = false;
  for (size_t i = 0; i < (*dyn_syms)->GetSymbolTable().size(); ++i) {
    absl::StatusOr<std::optional<elf_bridge::SymbolDefinition>> def =
        (*version_table)->GetDefinition(i);
    ASSERT_THAT(def, IsOk());
    if (def->has_value()) {
      found_def = true;
      EXPECT_THAT((*def)->GetName((*def)->GetNameCount()),
                  StatusIs(absl::StatusCode::kInternal));
      break;
    }
  }
  EXPECT_TRUE(found_def);
}

TEST(ElfStreamTest, GetSymbolVersionTableMatchesElfBytes) {
  std::string path = GetTestdataPath(kElfCcPath);
  // Get ElfBytes section data
  absl::StatusOr<std::string> elf_contents = ReadFileBytes(path);
  ASSERT_THAT(elf_contents, IsOk());
  absl::StatusOr<elf_bridge::ElfBytes> elf_bytes =
      elf_bridge::ElfBytes::Parse(*elf_contents);
  ASSERT_THAT(elf_bytes, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolVersionTable>> bytes_svt_opt =
      elf_bytes->GetSymbolVersionTable();
  ASSERT_THAT(bytes_svt_opt, IsOk());
  ASSERT_TRUE(bytes_svt_opt->has_value());
  absl::StatusOr<std::optional<elf_bridge::SymbolTableWithStrings>> dyn_syms =
      elf_bytes->GetDynamicSymbolTable();
  ASSERT_THAT(dyn_syms, IsOk());
  ASSERT_TRUE(dyn_syms->has_value());

  // Get ElfStream section data
  absl::StatusOr<elf_bridge::ElfStream> elf_stream =
      elf_bridge::ElfStream::Open(path);
  ASSERT_THAT(elf_stream, IsOk());
  absl::StatusOr<std::optional<elf_bridge::SymbolVersionTable>> stream_svt_opt =
      elf_stream->GetSymbolVersionTable();
  ASSERT_THAT(stream_svt_opt, IsOk());
  ASSERT_TRUE(stream_svt_opt->has_value());

  // Compare
  for (size_t i = 0; i < (*dyn_syms)->GetSymbolTable().size(); ++i) {
    absl::StatusOr<std::optional<elf_bridge::SymbolRequirement>> bytes_req =
        (*bytes_svt_opt)->GetRequirement(i);
    ASSERT_THAT(bytes_req, IsOk());
    absl::StatusOr<std::optional<elf_bridge::SymbolRequirement>> stream_req =
        (*stream_svt_opt)->GetRequirement(i);
    ASSERT_THAT(stream_req, IsOk());
    ASSERT_EQ(bytes_req->has_value(), stream_req->has_value());
    if (bytes_req->has_value()) {
      EXPECT_EQ((*bytes_req)->GetFile(), (*stream_req)->GetFile());
      EXPECT_EQ((*bytes_req)->GetName(), (*stream_req)->GetName());
      EXPECT_EQ((*bytes_req)->GetHash(), (*stream_req)->GetHash());
      EXPECT_EQ((*bytes_req)->GetFlags(), (*stream_req)->GetFlags());
      EXPECT_EQ((*bytes_req)->IsHidden(), (*stream_req)->IsHidden());
    }

    absl::StatusOr<std::optional<elf_bridge::SymbolDefinition>> bytes_def =
        (*bytes_svt_opt)->GetDefinition(i);
    ASSERT_THAT(bytes_def, IsOk());
    absl::StatusOr<std::optional<elf_bridge::SymbolDefinition>> stream_def =
        (*stream_svt_opt)->GetDefinition(i);
    ASSERT_THAT(stream_def, IsOk());
    ASSERT_EQ(bytes_def->has_value(), stream_def->has_value());
    if (bytes_def->has_value()) {
      EXPECT_EQ((*bytes_def)->GetHash(), (*stream_def)->GetHash());
      EXPECT_EQ((*bytes_def)->GetFlags(), (*stream_def)->GetFlags());
      EXPECT_EQ((*bytes_def)->IsHidden(), (*stream_def)->IsHidden());
      ASSERT_EQ((*bytes_def)->GetNameCount(), (*stream_def)->GetNameCount());
      for (size_t j = 0; j < (*bytes_def)->GetNameCount(); ++j) {
        absl::StatusOr<std::string> bytes_name = (*bytes_def)->GetName(j);
        ASSERT_THAT(bytes_name, IsOk());
        absl::StatusOr<std::string> stream_name = (*stream_def)->GetName(j);
        ASSERT_THAT(stream_name, IsOk());
        EXPECT_EQ(*bytes_name, *stream_name);
      }
    }
  }
}

TEST(ElfBridgeHelpersTest, OsAbiToString) {
  EXPECT_EQ(elf_bridge::OsAbiToString(0), "ELFOSABI_SYSV");
  EXPECT_EQ(elf_bridge::OsAbiToString(3), "ELFOSABI_LINUX");
  EXPECT_EQ(elf_bridge::OsAbiToString(0xff), "e_osabi(0xff)");
}

}  // namespace
