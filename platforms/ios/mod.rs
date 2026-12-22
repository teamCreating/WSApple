//! Read iNT sysroots without rebasing or rewriting the original dyld caches.
use std::fs::File;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::{Context, bail, ensure};

use crate::{Cache, Firmware, Platform, Result, cache, cache_file, normal_file};

const SYSTEM_VERSION: &str = "System/Library/CoreServices/SystemVersion.plist";
const DYLD: &str = "usr/lib/dyld";
const TRAMPOLINES: &str = "usr/lib/libobjc-trampolines.dylib";
const CACHE_DIR: &str = "System/Library/Caches/com.apple.dyld";
const RESOURCE_LISTS: &[&str] = &[
    include_str!("../../iNT/tools/firmware/uikit.paths"),
    include_str!("../../iNT/tools/firmware/trust.paths"),
    include_str!("../../iNT/tools/firmware/boot.paths"),
    include_str!("../../iNT/tools/firmware/home.paths"),
];

// Match the search precedence in iNT/src/sysroot.hpp, including the ARM64 fallback.
const CACHE_DIRS: &[&str] = &[
    "System/Cryptexes/OS/System/Library/Caches/com.apple.dyld",
    "System/Cryptexes/OS/System/Library/dyld",
    "System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld",
    CACHE_DIR,
    "System/Library/dyld",
];

pub fn matches(dir: &Path) -> bool {
    dir.join(SYSTEM_VERSION).is_file() || dir.join(DYLD).is_file()
}

fn main_cache(dir: &Path) -> Result<PathBuf> {
    for directory in CACHE_DIRS {
        for arch in ["arm64e", "arm64"] {
            let candidate = dir
                .join(directory)
                .join(format!("dyld_shared_cache_{arch}"));
            if candidate
                .try_exists()
                .with_context(|| candidate.display().to_string())?
            {
                normal_file(&candidate)?;
                return Ok(candidate);
            }
        }
    }
    bail!(
        "missing dyld_shared_cache_arm64e or dyld_shared_cache_arm64 under {} (searched {})",
        dir.display(),
        CACHE_DIRS.join(", ")
    )
}

fn system_version(path: &Path) -> Result<(String, String)> {
    normal_file(path)?;
    let plist = plist::Value::from_file(path)?;
    let fields = plist.as_dictionary().context("expected a dictionary")?;
    let field = |name: &str| {
        fields
            .get(name)
            .and_then(plist::Value::as_string)
            .filter(|s| !s.trim().is_empty())
            .with_context(|| format!("missing or invalid {name}"))
    };
    let name = field("ProductName")?;
    ensure!(
        matches!(name, "iPhone OS" | "iOS" | "iPadOS"),
        "expected iOS, found {name}"
    );
    Ok((
        field("ProductVersion")?.into(),
        field("ProductBuildVersion")?.into(),
    ))
}

fn check_dyld(path: &Path) -> Result<()> {
    normal_file(path)?;
    let mut header = [0; 32];
    File::open(path)?.read_exact(&mut header)?;
    let word = |offset: usize| u32::from_le_bytes(header[offset..offset + 4].try_into().unwrap());
    // iNT loads a thin MH_DYLINKER. Complete load-command validation belongs to its loader.
    ensure!(
        word(0) == 0xfeed_facf && word(4) == 0x0100_000c && word(12) == 7,
        "expected a thin ARM64 MH_DYLINKER"
    );
    Ok(())
}

pub fn inspect(dir: &Path) -> Result<Firmware> {
    let system = std::path::absolute(dir)?;
    let plist = system.join(SYSTEM_VERSION);
    let (version, build) = system_version(&plist).with_context(|| plist.display().to_string())?;
    let dyld = system.join(DYLD);
    check_dyld(&dyld).with_context(|| dyld.display().to_string())?;

    let main = main_cache(&system)?;
    let mut caches: Vec<Cache> = vec![cache_file(&main)?];
    let members = cache::members(&main)?;
    let workers = std::thread::available_parallelism()
        .map_or(1, usize::from)
        .min(4)
        .min(members.len());
    // Keep results in manifest order even when a later hash finishes first.
    let next = std::sync::atomic::AtomicUsize::new(0);
    let slots: Vec<_> = members.iter().map(|_| std::sync::OnceLock::new()).collect();
    std::thread::scope(|pool| {
        let run = || loop {
            let i = next.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
            let Some((path, _)) = members.get(i) else {
                break;
            };
            let _ = slots[i].get_or_init(|| cache_file(path));
        };
        for _ in 1..workers {
            if std::thread::Builder::new().spawn_scoped(pool, run).is_err() {
                break;
            }
        }
        run();
    });
    for ((path, expected), slot) in members.into_iter().zip(slots) {
        let member = slot.into_inner().expect("all cache workers joined")?;
        ensure!(
            member.uuid == expected,
            "{} UUID mismatch, expected {} from {}, got {}",
            path.display(),
            expected,
            main.display(),
            member.uuid
        );
        caches.push(member);
    }
    Ok(Firmware {
        platform: Platform::Ios,
        phase2_cli: false,
        device_class: None,
        version,
        build,
        system,
        caches,
    })
}

/// Prepare one system tree for UIKit apps and for launchd and its workers.
/// The caller owns the staging directory and publishes it after inspection.
pub fn install(ipsw: &Path, dir: &Path, extractor: &Path, board: Option<&str>) -> Result<()> {
    normal_file(extractor).context("build the iOS extractor with iNT/tools/build-firmware.ps1")?;
    let extract = |flags: &[&str], output: &Path, paths: &[&str]| -> Result<()> {
        let mut cmd = Command::new(extractor);
        if let Some(device) = board {
            cmd.args(["-device", device]);
        }
        let result = cmd
            .args(flags)
            .arg("-out")
            .arg(output)
            .arg(ipsw)
            .args(paths)
            .output()
            .with_context(|| format!("running {}", extractor.display()))?;
        ensure!(
            result.status.success(),
            "{} failed preparing {} ({}), {}",
            extractor.display(),
            output.display(),
            result.status,
            String::from_utf8_lossy(&result.stderr).trim()
        );
        Ok(())
    };
    let mut resources: Vec<_> = RESOURCE_LISTS
        .iter()
        .flat_map(|list| list.lines())
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .collect();
    // The extractor rejects duplicate destinations shared by UIKit and Home.
    resources.sort_unstable();
    resources.dedup();
    extract(&["-paths"], dir, &resources)?;
    extract(&["-static-trust-cache"], &dir.join("StaticTrustCache"), &[])?;
    let cryptex = "Cryptex1,SystemOS";
    extract(
        &["-volume", cryptex],
        &dir.join(TRAMPOLINES),
        &[TRAMPOLINES],
    )?;
    extract(
        &["-volume", cryptex, "-cache-set"],
        &dir.join(CACHE_DIRS[0]),
        &[CACHE_DIR],
    )
}

#[cfg(test)]
mod tests;
