//! Mach IPC boundary. Only task-local names and descriptors cross the wire.
//! The same kernel serves standalone library users and sessiond workers.
mod display;
mod kernel;
mod message;
pub const MACH_PORT_TASK_SELF: u32 = 0x103;

/// Only guest paths cross the wire. Import never replays open-time side effects.
#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct FdSnapshot {
    pub path: String,
    pub flags: u32,
    pub offset: u64,
}

use crate::{session::Connection, shared::SharedMapping, vm::VmSpace};
pub(crate) use kernel::Access;
pub use kernel::Kernel;
use serde::{Deserialize, Serialize};
use std::sync::Arc;

type Kr<T> = Result<T, u32>;
const INVALID_NAME: u32 = 15;
const INVALID_RIGHT: u32 = 17;
const INVALID_VALUE: u32 = 18;
const SEND_INVALID_RIGHT: u32 = 0x1000000a;
const FILE_READER: u8 = 0x4d;
const SEND_INVALID_MEMORY: u32 = 0x1000000c;
const RCV_INVALID_DATA: u32 = 0x10004008;
const LIMIT: usize = 64 * 1024;
pub const BOOT_IMAGE_LIMIT: usize = 100 * 1024;
pub const BOOT_STATUS_LIMIT: usize = 256;
// Only mixed boot snapshots have a larger negotiated transport. The
// legacy status API and per-object send-watch capacity remain unchanged.
pub const BOOT_POLL_LIMIT: usize = 2048;
const BOOT_WATCH_DEPTH: u32 = 0x100;
const BOOT_SEND_WATCH: u32 = 0x103;

// Darwin packs Mach structs on 4-byte boundaries even for 64-bit tasks.
pub fn trailer_size(options: u32) -> u32 {
    match (options >> 24) & 15 {
        0 => 8,
        1 => 12, // sequence number
        2 => 20, // security token
        3 => 52, // audit token
        4 => 60, // port context
        _ => 68, // maximum (MAC policy and labels)
    }
}

pub const AUDIT_SESSION: u32 = 100001;

#[derive(Clone, Copy, Serialize, Deserialize)]
pub struct AuditInfo {
    pub auid: u32,
    pub mask: [u32; 2],
    pub terminal: [u32; 6],
    pub asid: u32,
    pub flags: u64,
}

impl Default for AuditInfo {
    fn default() -> Self {
        Self {
            auid: 0,
            mask: [0; 2],
            terminal: [0, 4, 0, 0, 0, 0],
            asid: AUDIT_SESSION,
            flags: 0,
        }
    }
}

#[derive(Serialize, Deserialize)]
pub enum AuditRequest {
    Join(u32),
    Current,
    Session(u32),
    Process(u32),
    SetFlags(u64),
    SetId(u32),
    Set(AuditInfo),
}

#[derive(Default, Clone, Copy, Serialize, Deserialize)]
pub struct Credentials {
    pub user: [u32; 3],
    pub group: [u32; 3],
    // Snapshot credentials accompany Mach messages even after sender exit.
    pub audit: AuditInfo,
}

impl Credentials {
    pub fn change(&mut self, syscall: u32, value: u32) -> Result<(), i32> {
        if value == u32::MAX {
            return Err(22);
        }
        let privileged = self.user[1] == 0;
        let ids = if matches!(syscall, 23 | 183) {
            &mut self.user
        } else {
            &mut self.group
        };
        if !privileged && !ids.contains(&value) {
            return Err(1);
        }
        if privileged && matches!(syscall, 23 | 181) {
            *ids = [value; 3];
        }
        ids[1] = value;
        Ok(())
    }
    pub fn token(self, pid: u32) -> [u32; 8] {
        [
            self.audit.auid,
            self.user[1],
            self.group[1],
            self.user[0],
            self.group[0],
            pid,
            self.audit.asid,
            1,
        ]
    }
}

pub fn audit_token(pid: u32) -> [u32; 8] {
    Credentials::default().token(pid)
}

pub fn trailer(options: u32, seqno: u32, pid: u32, context: u64) -> Vec<u8> {
    let size = trailer_size(options);
    let mut bytes = vec![0; size as usize];
    message::put(&mut bytes, 4, size);
    if size >= 12 {
        message::put(&mut bytes, 8, seqno);
    }
    if pid == 0 && size >= 20 {
        // XNU kernel security and audit tokens are {0,1} and all-zero.
        message::put(&mut bytes, 16, 1);
    } else if size >= 52 {
        for (i, value) in audit_token(pid).into_iter().enumerate() {
            message::put(&mut bytes, 20 + 4 * i, value);
        }
    }
    if size >= 60 {
        bytes[52..60].copy_from_slice(&context.to_le_bytes());
    }
    bytes
}

/// The parent transmits a single-use ticket to the child over its private
/// startup pipe. Neither worker is allowed to name a task to copy rights from.
pub type SpawnTicket = [u8; 16];

#[derive(Serialize, Deserialize, Default)]
pub struct PortActions {
    pub audit: Vec<u32>,
    pub special: Vec<(u32, u32)>,
    pub registered: Option<[u32; 3]>,
    // Other port actions also require a send right during copyin.
    pub validate: Vec<u32>,
}

// Polling is read-only. A receive, including descriptor copyout and the
// receive trailer, always goes through the normal Mach message path.
pub const MAX_POLL: usize = 1024;

#[derive(Clone, Copy, Serialize, Deserialize)]
pub enum Poll {
    Port(u32),
    Process(u32),
}

#[derive(Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum Readiness {
    Port(Kr<Option<(u32, u32)>>),
    Process(Option<u32>),
}

