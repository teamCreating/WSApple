use anyhow::Result;
use std::fs;
use std::path::Path;

/// Two mapped pages, following iNT/tests/cache.py. macOS runs the resulting
/// raw pair through WSM's preparation step before handing it to the adapter.
pub fn cache(cache_dir: &Path, suffix: &str) -> Result<()> {
    fs::create_dir_all(cache_dir)?;
    const PAGE: u64 = 16 * 1024;
    const BASE: u64 = 0x180000000;
    let cache = |uuid: [u8; 16], offset: u64| {
        let mut page = vec![0; PAGE as usize];
        page[..16].copy_from_slice(b"dyld_v1  arm64e\0");
        page[0x10..0x14].copy_from_slice(&0x200u32.to_le_bytes());
        page[0x14..0x18].copy_from_slice(&1u32.to_le_bytes());
        page[0x58..0x68].copy_from_slice(&uuid);
        page[0xe0..0xe8].copy_from_slice(&BASE.to_le_bytes());
        page[0xe8..0xf0].copy_from_slice(&(2 * PAGE).to_le_bytes());
        page[0x138..0x13c].copy_from_slice(&0x400u32.to_le_bytes());
        page[0x13c..0x140].copy_from_slice(&1u32.to_le_bytes());
        for (mapping, prot) in [(0x200, 0x218), (0x400, 0x430)] {
            page[mapping..mapping + 8].copy_from_slice(&(BASE + offset).to_le_bytes());
            page[mapping + 8..mapping + 16].copy_from_slice(&PAGE.to_le_bytes());
            page[prot] = 1;
            page[prot + 4] = 1;
        }
        page
    };
    let sub_uuid = [0x22; 16];
    let mut main = cache([0x11; 16], 0);
    main[0x188..0x18c].copy_from_slice(&0x600u32.to_le_bytes());
    main[0x18c..0x190].copy_from_slice(&1u32.to_le_bytes());
    main[0x600..0x610].copy_from_slice(&sub_uuid);
    main[0x610..0x618].copy_from_slice(&PAGE.to_le_bytes());
    main[0x618..0x618 + suffix.len()].copy_from_slice(suffix.as_bytes());
    fs::write(cache_dir.join("dyld_shared_cache_arm64e"), main)?;
    fs::write(
        cache_dir.join(format!("dyld_shared_cache_arm64e{suffix}")),
        cache(sub_uuid, PAGE),
    )?;
    Ok(())
}

pub fn ios_system(dir: &Path) -> Result<()> {
    fs::create_dir_all(dir.join("System/Library/CoreServices"))?;
    fs::create_dir_all(dir.join("usr/lib"))?;
    let mut version = plist::Dictionary::new();
    version.insert(
        "ProductName".into(),
        plist::Value::String("iPhone OS".into()),
    );
    version.insert("ProductVersion".into(), plist::Value::String("17.1".into()));
    version.insert(
        "ProductBuildVersion".into(),
        plist::Value::String("21B74".into()),
    );
    plist::to_file_xml(
        dir.join("System/Library/CoreServices/SystemVersion.plist"),
        &plist::Value::Dictionary(version),
    )?;
    let mut dyld = vec![0u8; 32];
    dyld[0..4].copy_from_slice(&0xfeed_facfu32.to_le_bytes());
    dyld[4..8].copy_from_slice(&0x0100_000cu32.to_le_bytes());
    dyld[12..16].copy_from_slice(&7u32.to_le_bytes());
    fs::write(dir.join("usr/lib/dyld"), dyld)?;
    Ok(())
}

/// A minimal iOS root with two mapped pages, following iNT/tests/cache.py.
pub fn ios(dir: &Path) -> Result<()> {
    ios_system(dir)?;
    cache(
        &dir.join("System/Cryptexes/OS/System/Library/Caches/com.apple.dyld"),
        ".01",
    )
}
