use std::io::{Read, Seek};
use std::path::PathBuf;

use anyhow::{Context, Result};
use clap::{Args, Parser};
use wsapple::{
    Workspace,
    session::{Environment, WindowNetwork},
};

#[cfg(windows)]
fn activation_tick(enabled: bool) -> i64 {
    let mut tick = 0;
    if enabled {
        // The test harness and native host use the same system-wide clock.
        unsafe { windows_sys::Win32::System::Performance::QueryPerformanceCounter(&mut tick) };
    }
    tick
}

#[cfg(windows)]
fn default_activation_host() -> Option<PathBuf> {
    use windows_sys::Win32::System::{
        SystemInformation::{IMAGE_FILE_MACHINE_AMD64, IMAGE_FILE_MACHINE_ARM64},
        Threading::{GetCurrentProcess, IsWow64Process2},
    };
    // Match the IPA launcher's native machine lookup under Windows emulation.
    let (mut process, mut native) = (0, 0);
    if unsafe { IsWow64Process2(GetCurrentProcess(), &mut process, &mut native) } == 0 {
        return None;
    }
    let executable = match native {
        IMAGE_FILE_MACHINE_AMD64 => "iuwp.exe",
        IMAGE_FILE_MACHINE_ARM64 => "iuwp-arm64.exe",
        _ => return None,
    };
    Some(
        PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("iNT/build")
            .join(executable),
    )
}

#[derive(Args)]
pub struct Selection {
    /// Reopen or create a separate persistent user environment.
    #[arg(long, conflicts_with = "temporary")]
    isolated: Option<String>,
    /// Discard a fresh volume when this host exits.
    #[arg(long)]
    temporary: bool,
}

impl Selection {
    pub fn environment(self) -> Environment {
        match self.isolated {
            Some(name) => Environment::Isolated(name),
            None if self.temporary => Environment::Temporary,
            None => Environment::Default,
        }
    }
}

#[derive(Parser)]
pub struct Window {
    #[arg(long)]
    workspace: PathBuf,
    /// Bundle identifier installed in the workspace's Apps directory.
    #[arg(long)]
    app: String,
    #[command(flatten)]
    selection: Selection,
    /// Python interpreter for the iNT launcher.
    #[arg(long, default_value = "python")]
    python: PathBuf,
    /// Override the native iNT host.
    #[arg(long)]
    host: Option<PathBuf>,
    /// Guest canvas in points, optionally followed by @scale.
    #[arg(long)]
    display: Option<String>,
    /// Network access for a new process. Reopening a window keeps its original access.
    #[arg(long, value_enum, default_value = "off")]
    network: WindowNetwork,
    /// Write a separate host trace for each launch in this directory.
    #[arg(long)]
    trace_dir: Option<PathBuf>,
}

impl Window {
    pub fn execute(self, describe: bool, graphical: bool) -> Result<i32> {
        let environment = self.selection.environment();
        if describe {
            let ws = Workspace::open(&self.workspace)?;
            let installation = ws.ios_installation(&self.app)?;
            let home = match environment {
                Environment::Temporary => None,
                _ => ws.select(environment, Some(self.app))?.home,
            };
            println!(
                "{}",
                serde_json::json!({"installation": installation, "home": home})
            );
            return Ok(0);
        }
        let trace_enabled = self.trace_dir.is_some();
        #[cfg(windows)]
        let entry = activation_tick(trace_enabled);
        let mut errors = if let Some(path) = self.trace_dir {
            let trace = tempfile::Builder::new()
                .prefix("window-")
                .suffix(".log")
                .tempfile_in(&path)
                .with_context(|| path.display().to_string())?;
            let (file, name) = trace.keep()?;
            if !graphical {
                eprintln!("Host trace at {}", name.display());
            }
            Some(file)
        } else if graphical {
            Some(tempfile::tempfile()?)
        } else {
            None
        };
        #[cfg(windows)]
        let lookup = activation_tick(trace_enabled);
        #[cfg(windows)]
        if let Some(home) = Workspace::activation_home(&self.workspace, &environment, &self.app)? {
            use std::os::windows::process::CommandExt;
            use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;
            let resolved = activation_tick(trace_enabled);
            // Only the native presenter can confirm both home identity and ownership.
            // On any miss the regular verified launch still handles racing windows.
            if let Some(host) = self.host.clone().or_else(default_activation_host)
                && host.is_absolute()
                && host.is_file()
            {
                let mut activate = std::process::Command::new(host);
                activate
                    .creation_flags(CREATE_NO_WINDOW)
                    .arg("--activate-window")
                    .arg(home);
                if let Some(file) = &errors {
                    activate.stderr(file.try_clone()?);
                }
                let spawn = activation_tick(trace_enabled);
                if let Ok(mut child) = activate.spawn() {
                    let spawned = activation_tick(trace_enabled);
                    if child.wait().is_ok_and(|status| status.success()) {
                        if trace_enabled
                            && [entry, lookup, resolved, spawn, spawned]
                                .iter()
                                .all(|&tick| tick != 0)
                            && let Some(file) = &mut errors
                        {
                            use std::io::Write;
                            // Append after the child exits, outside the restore request path.
                            let _ = writeln!(
                                file,
                                "WSApple activation-qpc={entry},{lookup},{resolved},{spawn},{spawned}"
                            );
                        }
                        return Ok(0);
                    }
                }
            }
        }
        let ws = Workspace::open(&self.workspace)?;
        ws.ios_installation(&self.app)?;
        let session = ws.select(environment, Some(self.app.clone()))?;
        let mut cmd = session.window_command(
            &self.python,
            self.host.as_deref(),
            self.display.as_deref(),
            self.network,
            trace_enabled,
        )?;
        if let Some(file) = &errors {
            cmd.stderr(file.try_clone()?);
        }
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;
            cmd.creation_flags(CREATE_NO_WINDOW);
        }
        let code = session.wait(cmd)?.code().unwrap_or(1);
        if graphical
            && code != 0
            && let Some(file) = &mut errors
        {
            let mut details = Vec::new();
            let start = file.metadata()?.len().saturating_sub(4096);
            file.seek(std::io::SeekFrom::Start(start))?;
            file.read_to_end(&mut details)?;
            anyhow::bail!(
                "{} exited with code {code}.\n{}",
                self.app,
                String::from_utf8_lossy(&details)
            );
        }
        Ok(code)
    }
}
