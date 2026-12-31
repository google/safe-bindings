//! Owned ELF hash table sections for symbol tables: `.hash`, and `.gnu.hash`
use crate::string_table::StringTable;
use crate::symbol::{Symbol, SymbolTable};
use anyhow::{anyhow, Result};
use elf::endian::EndianParse;
use elf::file::Class;
use elf::hash::GnuHashHeader;
use elf::hash::SysVHashHeader;
use elf::parse::ParseAt;
use std::mem::size_of;

/// The SysV hash function.
pub fn sysv_hash(name: &[u8]) -> u32 {
    elf::hash::sysv_hash(name)
}

/// The GNU hash function.
pub fn gnu_hash(name: &[u8]) -> u32 {
    elf::hash::gnu_hash(name)
}

/// An owned ELF SysV hash table (`.hash`), analogous to
/// `elf::hash::SysVHashTable` but holding owned data (`Vec<u32>`) rather than
/// slices for easier FFI.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct SysVHashTable {
    buckets: Vec<u32>,
    chains: Vec<u32>,
}

impl SysVHashTable {
    /// Creates a new `SysVHashTable` by parsing section data.
    pub fn new<E: EndianParse>(endian: E, class: Class, data: &[u8]) -> Result<Self> {
        let mut offset = 0;
        let hdr = SysVHashHeader::parse_at(endian, class, &mut offset, data)?;

        let mut buckets = Vec::with_capacity(hdr.nbucket as usize);
        for _ in 0..hdr.nbucket {
            buckets.push(endian.parse_u32_at(&mut offset, data)?);
        }

        let mut chains = Vec::with_capacity(hdr.nchain as usize);
        for _ in 0..hdr.nchain {
            chains.push(endian.parse_u32_at(&mut offset, data)?);
        }

        Ok(SysVHashTable { buckets, chains })
    }

    /// Finds a symbol in the given symbol table and string table by name using
    /// the SysV hash table. Returns the symbol index and symbol if found.
    pub fn find(
        &self,
        name: &[u8],
        symtab: &SymbolTable,
        strtab: &StringTable,
    ) -> Result<Option<(usize, Symbol)>> {
        if self.buckets.is_empty() {
            return Ok(None);
        }

        let hash = sysv_hash(name);
        let bkt_idx = hash as usize % self.buckets.len();
        let mut index = *self.buckets.get(bkt_idx).ok_or_else(|| {
            anyhow!("Bucket index {} out of bounds in SysVHashTable::find", bkt_idx)
        })? as usize;

        // Bound the number of chain lookups by the chain size so we don't loop forever
        let mut i = 0;
        while index != 0 && i < self.chains.len() {
            let symbol = symtab
                .entries
                .get(index)
                .ok_or_else(|| {
                    anyhow!("Symbol index {} out of bounds in SysVHashTable::find", index)
                })?
                .clone();
            if strtab.get_slice(symbol.st_name as usize)? == name {
                return Ok(Some((index, symbol)));
            }
            index = *self.chains.get(index).ok_or_else(|| {
                anyhow!("Chain index {} out of bounds in SysVHashTable::find", index)
            })? as usize;
            i += 1;
        }

        Ok(None)
    }
}

/// An owned ELF GNU hash table (`.gnu.hash`), analogous to
/// `elf::hash::GnuHashTable` but holding owned data (`Vec<u32>`, `Vec<u64>`)
/// rather than slices for easier FFI.
///
/// The upstream `elf::hash::GnuHashTable<'data, E>` is designed for
/// zero-copy parsing and holds references (`&'data [u8]`) to the
/// underlying ELF data, tying it to the `'data` lifetime. An owned, self-contained (`'static`)
/// version of the hash table is easier to manage than the upstream type across the FFI
/// boundary.
///
/// This struct fulfills that need by eagerly parsing the section data
/// and copying it into owned `Vec` collections, removing the lifetime
/// dependency. As such, its implementation of `new` and `find` closely
/// mirrors the logic in `elf::hash` but is adapted to work with owned
/// collections rather than lazily-parsed slices.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GnuHashTable {
    hdr: GnuHashHeader,
    bloom: Vec<u64>,
    buckets: Vec<u32>,
    chains: Vec<u32>,
    bloom_width: u32,
}

