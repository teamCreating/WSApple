#[cfg(all(windows, target_arch = "x86_64"))]
fn main() -> std::io::Result<()> {
    if std::env::args_os().nth(1).as_deref() == Some(std::ffi::OsStr::new("--core")) {
        wsm::session::serve_with_boot_jobs(wsm::runtime::CORE)
    } else {
        wsm::session::serve()
    }
}

#[cfg(not(all(windows, target_arch = "x86_64")))]
fn main() {
    eprintln!("wsm-sessiond requires Windows x86_64");
    std::process::exit(1);
}
