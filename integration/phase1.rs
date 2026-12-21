//! Multi-process acceptance test. Cargo builds this without libtest so the same
//! process image can also receive the actual native hosts' command lines.
mod fixtures;
mod mac_ipsw;

// Exercise GuestVfs with the shared VM, without building a CPU backend.
use wsapple_ipc::vm;

#[allow(dead_code, unused_imports)]
#[path = "../wsm/src"]
mod wsm {
    pub mod vfs;
}

use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::{Result, ensure};
use wsm::vfs::{GUEST_DEV_DATA, GUEST_DEV_ROOTFS, GuestVfs};

const CLI: &str = env!("CARGO_BIN_EXE_wsapple");
const APP: &str = "org.wsapple.probe";
const INHERITED: &[&str] = &[
    "WSM_SESSION",
    "WSM_SESSION_JOB",
    "WSM_PHASE5",
    "WSM_GRAPHICS_PROBE",
    "WSM_LAUNCHSERVICES_PROBE",
    "IUWP_BOOT_SESSION",
    "IUWP_BOOT_TRACE_DIR",
    "IUWP_BOOT_IPC_TRACE",
    "IUWP_SUPERVISED",
    "IUWP_IPC_SERVICE",
    "IUWP_IPC_SERVICES",
    "IUWP_PRIVATE_APP_GROUP",
    "IUWP_KEEP_SERVICE",
];

// Exercise the iNT extractor protocol without requiring a restore image or
// contacting Apple. The separate Foundation probe consumes an actual sysroot.
fn extractor(args: &[String]) -> Result<()> {
    assert_eq!(args[..2], ["-device", "testap"]);
    let index = args.iter().position(|arg| arg == "-out").unwrap();
    let out = Path::new(&args[index + 1]);
    let ipsw = Path::new(&args[index + 2]);
    assert!(out.is_absolute() && ipsw.is_absolute() && ipsw.is_file());
    if args[2] == "-paths" {
        let paths = &args[index + 3..];
        for required in [
            "System/Library/CoreServices/SystemVersion.plist",
            "System/Library/CoreServices/SpringBoard.app",
            "System/Library/Frameworks/Foundation.framework",
            "System/Library/xpc/launchd.plist.sig",
            "sbin/launchd",
            "usr/libexec/xpcproxy",
            "usr/sbin/notifyd",
        ] {
            assert_eq!(paths.iter().filter(|p| *p == required).count(), 1);
        }
        fixtures::ios_system(out)?;
    } else if args[2] == "-static-trust-cache" {
        assert!(out.ends_with("StaticTrustCache"));
        assert_eq!(args.len(), index + 3);
        fs::write(out, "static trust cache fixture")?;
    } else {
        assert_eq!(args[2..4], ["-volume", "Cryptex1,SystemOS"]);
        if args[4] == "-cache-set" {
            assert!(out.ends_with("System/Cryptexes/OS/System/Library/Caches/com.apple.dyld"));
            fixtures::cache(out, ".01")?;
        } else {
            assert!(out.ends_with("usr/lib/libobjc-trampolines.dylib"));
            fs::write(out, "trampoline fixture")?;
        }
    }
    Ok(())
}

fn ios_archive(root: &Path) -> Result<()> {
    let source = root.join("Mac.ipsw");
    let output = root.join("from-ipsw");
    for build in ["wrong", "21B74"] {
        let manifest = serde_json::json!({
            "SupportedProductTypes": ["iPhone14,7"],
            "ProductVersion": "17.1",
            "ProductBuildVersion": build,
        });
        let mut zip = zip::ZipWriter::new(fs::File::create(&source)?);
        zip.start_file(
            "BuildManifest.plist",
            zip::write::SimpleFileOptions::default(),
        )?;
        plist::to_writer_binary(&mut zip, &manifest)?;
        zip.finish()?;
        let result = cli(root)
            .args(["prepare", "--source"])
            .arg(&source)
            .arg("--out")
            .arg(&output)
            .args(["--board", "testap", "--extractor"])
            .arg(env::current_exe()?)
            .output()?;
        let error = String::from_utf8_lossy(&result.stderr);
        if build == "wrong" {
            assert!(
                !result.status.success() && error.contains("disagrees with BuildManifest"),
                "{error}"
            );
            assert!(!output.exists());
        } else {
            ensure!(result.status.success(), "{error}");
            let ws = wsapple::Workspace::open(&output)?;
            assert_eq!(ws.firmware.system, output.join("firmware"));
            assert!(ws.runtime.join("StaticTrustCache").is_file());
            assert!(
                ws.runtime
                    .join("usr/lib/libobjc-trampolines.dylib")
                    .is_file()
            );
            assert_eq!(ws.firmware.caches.len(), 2);
        }
    }
    Ok(())
}

