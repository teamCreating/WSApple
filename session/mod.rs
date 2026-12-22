//! The firmware is shared. Only the child process receives its writable mount.
use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf, absolute};
use std::process::{Command, ExitStatus};

use anyhow::{Context, Result, ensure};
use clap::ValueEnum;
use serde::Serialize;
use sha2::{Digest, Sha256};
use tempfile::{Builder, TempDir};

use crate::{Firmware, Platform, Workspace, normal_dir, normal_file, workspace::create_dir};

#[cfg(windows)]
pub mod system;

#[derive(Debug, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Environment {
    Default,
    Isolated(String),
    Temporary,
}

/// Network policy for a newly launched standalone iOS window.
#[derive(Debug, Clone, Copy, Default, ValueEnum)]
pub enum WindowNetwork {
    /// Disable guest networking.
    #[default]
    Off,
    /// Allow connections to local loopback services only.
    Loopback,
    /// Allow outbound LAN and internet connections and host DNS resolution.
    Client,
}

#[derive(Debug, Serialize)]
pub struct Session<'a> {
    pub environment: Environment,
    pub data: PathBuf,
    pub app: Option<String>,
    pub home: Option<PathBuf>,
    #[serde(skip)]
    workspace: &'a Workspace,
    #[serde(skip)]
    temporary: Option<TempDir>,
}

fn key(name: &str) -> String {
    format!("{:x}", Sha256::digest(name.as_bytes()))
}

fn validate_bundle_id(identifier: &str) -> Result<()> {
    ensure!(
        !identifier.is_empty()
            && identifier
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b == b'.' || b == b'-'),
        "invalid bundle identifier"
    );
    Ok(())
}

// Publish a complete volume only once. Re-running WSM initialization on an
// existing volume would overwrite user preferences and launchd settings.
fn volume(fw: &Firmware, root: &Path) -> Result<PathBuf> {
    create_dir(root)?;
    let data = root.join("Data");
    if !data.try_exists()? {
        let stage = Builder::new().prefix(".init-").tempdir_in(root)?;
        if fw.platform == Platform::Macos {
            let board = fw
                .device_class
                .as_deref()
                .context("missing macOS device class")?;
            wsm_fwprep::data::init_data_volume(stage.path(), board)?;
        }
        if let Err(error) = fs::rename(stage.path(), &data)
            && !data.is_dir()
        {
            return Err(error).with_context(|| format!("publishing {}", data.display()));
        }
    }
    normal_dir(&data)?;
    Ok(data)
}

pub(crate) fn initialize_default(fw: &Firmware, environments: &Path) -> Result<PathBuf> {
    volume(fw, &environments.join("default"))
}

fn ios_home(data: &Path, identifier: &str) -> Result<PathBuf> {
    // Use the same bundle key and container layout as iNT/tools/ipa.py.
    let home = data.join(key(identifier)).join("data");
    for relative in include_str!("../iNT/tools/container.paths").lines() {
        create_dir(&home.join(relative))?;
    }
    Ok(home)
}

impl Workspace {
    /// Look up an existing application home without provisioning a volume.
    pub fn activation_home(dir: &Path, env: &Environment, app: &str) -> Result<Option<PathBuf>> {
        if matches!(env, Environment::Temporary) {
            return Ok(None);
        }
        let ws = Self::read_record(dir)?;
        ws.ios_installation(app)?;
        let data = match env {
            Environment::Default => ws.default_data,
            Environment::Isolated(name) => {
                ensure!(!name.trim().is_empty(), "empty environment name");
                ws.environments
                    .join("isolated")
                    .join(key(name))
                    .join("Data")
            }
            Environment::Temporary => return Ok(None),
        };
        let home = data.join(key(app)).join("data");
        if !home.try_exists()? {
            return Ok(None);
        }
        normal_dir(&home)?;
        Ok(Some(home))
    }

    /// Installed bundles are shared by all environments in one workspace.
    pub fn ios_installation(&self, identifier: &str) -> Result<PathBuf> {
        ensure!(
            self.firmware.platform == Platform::Ios,
            "window requires an iOS workspace"
        );
        validate_bundle_id(identifier)?;
        let installation = self.ios_library().join(key(identifier));
        normal_file(&installation.join("current.json"))?;
        Ok(installation)
    }

    fn ios_library(&self) -> PathBuf {
        self.environments.with_file_name("Apps")
    }