#[derive(Serialize, Deserialize)]
pub(crate) enum Request {
    AuditPort(u32),
    Audit(AuditRequest),
    Display(display::Display),
    Present(u32),
    PresentCursor(u32, Option<[i32; 4]>),
    LastCursorPresentation,
    LastPresentation,
    Credentials(Credentials),
    Pid,
    Init,
    Register([u32; 3]),
    Registered(u32),
    Special(u32),
    SetSpecial(u32, u32),
    StagePorts(Option<SpawnTicket>, PortActions),
    InheritPorts(SpawnTicket),
    CancelPorts,
    TaskName(u32),
    TaskPid(u32),
    DenyAttach,
    DebugAttach(u32),
    CreateIdentity,
    IdentityPid(u32),
    ResolveIdentity(u32),
    TaskAudit(u32),
    ProcessGeneration(u32),
    SetImage(String, u32, u32),
    Image(u32),
    Ready(u32),
    Peek(u32),
    Poll(Vec<Poll>),
    SelfPort(u32),
    IoPort,
    HidGlobals(u32, Option<bool>),
    HidSetMouseLocation(u32, i32, i32),
    HidMap(u32, bool),
    HidNotify(u32, u32, bool),
    ThreadPort(u64),
    RetireThread(u64),
    Stats,
    BootUuid,
    Clock,
    Allocate(u32),
    TimerCreate,
    TimerDestroy(u32),
    TimerArm(u32, u64, u64),
    TimerCancel(u32),
    Modify(u32, u32, i32),
    Deallocate(u32),
    Destroy(u32),
    Extract(u32, u32),
    Insert(u32, u32, u32),
    Member(u32, u32, i32),
    Type(u32),
    Refs(u32, u32),
    Status(u32),
    IsSemaphore(u32),
    MakeFileport(FdSnapshot, Option<usize>),
    OpenFileport(u32),
    MakeMemoryEntry(String, usize, u32, u64),
    OpenMemoryEntry(u32),
    MapInto(u32, u32, MapRange),
    Mapped(u64, Kr<u64>),
    ShmOpen(String, bool, bool),
    ShmUnlink(String),
    Limit(u32, u32),
    SetContext(u32, u64),
    Guard(u32, u64, bool),
    Unguard(u32, u64),
    GetContext(u32),
    BindService(u32, u32),
    CheckService(u32, u32),
    AssertGuard(u32, u64),
    Notify(u32, u32, u32, bool),
    NotifySendPossible(u32, u32, u32, bool),
    Backup(u32, u32, u32),
    NoSenders(u32, u32, u32, u32),
    CheckIn(String),
    ServiceGeneration(bool),
    BootExec(u32),
    BootAttach(u32),
    Publish(String, u32),
    Lookup(String),
    CreateSemaphore(i32, i32),
    DestroySemaphore(u32),
    Semaphore(i32, [u32; 4]),
    Send(Packet, Option<u32>, bool),
    Receive(u32, u32, Option<u32>, u32),
    FinishReceive(bool),
    HidOpen(u32, bool, bool),
    FsInterest,
    FsWatch(Vec<u8>, u32),
    FsFilter(u32, Vec<u32>),
    FsUnwatch(u32),
    FsRead(u32, u32),
    FsNotify(u32, u32, Vec<u8>),
    EnableDonation(u32),
    CaptureNextFrame,
    TerminationEpoch,
    PendingTermination,
    TerminateProcess(u32, u32),
    ExitStatus(u32),
    BootDropIds(u32, u32),
    BootServicePort(u32, u32, u32),
    BootPublishImage(u32, Vec<u8>),
    BootPeerImage(u32, u32),
    BootStatuses(Vec<u32>),
    BootPoll(Vec<u32>, Vec<u32>),
    BootEnableTaskNameBroker,
    BootForegroundTask(u32),
    BootEnableForegroundReceiver,
    BootValidForegroundReply(u32, BootAudit, u32, BootAudit),
    BootCancelExtractOnce(u32, u32),
    BootLaunchTask(u32, u32),
}
#[derive(Serialize, Deserialize, Default)]
pub(crate) struct Packet {
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    aux: Vec<u8>,
    bytes: Vec<u8>,
    mappings: Vec<String>,
    // Concatenated OOL port names in descriptor order. These need the same
    // namespace translation as inline rights, never a shared byte mapping.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    ports: Vec<u32>,
}

#[derive(Serialize, Deserialize, Copy, Clone)]
pub struct MapRange {
    pub size: u64,
    pub offset: u64,
    pub prot: u32,
    pub max: u32,
}

#[derive(Serialize, Deserialize, Debug, Default, PartialEq, Eq)]
pub struct Stats {
    pub tasks: usize,
    pub ports: usize,
    pub messages: usize,
    pub mappings: usize,
    pub waiters: usize,
}
#[derive(Serialize, Deserialize)]
pub(crate) enum Reply {
    Audit(Result<AuditInfo, i32>),
    TaskAudit([u32; 8]),
    Surface(display::View),
    Frame(Option<(display::View, u64, u32)>),
    Serial(u64),
    Value(Kr<u32>),
    Stats(Stats),
    LastPresentation(Option<crate::surface::Presentation>),
    LastCursorPresentation(Option<crate::surface::CursorPresentation>),
    BootUuid(String),
    Clock((u64, u64, u64)),
    TimerDeadline(u64),
    Context(u64),
    Image(String, u32, u32),
    Status([u32; 10]),
    Peek(Option<(u32, u32)>),
    Readiness(Vec<Readiness>),
    Message(Packet, Vec<u8>, u32, Option<BootAudit>),
    File(FdSnapshot, Option<usize>),
    MemoryEntry(String, usize, u32, u64),
    Install(u64, String, usize, MapRange),
    Mapped(Kr<u64>),
    Shm(usize),
    TooLarge(u32, Option<u32>),
    FsInterest(String),
    FsRecords(Vec<u8>),
    Extracted(u32, u8),
    TerminationEpoch(String),
    ExitStatus(Option<u32>),
    BootImage(Vec<u8>),
    BootStatuses(Vec<[u32; 2]>),
    BootForegroundTask(u32, BootAudit),
    BootAttach(u32, u32),
    BootLaunchTask(u32, BootAudit, Vec<u8>),
}

// Set by the boot supervisor when it creates a private task.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct BootAudit {
    pub pid: u32,
    pub uid: u32,
    pub gid: u32,
    pub version: u32,
}

enum Service {
    Disconnected,
    Private(crate::private::Pipe),
    Local(Arc<Kernel>, u64),
    Remote(Connection),
}
pub struct Client {
    service: Service,
    pid: u32,
    endpoint: Option<String>,
    fs_interest: Option<SharedMapping>,
    termination_epoch: Option<SharedMapping>,
    last_termination_epoch: u32,
    terminated: Option<u32>,
    last_sender: u32,
    last_boot_audit: Option<BootAudit>,
}
impl Drop for Client {
    fn drop(&mut self) {
        if let Service::Local(k, task) = &self.service {
            k.detach(*task)
        }
    }
}
impl Default for Client {
    fn default() -> Self {
        Self::local(Arc::new(Kernel::default()))
    }
}
impl Client {
    pub fn map_into(&mut self, task: u32, entry: u32, range: MapRange) -> Kr<u64> {
        match self.call(Request::MapInto(task, entry, range)) {
            Reply::Mapped(result) => result,
            Reply::Value(Err(e)) => Err(e),
            _ => Err(5),
        }
    }
    pub fn make_memory_entry(
        &mut self,
        mapping: &SharedMapping,
        prot: u32,
        data_offset: u64,
    ) -> Kr<u32> {
        self.value(Request::MakeMemoryEntry(
            mapping.name().to_owned(),
            mapping.len(),
            prot,
            data_offset,
        ))
    }

