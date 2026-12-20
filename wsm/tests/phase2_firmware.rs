//! Opt-in end-to-end checks against a locally prepared Apple runtime.
#![cfg(all(windows, target_arch = "x86_64"))]

use std::io::Read;
use std::path::Path;
use std::process::{Command, Stdio};
use std::thread;
use std::time::{Duration, Instant};
use wsm::loader::{CPU_SUBTYPE_ARM64E, parse_macho64};

fn run(runtime: &Path, args: &[&str]) -> String {
    let data = tempfile::tempdir().unwrap();
    let mut child = Command::new(env!("CARGO_BIN_EXE_wsm"))
        .env_remove("WSM_SESSION")
        .env_remove("WSM_SESSION_JOB")
        .env_remove("WSM_PHASE5")
        .env("WSM_DATA_DIR", data.path())
        .args(["run", "--runtime"])
        .arg(runtime)
        .args(args)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .spawn()
        .expect("launch wsm");
    // Drain the pipe while waiting. Inherit stderr so guest failures are visible.
    let mut stdout = child.stdout.take().unwrap();
    let reader = thread::spawn(move || {
        let mut output = String::new();
        stdout.read_to_string(&mut output).unwrap();
        output
    });
    let deadline = Instant::now() + Duration::from_secs(30);
    let status = loop {
        if let Some(status) = child.try_wait().unwrap() {
            break status;
        }
        if Instant::now() >= deadline {
            let _ = child.kill();
            let _ = child.wait();
            panic!("{args:?} timed out after 30s");
        }
        thread::sleep(Duration::from_millis(20));
    };
    let output = reader.join().unwrap();
    eprintln!("{args:?} {status} stdout={output:?}");
    assert!(
        status.success(),
        "{args:?} returned {status}, stdout={output:?}"
    );
    output
}

#[test]
#[ignore = "requires local wsm-fwprep output (WSM_RUNTIME_DIR or runtime-out)"]
fn official_arm64e_cli() {
    let dir = std::env::var_os("WSM_RUNTIME_DIR").unwrap_or_else(|| "runtime-out".into());
    let runtime = Path::new(&dir);
    assert!(
        runtime.join("manifest.json").is_file(),
        "missing prepared runtime at {runtime:?}"
    );
    // An executable that runs without dyld would not exercise this path.
    let root = runtime.join("rootfs");
    for path in ["usr/lib/dyld", "bin/echo", "bin/pwd", "bin/ls"] {
        let data = std::fs::read(root.join(path)).unwrap();
        let image = parse_macho64(&data).unwrap();
        eprintln!(
            "/{path} subtype={:#x} offset={:#x} dyld={:?}",
            image.cpusubtype, image.slice_offset, image.dylinker
        );
        assert_eq!(image.cpusubtype & 0x00ff_ffff, CPU_SUBTYPE_ARM64E, "{path}");
        if path == "usr/lib/dyld" {
            assert_eq!(image.filetype, 7); // MH_DYLINKER
        } else {
            assert_eq!(image.dylinker.as_deref(), Some("/usr/lib/dyld"), "{path}");
        }
    }
    assert_eq!(run(runtime, &["/bin/echo", "hello"]), "hello\n");
    assert_eq!(
        run(runtime, &["--cwd", "/System/Library", "/bin/pwd", "-P"]),
        "/System/Library\n"
    );

    let mut expected: Vec<_> = runtime
        .join("rootfs/bin")
        .read_dir()
        .unwrap()
        .map(|entry| entry.unwrap().file_name().into_string().unwrap())
        .filter(|name| !name.starts_with('.'))
        .collect();
    assert!(!expected.is_empty());
    let output = run(runtime, &["/bin/ls", "/bin"]);
    let mut actual: Vec<_> = output.lines().collect();
    expected.sort_unstable();
    actual.sort_unstable();
    assert_eq!(actual, expected);
}
