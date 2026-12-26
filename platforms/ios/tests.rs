use super::*;
use std::fs;

use crate::fixtures::ios as fixture;

#[test]
fn ios_inspection_reports_the_declared_missing_or_mismatched_subcache() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    fixture(tmp.path())?;
    let fw = inspect(tmp.path())?;
    assert_eq!(fw.version, "17.1");
    assert_eq!(fw.build, "21B74");
    assert_eq!(fw.caches.len(), 2);
    let sub = &fw.caches[1].path;
    let mut bytes = fs::read(sub)?;
    bytes[0x58] ^= 1;
    fs::write(sub, &bytes)?;
    let mismatch = format!("{:#}", inspect(tmp.path()).err().unwrap());
    assert!(
        mismatch.contains("dyld_shared_cache_arm64e.01"),
        "{mismatch}"
    );
    assert!(mismatch.contains("UUID mismatch"), "{mismatch}");
    fs::remove_file(sub)?;
    let missing = format!("{:#}", inspect(tmp.path()).err().unwrap());
    assert!(missing.contains("dyld_shared_cache_arm64e.01"), "{missing}");
    Ok(())
}

#[test]
fn ios_checks_system_identity_and_loader_before_cache_discovery() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let root = tmp.path();
    fixture(root)?;
    let path = root.join(SYSTEM_VERSION);
    let mut plist = plist::Value::from_file(&path)?;
    plist
        .as_dictionary_mut()
        .unwrap()
        .insert("ProductName".into(), "macOS".into());
    plist.to_file_binary(&path)?;
    let wrong_os = format!("{:#}", inspect(root).err().unwrap());
    assert!(
        wrong_os.contains("SystemVersion.plist") && wrong_os.contains("macOS"),
        "{wrong_os}"
    );

    plist
        .as_dictionary_mut()
        .unwrap()
        .insert("ProductName".into(), "iPhone OS".into());
    plist.to_file_binary(&path)?;
    inspect(root)?;
    fs::write(root.join(DYLD), [0; 32])?;
    let bad_loader = format!("{:#}", inspect(root).err().unwrap());
    assert!(
        bad_loader.contains("dyld") && bad_loader.contains("MH_DYLINKER"),
        "{bad_loader}"
    );
    Ok(())
}

#[test]
fn ios_honors_int_cache_search_order_and_fallbacks() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let root = tmp.path();
    fixture(root)?;
    let usual = main_cache(root)?;
    let fallback = root.join(CACHE_DIR).join("dyld_shared_cache_arm64");
    fs::create_dir_all(fallback.parent().unwrap())?;
    fs::write(&fallback, [])?;
    assert_eq!(main_cache(root)?, usual);
    fs::remove_file(usual)?;
    assert_eq!(main_cache(root)?, fallback);
    fs::remove_file(fallback)?;
    let missing = format!("{:#}", inspect(root).err().unwrap());
    assert!(
        missing.contains("dyld_shared_cache_arm64e") && missing.contains(CACHE_DIR),
        "{missing}"
    );
    Ok(())
}

#[test]
fn verification_hashes_every_byte_even_when_table_crosses_the_prefix() -> Result<()> {
    use wsm_fwprep::cache::dsc::sha256_file;

    let tmp = tempfile::tempdir()?;
    fixture(tmp.path())?;
    let sub = inspect(tmp.path())?.caches[1].path.clone();
    let mut bytes = fs::read(&sub)?;
    bytes.resize(5 * 1024 * 1024, 0);
    bytes.copy_within(0x400..0x438, 4090);
    bytes[0x138..0x13c].copy_from_slice(&4090u32.to_le_bytes());
    fs::write(&sub, &bytes)?;
    let before = cache_file(&sub)?;
    assert_eq!(before.sha256, sha256_file(&sub)?);
    *bytes.last_mut().unwrap() ^= 1;
    fs::write(&sub, &bytes)?;
    let after = cache_file(&sub)?;
    assert_ne!(before.sha256, after.sha256);
    assert_eq!(after.sha256, sha256_file(&sub)?);
    assert_eq!((before.size, before.uuid), (after.size, after.uuid));
    Ok(())
}