    pub fn open_memory_entry(&mut self, name: u32) -> Kr<(SharedMapping, u32, u64)> {
        match self.call(Request::OpenMemoryEntry(name)) {
            Reply::MemoryEntry(name, len, prot, data_offset) => {
                let mapping = SharedMapping::open(&name, len).map_err(|_| INVALID_RIGHT)?;
                Ok((mapping, prot, data_offset))
            }
            Reply::Value(Err(e)) => Err(e),
            _ => Err(5),
        }
    }

    pub fn make_fileport(&mut self, info: FdSnapshot, file: Option<&std::fs::File>) -> Kr<u32> {
        use std::os::windows::io::AsRawHandle;
        self.value(Request::MakeFileport(
            info,
            file.map(|f| f.as_raw_handle() as usize),
        ))
    }

    pub fn open_fileport(&mut self, name: u32) -> Kr<(FdSnapshot, Option<std::fs::File>)> {
        use std::os::windows::io::FromRawHandle;
        match self.call(Request::OpenFileport(name)) {
            // The authenticated server duplicates the handle into this worker
            // before replying. It is now exclusively owned by the File.
            Reply::File(info, raw) => Ok((
                info,
                raw.map(|h| unsafe { std::fs::File::from_raw_handle(h as _) }),
            )),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(5),
        }
    }

    pub fn shm_open(
        &mut self,
        name: String,
        create: bool,
        exclusive: bool,
    ) -> Result<std::fs::File, i32> {
        use std::os::windows::io::FromRawHandle;
        match self.call(Request::ShmOpen(name, create, exclusive)) {
            // Owned duplicate created in this worker by the session server.
            Reply::Shm(h) => Ok(unsafe { std::fs::File::from_raw_handle(h as _) }),
            Reply::Value(Err(e)) => Err(e as i32),
            _ => Err(5),
        }
    }

    pub fn shm_unlink(&mut self, name: String) -> Result<(), i32> {
        self.value(Request::ShmUnlink(name))
            .map(|_| ())
            .map_err(|e| e as i32)
    }

    pub fn private(mut pipe: crate::private::Pipe) -> Option<Self> {
        let Reply::Value(Ok(pid)) = pipe.call(Request::Pid).ok()? else {
            return None;
        };
        Some(Self {
            service: Service::Private(pipe),
            pid,
            endpoint: None,
            fs_interest: None,
            termination_epoch: None,
            last_termination_epoch: 0,
            terminated: None,
            last_sender: 0,
            last_boot_audit: None,
        })
    }
    pub fn private_attach(mut pipe: crate::private::Pipe, name: u32) -> Option<(Self, u32)> {
        let Reply::BootAttach(pid, kind) = pipe.call(Request::BootAttach(name)).ok()? else {
            return None;
        };
        Some((
            Self {
                service: Service::Private(pipe),
                pid,
                endpoint: None,
                fs_interest: None,
                termination_epoch: None,
                last_termination_epoch: 0,
                terminated: None,
                last_sender: 0,
                last_boot_audit: None,
            },
            kind,
        ))
    }
    pub fn local(k: Arc<Kernel>) -> Self {
        let task = k.attach();
        Self {
            service: Service::Local(k, task),
            pid: task as u32,
            endpoint: None,
            fs_interest: None,
            termination_epoch: None,
            last_termination_epoch: 0,
            terminated: None,
            last_sender: 0,
            last_boot_audit: None,
        }
    }
    pub fn local_task(&self) -> Option<(Arc<Kernel>, u64)> {
        match &self.service {
            Service::Local(kernel, task) => Some((kernel.clone(), *task)),
            _ => None,
        }
    }

