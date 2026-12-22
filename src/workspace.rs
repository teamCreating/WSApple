use std::fs::{self, File};
use std::io::Cursor;
use std::path::{Path, PathBuf, absolute};

use anyhow::{Context, Result, bail, ensure};
use serde::{Deserialize, Serialize};
use wsm_fwprep::ipsw::IpswArchive;

use crate::{Firmware, Platform, ios, macos, normal_dir, normal_file, session};

const RECORD: &str = "workspace.json";

#[derive(Debug, Serialize, Deserialize)]
pub struct Workspace {
    schema: u32,
    pub runtime: PathBuf,
    pub firmware: Firmware,
    pub environments: PathBuf,
    pub default_data: PathBuf,
}

#[derive(Deserialize)]
#[serde(rename_all = "PascalCase")]
struct BuildManifest {
    supported_product_types: Vec<String>,
    product_version: String,
    product_build_version: String,
}

impl BuildManifest {
    fn platform(&self) -> Result<Platform> {
        let mut selected = None;
        for product in &self.supported_product_types {
            let platform = if product.starts_with("Mac") || product.starts_with("iMac") {
                Platform::Macos
            } else if ["iPhone", "iPad", "iPod"]
                .iter()
                .any(|p| product.starts_with(p))
            {
                Platform::Ios
            } else {
                continue;
            };
            ensure!(
                selected.is_none_or(|p| p == platform),
                "ambiguous product families in BuildManifest.plist"
            );
            selected = Some(platform);
        }
        selected.context("no supported iOS or macOS products in BuildManifest.plist")
    }
}

fn inspect(dir: &Path) -> Result<Firmware> {
    normal_dir(dir)?;
    match (ios::matches(dir), macos::matches(dir)) {
        (true, false) => ios::inspect(dir),
        (false, true) => macos::inspect(dir),
        (true, true) => bail!("ambiguous system roots at {}", dir.display()),
        _ => bail!(
            "expected an iNT sysroot or WSM runtime at {}",
            dir.display()
        ),
    }
}

fn extract(
    source: &Path,
    dir: &Path,
    board: Option<&str>,
    extractor: Option<&Path>,
) -> Result<Firmware> {
    normal_file(source)?;
    let raw = IpswArchive::open(source)?.read_entry_bytes("BuildManifest.plist")?;
    let manifest: BuildManifest =
        plist::from_reader(Cursor::new(raw)).context("reading BuildManifest.plist")?;
    let platform = manifest.platform()?;
    match platform {
        Platform::Ios => {
            let default = Path::new(env!("CARGO_MANIFEST_DIR")).join("iNT/build/iuwp-firmware.exe");
            ios::install(
                source,
                dir,
                &absolute(extractor.unwrap_or(&default))?,
                board,
            )?;
        }
        Platform::Macos => {
            ensure!(extractor.is_none(), "--extractor applies only to iOS IPSWs");
            macos::install(source, dir, board)?;
        }
    }
    let firmware = inspect(dir)?;
    ensure!(
        firmware.platform == platform
            && firmware.version == manifest.product_version
            && firmware.build == manifest.product_build_version,
        "extracted system identity disagrees with BuildManifest.plist"
    );
    Ok(firmware)
}

// Reject links before descending. In particular, create_dir_all alone could
// write through a junction before its ancestors have been checked.
pub(crate) fn create_dir(path: &Path) -> Result<()> {
    if !path.try_exists()? {
        if let Some(parent) = path.parent() {
            create_dir(parent)?;
        }
        if let Err(e) = fs::create_dir(path)
            && e.kind() != std::io::ErrorKind::AlreadyExists
        {
            return Err(e).with_context(|| format!("creating {}", path.display()));
        }
    }
    normal_dir(path)
}

pub(crate) fn below(path: &Path, root: &Path) -> Result<bool> {
    // Compare existing directory identities, including case and DOS short names.
    let root = root
        .canonicalize()
        .with_context(|| root.display().to_string())?;
    for part in path.ancestors() {
        if part.try_exists()? && part.canonicalize()? == root {
            return Ok(true);
        }
    }
    Ok(false)
}

