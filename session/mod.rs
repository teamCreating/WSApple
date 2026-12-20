//! The firmware is shared. Only the child process receives its writable mount.
use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf, absolute};
use std::process::{Command, ExitStatus};

use anyhow::{Context, Result, ensure};
use serde::Serialize;
use sha2::{Digest, Sha256};
use tempfile::{Builder, TempDir};

use crate::{Firmware, Platform, Workspace, normal_dir, normal_file, workspace::create_dir};

#[derive(Debug, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Environment {
    Default,
    Isolated(String),
    Temporary,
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
    pub fn select(&self, environment: Environment, app: Option<String>) -> Result<Session<'_>> {
        let ios_identifier = if self.firmware.platform == Platform::Ios {
            let identifier = app.as_deref().context("iOS requires --app <bundle-id>")?;
            ensure!(
                !identifier.is_empty()
                    && identifier
                        .bytes()
                        .all(|b| b.is_ascii_alphanumeric() || b == b'.' || b == b'-'),
                "invalid bundle identifier"
            );
            Some(identifier)
        } else {
            None
        };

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
        let home = ios_identifier.map(|id| ios_home(&data, id)).transpose()?;
        Ok(Session {
            environment,
            data,
            home,
            app,
            temporary,
            workspace: self,
        })
    }
}

impl Session<'_> {
    fn command(&self, host: &Path, program: &Path, args: &[OsString]) -> Result<Command> {
        let workspace = self.workspace;
        let host = absolute(host)?;
        normal_file(&host)?;
        let mut command = Command::new(host);
        // A caller might itself be a worker. Do not join its session or
        // inherit its service permissions when starting another environment.
        for name in [
            "WSM_SESSION",
            "WSM_SESSION_JOB",
            "WSM_DATA_DIR",
            "WSM_PHASE5",
            "WSM_GRAPHICS_PROBE",
            "IUWP_IPC_SERVICE",
            "IUWP_IPC_SERVICES",
            "IUWP_PRIVATE_APP_GROUP",
            "IUWP_KEEP_SERVICE",
        ] {
            command.env_remove(name);
        }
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
    pub fn run(mut self, host: &Path, program: &Path, args: &[OsString]) -> Result<ExitStatus> {
        let status = self
            .command(host, program, args)?
            .status()
            .with_context(|| format!("launching {}", host.display()));
        if let Some(lease) = self.temporary.take() {
            lease.close().context("cleaning up temporary environment")?;
        }
        status
    }
}