    pub fn from_env() -> Result<Self, String> {
        match Connection::from_env()? {
            Some(c) => Self::connect(c),
            None => Ok(Self::default()),
        }
    }
    pub fn connect(mut c: Connection) -> Result<Self, String> {
        let Reply::Value(Ok(pid)) = c.call(Request::Pid)? else {
            return Err("missing session task identity".into());
        };
        Ok(Self {
            service: Service::Remote(c),
            pid,
            endpoint: None,
            fs_interest: None,
            termination_epoch: None,
            last_termination_epoch: 0,
            terminated: None,
            last_sender: 0,
            last_boot_audit: None,
        })
    }
    pub fn configure_child(&mut self, cmd: &mut std::process::Command) -> std::io::Result<()> {
        let endpoint = match &self.service {
            Service::Local(k, _) => {
                if self.endpoint.is_none() {
                    self.endpoint = Some(crate::session::listen_with(k)?);
                }
                self.endpoint.as_ref().unwrap()
            }
            Service::Remote(c) => &c.1,
            Service::Private(_) | Service::Disconnected => {
                return Err(std::io::Error::other("session cannot be inherited"));
            }
        };
        cmd.env("WSM_SESSION", endpoint);
        Ok(())
    }
    pub fn register_ports(&mut self, ports: [u32; 3]) -> u32 {
        self.code(Request::Register(ports))
    }
    pub fn registered_port(&mut self, index: u32) -> Kr<u32> {
        self.value(Request::Registered(index))
    }
    pub fn claim_init(&mut self) -> Kr<()> {
        self.pid = self.value(Request::Init)?;
        Ok(())
    }
    pub fn bootstrap(&mut self) -> Kr<u32> {
        self.special_port(4)
    }
    pub fn set_bootstrap(&mut self, name: u32) -> Kr<u32> {
        self.set_special_port(4, name)
    }
    pub fn special_port(&mut self, slot: u32) -> Kr<u32> {
        self.value(Request::Special(slot))
    }
    pub fn set_special_port(&mut self, slot: u32, name: u32) -> Kr<u32> {
        self.value(Request::SetSpecial(slot, name))
    }
    pub fn stage_ports(&mut self, ticket: Option<SpawnTicket>, actions: PortActions) -> Kr<u32> {
        self.value(Request::StagePorts(ticket, actions))
    }
    pub fn inherit_ports(&mut self, ticket: SpawnTicket) -> Kr<u32> {
        self.value(Request::InheritPorts(ticket))
    }
    pub fn cancel_ports(&mut self) {
        self.code(Request::CancelPorts);
    }
    pub fn set_image(&mut self, path: &str, parent: u32, group: u32) {
        self.code(Request::SetImage(path.into(), parent, group));
    }
    pub fn image(&mut self, pid: u32) -> Option<(String, u32, u32)> {
        match self.call(Request::Image(pid)) {
            Reply::Image(path, parent, group) => Some((path, parent, group)),
            _ => None,
        }
    }
    pub fn task_name(&mut self, pid: u32) -> Kr<u32> {
        self.value(Request::TaskName(pid))
    }
    pub fn task_pid(&mut self, port: u32) -> Kr<u32> {
        self.value(Request::TaskPid(port))
    }
    pub fn deny_attach(&mut self) -> Kr<u32> {
        self.value(Request::DenyAttach)
    }
    pub fn debug_attach(&mut self, pid: u32) -> Kr<u32> {
        self.value(Request::DebugAttach(pid))
    }
    pub fn create_identity(&mut self) -> Kr<u32> {
        self.value(Request::CreateIdentity)
    }
    pub fn identity_pid(&mut self, port: u32) -> Kr<u32> {
        self.value(Request::IdentityPid(port))
    }
    pub fn resolve_identity(&mut self, name: u32) -> Kr<u32> {
        self.value(Request::ResolveIdentity(name))
    }
    pub fn task_audit(&mut self, name: u32) -> Kr<[u32; 8]> {
        match self.call(Request::TaskAudit(name)) {
            Reply::TaskAudit(token) => Ok(token),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(INVALID_VALUE),
        }
    }
    /// Read the guest audit token without retaining a task-name right.
    pub fn process_audit_token(&mut self, pid: u32) -> Kr<[u32; 8]> {
        let name = self.task_name(pid)?;
        let result = self.task_audit(name);
        let _ = self.deallocate(name);
        result
    }
    pub fn process_alive(&mut self, pid: u32) -> bool {
        self.process_generation(pid).is_some()
    }
    pub fn process_generation(&mut self, pid: u32) -> Option<u32> {
        self.value(Request::ProcessGeneration(pid)).ok()
    }
    pub fn ready_port(&mut self, name: u32) -> Kr<u32> {
        self.value(Request::Ready(name))
    }
    pub fn poll(&mut self, queries: Vec<Poll>) -> Vec<Readiness> {
        let n = queries.len();
        match self.call(Request::Poll(queries)) {
            Reply::Readiness(results) if results.len() == n => results,
            // A dropped connection is not a port teardown. The caller can
            // use the ordinary one-at-a-time checks if no snapshot arrived.
            _ => Vec::new(),
        }
    }
    /// The receiving member and message size, excluding the receive trailer.
    /// Both describe the same queue head. The message remains available.
    pub fn peek_port(&mut self, name: u32) -> Kr<Option<(u32, u32)>> {
        match self.call(Request::Peek(name)) {
            Reply::Peek(head) => Ok(head),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(5),
        }
    }
    pub fn credentials(&mut self, ids: Credentials) -> Kr<()> {
        self.value(Request::Credentials(ids)).map(drop)
    }

    pub fn audit(&mut self, request: AuditRequest) -> Result<AuditInfo, i32> {
        match self.call(Request::Audit(request)) {
            Reply::Audit(result) => result,
            _ => Err(5),
        }
    }

    pub fn audit_port(&mut self, asid: u32) -> Result<u32, i32> {
        self.value(Request::AuditPort(asid)).map_err(|e| e as i32)
    }