// A test host for the same marker application on each platform. On macOS
// resolve the system and writable paths through WSM's real GuestVfs.
fn host(args: &[String]) -> Result<()> {
    for name in INHERITED {
        assert!(env::var_os(name).is_none(), "host inherited {name}");
    }
    let (path, operation) = if args[0] == "run" {
        assert_eq!(args[1], "--runtime");
        assert_eq!(args[3], "--");
        assert_eq!(args[4], "/bin/probe");
        let runtime = Path::new(&args[2]);
        let mut vfs = GuestVfs::open(runtime).unwrap();
        assert!(vfs.data_dir.is_absolute());
        assert_ne!(vfs.data_dir, runtime.join("Data"));
        let dyld = vfs.stat("/", "/usr/lib/dyld", true).unwrap();
        assert_eq!(dyld.dev, GUEST_DEV_ROOTFS);
        assert_eq!(dyld.host_path.unwrap(), runtime.join("rootfs/usr/lib/dyld"));
        assert!(vfs.data_overlay_host_path(&dyld.canonical_path).is_none());
        assert!(vfs.data_overlay_host_path("/usr/lib/new").is_none());
        let guest = "/Users/wsm/Documents/probe.txt";
        let marker = vfs.data_overlay_host_path(guest).unwrap();
        assert!(marker.starts_with(vfs.data_dir.as_path()));
        if marker.exists() {
            let stat = vfs.stat("/", guest, true).unwrap();
            assert_eq!(stat.dev, GUEST_DEV_DATA);
            assert_eq!(stat.host_path.unwrap(), marker);
        }
        (marker, &args[5..])
    } else {
        assert_eq!(args[0], "--sysroot");
        let sysroot = Path::new(&args[1]);
        assert!(sysroot.is_absolute() && sysroot.join("usr/lib/dyld").is_file());
        assert_eq!(args[2..5], ["--bundle-id", APP, "--home"]);
        let home = Path::new(&args[5]);
        assert!(home.is_absolute() && !home.starts_with(sysroot));
        assert!(home.join("Library/Preferences").is_dir());
        assert_eq!(args[6..8], ["--network", "off"]);
        assert_eq!(Path::new(&args[8]), env::current_exe()?);
        (home.join("Documents/probe.txt"), &args[9..])
    };
    match operation[0].as_str() {
        "write" => {
            assert!(!path.exists());
            fs::write(&path, &operation[1])?;
            assert_eq!(fs::read_to_string(&path)?, operation[1]);
        }
        "read" => assert_eq!(fs::read_to_string(&path)?, operation[1]),
        "empty" => assert!(!path.exists()),
        "fail" => {
            fs::write(&path, "discard")?;
            std::process::exit(37);
        }
        _ => panic!("unexpected guest arguments {operation:?}"),
    }
    println!("{}", path.display());
    Ok(())
}

fn cli(cwd: &Path) -> Command {
    let mut cmd = Command::new(CLI);
    cmd.current_dir(cwd);
    cmd
}

