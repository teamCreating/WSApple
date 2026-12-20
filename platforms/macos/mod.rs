//! macOS uses WSM's slide-zero cache set and its immutable firmware manifest.

use std::collections::BTreeMap;
use std::fs;
use std::path::Path;

use anyhow::{Context, ensure};
use wsm_fwprep::cache::dsc::sha256_file;
use wsm_fwprep::manifest::{ManifestCacheSummary, PrepManifest};
use wsm_fwprep::{InstallOptions, run_install, trust_cache};

use crate::{Cache, Firmware, Platform, Result, cache, cache_file, normal_dir, normal_file};

// The WSM loader opens this exact name in cache/ before considering the raw rootfs.
const MAIN: &str = "dyld_shared_cache_arm64e";

pub fn matches(dir: &Path) -> bool {
    dir.join("manifest.json").is_file() || dir.join("fsmeta.bin").is_file()
}

/// The caller supplies an empty staging directory and inspects it before publication.
pub fn install(ipsw: &Path, dir: &Path, board: Option<&str>) -> Result<()> {
    run_install(&InstallOptions {
        ipsw_path: ipsw.to_owned(),
        out_dir: dir.to_owned(),
        board: board.unwrap_or(wsm_fwprep::DEFAULT_BOARD).to_owned(),
        aea_key: None,
        fcs_key_pem: None,
        cryptex_dmg_override: None,
        rewrite_code: false,
        skip_system_os: false,
        phase2_cli: false,
    })
    .with_context(|| format!("preparing macOS from {}", ipsw.display()))?;
    Ok(())
}

fn check_digest(path: &Path, expected: &str) -> Result<()> {
    normal_file(path)?;
    let actual = sha256_file(path).with_context(|| path.display().to_string())?;
    ensure!(
        actual.eq_ignore_ascii_case(expected),
        "{} SHA-256 mismatch, expected {expected}, got {actual}",
        path.display()
    );
    Ok(())
}

fn cache_set(dir: &Path, summary: &ManifestCacheSummary) -> Result<Vec<Cache>> {
    normal_dir(dir)?;
    ensure!(
        summary.main_cache == MAIN,
        "manifest.json expected {MAIN} as main cache, got {:?}",
        summary.main_cache
    );
    let mut records = BTreeMap::new();
    for record in &summary.subcaches {
        ensure!(
            records.insert(record.filename.as_str(), record).is_none(),
            "duplicate cache {} in manifest.json",
            record.filename
        );
    }

    // Derive all paths from the actual main file and its checked suffixes.
    // Never use a path supplied by a manifest as a filesystem lookup.
    let main = dir.join(MAIN);
    let members = cache::members(&main)?;
    let mut caches = Vec::with_capacity(1 + members.len());
    for (path, uuid) in std::iter::once((main, summary.main_uuid.clone())).chain(members) {
        let name = path
            .file_name()
            .and_then(|s| s.to_str())
            .context("invalid cache filename")?;
        let record = records
            .remove(name)
            .with_context(|| format!("{name} missing from manifest.json"))?;
        let file = cache_file(&path)?;
        ensure!(
            file.uuid.eq_ignore_ascii_case(&uuid) && file.uuid.eq_ignore_ascii_case(&record.uuid),
            "{name} UUID mismatch, expected {uuid}, manifest {}, got {}",
            record.uuid,
            file.uuid
        );
        ensure!(
            file.size == record.size_bytes,
            "{name} size mismatch, expected {}, got {}",
            record.size_bytes,
            file.size
        );
        ensure!(
            file.sha256.eq_ignore_ascii_case(&record.sha256),
            "{name} SHA-256 mismatch, expected {}, got {}",
            record.sha256,
            file.sha256
        );
        caches.push(file);
    }
    if let Some(name) = records.keys().next() {
        anyhow::bail!("manifest.json lists {name}, which is not referenced by {MAIN}");
    }
    check_digest(&dir.join("cache_patches.bin"), &summary.patches_sha256)?;
    Ok(caches)
}

pub fn inspect(dir: &Path) -> Result<Firmware> {
    let dir = std::path::absolute(dir)?;
    let manifest_path = dir.join("manifest.json");
    normal_file(&manifest_path)?;
    let manifest = PrepManifest::read_from_file(&manifest_path)
        .with_context(|| manifest_path.display().to_string())?;
    ensure!(
        manifest.schema_version == 1,
        "unsupported manifest.json schema {}",
        manifest.schema_version
    );
    for (key, value) in [
        ("product_version", &manifest.product_version),
        ("product_build_version", &manifest.product_build_version),
        ("device_class", &manifest.device_class),
    ] {
        ensure!(
            !value.trim().is_empty() && !value.eq_ignore_ascii_case("unknown"),
            "missing {key} in manifest.json"
        );
    }
    let system = dir.join("rootfs");
    normal_dir(&system)?;
    normal_file(&system.join("usr/lib/dyld"))?;
    let cache = manifest
        .cache
        .with_context(|| format!("manifest.json has no cache summary for {MAIN}"))?;
    let caches = cache_set(&dir.join("cache"), &cache)?;

    // WSM's standalone verifier also checks its original Data/ tree. WSApple
    // selects an independent writable volume, so only firmware files belong here.
    let fs = manifest
        .fs
        .context("manifest.json has no fsmeta.bin summary")?;
    check_digest(&dir.join("fsmeta.bin"), &fs.fsmeta_sha256)?;
    if let Some(registry) = manifest.registry {
        check_digest(&dir.join("registry.bin"), &registry.registry_sha256)?;
    }
    if let Some(expected) = manifest.static_trust_cache_sha256 {
        let path = dir.join(trust_cache::FILENAME);
        normal_file(&path)?;
        let bytes = fs::read(&path).with_context(|| path.display().to_string())?;
        trust_cache::verify_payload(&bytes, &expected)
            .with_context(|| path.display().to_string())?;
    }
    Ok(Firmware {
        platform: Platform::Macos,
        phase2_cli: manifest.phase2_cli,
        version: manifest.product_version,
        build: manifest.product_build_version,
        device_class: Some(manifest.device_class),
        system,
        caches,
    })
}

#[cfg(test)]
mod tests;
#[cfg(test)]
pub(crate) use tests::fixture;