    pub fn present(&mut self, id: u32) -> Kr<()> {
        self.value(Request::Present(id)).map(drop)
    }
    pub fn present_cursor(&mut self, id: u32, destination: Option<[i32; 4]>) -> Kr<()> {
        self.value(Request::PresentCursor(id, destination))
            .map(drop)
    }
    pub fn last_cursor_presentation(&mut self) -> Kr<Option<crate::surface::CursorPresentation>> {
        match self.call(Request::LastCursorPresentation) {
            Reply::LastCursorPresentation(cursor) => Ok(cursor),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(5),
        }
    }
    /// Session task that sent the last successful receive. Notifications
    /// generated by the kernel have no sending task.
    pub fn last_sender(&self) -> u32 {
        self.last_sender
    }
    pub fn last_boot_audit(&self) -> Option<BootAudit> {
        self.last_boot_audit
    }
    pub fn advance_boot_audit(&mut self, version: u32) -> u32 {
        if !matches!(self.service, Service::Private(_)) {
            return INVALID_RIGHT;
        }
        self.code(Request::BootExec(version))
    }
    pub fn drop_boot_ids(&mut self, uid: u32, gid: u32) -> u32 {
        if !matches!(self.service, Service::Private(_)) {
            return INVALID_RIGHT;
        }
        self.code(Request::BootDropIds(uid, gid))
    }
    pub fn boot_service_port(&mut self, action: u32, port: u32, listener: u32) -> u32 {
        match &self.service {
            Service::Local(kernel, task) => kernel
                .boot_service_port(*task, action, port, listener)
                .err()
                .unwrap_or(0),
            Service::Private(_) if matches!(action, 2 | 3) => {
                self.code(Request::BootServicePort(action, port, listener))
            }
            _ => INVALID_RIGHT,
        }
    }
    pub fn publish_boot_image(&mut self, version: u32, bytes: &[u8]) -> u32 {
        if !matches!(self.service, Service::Private(_))
            || !(1..=BOOT_IMAGE_LIMIT).contains(&bytes.len())
        {
            return INVALID_RIGHT;
        }
        self.code(Request::BootPublishImage(version, bytes.to_vec()))
    }
    pub fn peer_boot_image(&mut self, pid: u32, version: u32) -> Kr<Vec<u8>> {
        if !matches!(self.service, Service::Private(_)) {
            return Err(INVALID_RIGHT);
        }
        match self.call(Request::BootPeerImage(pid, version)) {
            Reply::BootImage(bytes) => Ok(bytes),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(INVALID_RIGHT),
        }
    }
    pub fn enable_task_name_broker(&mut self) -> u32 {
        if !matches!(self.service, Service::Private(_)) { return INVALID_RIGHT; }
        self.code(Request::BootEnableTaskNameBroker)
    }
    pub fn enable_foreground_receiver(&mut self) -> u32 {
        if !matches!(self.service, Service::Private(_)) { return INVALID_RIGHT; }
        self.code(Request::BootEnableForegroundReceiver)
    }
    pub fn valid_foreground_reply(&mut self, issuer: u32, broker: BootAudit, app: u32, target: BootAudit) -> u32 {
        if !matches!(self.service, Service::Private(_)) { return INVALID_RIGHT; }
        self.code(Request::BootValidForegroundReply(issuer, broker, app, target))
    }
    pub fn foreground_task(&mut self, pid: u32) -> Kr<(u32, BootAudit)> {
        if !matches!(self.service, Service::Private(_)) { return Err(INVALID_RIGHT); }
        match self.call(Request::BootForegroundTask(pid)) {
            Reply::BootForegroundTask(id, audit) if id != 0 && audit.pid == pid => Ok((id, audit)),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(INVALID_RIGHT),
        }
    }
    pub fn launch_task(&mut self, pid: u32, version: u32) -> Kr<(u32, BootAudit, Vec<u8>)> {
        if !matches!(self.service, Service::Private(_)) { return Err(INVALID_RIGHT); }
        match self.call(Request::BootLaunchTask(pid, version)) {
            Reply::BootLaunchTask(id, audit, data) if id != 0 && audit.pid == pid &&
                (version == 0 && data.is_empty() || version == audit.version &&
                    (1..=BOOT_IMAGE_LIMIT).contains(&data.len())) => Ok((id, audit, data)),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(INVALID_RIGHT),
        }
    }
    pub fn boot_poll(&mut self, names: &[u32], flags: &[u32]) -> Kr<Vec<[u32; 2]>> {
        if !(1..=BOOT_POLL_LIMIT).contains(&names.len()) || flags.len() != names.len() ||
            flags.iter().any(|&f| f > 3 && f != BOOT_SEND_WATCH && f != BOOT_WATCH_DEPTH) {
            return Err(INVALID_VALUE);
        }
        let result = match &mut self.service {
            Service::Local(kernel, task) => return kernel.boot_poll(*task, names, flags),
            Service::Private(pipe) => pipe.boot_poll(names, flags).ok(),
            _ => return Err(INVALID_RIGHT),
        };
        match self.finish_call(result) {
            Reply::BootStatuses(rows) if rows.len() == names.len() => Ok(rows),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(INVALID_RIGHT),
        }
    }
    pub fn boot_statuses(&mut self, ports: &[u32]) -> Kr<Vec<[u32; 2]>> {
        if !(1..=BOOT_STATUS_LIMIT).contains(&ports.len()) {
            return Err(INVALID_VALUE);
        }
        match &self.service {
            Service::Local(kernel, task) => kernel.boot_statuses(*task, ports),
            Service::Private(_) => match self.call(Request::BootStatuses(ports.to_vec())) {
                Reply::BootStatuses(rows) if rows.len() == ports.len() => Ok(rows),
                Reply::Value(Err(e)) => Err(e),
                _ => Err(INVALID_RIGHT),
            },
            _ => Err(INVALID_RIGHT),
        }
    }
    pub fn pid(&self) -> u32 {
        self.pid
    }
    pub fn self_port(&mut self, name: u32) -> Kr<u32> {
        self.value(Request::SelfPort(name))
    }
    pub fn io_port(&mut self) -> Kr<u32> {
        self.value(Request::IoPort)
    }
    pub fn thread_port(&mut self, id: u64) -> Kr<u32> {
        self.value(Request::ThreadPort(id))
    }
    pub fn retire_thread(&mut self, id: u64) {
        self.code(Request::RetireThread(id));
    }
    pub fn is_semaphore(&mut self, name: u32) -> bool {
        self.value(Request::IsSemaphore(name)) == Ok(1)
    }
    pub fn port_context(&mut self, name: u32) -> Kr<u64> {
        match self.call(Request::GetContext(name)) {
            Reply::Context(v) => Ok(v),
            Reply::Value(Err(kr)) => Err(kr),
            _ => Err(5),
        }
    }
    pub fn set_context(&mut self, name: u32, context: u64) -> u32 {
        self.code(Request::SetContext(name, context))
    }
    pub fn guard_port(&mut self, name: u32, guard: u64, strict: bool) -> u32 {
        self.code(Request::Guard(name, guard, strict))
    }
    pub fn unguard_port(&mut self, name: u32, guard: u64) -> u32 {
        self.code(Request::Unguard(name, guard))
    }
    pub fn bind_service(&mut self, connection: u32, service: u32) -> u32 {
        self.code(Request::BindService(connection, service))
    }