/// A prepared source is registered in place. For an IPSW, publish the extracted
/// firmware, manifest and first writable volume together on the same filesystem.
pub fn prepare(
    source: &Path,
    output: &Path,
    board: Option<&str>,
    extractor: Option<&Path>,
) -> Result<Workspace> {
    let source = absolute(source)?;
    let output = absolute(output)?;
    let parent = output
        .parent()
        .context("expected a new workspace directory")?;
    ensure!(
        !output.try_exists()?,
        "workspace already exists at {}",
        output.display()
    );
    ensure!(
        !below(parent, &source)?,
        "workspace must be outside the firmware directory"
    );
    create_dir(parent)?;
    let stage = tempfile::Builder::new()
        .prefix(".wsapple-")
        .tempdir_in(parent)?;
    let (runtime, firmware) = if source.is_dir() {
        ensure!(
            board.is_none() && extractor.is_none(),
            "extraction options require an IPSW"
        );
        let firmware = inspect(&source)?;
        (source, firmware)
    } else {
        let dir = stage.path().join("firmware");
        fs::create_dir(&dir)?;
        let mut fw = extract(&source, &dir, board, extractor)
            .with_context(|| format!("preparing {}", source.display()))?;
        let runtime = output.join("firmware");
        let published = |path: &Path| -> Result<PathBuf> {
            let rel = path.strip_prefix(&dir)?;
            Ok(if rel.as_os_str().is_empty() {
                runtime.clone()
            } else {
                runtime.join(rel)
            })
        };
        fw.system = published(&fw.system)?;
        for cache in &mut fw.caches {
            cache.path = published(&cache.path)?;
        }
        (runtime, fw)
    };

    let default = session::initialize_default(&firmware, &stage.path().join("environments"))?;
    let ws = Workspace {
        schema: 1,
        runtime,
        firmware,
        environments: output.join("environments"),
        default_data: output.join(default.strip_prefix(stage.path())?),
    };
    let record = stage.path().join(RECORD);
    serde_json::to_writer_pretty(File::create(record)?, &ws)?;
    fs::rename(stage.path(), &output)
        .with_context(|| format!("publishing {}", output.display()))?;
    Ok(ws)
}

impl Workspace {
    /// Re-discover the host's cache set before starting a child. This catches
    /// changed search precedence and replaced files as well as removed members.
    pub fn open(dir: &Path) -> Result<Self> {
        let ws = Self::read_record(dir)?;
        ws.verify_runtime()?;
        Ok(ws)
    }

    // Never expose a partially verified workspace to callers that can start guests.
    pub(crate) fn read_record(dir: &Path) -> Result<Self> {
        let dir = absolute(dir)?;
        let path = dir.join(RECORD);
        normal_file(&path)?;
        let ws: Self = serde_json::from_reader(std::io::BufReader::new(File::open(&path)?))
            .with_context(|| path.display().to_string())?;
        ensure!(
            ws.schema == 1 && ws.runtime.is_absolute(),
            "invalid {}",
            path.display()
        );
        ensure!(
            ws.environments.is_absolute(),
            "invalid environment path in {}",
            path.display()
        );
        normal_dir(&ws.environments)?;
        let local = dir.join("environments");
        normal_dir(&local)?;
        ensure!(
            ws.environments.canonicalize()? == local.canonicalize()?,
            "workspace location differs from {}",
            path.display()
        );
        ensure!(
            ws.default_data == ws.environments.join("default/Data"),
            "invalid default data location in {}",
            path.display()
        );
        normal_dir(&ws.default_data)?;
        ensure!(
            !below(&ws.environments, &ws.runtime)? && !below(&ws.runtime, &ws.environments)?,
            "environment overlaps system files"
        );
        Ok(ws)
    }

    fn verify_runtime(&self) -> Result<()> {
        let ws = self;
        let current = inspect(&ws.runtime)?;
        let saved = &ws.firmware;
        ensure!(
            saved.system == current.system
                && saved.platform == current.platform
                && saved.phase2_cli == current.phase2_cli
                && saved.version == current.version
                && saved.build == current.build
                && saved.device_class == current.device_class,
            "system identity changed in {}",
            ws.runtime.display()
        );
        for (index, expected) in saved.caches.iter().enumerate() {
            let actual = current
                .caches
                .get(index)
                .with_context(|| format!("missing cache {}", expected.path.display()))?;
            ensure!(
                actual.path == expected.path,
                "expected cache {}, found {}",
                expected.path.display(),
                actual.path.display()
            );
            ensure!(
                actual.uuid == expected.uuid,
                "{} UUID mismatch",
                expected.path.display()
            );
            ensure!(
                actual.size == expected.size,
                "{} size mismatch",
                expected.path.display()
            );
            ensure!(
                actual.sha256 == expected.sha256,
                "{} SHA-256 mismatch",
                expected.path.display()
            );
        }
        if let Some(extra) = current.caches.get(saved.caches.len()) {
            bail!("unexpected cache {}", extra.path.display());
        }
        Ok(())
    }
}

#[cfg(test)]
#[path = "workspace_tests.rs"]
mod tests;
