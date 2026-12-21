//! A coordinator owns one verified volume, one PID 1 and its app workers.
//! Only the trusted parent sees the startup pipes. Control replies contain
//! process identifiers, never the native session credentials.
mod catalog;
mod worker;

use super::{Environment, Platform, Session, Workspace, ios_home, normal_file};
use anyhow::{Context, Result, ensure};
use catalog::Catalog;
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::{BTreeMap, BTreeSet};
use std::fs::{self, File};
use std::io::{self, BufRead, Read, Write};
use std::path::{Path, PathBuf, absolute};
use std::process::{Command, Stdio};
use std::time::{Duration, Instant};
use worker::Worker;

const BOOT_LIMIT: Duration = Duration::from_secs(300);
const REQUEST_LIMIT_MS: u32 = 30_000;

#[derive(clap::Args)]
pub struct Options {
    /// Native iuwp or wsm executable.
    #[arg(long)]
    host: PathBuf,
    /// Trusted JSON application and service definitions.
    #[arg(long)]
    catalog: PathBuf,
    /// Empty output directory for boot traces and per-worker logs.
    #[arg(long)]
    trace_dir: Option<PathBuf>,
    /// iOS display geometry in points, optionally followed by @scale.
    #[arg(long)]
    display: Option<String>,
    /// Limit on simultaneous iOS system processes including launchd.
    #[arg(long, default_value_t = 42, value_parser = clap::value_parser!(u32).range(2..=2147483647))]
    process_limit: u32,
}

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "lowercase", deny_unknown_fields)]
enum Request {
    Status,
    Open {
        name: String,
    },
    Wait {
        name: String,
        timeout_ms: Option<u32>,
    },
    Shutdown,
}

type Endpoints = BTreeMap<String, String>;

#[derive(Deserialize)]
struct Grants {
    task: u32,
    services: Endpoints,
    clients: Endpoints,
}

enum Transport {
    Ios(Grants),
    Mac { daemon: Worker, endpoint: String },
}

struct System<'a> {
    apps: BTreeMap<String, Worker>,
    services: BTreeMap<String, Worker>,
    registered: BTreeSet<String>,
    init: Worker,
    transport: Transport,
    host: PathBuf,
    trace: PathBuf,
    trace_workers: bool,
    catalog: Catalog,
    // Drop the boot and app process trees before releasing the data lease.
    _lock: File,
    volume: Session<'a>,
}

fn check_endpoint(endpoint: &str) -> Result<()> {
    let (port, token) = endpoint
        .split_once(':')
        .context("invalid session endpoint")?;
    ensure!(
        port.parse::<u16>().is_ok_and(|p| p != 0)
            && token.len() == 32
            && token.bytes().all(|b| b.is_ascii_hexdigit()),
        "invalid session endpoint"
    );
    Ok(())
}

impl Options {
    pub fn serve(self, ws: &Workspace, env: Environment) -> Result<()> {
        let mut bytes = Vec::new();
        let limit = 1 << 20;
        File::open(&self.catalog)?
            .take(limit + 1)
            .read_to_end(&mut bytes)?;
        ensure!(bytes.len() as u64 <= limit, "catalog exceeds 1 MiB");
        let catalog: Catalog = serde_json::from_slice(&bytes)?;
        catalog.validate(ws.firmware.platform)?;
        let temporary;
        let trace = if let Some(path) = &self.trace_dir {
            let path = absolute(path)?;
            ensure!(
                !crate::workspace::below(&path, &ws.runtime)?
                    && !crate::workspace::below(&path, &ws.environments)?,
                "trace directory must be outside firmware and data volumes"
            );
            crate::workspace::create_dir(&path)?;
            ensure!(
                fs::read_dir(&path)?.next().is_none(),
                "trace directory must be empty"
            );
            path
        } else {
            temporary = tempfile::tempdir()?;
            temporary.path().to_owned()
        };
        let mut system = self.boot(ws.select_volume(env)?, catalog, trace)?;
        let mut out = io::stdout().lock();
        let mut reply = |event: Value| -> Result<()> {
            writeln!(out, "{event}")?;
            Ok(out.flush()?)
        };
        reply(system.status("boot")?)?;
        for line in io::stdin().lock().lines() {
            let line = line?;
            let request = serde_json::from_str::<Request>(&line);
            system.live()?;
            let result = match request {
                Ok(Request::Shutdown) => break,
                Ok(Request::Status) => system.status("status"),
                Ok(Request::Open { name }) => system.open(&name),
                Ok(Request::Wait { name, timeout_ms }) => system.wait(&name, timeout_ms),
                Err(error) => Err(error.into()),
            };
            reply(
                result
                    .unwrap_or_else(|error| json!({"event":"error","error":format!("{error:#}")})),
            )?;
        }
        Ok(())
    }