    pub fn check_service(&mut self, connection: u32, service: u32) -> Kr<u32> {
        self.value(Request::CheckService(connection, service))
    }
    pub fn assert_guard(&mut self, name: u32, guard: u64) -> u32 {
        self.code(Request::AssertGuard(name, guard))
    }
    pub fn enable_donation(&mut self, name: u32) -> u32 {
        self.code(Request::EnableDonation(name))
    }
    pub fn set_qlimit(&mut self, name: u32, limit: u32) -> u32 {
        self.code(Request::Limit(name, limit))
    }
    pub fn disconnected(&self) -> bool {
        matches!(self.service, Service::Disconnected)
    }
    fn call(&mut self, req: Request) -> Reply {
        let result = match &mut self.service {
            Service::Local(k, task) => return k.dispatch(*task, req),
            Service::Private(pipe) => pipe.call(req).ok(),
            Service::Remote(c) => c.call(req).ok(),
            Service::Disconnected => None,
        };
        self.finish_call(result)
    }
    fn finish_call(&mut self, result: Option<Reply>) -> Reply {
        result.unwrap_or_else(|| {
            // A moved right cannot be retried on another connection.
            self.service = Service::Disconnected;
            Reply::Value(Err(0x10000003))
        })
    }
    fn value(&mut self, req: Request) -> Kr<u32> {
        match self.call(req) {
            Reply::Value(v) => v,
            _ => Err(5),
        }
    }
    fn code(&mut self, req: Request) -> u32 {
        self.value(req).unwrap_or_else(|e| e)
    }
    pub fn clock(&mut self) -> Result<crate::commpage::HostClock, String> {
        match self.call(Request::Clock) {
            Reply::Clock((freq, start, boot)) => {
                Ok(crate::commpage::HostClock::from_epoch(freq, start, boot))
            }
            _ => Err("missing session clock".into()),
        }
    }
    pub fn boot_uuid(&mut self) -> Option<String> {
        match self.call(Request::BootUuid) {
            Reply::BootUuid(uuid) => Some(uuid),
            _ => None,
        }
    }
    /// Request one additional desktop snapshot in the session's opt-in
    /// capture directory. Multiple requests before the next swap coalesce.
    pub fn capture_next_frame(&mut self) -> Kr<()> {
        self.value(Request::CaptureNextFrame).map(|_| ())
    }
    /// The latest completed desktop submission, excluding cursor-only updates.
    pub fn last_presentation(&mut self) -> Kr<Option<crate::surface::Presentation>> {
        match self.call(Request::LastPresentation) {
            Reply::LastPresentation(frame) => Ok(frame),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(5),
        }
    }
    pub fn stats(&mut self) -> Kr<Stats> {
        match self.call(Request::Stats) {
            Reply::Stats(s) => Ok(s),
            _ => Err(5),
        }
    }
    pub fn allocate(&mut self, right: u32) -> Kr<u32> {
        self.value(Request::Allocate(right))
    }
    pub fn timer_create(&mut self) -> u32 {
        self.value(Request::TimerCreate).unwrap_or(0)
    }
    pub fn timer_destroy(&mut self, name: u32) -> u32 {
        self.code(Request::TimerDestroy(name))
    }
    pub fn timer_arm(&mut self, name: u32, deadline: u64, now: u64) -> u32 {
        self.code(Request::TimerArm(name, deadline, now))
    }
    pub fn timer_cancel(&mut self, name: u32) -> Kr<u64> {
        match self.call(Request::TimerCancel(name)) {
            Reply::TimerDeadline(deadline) => Ok(deadline),
            Reply::Value(Err(code)) => Err(code),
            _ => Err(5),
        }
    }
    pub fn modify(&mut self, name: u32, right: u32, delta: i32) -> u32 {
        self.code(Request::Modify(name, right, delta))
    }
    pub fn deallocate(&mut self, name: u32) -> u32 {
        self.code(Request::Deallocate(name))
    }
    pub fn destroy(&mut self, name: u32) -> u32 {
        self.code(Request::Destroy(name))
    }
    pub fn insert(&mut self, name: u32, source: u32, disposition: u32) -> u32 {
        self.code(Request::Insert(name, source, disposition))
    }
    pub fn extract(&mut self, name: u32, disposition: u32) -> Kr<(u32, u8)> {
        match self.call(Request::Extract(name, disposition)) {
            Reply::Extracted(port, kind) => Ok((port, kind)),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(5),
        }
    }
    pub fn boot_cancel_extract_once(&mut self, receiver: u32, alias: u32) -> u32 {
        match &self.service {
            Service::Local(kernel, task) => kernel.cancel_extract_once(*task, receiver, alias).err().unwrap_or(0),
            Service::Private(_) => self.code(Request::BootCancelExtractOnce(receiver, alias)),
            _ => INVALID_RIGHT,
        }
    }
    pub fn terminate_process(&mut self, pid: u32, signal: u32) -> Result<(), i32> {
        self.value(Request::TerminateProcess(pid, signal))
            .map(drop)
            .map_err(|e| e as i32)
    }
    pub fn exit_status(&mut self, pid: u32) -> Option<u32> {
        match self.call(Request::ExitStatus(pid)) {
            Reply::ExitStatus(status) => status,
            _ => None,
        }
    }
    pub fn pending_termination(&mut self) -> Option<u32> {
        use std::sync::atomic::{AtomicU32, Ordering};
        if self.terminated.is_some() {
            return self.terminated;
        }
        if self.termination_epoch.is_none()
            && let Reply::TerminationEpoch(name) = self.call(Request::TerminationEpoch)
        {
            self.termination_epoch = SharedMapping::open(&name, 4).ok();
        }
        let changed = match &self.termination_epoch {
            Some(mapping) => {
                // SAFETY: a page-aligned, four-byte section used only for atomic access.
                let epoch = unsafe { AtomicU32::from_ptr(mapping.page_ptr(0).cast()) }
                    .load(Ordering::Acquire);
                if epoch == self.last_termination_epoch {
                    false
                } else {
                    self.last_termination_epoch = epoch;
                    true
                }
            }
            None => false,
        };
        if changed
            && let Ok(sig) = self.value(Request::PendingTermination)
            && sig != 0
        {
            self.terminated = Some(sig);
        }
        self.terminated
    }
    pub fn member(&mut self, port: u32, set: u32, trap: i32) -> u32 {
        self.code(Request::Member(port, set, trap))
    }
    pub fn port_type(&mut self, name: u32) -> Kr<u32> {
        self.value(Request::Type(name))
    }
    pub fn refs(&mut self, name: u32, right: u32) -> Kr<u32> {
        self.value(Request::Refs(name, right))
    }
    pub fn status(&mut self, name: u32) -> Kr<[u32; 10]> {
        match self.call(Request::Status(name)) {
            Reply::Status(s) => Ok(s),
            Reply::Value(Err(e)) => Err(e),
            _ => Err(5),
        }
    }
    pub fn request_dead_name(&mut self, name: u32, notify: u32, disposition: u32) -> Kr<u32> {
        self.notify_dead_name(name, notify, disposition, true)
    }
    pub fn notify_no_senders(
        &mut self,
        name: u32,
        notify: u32,
        disposition: u32,
        sync: u32,
    ) -> Kr<u32> {
        self.value(Request::NoSenders(name, notify, disposition, sync))
    }
    pub fn notify_port_destroyed(
        &mut self,
        name: u32,
        notify: u32,
        disposition: u32,
        sync: u32,
    ) -> Kr<u32> {
        if sync != 0 {
            return Err(INVALID_VALUE);
        }
        self.value(Request::Backup(name, notify, disposition))
    }
    pub fn notify_send_possible(
        &mut self,
        name: u32,
        notify: u32,
        disposition: u32,
        immediate: bool,
    ) -> Kr<u32> {
        self.value(Request::NotifySendPossible(
            name,
            notify,
            disposition,
            immediate,
        ))
    }
    pub fn notify_dead_name(
        &mut self,
        name: u32,
        notify: u32,
        disposition: u32,
        immediate: bool,
    ) -> Kr<u32> {
        self.value(Request::Notify(name, notify, disposition, immediate))
    }
    /// Initial rendezvous for trusted workers before a guest bootstrap server exists.
    pub fn publish(&mut self, key: &str, port: u32) -> u32 {
        self.code(Request::Publish(key.into(), port))
    }
    pub fn service_generation(&mut self, require_live: bool) -> u32 {
        self.value(Request::ServiceGeneration(require_live))
            .unwrap_or(0)
    }
    pub fn check_in(&mut self, key: &str) -> Kr<u32> {
        self.value(Request::CheckIn(key.into()))
    }
    pub fn lookup(&mut self, key: &str) -> Kr<u32> {
        self.value(Request::Lookup(key.into()))
    }
    pub fn semaphore_create(&mut self, policy: i32, value: i32) -> Kr<u32> {
        self.value(Request::CreateSemaphore(policy, value))
    }
    pub fn semaphore_destroy(&mut self, name: u32) -> u32 {
        self.code(Request::DestroySemaphore(name))
    }
    pub fn semaphore(&mut self, trap: i32, args: &[u64]) -> u32 {
        self.code(Request::Semaphore(
            trap,
            std::array::from_fn(|i| args.get(i).copied().unwrap_or(0) as u32),
        ))
    }

