//! Self-contained macOS IPSW for the raw firmware preparation regression.
use std::fs::{self, File};
use std::io::Write;
use std::path::Path;

use anyhow::Result;
use serde_json::json;
use wsm_fwprep::dmg::build_synthetic_dmg;
use zip::{CompressionMethod, ZipWriter, write::SimpleFileOptions};

#[path = "../wsm/crates/wsm-fwprep/tests/support/apfs.rs"]
mod apfs;

pub fn write(path: &Path) -> Result<()> {
    let tmp = tempfile::tempdir()?;
    crate::fixtures::cache(tmp.path(), ".01.data")?;
    let main = fs::read(tmp.path().join("dyld_shared_cache_arm64e"))?;
    let member = fs::read(tmp.path().join("dyld_shared_cache_arm64e.01.data"))?;
    let volume = apfs::image(&[
        ("usr/lib/dyld", b"fixture dyld"),
        ("System/Library/dyld/dyld_shared_cache_arm64e", &main),
        (
            "System/Library/dyld/dyld_shared_cache_arm64e.01.data",
            &member,
        ),
    ]);
    let manifest = json!({
        "SupportedProductTypes": ["MacBookAir10,1"],
        "ProductVersion": "15.3",
        "ProductBuildVersion": "24D60",
        "BuildIdentities": [{
            "Info": {"DeviceClass": "j313ap"},
            "Manifest": {"OS": {"Info": {"Path": "System.dmg"}}}
        }]
    });
    let mut zip = ZipWriter::new(File::create(path)?);
    let options = SimpleFileOptions::default().compression_method(CompressionMethod::Stored);
    zip.start_file("BuildManifest.plist", options)?;
    plist::to_writer_xml(&mut zip, &manifest)?;
    zip.start_file("System.dmg", options)?;
    zip.write_all(&build_synthetic_dmg(&volume)?)?;
    zip.finish()?;
    Ok(())
}
