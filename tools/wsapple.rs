use std::ffi::OsString;
use std::path::PathBuf;

use anyhow::Result;
use clap::{Parser, Subcommand};
use wsapple::{Workspace, prepare};

mod window;
use window::{Selection, Window};

#[derive(Parser)]
#[command(version, about = "Prepare and run iOS and macOS user environments")]
struct Cli {
    #[command(subcommand)]
    action: Action,
}

#[derive(Subcommand)]
enum Action {
    /// Register an iNT sysroot or WSM runtime, or extract a local IPSW.
    Prepare {
        #[arg(long)]
        source: PathBuf,
        /// New workspace, outside the source tree.
        #[arg(long)]
        out: PathBuf,
        /// Device class for an IPSW with multiple identities.
        #[arg(long)]
        board: Option<String>,
        /// Path to iuwp-firmware.exe for iOS IPSWs.
        #[arg(long)]
        extractor: Option<PathBuf>,
    },
    /// Validate the system and every cache against the saved inventory.
    Verify {
        #[arg(long)]
        workspace: PathBuf,
    },
    /// Boot one system and accept application requests over standard input.
    #[cfg(windows)]
    Session {
        #[arg(long)]
        workspace: PathBuf,
        #[command(flatten)]
        selection: Selection,
        #[command(flatten)]
        options: wsapple::session::system::Options,
    },
    /// Open or restore an installed iOS app in a Windows window.
    Window {
        #[command(flatten)]
        options: Window,
        /// Resolve installed paths and prepare a persistent home without launching.
        #[arg(long)]
        describe: bool,
    },
    /// Verify caches, select a data volume and run a guest through its native host.
    Run {
        #[arg(long)]
        workspace: PathBuf,
        /// Native iuwp or wsm executable.
        #[arg(long)]
        host: PathBuf,
        /// iOS bundle ID. macOS applications share a user volume.
        #[arg(long)]
        app: Option<String>,
        #[command(flatten)]
        selection: Selection,
        /// Print selected paths to stderr before starting the host.
        #[arg(long)]
        show_paths: bool,
        /// iOS host file path or macOS guest executable, followed by guest arguments.
        #[arg(last = true, required = true)]
        guest: Vec<OsString>,
    },
}

fn execute() -> Result<i32> {
    let workspace = match Cli::parse().action {
        Action::Prepare {
            source,
            out,
            board,
            extractor,
        } => prepare(&source, &out, board.as_deref(), extractor.as_deref())?,
        Action::Verify { workspace } => Workspace::open(&workspace)?,
        #[cfg(windows)]
        Action::Session {
            workspace,
            selection,
            options,
        } => {
            options.serve(&Workspace::open(&workspace)?, selection.environment())?;
            return Ok(0);
        }
        Action::Window { options, describe } => return options.execute(describe, false),
        Action::Run {
            workspace,
            host,
            app,
            selection,
            show_paths,
            guest,
        } => {
            let workspace = Workspace::open(&workspace)?;
            let session = workspace.select(selection.environment(), app)?;
            if show_paths {
                eprintln!("{}", serde_json::to_string(&session)?);
            }
            let status = session.run(&host, guest[0].as_ref(), &guest[1..])?;
            return Ok(status.code().unwrap_or(1));
        }
    };
    println!("{}", serde_json::to_string_pretty(&workspace)?);
    Ok(0)
}

fn main() {
    match execute() {
        Ok(code) => std::process::exit(code),
        Err(error) => {
            eprintln!("wsapple: {error:#}");
            std::process::exit(1);
        }
    }
}