    #[allow(clippy::too_many_arguments)]
    pub fn mach_msg(
        &mut self,
        vm: &mut VmSpace,
        send: u64,
        send_size: u32,
        recv: u64,
        recv_size: u32,
        recv_name: u32,
        options: u64,
        timeout_ms: u32,
    ) -> u32 {
        self.mach_msg_aux(
            vm,
            send,
            send_size,
            recv,
            recv_size,
            recv_name,
            options,
            timeout_ms,
            &mut Vec::new(),
        )
    }

    #[allow(clippy::too_many_arguments)]
    pub fn mach_msg_aux(
        &mut self,
        vm: &mut VmSpace,
        send: u64,
        send_size: u32,
        recv: u64,
        recv_size: u32,
        recv_name: u32,
        options: u64,
        timeout_ms: u32,
        aux: &mut Vec<u8>,
    ) -> u32 {
        self.last_sender = 0;
        self.last_boot_audit = None;
        if options & 3 == 0 {
            return 0x10000013;
        }
        if options & 1 != 0 {
            let timeout = (options & 0x10 != 0).then_some(timeout_ms);
            if let Err(e) = self.send(
                vm,
                send,
                send_size as usize,
                timeout,
                options & 0x80 != 0,
                std::mem::take(aux),
                None,
            ) {
                return e;
            }
        }
        if options & 2 != 0 {
            let start = std::time::Instant::now();
            loop {
                let timeout = (options & 0x100 != 0).then(|| timeout_ms.saturating_sub(start.elapsed().as_millis().min(u32::MAX as u128) as u32));
                match self.call(Request::Receive(
                    recv_name,
                    recv_size,
                    timeout,
                    options as u32,
                )) {
                    Reply::Install(ticket, name, len, range) => {
                        // The target worker owns its page tables. Service a pending
                        // VM request without consuming a guest message or repeating
                        // the send half of a combined send/receive.
                        let result = SharedMapping::open(&name, len)
                            .map_err(|_| INVALID_RIGHT)
                            .and_then(|mapping| {
                                let base = vm.find_free_range(range.size, 0, false).ok_or(3u32)?;
                                vm.map_shared_fixed(
                                    mapping.into(),
                                    base,
                                    range.size,
                                    range.offset,
                                    range.prot,
                                    range.max,
                                )
                                .map_err(|_| 4u32)
                            });
                        if self.code(Request::Mapped(ticket, result)) != 0 {
                            if let Ok(base) = result {
                                vm.unmap(base, range.size);
                            }
                            return RCV_INVALID_DATA;
                        }
                    }
                    Reply::Message(mut packet, trailer, sender, audit) => {
                        let vector = std::mem::take(&mut packet.aux);
                        let result = message::copy_out(vm, recv, packet, trailer);
                        let ack = self.code(Request::FinishReceive(result.is_ok()));
                        let status = result.err().unwrap_or(ack);
                        if status == 0 {
                            self.last_sender = sender;
                            if matches!(self.service, Service::Private(_) | Service::Local(_, _)) {
                                self.last_boot_audit = audit;
                            }
                            *aux = vector;
                        }
                        return status;
                    }
                    Reply::TooLarge(size, member) => {
                        if recv_size >= 8
                            && !recv
                                .checked_add(4)
                                .is_some_and(|p| vm.guest_write_bytes(p, &size.to_le_bytes()))
                        {
                            return RCV_INVALID_DATA;
                        }
                        if let Some(member) = member
                            && recv_size >= 16
                            && !recv
                                .checked_add(12)
                                .is_some_and(|p| vm.guest_write_bytes(p, &member.to_le_bytes()))
                        {
                            return RCV_INVALID_DATA;
                        }
                        return 0x10004004;
                    }
                    Reply::Value(Err(e)) => return e,
                    _ => return RCV_INVALID_DATA,
                }
            }
        }
        0
    }

    /// Send from a host-owned staging VM. Only its explicit reader descriptor
    /// may transport an existing section. Guest Mach calls never set this tag.
    pub fn send_staged(
        &mut self,
        vm: &mut VmSpace,
        addr: u64,
        size: u32,
        timeout: u32,
        aux: Vec<u8>,
        reader_tag: u8,
    ) -> Kr<()> {
        self.send_staged_mappings(vm, addr, size, timeout, aux, &[reader_tag])
    }

    /// The host bridge identifies live sections by its private descriptor
    /// tags. Untagged payloads and all guest-originated OOL data stay snapshots.
    pub fn send_staged_mappings(
        &mut self,
        vm: &mut VmSpace,
        addr: u64,
        size: u32,
        timeout: u32,
        aux: Vec<u8>,
        live_tags: &[u8],
    ) -> Kr<()> {
        self.last_sender = 0;
        self.last_boot_audit = None;
        self.send(vm, addr, size as usize, Some(timeout), false, aux, Some(live_tags))
    }

