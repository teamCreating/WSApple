//! Shared firmware inspection and data selection for the two native hosts.
use std::fs::{self, File};
use std::io::Read;
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use wsm_fwprep::cache::dsc::{
    format_uuid, parse_cache_header, parse_mappings_with_slide, sha256_reader,
};

#[path = "../platforms/cache.rs"]
mod cache;
#[cfg(test)]
#[path = "../integration/fixtures.rs"]
mod fixtures;
#[path = "../platforms/ios/mod.rs"]
mod ios;
#[path = "../platforms/macos/mod.rs"]
mod macos;
#[path = "../session/mod.rs"]
pub mod session;
mod workspace;
pub use workspace::{Workspace, prepare};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Platform {
    Ios,
    Macos,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Cache {
    pub path: PathBuf,
    pub uuid: String,
    pub size: u64,
    pub sha256: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Firmware {
    pub platform: Platform,
    /// WSM's reduced command-line image lacks the files needed for system boot.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub phase2_cli: bool,
    pub version: String,
    pub build: String,
    pub device_class: Option<String>,
    pub system: PathBuf,
    pub caches: Vec<Cache>,
}

// Check ancestors as well as the leaf. A directory junction can redirect
// writes even when the destination itself is an ordinary file.
fn regular(path: &Path, directory: bool) -> Result<()> {
    for part in path.ancestors().filter(|p| !p.as_os_str().is_empty()) {
        let meta = fs::symlink_metadata(part).with_context(|| part.display().to_string())?;
        #[cfg(windows)]
        {
            use std::os::windows::fs::MetadataExt;
            ensure!(
                meta.file_attributes() & 0x400 == 0,
                "unexpected reparse point {}",
                part.display()
            );
        }
        if directory || part != path {
            ensure!(meta.is_dir(), "expected directory {}", part.display());
        } else {
            ensure!(meta.is_file(), "expected file {}", part.display());
        }
    }
    Ok(())
}

fn normal_file(path: &Path) -> Result<()> {
    regular(path, false)
}

fn normal_dir(path: &Path) -> Result<()> {
    regular(path, true)
}

fn cache_file(path: &Path) -> Result<Cache> {
    normal_file(path)?;
    let inspect = || -> Result<Cache> {
        let mut file = File::open(path)?;
        let size = file.metadata()?.len();
        // Read the header and common mapping tables. Retain the
        // original metadata bound and hash those same bytes before the tail.
        let mut bytes = vec![0; size.min(4096) as usize];
        file.read_exact(&mut bytes)?;
        let header = parse_cache_header(&bytes)?;
        ensure!(
            matches!(
                header.magic.split_whitespace().last(),
                Some("arm64e" | "arm64")
            ),
            "expected ARM64 dyld cache"
        );
        ensure!(header.uuid != [0; 16], "missing dyld UUID");
        // Initial registration has no trusted previous size. Check the mapped
        // extents before accepting a truncated file as the baseline.
        let mappings = match parse_mappings_with_slide(&bytes, &header) {
            Ok(mappings) => mappings,
            Err(_) if size > bytes.len() as u64 => {
                // Unusual tables can extend beyond the first host page.
                let prefix = bytes.len();
                bytes.resize(size.min(4 * 1024 * 1024) as usize, 0);
                file.read_exact(&mut bytes[prefix..])?;
                parse_mappings_with_slide(&bytes, &header)?
            }
            Err(error) => return Err(error.into()),
        };
        ensure!(!mappings.is_empty(), "missing dyld mappings");
        let fits = |start: u64, len: u64| start <= size && len <= size - start;
        for mapping in mappings {
            ensure!(
                mapping.size != 0
                    && fits(mapping.file_offset, mapping.size)
                    && (mapping.slide_info_file_size == 0
                        || fits(mapping.slide_info_file_offset, mapping.slide_info_file_size)),
                "size mismatch, dyld mapping exceeds {size} bytes"
            );
        }
        Ok(Cache {
            path: std::path::absolute(path)?,
            uuid: format_uuid(&header.uuid),
            size,
            sha256: sha256_reader(bytes.as_slice().chain(file))?,
        })
    };
    inspect().with_context(|| format!("checking {}", path.display()))
}
