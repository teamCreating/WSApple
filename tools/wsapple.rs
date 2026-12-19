use std::ffi::OsString;
use std::path::PathBuf;

use anyhow::Result;
use clap::{Parser, Subcommand};
use wsapple::{Workspace, prepare, session::Environment};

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
        /// Reopen or create a separate persistent user environment.
        #[arg(long, conflicts_with = "temporary")]
        isolated: Option<String>,
        /// Use a fresh volume and discard it when this host exits.
        #[arg(long)]
        temporary: bool,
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
        Action::Run {
            workspace,
            host,
            app,
            isolated,
            temporary,
            show_paths,
            guest,
        } => {
            let workspace = Workspace::open(&workspace)?;
            let environment = match isolated {
                Some(name) => Environment::Isolated(name),
                None if temporary => Environment::Temporary,
                None => Environment::Default,
            };
            let session = workspace.select(environment, app)?;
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