impl Default for GnuHashTable {
    fn default() -> Self {
        Self {
            hdr: GnuHashHeader { nbucket: 0, table_start_idx: 0, nbloom: 0, nshift: 0 },
            bloom: Vec::new(),
            buckets: Vec::new(),
            chains: Vec::new(),
            bloom_width: 0,
        }
    }
}

impl GnuHashTable {
    /// Creates a new `GnuHashTable` by parsing section data.
    pub fn new<E: EndianParse>(endian: E, class: Class, data: &[u8]) -> Result<Self> {
        let mut offset = 0;
        let hdr = GnuHashHeader::parse_at(endian, class, &mut offset, data)?;

        let nbloom = hdr.nbloom as usize;
        let mut bloom = Vec::with_capacity(nbloom);
        let bloom_width;
        match class {
            Class::ELF32 => {
                bloom_width = 8 * size_of::<u32>() as u32;
                for _ in 0..nbloom {
                    bloom.push(endian.parse_u32_at(&mut offset, data)? as u64);
                }
            }
            Class::ELF64 => {
                bloom_width = 8 * size_of::<u64>() as u32;
                for _ in 0..nbloom {
                    bloom.push(endian.parse_u64_at(&mut offset, data)?);
                }
            }
        }

        let mut buckets = Vec::with_capacity(hdr.nbucket as usize);
        for _ in 0..hdr.nbucket {
            buckets.push(endian.parse_u32_at(&mut offset, data)?);
        }

        let mut chains = Vec::new();
        while offset < data.len() {
            chains.push(endian.parse_u32_at(&mut offset, data)?);
        }

        Ok(GnuHashTable { hdr, bloom, buckets, chains, bloom_width })
    }