fn check(root: &Path, source: &Path, mac: bool) -> Result<()> {
    let dir = root.join("workspace");
    let other = root.join("another working directory");
    fs::create_dir(&other)?;
    let prepared = cli(root)
        .arg("prepare")
        .arg("--source")
        .arg(source)
        .args(["--out", "workspace"])
        .output()?;
    ensure!(
        prepared.status.success(),
        "{}",
        String::from_utf8_lossy(&prepared.stderr)
    );
    let saved: wsapple::Workspace = serde_json::from_slice(&prepared.stdout)?;
    let fw = &saved.firmware;
    assert!(!fw.phase2_cli);
    assert_eq!(fw.caches.len(), 2);
    let loader = fw.system.join("usr/lib/dyld");
    let original = fs::read(&loader)?;
    if mac {
        assert_eq!(original, b"fixture dyld");
        assert_eq!(fw.system, dir.join("firmware/rootfs"));
        wsm_fwprep::manifest::verify_prepared_dir(&saved.runtime)?;
    }
    let verified = cli(&other)
        .arg("verify")
        .arg("--workspace")
        .arg(&dir)
        .output()?;
    assert_eq!(verified.stdout, prepared.stdout);
    assert!(verified.status.success());

    let probe = env::current_exe()?;
    let launch = |cwd: &Path, flags: &[&str], op: &[&str]| {
        let mut cmd = cli(cwd);
        for name in INHERITED {
            cmd.env(name, "unrelated");
        }
        cmd.args(["run", "--workspace"])
            .arg(&dir)
            .arg("--host")
            .arg(&probe)
            .args(flags);
        if mac {
            cmd.env("WSM_DATA_DIR", root.join("wrong"))
                .args(["--", "/bin/probe"]);
        } else {
            cmd.args(["--app", APP, "--"]).arg(&probe);
        }
        cmd.args(op).output()
    };
    let cases: [(&[&str], &str); 3] = [
        (&[], "A"),
        (&["--isolated", "work 工作"], "B"),
        (&["--temporary"], "C"),
    ];
    let mut written = Vec::new();
    for (flags, value) in cases {
        let output = launch(root, flags, &["write", value])?;
        ensure!(
            output.status.success(),
            "{}",
            String::from_utf8_lossy(&output.stderr)
        );
        let path = PathBuf::from(String::from_utf8(output.stdout)?.trim());
        assert!(path.starts_with(&saved.environments));
        assert_eq!(path.exists(), value != "C");
        written.push(path);
    }
    assert_ne!(written[0], written[1]);
    for (index, (flags, value)) in cases.iter().enumerate() {
        let op: &[&str] = if index == 2 {
            &["empty"]
        } else {
            &["read", value]
        };
        let output = launch(&other, flags, op)?;
        ensure!(
            output.status.success(),
            "{}",
            String::from_utf8_lossy(&output.stderr)
        );
        let reopened = PathBuf::from(String::from_utf8(output.stdout)?.trim());
        assert_eq!(written[index] == reopened, index != 2);
    }
    assert_eq!(
        launch(&other, &["--temporary"], &["fail"])?.status.code(),
        Some(37)
    );
    assert!(
        fs::read_dir(saved.environments.join("temporary"))?
            .next()
            .is_none()
    );
    assert_eq!(fs::read(&loader)?, original);
    assert!(!root.join("wrong").exists());

    // Preserve length and UUID while changing content. Neither failure may
    // reach the host or even allocate a new application environment.
    let path = &fw.caches[1].path;
    let mut bytes = fs::read(path)?;
    *bytes.last_mut().unwrap() ^= 1;
    for mismatch in [true, false] {
        if mismatch {
            fs::write(path, &bytes)?;
        } else {
            fs::remove_file(path)?;
        }
        let output = launch(root, &["--isolated", "should not exist"], &["write", "D"])?;
        let error = String::from_utf8(output.stderr)?;
        assert!(!output.status.success() && output.stdout.is_empty());
        assert!(
            error.contains(path.file_name().unwrap().to_str().unwrap()),
            "{error}"
        );
        if mismatch {
            assert!(error.contains("SHA-256 mismatch"), "{error}");
        }
        assert_eq!(
            fs::read_dir(saved.environments.join("isolated"))?.count(),
            1
        );
    }
    println!(
        "{:?} {} ({}) cache {}. A/B persisted, C discarded, failed child cleaned up, bad caches rejected",
        fw.platform, fw.version, fw.build, fw.caches[0].uuid
    );
    Ok(())
}

fn main() -> Result<()> {
    let args: Vec<_> = env::args().skip(1).collect();
    if args.first().is_some_and(|s| s == "-device") {
        return extractor(&args);
    }
    if matches!(args.first().map(String::as_str), Some("run" | "--sysroot")) {
        return host(&args);
    }
    let temp = tempfile::tempdir()?;
    let ios = temp.path().join("iOS");
    let mac = temp.path().join("macOS");
    let sysroot = ios.join("system");
    fixtures::ios(&sysroot)?;
    ios_archive(&ios)?;
    check(&ios, &sysroot, false)?;
    fs::create_dir(&mac)?;
    // A misleading filename must not influence IPSW product selection.
    let ipsw = mac.join("iPhone.ipsw");
    mac_ipsw::write(&ipsw)?;
    check(&mac, &ipsw, true)
}