    fn boot<'a>(
        &self,
        volume: Session<'a>,
        catalog: Catalog,
        trace: PathBuf,
    ) -> Result<System<'a>> {
        let host = absolute(&self.host)?;
        normal_file(&host)?;
        let ws = volume.workspace;
        normal_file(&ws.firmware.system.join("sbin/launchd"))?;
        let path = volume.data.with_file_name("system.lock");
        let lock = File::options()
            .read(true)
            .write(true)
            .create(true)
            .truncate(false)
            .open(path)?;
        lock.try_lock()
            .context("cannot acquire exclusive system volume")?;
        let deadline = Instant::now() + BOOT_LIMIT;
        let mut cmd = volume.child(&host);
        cmd.stderr(File::create_new(trace.join("root.log"))?);
        let (init, transport) = match ws.firmware.platform {
            Platform::Ios => {
                normal_file(&host.with_file_name("iuwp_phase3.dll"))?;
                let system = volume.data.join("System");
                crate::workspace::create_dir(&system)?;
                cmd.env("IUWP_BOOT_SESSION", "1")
                    .env("IUWP_SUPERVISED", "1")
                    .args(["--boot", "--sysroot"])
                    .arg(&ws.firmware.system)
                    .arg("--system-data")
                    .arg(system)
                    .arg("--process-limit")
                    .arg(self.process_limit.to_string())
                    .args(["--network", "off"])
                    .stdin(Stdio::piped())
                    .stdout(Stdio::piped());
                if self.trace_dir.is_some() {
                    cmd.env("IUWP_BOOT_TRACE_DIR", &trace).arg("--trace");
                }
                if let Some(display) = &self.display {
                    cmd.arg("--display").arg(display);
                }
                let mut init = Worker::start(&mut cmd)?;
                let pipe = init.output()?;
                let requests: BTreeMap<_, _> = catalog
                    .apps
                    .iter()
                    .map(|(name, app)| (name, &app.requires))
                    .collect();
                let grants = json!({"services":catalog.services.keys().collect::<Vec<_>>(), "clients":requests});
                let mut input = init.child.stdin.take().context("missing grant channel")?;
                std::thread::Builder::new().spawn(move || {
                    let _ = serde_json::to_writer(&mut input, &grants);
                })?;
                let line = init
                    .line(&pipe, deadline)
                    .context("waiting for iOS bootstrap")?;
                let grants: Grants =
                    serde_json::from_slice(&line).context("invalid iOS bootstrap reply")?;
                ensure!(
                    grants.task != 0
                        && grants.services.keys().eq(catalog.services.keys())
                        && grants.clients.keys().eq(catalog.apps.keys()),
                    "wrong iOS bootstrap grants"
                );
                for endpoint in grants.services.values().chain(grants.clients.values()) {
                    check_endpoint(endpoint)?;
                }
                (init, Transport::Ios(grants))
            }
            Platform::Macos => {
                let daemon = host.with_file_name("wsm-sessiond.exe");
                normal_file(&daemon)?;
                let mut daemon = Worker::start(
                    volume
                        .child(&daemon)
                        .arg("--core")
                        .stdin(Stdio::piped())
                        .stdout(Stdio::piped()),
                )?;
                let pipe = daemon.output()?;
                let endpoint = String::from_utf8(daemon.line(&pipe, deadline)?)?
                    .trim()
                    .to_string();
                check_endpoint(&endpoint)?;
                let mut init = Worker::start(
                    cmd.env("WSM_SESSION", &endpoint)
                        .env("WSM_DATA_DIR", &volume.data)
                        .args(["run", "--runtime"])
                        .arg(&ws.runtime)
                        .args(["--trace-exec", "/sbin/launchd"])
                        .stdin(Stdio::null())
                        .stdout(Stdio::null()),
                )?;
                let ready = init
                    .line(&pipe, deadline)
                    .context("waiting for core macOS services")?;
                ensure!(ready == b"READY\n", "invalid macOS bootstrap reply");
                (init, Transport::Mac { daemon, endpoint })
            }
        };
        Ok(System {
            apps: BTreeMap::new(),
            services: BTreeMap::new(),
            registered: BTreeSet::new(),
            init,
            transport,
            host,
            trace,
            trace_workers: self.trace_dir.is_some(),
            catalog,
            _lock: lock,
            volume,
        })
    }
}

