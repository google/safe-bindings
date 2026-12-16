//! Owned wrapper for ELF string table sections.
use anyhow::{anyhow, Result};

/// An owned ELF string table, analogous to `elf::string_table::StringTable`
/// but holding owned data (`Vec<u8>`) rather than a slice for easier FFI.
#[derive(Debug, Default, Clone, PartialEq, Eq)]
#[repr(C)]
pub struct StringTable {
    data: Vec<u8>,
}

impl StringTable {
    /// Creates a new StringTable by cloning the provided data slice.
    ///
    /// # Arguments
    ///
    /// * `data` - The raw byte slice containing the string table data.
    pub fn new(data: &[u8]) -> Self {
        StringTable { data: data.to_vec() }
    }

    /// Internal helper to get a slice from the buffer corresponding to the
    /// string at `offset`.
    ///
    /// The returned slice does *not* include the NUL terminator.
    ///
    /// # Arguments
    ///
    /// * `offset` - The byte offset within the string table where the string begins.
    ///
    /// # Returns
    ///
    /// A `Result` containing a byte slice (`&[u8]`) if successful, or an `anyhow::Error`
    /// if the offset is out of bounds, the table is empty, or no NUL terminator is found.
    pub(crate) fn get_slice(&self, offset: usize) -> Result<&[u8]> {
        if self.data.is_empty() {
            return Err(anyhow!("StringTable: Bad offset {offset} in empty table"));
        }
        let start =
            self.data.get(offset..).ok_or_else(|| anyhow!("StringTable: Bad offset {offset}"))?;
        let end = start
            .iter()
            .position(|&b| b == 0u8)
            .ok_or_else(|| anyhow!("StringTable: Missing NUL terminator for offset {offset}"))?;
        Ok(&start[..end])
    }

    /// Returns an owned copy of the string bytes at `offset`.
    pub fn get(&self, offset: usize) -> Result<Vec<u8>> {
        self.get_slice(offset).map(|s| s.to_vec())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;

    #[gtest]
    fn test_empty_table_errors() {
        let st = StringTable::default();
        assert!(st.get(0).is_err());
        assert!(st.get(1).is_err());
    }

    #[gtest]
    fn test_get_index_0_gives_empty_string() {
        let data = [0u8, 42u8, 0u8];
        let st = StringTable::new(&data);
        assert_eq!(st.get(0).unwrap(), b"");
    }

    #[gtest]
    fn test_get_bytes_works() {
        let data = [0u8, 0x45, 0x4C, 0x46, 0u8];
        let st = StringTable::new(&data);
        assert_eq!(st.get(1).unwrap(), vec![0x45, 0x4c, 0x46]);
    }

    #[gtest]
    fn test_get_index_out_of_bounds_errors() {
        let data = [0u8, 0x45, 0x4C, 0x46, 0u8];
        let st = StringTable::new(&data);
        assert!(st.get(7).is_err());
    }

    #[gtest]
    fn test_get_with_malformed_table_no_trailing_nul() {
        let data = [0u8, 0x45, 0x4C, 0x46];
        let st = StringTable::new(&data);
        assert!(st.get(1).is_err());
    }
}