    /// Finds a symbol in the given symbol table and string table by name using
    /// the GNU hash table. Returns the symbol index and symbol if found.
    pub fn find(
        &self,
        name: &[u8],
        symtab: &SymbolTable,
        strtab: &StringTable,
    ) -> Result<Option<(usize, Symbol)>> {
        if self.buckets.is_empty() || self.hdr.nbloom == 0 {
            return Ok(None);
        }

        let hash = gnu_hash(name);

        // Test against bloom filter.
        let bloom_idx = (hash / self.bloom_width) % self.hdr.nbloom;
        let filter = *self.bloom.get(bloom_idx as usize).ok_or_else(|| {
            anyhow!("Bloom index {} out of bounds in GnuHashTable::find", bloom_idx)
        })?;

        if filter & (1 << (hash % self.bloom_width)) == 0 {
            return Ok(None);
        }
        let hash2 = hash.checked_shr(self.hdr.nshift).ok_or_else(|| anyhow!("Bad shift"))?;
        if filter & (1 << (hash2 % self.bloom_width)) == 0 {
            return Ok(None);
        }

        let table_start_idx = self.hdr.table_start_idx as usize;
        let bucket_idx = (hash as usize) % self.buckets.len();
        let chain_start_idx = *self.buckets.get(bucket_idx).ok_or_else(|| {
            anyhow!("Bucket index {} out of bounds in GnuHashTable::find", bucket_idx)
        })? as usize;
        if chain_start_idx < table_start_idx {
            return Ok(None);
        }

        for chain_idx in (chain_start_idx - table_start_idx)..self.chains.len() {
            let chain_hash = *self.chains.get(chain_idx).ok_or_else(|| {
                anyhow!("Chain index {} out of bounds in GnuHashTable::find", chain_idx)
            })?;

            if hash | 1 == chain_hash | 1 {
                let sym_idx = chain_idx.checked_add(table_start_idx).ok_or_else(|| {
                    anyhow!("Integer overflow calculating symbol index in GnuHashTable::find")
                })?;
                let symbol = symtab
                    .entries
                    .get(sym_idx)
                    .ok_or_else(|| {
                        anyhow!("Symbol index {} out of bounds in GnuHashTable::find", sym_idx)
                    })?
                    .clone();
                if strtab.get_slice(symbol.st_name as usize)? == name {
                    return Ok(Some((sym_idx, symbol)));
                }
            }

            if chain_hash & 1 != 0 {
                break;
            }
        }

        Ok(None)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::string_table::StringTable;
    use crate::symbol::{Symbol, SymbolTable};
    use elf::endian::LittleEndian;
    use elf::file::Class;
    use googletest::prelude::*;
    use std::path::PathBuf;

    fn testdata_path(filename: &str) -> PathBuf {
        // OSS `cargo test` (including CTest invocations with `--manifest-path`
        // from an out-of-tree build directory): resolve relative to `elf/`.
        if let Some(manifest_dir) = std::env::var_os("CARGO_MANIFEST_DIR") {
            PathBuf::from(manifest_dir).join("testdata").join(filename)
        } else {
            // Direct test-binary execution from `elf/` without Cargo.
            PathBuf::from("testdata").join(filename)
        }
    }

    // Sample data for testing SysV hash table.
    // Generated from a small ELF file with symbols:
    // 0:
    // 1: sym1
    // 2: sym2
    // 3: sym3
    // With sysv_hash("sym1")=503809, sysv_hash("sym2")=503810, sysv_hash("sym3")=503811
    fn get_sysv_hash_data() -> Vec<u8> {
        let mut data = Vec::new();
        data.extend_from_slice(&1u32.to_le_bytes()); // nbucket
        data.extend_from_slice(&4u32.to_le_bytes()); // nchain
        data.extend_from_slice(&1u32.to_le_bytes()); // buckets[0]
        data.extend_from_slice(&0u32.to_le_bytes()); // chains[0]
        data.extend_from_slice(&2u32.to_le_bytes()); // chains[1]
        data.extend_from_slice(&3u32.to_le_bytes()); // chains[2]
        data.extend_from_slice(&0u32.to_le_bytes()); // chains[3]
        data
    }

    // Sample data for testing GNU hash table structure parsing.
    fn get_gnu_hash_data() -> Vec<u8> {
        let mut data = Vec::new();
        data.extend_from_slice(&1u32.to_le_bytes()); // nbucket
        data.extend_from_slice(&1u32.to_le_bytes()); // symoffset
        data.extend_from_slice(&1u32.to_le_bytes()); // bloom_size
        data.extend_from_slice(&1u32.to_le_bytes()); // bloom_shift
        data.extend_from_slice(&0xdeadbeefdeadbeefu64.to_le_bytes()); // bloom filter
        data.extend_from_slice(&1u32.to_le_bytes()); // buckets
        data.extend_from_slice(&0u32.to_le_bytes()); // hash values
        data
    }

    fn get_test_symtab_strtab() -> (SymbolTable, StringTable) {
        let names = b"\0sym1\0sym2\0sym3\0";
        let strtab = StringTable::new(names);
        let mut symtab = SymbolTable { entries: vec![] };
        symtab.entries.push(Symbol::default()); // NULL symbol
        symtab.entries.push(Symbol { st_name: 1, ..Default::default() }); // sym1
        symtab.entries.push(Symbol { st_name: 6, ..Default::default() }); // sym2
        symtab.entries.push(Symbol { st_name: 11, ..Default::default() }); // sym3
        (symtab, strtab)
    }

    #[gtest]
    fn test_sysv_hash_table_new() {
        let data = get_sysv_hash_data();
        let hash_table = SysVHashTable::new(LittleEndian, Class::ELF64, &data).unwrap();
        expect_that!(hash_table.buckets.len(), eq(1));
        expect_that!(hash_table.chains.len(), eq(4));
        expect_that!(hash_table.buckets[0], eq(1));
        expect_that!(hash_table.chains[0], eq(0));
        expect_that!(hash_table.chains[1], eq(2));
        expect_that!(hash_table.chains[2], eq(3));
        expect_that!(hash_table.chains[3], eq(0));
    }

    #[gtest]
    fn test_sysv_hash_table_find() {
        let data = get_sysv_hash_data();
        let hash_table = SysVHashTable::new(LittleEndian, Class::ELF64, &data).unwrap();
        let (symtab, strtab) = get_test_symtab_strtab();

        let result = hash_table.find(b"sym1", &symtab, &strtab).unwrap();
        expect_that!(result.is_some(), eq(true));
        let (idx, sym) = result.unwrap();
        expect_that!(idx, eq(1));
        expect_that!(sym.st_name, eq(1));

        let result = hash_table.find(b"sym2", &symtab, &strtab).unwrap();
        expect_that!(result.is_some(), eq(true));
        let (idx, sym) = result.unwrap();
        expect_that!(idx, eq(2));
        expect_that!(sym.st_name, eq(6));

        let result = hash_table.find(b"sym3", &symtab, &strtab).unwrap();
        expect_that!(result.is_some(), eq(true));
        let (idx, sym) = result.unwrap();
        expect_that!(idx, eq(3));
        expect_that!(sym.st_name, eq(11));

        let result = hash_table.find(b"notfound", &symtab, &strtab).unwrap();
        expect_that!(result.is_none(), eq(true));
    }

    #[gtest]
    fn test_sysv_hash_table_find_cycle_safely_terminates() {
        let mut data = Vec::new();
        data.extend_from_slice(&1u32.to_le_bytes()); // nbucket = 1
        data.extend_from_slice(&3u32.to_le_bytes()); // nchain = 3
        data.extend_from_slice(&1u32.to_le_bytes()); // buckets[0] = 1 (start at chain index 1)
        data.extend_from_slice(&0u32.to_le_bytes()); // chains[0] = 0 (ignored, 0th index is
                                                     // STN_UNDEF)
        data.extend_from_slice(&2u32.to_le_bytes()); // chains[1] = 2
        data.extend_from_slice(&1u32.to_le_bytes()); // chains[2] = 1 (points back to 1 creating an
                                                     // infinite cycle)

        let hash_table = SysVHashTable::new(LittleEndian, Class::ELF64, &data).unwrap();
        let (symtab, strtab) = get_test_symtab_strtab();

        // Normally, a cycle in the table would cause an infinite loop. The iterator .take() bounds
        // it. It skips all matching so it will not find the symbol and eventually breaks
        // out of the loop and safely returns None.
        let result = hash_table.find(b"sym99", &symtab, &strtab).unwrap();
        expect_that!(result.is_none(), eq(true));
    }

    #[gtest]
    fn test_sysv_hash_table_find_empty_buckets() {
        let hash_table = SysVHashTable { buckets: vec![], chains: vec![] };
        let (symtab, strtab) = get_test_symtab_strtab();
        let result = hash_table.find(b"sym1", &symtab, &strtab).unwrap();
        expect_that!(result.is_none(), eq(true));
    }

    #[gtest]
    fn test_sysv_hash_table_find_malformed_symbol_index() {
        let mut data = Vec::new();
        data.extend_from_slice(&1u32.to_le_bytes()); // nbucket
        data.extend_from_slice(&2u32.to_le_bytes()); // nchain
        data.extend_from_slice(&1u32.to_le_bytes()); // buckets[0] = 1
        data.extend_from_slice(&0u32.to_le_bytes()); // chains[0]
        data.extend_from_slice(&99u32.to_le_bytes()); // chains[1] = 99 (out of bounds)

        let hash_table = SysVHashTable::new(LittleEndian, Class::ELF64, &data).unwrap();
        let (symtab, strtab) = get_test_symtab_strtab();

        // Use a symbol name that does NOT match the first item in the chain, forcing it to look up
        // index 99
        let result = hash_table.find(b"not_sym1", &symtab, &strtab);
        expect_that!(result.is_err(), eq(true));
        expect_that!(
            format!("{:?}", result.err().unwrap()),
            contains_regex("Symbol index 99 out of bounds")
        );
    }

    #[gtest]
    fn test_sysv_hash_table_find_out_of_bounds_string_index() {
        let mut data = Vec::new();
        data.extend_from_slice(&1u32.to_le_bytes()); // nbucket
        data.extend_from_slice(&2u32.to_le_bytes()); // nchain
        data.extend_from_slice(&1u32.to_le_bytes()); // buckets[0] = 1
        data.extend_from_slice(&0u32.to_le_bytes()); // chains[0]
        data.extend_from_slice(&0u32.to_le_bytes()); // chains[1]

        let hash_table = SysVHashTable::new(LittleEndian, Class::ELF64, &data).unwrap();

        let mut symtab = SymbolTable { entries: vec![] };
        symtab.entries.push(Symbol::default());
        // Add a symbol with st_name well past the end of the string table.
        symtab.entries.push(Symbol { st_name: 9999, ..Default::default() });
        let strtab = StringTable::new(b"\0sym1\0");

        let result = hash_table.find(b"sym1", &symtab, &strtab);
        expect_that!(result.is_err(), eq(true));
        expect_that!(
            format!("{:?}", result.err().unwrap()),
            contains_regex("StringTable: Bad offset 9999")
        );
    }

    #[gtest]
    fn test_sysv_hash_table_new_invalid_data_size() {
        let data = get_sysv_hash_data();
        // Cut the data buffer short so it fails to parse headers/buckets/chains correctly.
        let short_data = &data[..8];

        let result = SysVHashTable::new(LittleEndian, Class::ELF64, short_data);
        expect_that!(result.is_err(), eq(true));
    }

    #[gtest]
    fn test_sysv_hash_deterministic_output() {
        // Simple test to ensure sysv_hash behaves predictably
        expect_that!(sysv_hash(b"sym1"), eq(503809));
        expect_that!(sysv_hash(b"sym2"), eq(503810));
        expect_that!(sysv_hash(b"sym3"), eq(503811));
    }

    #[gtest]
    fn test_gnu_hash_table_new_elf64() {
        let data = get_gnu_hash_data();
        let hash_table = GnuHashTable::new(LittleEndian, Class::ELF64, &data).unwrap();
        expect_that!(hash_table.hdr.nbucket, eq(1));
        expect_that!(hash_table.hdr.table_start_idx, eq(1));
        expect_that!(hash_table.hdr.nbloom, eq(1));
        expect_that!(hash_table.hdr.nshift, eq(1));
        expect_that!(hash_table.bloom.len(), eq(1));
        expect_that!(hash_table.bloom[0], eq(0xdeadbeefdeadbeef));
        expect_that!(hash_table.buckets.len(), eq(1));
        expect_that!(hash_table.buckets[0], eq(1));
        expect_that!(hash_table.chains.len(), eq(1));
        expect_that!(hash_table.chains[0], eq(0));
    }

    #[gtest]
    fn test_gnu_hash_table_new_elf32() {
        let mut data = Vec::new();
        data.extend_from_slice(&1u32.to_le_bytes()); // nbucket
        data.extend_from_slice(&1u32.to_le_bytes()); // symoffset
        data.extend_from_slice(&1u32.to_le_bytes()); // bloom_size
        data.extend_from_slice(&1u32.to_le_bytes()); // bloom_shift
        data.extend_from_slice(&0xdeadbeefu32.to_le_bytes()); // bloom filter
        data.extend_from_slice(&1u32.to_le_bytes()); // buckets
        data.extend_from_slice(&0u32.to_le_bytes()); // hash values
        let hash_table = GnuHashTable::new(LittleEndian, Class::ELF32, &data).unwrap();
        expect_that!(hash_table.hdr.nbucket, eq(1));
        expect_that!(hash_table.hdr.table_start_idx, eq(1));
        expect_that!(hash_table.hdr.nbloom, eq(1));
        expect_that!(hash_table.hdr.nshift, eq(1));
        expect_that!(hash_table.bloom.len(), eq(1));
        expect_that!(hash_table.bloom[0], eq(0xdeadbeef));
        expect_that!(hash_table.buckets.len(), eq(1));
        expect_that!(hash_table.buckets[0], eq(1));
        expect_that!(hash_table.chains.len(), eq(1));
        expect_that!(hash_table.chains[0], eq(0));
    }

    #[gtest]
    fn test_gnu_hash_table_find_not_found_dummy() {
        let data = get_gnu_hash_data();
        let hash_table = GnuHashTable::new(LittleEndian, Class::ELF64, &data).unwrap();
        let (symtab, strtab) = get_test_symtab_strtab();
        let result = hash_table.find(b"sym1", &symtab, &strtab).unwrap();
        expect_that!(result.is_none(), eq(true));
    }

    #[gtest]
    fn test_gnu_hash_table_find_bloom_filter_reject() {
        let mut data = Vec::new();
        data.extend_from_slice(&1u32.to_le_bytes()); // nbucket
        data.extend_from_slice(&1u32.to_le_bytes()); // symoffset
        data.extend_from_slice(&1u32.to_le_bytes()); // bloom_size
        data.extend_from_slice(&1u32.to_le_bytes()); // bloom_shift

        // Use an empty bloom filter (0) so EVERYTHING gets rejected
        data.extend_from_slice(&0u64.to_le_bytes()); // bloom filter
        data.extend_from_slice(&1u32.to_le_bytes()); // buckets
        data.extend_from_slice(&0u32.to_le_bytes()); // hash values

        let hash_table = GnuHashTable::new(LittleEndian, Class::ELF64, &data).unwrap();
        let (symtab, strtab) = get_test_symtab_strtab();

        // Should return early due to bloom filter instead of continuing to check hash chains
        let result = hash_table.find(b"sym1", &symtab, &strtab).unwrap();
        expect_that!(result.is_none(), eq(true));
    }

    #[gtest]
    fn test_gnu_hash_table_find_real_data() {
        let path = testdata_path("elf_cc.elf");

        let file_data = std::fs::read(&path).expect("Could not read generated_elf test data");
        let elf_bytes = elf::ElfBytes::<elf::endian::AnyEndian>::minimal_parse(&file_data).unwrap();

        // Find .dynsym and .gnu.hash section headers
        let shdrs = elf_bytes.section_headers().unwrap();
        let symtab_shdr = shdrs.iter().find(|shdr| shdr.sh_type == elf::abi::SHT_DYNSYM).unwrap();
        let strtab_shdr = shdrs.get(symtab_shdr.sh_link as usize).unwrap();
        let gnuhash_shdr =
            shdrs.iter().find(|shdr| shdr.sh_type == elf::abi::SHT_GNU_HASH).unwrap();

        let (symtab_data, _) = elf_bytes.section_data(&symtab_shdr).unwrap();
        let (strtab_data, _) = elf_bytes.section_data(&strtab_shdr).unwrap();
        let (gnuhash_data, _) = elf_bytes.section_data(&gnuhash_shdr).unwrap();

        let tp_symtab = elf::symbol::SymbolTable::new(
            elf_bytes.ehdr.endianness,
            elf_bytes.ehdr.class,
            symtab_data,
        );
        let symtab = SymbolTable::from(tp_symtab.clone());
        let strtab = StringTable::new(strtab_data);

        let hash_table =
            GnuHashTable::new(elf_bytes.ehdr.endianness, elf_bytes.ehdr.class, gnuhash_data)
                .unwrap();

        // The test_elf.cc binary explicitly exports the "foo" function.
        let symbol_name = b"foo";

        // Test symbol is found successfully
        let result = hash_table.find(symbol_name, &symtab, &strtab).unwrap();
        expect_that!(result.is_some(), eq(true));

        if let Some((_, sym)) = result {
            let found_name = strtab.get_slice(sym.st_name as usize).unwrap();
            expect_that!(found_name, eq(symbol_name.as_slice()));
        }

        // Test missing symbol
        let missing = hash_table.find(b"does_not_exist_at_all", &symtab, &strtab).unwrap();
        expect_that!(missing.is_none(), eq(true));
    }

    #[gtest]
    fn test_sysv_hash_table_find_real_data() {
        let path = testdata_path("elf_cc_sysv.elf");

        let file_data = std::fs::read(&path).expect("Could not read generated_elf_sysv test data");
        let elf_bytes = elf::ElfBytes::<elf::endian::AnyEndian>::minimal_parse(&file_data).unwrap();

        // Find .dynsym and .hash section headers
        let shdrs = elf_bytes.section_headers().unwrap();
        let symtab_shdr = shdrs.iter().find(|shdr| shdr.sh_type == elf::abi::SHT_DYNSYM).unwrap();
        let strtab_shdr = shdrs.get(symtab_shdr.sh_link as usize).unwrap();
        let sysvhash_shdr = shdrs.iter().find(|shdr| shdr.sh_type == elf::abi::SHT_HASH).unwrap();

        let (symtab_data, _) = elf_bytes.section_data(&symtab_shdr).unwrap();
        let (strtab_data, _) = elf_bytes.section_data(&strtab_shdr).unwrap();
        let (sysvhash_data, _) = elf_bytes.section_data(&sysvhash_shdr).unwrap();

        let tp_symtab = elf::symbol::SymbolTable::new(
            elf_bytes.ehdr.endianness,
            elf_bytes.ehdr.class,
            symtab_data,
        );
        let symtab = SymbolTable::from(tp_symtab.clone());
        let strtab = StringTable::new(strtab_data);

        let hash_table =
            SysVHashTable::new(elf_bytes.ehdr.endianness, elf_bytes.ehdr.class, sysvhash_data)
                .unwrap();

        // The test_elf_sysv binary explicitly exports the "foo" function.
        let symbol_name = b"foo";

        // Test symbol is found successfully
        let result = hash_table.find(symbol_name, &symtab, &strtab).unwrap();
        expect_that!(result.is_some(), eq(true));

        if let Some((_, sym)) = result {
            let found_name = strtab.get_slice(sym.st_name as usize).unwrap();
            expect_that!(found_name, eq(symbol_name.as_slice()));
        }

        // Test missing symbol
        let missing = hash_table.find(b"does_not_exist_at_all", &symtab, &strtab).unwrap();
        expect_that!(missing.is_none(), eq(true));
    }
}
