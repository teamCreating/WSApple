//! Opt-in Phase 1 guest checks. Use the same session API as `wsapple run` so
//! the static guest can be installed in a fresh temporary volume before launch.
use std::env;
use std::fs;
use std::path::{Path, PathBuf, absolute};

use anyhow::{Context, Result, ensure};
use wsapple::{Platform, Workspace, prepare, session::Environment};
use wsm_fwprep::cache::dsc::sha256_file;
use wsm_fwprep::manifest::verify_prepared_dir;

const APP: &str = "/private/tmp/mac_data";

fn input(name: &str) -> Result<PathBuf> {
    let path = env::var_os(name).with_context(|| format!("set {name}"))?;
    Ok(absolute(path)?)
}

#[test]
#[ignore = "requires WSAPPLE_MAC_RUNTIME, WSAPPLE_MAC_HOST and WSAPPLE_MAC_PROBE"]
fn macos_data_volumes() -> Result<()> {
    let runtime = input("WSAPPLE_MAC_RUNTIME")?;
    let host = input("WSAPPLE_MAC_HOST")?;
    let probe = input("WSAPPLE_MAC_PROBE")?;
    let root = tempfile::tempdir()?;
    let workspace = root.path().join("workspace");
    let other = root.path().join("another working directory");
    fs::create_dir(&other)?;
    let ws = prepare(&runtime, &workspace, None, None)?;
    ensure!(ws.firmware.platform == Platform::Macos);
    let report = verify_prepared_dir(&runtime)?;
    ensure!(report.verified_subcaches == ws.firmware.caches.len());
    let dyld = ws.firmware.system.join("usr/lib/dyld");
    let original = sha256_file(&dyld)?;
    let marker = format!(
        "/Users/wsm/Documents/{}.txt",
        root.path().file_name().unwrap().to_string_lossy()
    );
    let relative = marker.trim_start_matches('/');
    let legacy = runtime.join("Data").join(relative);
    ensure!(!legacy.try_exists()?);
    let run = |env, operation: &str, expected: &str| -> Result<PathBuf> {
        let verified = Workspace::open(&workspace)?;
        let session = verified.select(env, None)?;
        let data = session.data.clone();
        fs::copy(&probe, data.join(APP.trim_start_matches('/')))?;
        let args = [marker.as_str().into(), operation.into(), expected.into()];
        let status = session.run(&host, Path::new(APP), &args)?;
        ensure!(
            status.success(),
            "guest {operation} {expected:?} in {} returned {status}",
            data.display()
        );
        Ok(data)
    };
    let isolated = || Environment::Isolated("work".into());
    let default = run(Environment::Default, "write", "A")?;
    let work = run(isolated(), "write", "B")?;
    let temporary = run(Environment::Temporary, "write", "C")?;
    ensure!(default == ws.default_data && work.starts_with(ws.environments.join("isolated")));
    ensure!(fs::read(default.join(relative))? == b"A" && fs::read(work.join(relative))? == b"B");
    ensure!(!temporary.try_exists()?);

    // This integration test runs alone in its own process. Restore the original
    // directory before TempDir removes the workspace, including on a guest error.
    let cwd = env::current_dir()?;
    env::set_current_dir(other)?;
    let reopened = (|| -> Result<()> {
        ensure!(run(Environment::Default, "read", "A")? == default);
        ensure!(run(isolated(), "read", "B")? == work);
        let fresh = run(Environment::Temporary, "read", "")?;
        ensure!(fresh != temporary && !fresh.try_exists()?);
        Ok(())
    })();
    env::set_current_dir(cwd)?;
    reopened?;
    ensure!(
        fs::read_dir(ws.environments.join("temporary"))?
            .next()
            .is_none()
    );
    ensure!(!legacy.try_exists()? && sha256_file(&dyld)? == original);
    println!(
        "{}",
        serde_json::json!({
            "app": APP,
            "version": ws.firmware.version,
            "build": ws.firmware.build,
            "device_class": ws.firmware.device_class,
            "cache_count": ws.firmware.caches.len(),
            "main_uuid": ws.firmware.caches[0].uuid,
            "fsmeta_entries": report.verified_fsmeta_entries,
            "registry_nodes": report.verified_registry_nodes,
            "trust_cache_entries": report.verified_trust_cache_entries,
            "homes": {
                "default": default.strip_prefix(&workspace)?,
                "isolated": work.strip_prefix(&workspace)?,
                "temporary": temporary.strip_prefix(&workspace)?,
            },
            "written": ["A", "B", "C"],
            "reopened": ["A", "B", null],
            "dyld_sha256": original,
            "write_denied": true,
        })
    );
    Ok(())
}