    fn send(
        &mut self,
        vm: &mut VmSpace,
        addr: u64,
        size: usize,
        timeout: Option<u32>,
        notify: bool,
        aux: Vec<u8>,
        live_tags: Option<&[u8]>,
    ) -> Kr<()> {
        if size < 24 {
            return Err(0x10000008);
        }
        if size > LIMIT {
            return Err(0x1000000e);
        }
        let mut packet = Packet {
            aux,
            bytes: vec![0; size],
            ..Default::default()
        };
        if !vm.guest_read_bytes(addr, &mut packet.bytes) {
            return Err(0x10000002);
        }
        let mut keep_alive = Vec::new();
        let mut unmap = Vec::new();
        for offset in message::descriptors(&packet.bytes)? {
            let d = &mut packet.bytes[offset..];
            if d[11] == 0 {
                continue;
            }
            let base = u64::from_le_bytes(d[..8].try_into().unwrap());
            let len = u32::from_le_bytes(d[12..16].try_into().unwrap()) as usize;
            if d[11] == 2 {
                let mut bytes = vec![0; len * 4];
                if len != 0 && !vm.guest_read_bytes(base, &mut bytes) {
                    return Err(SEND_INVALID_MEMORY);
                }
                packet
                    .ports
                    .extend(bytes.chunks_exact(4).map(|b| message::word(b, 0)));
                if len != 0 && d[8] != 0 {
                    unmap.push((base, bytes.len() as u64));
                }
            } else if len != 0 {
                let mapping = if d[10] == FILE_READER {
                    vm.read_only_file_mapping(base, len)
                        .filter(|m| m.is_file_source())
                        .ok_or(SEND_INVALID_MEMORY)?
                } else if d[10] != 0 && live_tags.is_some_and(|tags| tags.contains(&d[10])) {
                    if d[8] != 0 || d[9] != 1 || d[11] != 1 {
                        return Err(SEND_INVALID_MEMORY);
                    }
                    vm.shared_mapping(base, len).ok_or(SEND_INVALID_MEMORY)?
                } else {
                    // MACH_MSG_VIRTUAL_COPY is a snapshot, even when the
                    // original pages are backed by a shared memory entry.
                    let copy =
                        Arc::new(SharedMapping::create(len).map_err(|_| SEND_INVALID_MEMORY)?);
                    vm.export_shared(base, len, copy.clone(), false)
                        .map_err(|_| SEND_INVALID_MEMORY)?;
                    copy
                };
                packet.mappings.push(mapping.name().to_owned());
                keep_alive.push(mapping);
                if d[8] != 0 {
                    unmap.push((base, len as u64))
                }
            }
            d[..8].fill(0);
        }
        self.value(Request::Send(packet, timeout, notify))?;
        for (base, len) in unmap {
            vm.unmap(base, len)
        }
        Ok(())
    }
}

#[cfg(test)]
mod spawn_tests {
    use super::*;

    #[test]
    fn ordinary_dispatch_rejects_boot_roles() {
        let kernel = Arc::new(Kernel::default());
        let client = Client::local(kernel.clone());
        let (_, id) = client.local_task().unwrap();
        let audit = BootAudit { pid: 4, uid: 501, gid: 501, version: 4 };
        for request in [Request::BootEnableTaskNameBroker, Request::BootForegroundTask(4), Request::BootLaunchTask(4, 0),
            Request::BootEnableForegroundReceiver, Request::BootValidForegroundReply(3, audit, 4, audit)] {
            assert!(matches!(kernel.dispatch(id, request), Reply::Value(Err(INVALID_RIGHT))));
        }
    }

    #[test]
    fn audit_membership_follows_spawn_and_outlives_parent() {
        let kernel = Arc::new(Kernel::default());
        let mut parent = Client::local(kernel.clone());
        let mut child = Client::local(kernel.clone());
        let mut observer = Client::local(kernel);
        let info = parent
            .audit(AuditRequest::Set(AuditInfo {
                asid: 0,
                auid: 501,
                mask: [12, 34],
                ..Default::default()
            }))
            .unwrap();
        let ticket = [0x52; 16];
        parent
            .stage_ports(Some(ticket), PortActions::default())
            .unwrap();
        child.inherit_ports(ticket).unwrap();
        parent.audit(AuditRequest::SetFlags(0x10)).unwrap();
        drop(parent);
        let current = child.audit(AuditRequest::Current).unwrap();
        assert_eq!(
            (current.asid, current.auid, current.mask, current.flags),
            (info.asid, 501, [12, 34], 0x10)
        );
        let shared = observer.audit(AuditRequest::Session(info.asid)).unwrap();
        assert_eq!((shared.flags, shared.mask), (0x10, [0; 2]));
        drop(child);
        assert!(matches!(
            observer.audit(AuditRequest::Session(info.asid)),
            Err(22)
        ));
    }

    #[test]
    fn staged_rights_are_single_use_and_survive_parent_reregistration() {
        let kernel = Arc::new(Kernel::default());
        let mut init = Client::local(kernel.clone());
        init.claim_init().unwrap();
        let port = init.allocate(1).unwrap();
        assert_eq!(init.insert(port, port, 20), 0);
        assert_eq!(init.register_ports([port, 0, 0]), 0);
        init.set_bootstrap(port).unwrap();
        let mut child = Client::local(kernel.clone());
        let mut other = Client::local(kernel.clone());
        let ticket = [0x12; 16];
        init.stage_ports(Some(ticket), PortActions::default())
            .unwrap();
        init.set_bootstrap(0).unwrap();
        assert_eq!(init.register_ports([0; 3]), 0);
        assert!(other.inherit_ports([0; 16]).is_err());
        assert_eq!(child.inherit_ports(ticket), Ok(1));
        assert!(other.inherit_ports(ticket).is_err());
        assert_eq!(other.registered_port(0), Ok(0));
        let inherited = child.registered_port(0).unwrap();
        assert_ne!(inherited, 0);
        assert_eq!(child.bootstrap(), Ok(inherited));
        assert_eq!(child.refs(inherited, 0), Ok(2));
        assert_eq!(init.destroy(port), 0);
        assert_eq!(child.refs(inherited, 4), Ok(2));
        assert_eq!(child.registered_port(0), Ok(u32::MAX));
        init.stage_ports(Some(ticket), PortActions::default())
            .unwrap();
        init.cancel_ports();
        assert!(other.inherit_ports(ticket).is_err());
    }
}