    pub fn select(&self, environment: Environment, app: Option<String>) -> Result<Session<'_>> {
        let id = if self.firmware.platform == Platform::Ios {
            let id = app.as_deref().context("iOS requires --app <bundle-id>")?;
            validate_bundle_id(id)?;
            Some(id)
        } else {
            None
        };
        let mut session = self.select_volume(environment)?;
        session.home = id.map(|id| ios_home(&session.data, id)).transpose()?;
        session.app = app;
        Ok(session)
    }

    fn select_volume(&self, environment: Environment) -> Result<Session<'_>> {
        let mut temporary = None;
        let root = match &environment {
            Environment::Default => self.environments.join("default"),
            Environment::Isolated(name) => {
                ensure!(!name.trim().is_empty(), "empty environment name");
                self.environments.join("isolated").join(key(name))
            }
            Environment::Temporary => {
                let base = self.environments.join("temporary");
                create_dir(&base)?;
                let lease = Builder::new().prefix("session-").tempdir_in(&base)?;
                let root = lease.path().to_owned();
                temporary = Some(lease);
                root
            }
        };
        let data = volume(&self.firmware, &root)?;
        Ok(Session {
            environment,
            data,
            home: None,
            app: None,
            temporary,
            workspace: self,
        })
    }
}

impl Session<'_> {
    fn child(&self, host: &Path) -> Command {
        let mut command = Command::new(host);
        // A caller might itself be a worker. Do not join its session or
        // inherit its service permissions when starting another environment.
        for name in [
            "WSM_SESSION",
            "WSM_SESSION_JOB",
            "WSM_DATA_DIR",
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
        ] {
            command.env_remove(name);
        }
        command
    }

    fn command(&self, host: &Path, program: &Path, args: &[OsString]) -> Result<Command> {
        let workspace = self.workspace;
        let host = absolute(host)?;
        normal_file(&host)?;
        let mut command = self.child(&host);
        match workspace.firmware.platform {
            Platform::Ios => {
                let program = absolute(program)?;
                normal_file(&program)?;
                command
                    .arg("--sysroot")
                    .arg(&workspace.firmware.system)
                    .arg("--bundle-id")
                    .arg(self.app.as_ref().context("missing bundle ID")?)
                    .arg("--home")
                    .arg(self.home.as_ref().context("missing iOS home")?)
                    .arg("--network")
                    .arg("off")
                    .arg(program);
            }
            Platform::Macos => {
                command
                    .env("WSM_DATA_DIR", &self.data)
                    .arg("run")
                    .arg("--runtime")
                    .arg(&workspace.runtime)
                    .arg("--")
                    .arg(program);
            }
        }
        command.args(args);
        Ok(command)
    }

    /// Keep the lease until the native host exits, including failure exits.
    pub fn run(self, host: &Path, program: &Path, args: &[OsString]) -> Result<ExitStatus> {
        let cmd = self.command(host, program, args)?;
        self.wait(cmd)
    }

    /// Use iNT's version lease, presenter selection and private runtime staging.
    /// The installed program is shared. The selected container owns the window.
    pub fn window_command(
        &self,
        python: &Path,
        host: Option<&Path>,
        display: Option<&str>,
        network: WindowNetwork,
        trace: bool,
    ) -> Result<Command> {
        let launcher = Path::new(env!("CARGO_MANIFEST_DIR")).join("iNT/tools/ipa.py");
        normal_file(&launcher)?;
        let mode = network
            .to_possible_value()
            .context("invalid window network mode")?;
        let mut cmd = self.child(python);
        cmd.args(["-B", "-E", "-s", "-X", "utf8"])
            .arg(launcher)
            .arg("--library")
            .arg(self.workspace.ios_library())
            .args([
                "run",
                "--window",
                "--reuse-window",
                "--auto-uikit",
                "--network",
                mode.get_name(),
            ])
            .arg("--sysroot")
            .arg(&self.workspace.firmware.system)
            .arg("--data-home")
            .arg(self.home.as_ref().context("missing iOS home")?);
        if let Some(host) = host {
            cmd.arg("--host").arg(host);
        }
        if let Some(display) = display {
            cmd.arg("--display").arg(display);
        }
        if trace {
            cmd.arg("--trace");
        }
        cmd.arg("--")
            .arg(self.app.as_ref().context("missing bundle ID")?);
        Ok(cmd)
    }

    pub fn wait(mut self, mut command: Command) -> Result<ExitStatus> {
        let status = command
            .status()
            .with_context(|| format!("launching {:?}", command.get_program()));
        if let Some(lease) = self.temporary.take() {
            lease.close().context("cleaning up temporary environment")?;
        }
        status
    }
}