impl System<'_> {
    fn live(&mut self) -> Result<()> {
        self.init.live().context("launchd stopped")?;
        if let Transport::Mac { daemon, .. } = &mut self.transport {
            daemon.live().context("session daemon stopped")?;
        }
        Ok(())
    }

    fn command(&self, name: &str, program: &Path, args: &[String]) -> Result<Command> {
        let mut cmd = self.volume.child(&self.host);
        cmd.stdin(Stdio::null());
        let ws = self.volume.workspace;
        match &self.transport {
            Transport::Ios(grants) => {
                let program = absolute(program)?;
                normal_file(&program)?;
                if let Some(endpoint) = grants.services.get(name) {
                    cmd.env("WSM_SESSION", endpoint)
                        .env("IUWP_IPC_SERVICE", name);
                } else if let Some(endpoint) = grants.clients.get(name) {
                    cmd.env("WSM_SESSION", endpoint).env(
                        "IUWP_IPC_SERVICES",
                        self.catalog.apps[name].requires.join(","),
                    );
                }
                cmd.env("IUWP_SUPERVISED", "1")
                    .arg("--sysroot")
                    .arg(&ws.firmware.system)
                    .arg("--home")
                    .arg(ios_home(&self.volume.data, name)?)
                    .args(["--bundle-id", name, "--network", "off"]);
                if self.trace_workers {
                    cmd.arg("--trace");
                }
                cmd.arg(program);
            }
            Transport::Mac { endpoint, .. } => {
                cmd.env("WSM_SESSION", endpoint)
                    .env("WSM_DATA_DIR", &self.volume.data)
                    .args(["run", "--runtime"])
                    .arg(&ws.runtime)
                    .arg("--")
                    .arg(program);
            }
        }
        cmd.args(args);
        Ok(cmd)
    }

    fn launchctl(&self, args: &[String]) -> Result<std::process::ExitStatus> {
        let mut cmd = self.command("", Path::new("/bin/launchctl"), args)?;
        let mut job = Worker::start(cmd.stdout(Stdio::null()).stderr(Stdio::null()))?;
        job.wait(Duration::from_millis(REQUEST_LIMIT_MS.into()))
    }

    fn register(&mut self, label: &str) -> Result<()> {
        // A guest may have unloaded a previously admitted job. Respect the
        // live system domain and never bootstrap an already registered job.
        let service = format!("system/{label}");
        let query = ["print".into(), service.clone()];
        let status = self.launchctl(&query)?;
        if !status.success() {
            self.registered.remove(label);
            ensure!(
                status.code() == Some(113),
                "querying {service} returned {status}"
            );
            let path = format!("/System/Library/LaunchDaemons/{label}.plist");
            normal_file(&self.volume.workspace.firmware.system.join(&path[1..]))?;
            let status = self.launchctl(&["bootstrap".into(), "system".into(), path])?;
            ensure!(status.success(), "registering {service} returned {status}");
            ensure!(
                self.launchctl(&query)?.success(),
                "{service} absent after bootstrap"
            );
        }
        self.registered.insert(label.to_owned());
        Ok(())
    }

    fn require(&mut self, name: &str) -> Result<()> {
        if let Some(worker) = self.services.get_mut(name)
            && worker.child.try_wait()?.is_none()
        {
            return Ok(());
        }
        self.services.remove(name);
        let service = &self.catalog.services[name];
        let limit = Duration::from_millis(service.timeout_ms.unwrap_or(REQUEST_LIMIT_MS).into());
        let mut cmd = self.command(name, &service.program, &service.args)?;
        let deadline = Instant::now() + limit;
        let mut worker = Worker::start(
            cmd.stdout(Stdio::piped())
                .stderr(File::create(self.trace.join(format!("{name}.err")))?),
        )?;
        let pipe = worker.output()?;
        let ready = worker.line(&pipe, deadline)?;
        ensure!(
            ready == b"READY\n" || ready == b"READY\r\n",
            "invalid service readiness message"
        );
        worker.live()?;
        self.services.insert(name.into(), worker);
        Ok(())
    }

    fn open(&mut self, name: &str) -> Result<Value> {
        let app = self.catalog.apps.get(name).context("unknown application")?;
        if let Some(worker) = self.apps.get_mut(name)
            && worker.child.try_wait()?.is_none()
        {
            return self.status_for_app(name);
        }
        for job in app.jobs.clone() {
            self.register(&job)?;
        }
        for dep in self.catalog.apps[name].requires.clone() {
            self.require(&dep)
                .with_context(|| format!("starting service {dep}"))?;
        }
        self.live()?;
        let app = &self.catalog.apps[name];
        for dep in &app.requires {
            self.services
                .get_mut(dep)
                .context("required service was not started")?
                .live()
                .with_context(|| format!("service {dep}"))?;
        }
        let mut cmd = self.command(name, &app.program, &app.args)?;
        cmd.stdout(File::create(self.trace.join(format!("{name}.out")))?)
            .stderr(File::create(self.trace.join(format!("{name}.err")))?);
        let worker = Worker::start(&mut cmd)?;
        self.apps.insert(name.into(), worker);
        self.status_for_app(name)
    }

    fn status_for_app(&mut self, name: &str) -> Result<Value> {
        let pid = self.apps[name].child.id();
        Ok(json!({"event":"opened", "name":name, "pid":pid, "services":self.service_pids()?}))
    }

    fn service_pids(&mut self) -> Result<BTreeMap<String, Option<u32>>> {
        let mut services: BTreeMap<_, _> = self
            .catalog
            .services
            .keys()
            .map(|s| (s.clone(), None))
            .collect();
        for (name, worker) in &mut self.services {
            if worker.child.try_wait()?.is_none() {
                services.insert(name.clone(), Some(worker.child.id()));
            }
        }
        Ok(services)
    }

    fn status(&mut self, event: &str) -> Result<Value> {
        self.live()?;
        let mut apps = BTreeMap::new();
        for (name, worker) in &mut self.apps {
            if worker.child.try_wait()?.is_none() {
                apps.insert(name.clone(), worker.child.id());
            }
        }
        Ok(
            json!({"event":event,"pid":self.init.child.id(),"data":self.volume.data,
                  "apps":apps,"services":self.service_pids()?,"jobs":self.registered}),
        )
    }

    fn wait(&mut self, name: &str, timeout: Option<u32>) -> Result<Value> {
        let worker = self
            .apps
            .get_mut(name)
            .context("application has not been opened")?;
        let status = worker.wait(Duration::from_millis(
            timeout.unwrap_or(REQUEST_LIMIT_MS).into(),
        ))?;
        self.apps.remove(name);
        Ok(json!({"event":"exit","name":name,"code":status.code()}))
    }
}
