//! Resolve the direct members of a dyld cache using its own reference table.

use std::collections::HashSet;
use std::fs::File;
use std::io::Read;
use std::path::{Path, PathBuf};

use anyhow::{Context, ensure};
use wsm_fwprep::cache::dsc::{format_uuid, parse_cache_header, parse_subcache_entries};

use crate::{Result, normal_file};

/// Return the paths and expected UUIDs in load order, excluding the main file.
pub fn members(main: &Path) -> Result<Vec<(PathBuf, String)>> {
    normal_file(main)?;
    read_members(&std::path::absolute(main)?)
        .with_context(|| format!("subcache table in {}", main.display()))
}

fn read_members(main: &Path) -> Result<Vec<(PathBuf, String)>> {
    // Match the upper bound used by WSM's loader. The cache can span several GiB.
    let mut bytes = Vec::new();
    File::open(main)?
        .take(4 * 1024 * 1024)
        .read_to_end(&mut bytes)?;
    let header = parse_cache_header(&bytes)?;
    let count = header.subcache_array_count as usize;
    if count == 0 {
        return Ok(Vec::new());
    }
    let offset = header.subcache_array_offset as usize;
    ensure!(
        count <= 256 && offset >= 0x190,
        "invalid subcache array offset or count"
    );
    // Modern headers use 56-byte entries with explicit suffixes. A malformed
    // suffix must not be taken for the old array with implicit numeric names.
    if header.mapping_offset >= 0x1c8 {
        ensure!(
            offset + count * 56 <= bytes.len() && bytes[offset + 24] == b'.',
            "invalid or truncated subcache suffix table"
        );
    }

    let mut seen = HashSet::new();
    let mut result = Vec::with_capacity(count);
    for entry in parse_subcache_entries(&bytes, &header)? {
        let suffix = entry.file_suffix;
        ensure!(
            wsapple_abi::valid_suffix(&suffix),
            "invalid subcache suffix {suffix:?}"
        );
        ensure!(
            seen.insert(suffix.to_ascii_lowercase()),
            "duplicate subcache {suffix}"
        );
        let mut path = main.as_os_str().to_owned();
        path.push(suffix);
        result.push((PathBuf::from(path), format_uuid(&entry.uuid)));
    }
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn rejects_invalid_or_aliasing_modern_subcache_names() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let path = temp.path().join("dyld_shared_cache_arm64e");
        let mut data = [0; 0x300];
        data[..16].copy_from_slice(b"dyld_v1  arm64e\0");
        data[0x10..0x14].copy_from_slice(&0x200u32.to_le_bytes());
        data[0x188..0x18c].copy_from_slice(&0x200u32.to_le_bytes());
        data[0x18c..0x190].copy_from_slice(&2u32.to_le_bytes());
        data[0x218..0x220].copy_from_slice(b".01.data");
        for suffix in [".a", ".123456789012345678901234567890"] {
            let mut good = data;
            good[0x250..0x250 + suffix.len()].copy_from_slice(suffix.as_bytes());
            fs::write(&path, good)?;
            assert_eq!(members(&path)?.len(), 2);
        }
        for suffix in [
            ".01.DATA",
            ".01.",
            ".",
            "invalid",
            "../file",
            ".a:b",
            ".a\\b",
            ".1234567890123456789012345678901",
        ] {
            let mut bad = data;
            bad[0x250..0x250 + suffix.len()].copy_from_slice(suffix.as_bytes());
            fs::write(&path, bad)?;
            assert!(members(&path).is_err(), "{suffix}");
        }
        // Invalid first entry or incomplete v2 table cannot be reinterpreted as v1.
        fs::write(&path, &data[..0x230])?;
        assert!(members(&path).is_err());
        data[0x218] = b'a';
        fs::write(&path, data)?;
        assert!(members(&path).is_err());
        Ok(())
    }
}
