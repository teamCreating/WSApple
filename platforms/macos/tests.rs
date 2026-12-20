use super::*;
use wsm_fwprep::cache::dsc::prepare_shared_cache_with_options;
use wsm_fwprep::fsmeta::{FsMetaEntry, FsMetaIndex};
use wsm_fwprep::manifest::{ManifestFsSummary, ManifestRegistrySummary, ManifestSubcache};
use wsm_fwprep::registry::{DeviceTreeNode, serialize_registry_bin};

const PART: &str = "dyld_shared_cache_arm64e.01.data";

/// Build a small real WSM manifest with two cache files, without Apple binaries.
pub(crate) fn fixture(dir: &Path) -> Result<()> {
    let root = dir.join("rootfs");
    fs::create_dir_all(root.join("usr/lib"))?;
    let dyld = b"fixture dyld";
    fs::write(root.join("usr/lib/dyld"), dyld)?;
    let index = FsMetaIndex {
        entries: vec![FsMetaEntry {
            guest_path: "/usr/lib/dyld".into(),
            host_rel_path: "usr/lib/dyld".into(),
            symlink_target: String::new(),
            mode: 0o100755,
            uid: 0,
            gid: 0,
            bsd_flags: 0,
            size: dyld.len() as u64,
            xattrs: Default::default(),
        }],
    };
    index.write_to_file(dir.join("fsmeta.bin"))?;
    let tree = DeviceTreeNode::new("device-tree");
    fs::write(dir.join("registry.bin"), serialize_registry_bin(&tree))?;
    let mut trust = [0; 48];
    trust[0] = 2;
    trust[20] = 1;
    fs::write(dir.join(trust_cache::FILENAME), trust)?;

    // Run fwprep's own cache writer, including its patch file and SHA-256 report.
    let raw = root.join("System/Library/dyld");
    crate::fixtures::cache(&raw, ".01.data")?;
    let report = prepare_shared_cache_with_options(raw.join(MAIN), dir.join("cache"), false)?;
    let board = wsm_fwprep::DEFAULT_BOARD;
    wsm_fwprep::data::init_data_volume(dir.join("Data"), board)?;
    PrepManifest {
        schema_version: 1,
        phase2_cli: false,
        product_version: "15.3".into(),
        product_build_version: "24D60".into(),
        device_class: board.into(),
        fs: Some(ManifestFsSummary {
            fsmeta_sha256: sha256_file(dir.join("fsmeta.bin"))?,
            total_entries: index.entries.len(),
            files: 1,
            dirs: 0,
            symlinks: 0,
            remapped_host_names: 0,
        }),
        cache: Some(ManifestCacheSummary {
            main_cache: report.main_cache_name,
            main_uuid: report.main_uuid,
            shared_region_start: report.shared_region_start,
            total_rebased_pointers: 0,
            instructions_scanned: 0,
            pac_rewritten: 0,
            tls_rewritten: 0,
            ldraa_fallback_svcs: 0,
            total_patches: 0,
            patches_sha256: sha256_file(dir.join("cache/cache_patches.bin"))?,
            subcaches: report
                .subcaches
                .into_iter()
                .map(|part| ManifestSubcache {
                    filename: part.filename,
                    uuid: part.uuid,
                    size_bytes: part.size_bytes,
                    sha256: part.sha256,
                    rebased_pointers: part.rebased_pointers,
                })
                .collect(),
        }),
        registry: Some(ManifestRegistrySummary {
            registry_sha256: sha256_file(dir.join("registry.bin"))?,
            node_count: tree.node_count(),
        }),
        static_trust_cache_sha256: Some(sha256_file(dir.join(trust_cache::FILENAME))?),
        data_initialized: true,
    }
    .write_to_file(dir.join("manifest.json"))?;
    Ok(())
}

fn expect_error(dir: &Path, fragment: &str) {
    let error = inspect(dir).err().expect("invalid runtime accepted");
    assert!(format!("{error:#}").contains(fragment), "{error:#}");
}

#[test]
fn follows_header_order_and_ignores_mutable_data() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let dir = tmp.path();
    fixture(dir)?;
    assert!(matches(dir));
    wsm_fwprep::manifest::verify_prepared_dir(dir)?;
    fs::rename(dir.join("Data"), dir.join("moved"))?;
    let path = dir.join("manifest.json");
    let mut manifest = PrepManifest::read_from_file(&path)?;
    manifest.cache.as_mut().unwrap().subcaches.reverse();
    manifest.write_to_file(&path)?;
    let firmware = inspect(dir)?;
    assert_eq!(firmware.system, dir.join("rootfs"));
    assert_eq!(firmware.version, manifest.product_version);
    assert_eq!(firmware.build, manifest.product_build_version);
    assert_eq!(firmware.caches.len(), 2);
    assert_eq!(firmware.caches[0].path, dir.join("cache").join(MAIN));
    assert_eq!(firmware.caches[1].path, dir.join("cache").join(PART));
    Ok(())
}

#[test]
fn cache_files_must_match_manifest_and_main_header() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let dir = tmp.path();
    fixture(dir)?;
    let path = dir.join("cache").join(PART);
    let mut bytes = fs::read(&path)?;
    fs::remove_file(&path)?;
    expect_error(dir, PART);
    fs::write(&path, &bytes[..bytes.len() - 1])?;
    expect_error(dir, "size mismatch");
    bytes[0x200] ^= 1;
    fs::write(&path, &bytes)?;
    expect_error(dir, "SHA-256 mismatch");

    // Even a matching manifest must not authorize a different split cache.
    bytes[0x58] ^= 1;
    fs::write(&path, &bytes)?;
    let manifest_path = dir.join("manifest.json");
    let mut manifest = PrepManifest::read_from_file(&manifest_path)?;
    let record = &mut manifest.cache.as_mut().unwrap().subcaches[1];
    record.uuid = cache_file(&path)?.uuid;
    record.sha256 = sha256_file(&path)?;
    manifest.write_to_file(&manifest_path)?;
    expect_error(dir, "UUID mismatch");
    manifest.cache.as_mut().unwrap().subcaches.pop();
    manifest.write_to_file(&manifest_path)?;
    expect_error(dir, PART);
    Ok(())
}

#[test]
fn metadata_and_patch_errors_name_the_file() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let dir = tmp.path();
    fixture(dir)?;
    for file in [
        "cache/cache_patches.bin",
        "fsmeta.bin",
        "registry.bin",
        trust_cache::FILENAME,
    ] {
        let path = dir.join(file);
        let original = fs::read(&path)?;
        fs::write(&path, b"changed")?;
        expect_error(dir, path.file_name().unwrap().to_str().unwrap());
        fs::write(path, original)?;
    }
    Ok(())
}
