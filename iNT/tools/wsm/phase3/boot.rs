// SPDX-License-Identifier: GPL-3.0-only
//! Capability handoff for a freshly created System Mode child.
use super::{Client, Task, staging};
use crate::ipc::{BOOT_IMAGE_LIMIT, BOOT_STATUS_LIMIT, BOOT_POLL_LIMIT, BootAudit, Kernel};
use crate::private::Pipe;
use std::os::windows::io::RawHandle;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};

/// # Safety
/// The supervisor transfers a PROCESS_DUP_HANDLE | SYNCHRONIZE reference to its
/// suspended child. Consume the reference even when binding is rejected.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_file_worker_v1(
    root: &mut Task, pid: u32, version: u32, process: RawHandle,
) -> u32 {
    use std::os::windows::io::{FromRawHandle, OwnedHandle};
    if process.is_null() { return 0; }
    let worker = unsafe { OwnedHandle::from_raw_handle(process) };
    let Some((kernel, parent)) = root.0.local_task() else { return 0 };
    u32::from(kernel.bind_boot_file_worker(parent, pid, version, worker).is_ok())
}

/// # Safety
/// The host exclusively borrows its task and retains ownership of the
/// validated unlinked read/write data file for the duration of the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_make_temp_v1(task: &mut Task, raw: RawHandle) -> u32 {
    use std::os::windows::io::FromRawHandle;
    if raw.is_null() { return 0; }
    let file = std::mem::ManuallyDrop::new(unsafe { std::fs::File::from_raw_handle(raw) });
    let info = crate::ipc::FdSnapshot { path: String::new(), flags: 2, offset: 0 };
    task.0.make_fileport(info, Some(&file)).unwrap_or(0)
}

/// The caller owns the returned file. Never reopen a path or seek the
/// duplicate, which shares its position with the original description.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_open_temp_v1(task: &mut Task, name: u32) -> RawHandle {
    use std::os::windows::io::IntoRawHandle;
    match task.0.open_fileport(name) {
        Ok((info, Some(file))) if info.path.is_empty() && info.flags == 2 && info.offset == 0 =>
            file.into_raw_handle(),
        _ => std::ptr::null_mut(),
    }
}

/// # Safety
/// The host borrows a validated read-only system data handle and len
/// readable bytes of its guest name for this call. No host paths.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_make_reader_v1(
    task: &mut Task, raw: RawHandle, path: *const u8, len: usize,
) -> u32 {
    unsafe { make_named(task, raw, path, len, 0) }
}

/// # Safety
/// Caller borrows an O_WRONLY guest scratch file and len bytes of guest path.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_make_writer_v1(
    task: &mut Task, raw: RawHandle, path: *const u8, len: usize,
) -> u32 {
    unsafe { make_named(task, raw, path, len, 1) }
}

fn valid_named(path: &str, flags: u32) -> bool {
    let root = match flags {
        0 => "/private/var/",
        1 => "/private/var/mobile/tmp/",
        _ => return false,
    };
    path.len() < 1024 && !path.contains('\0') && path.strip_prefix(root)
        .is_some_and(|tail| tail.split('/').all(|s| !matches!(s, "" | "." | "..")))
}

unsafe fn make_named(task: &mut Task, raw: RawHandle, path: *const u8, len: usize, flags: u32) -> u32 {
    use std::os::windows::io::FromRawHandle;
    if raw.is_null() || path.is_null() || !(1..1024).contains(&len) { return 0; }
    let Ok(path) = std::str::from_utf8(unsafe { std::slice::from_raw_parts(path, len) }) else { return 0; };
    if !valid_named(path, flags) { return 0; }
    let file = std::mem::ManuallyDrop::new(unsafe { std::fs::File::from_raw_handle(raw) });
    let info = crate::ipc::FdSnapshot { path: path.to_owned(), flags, offset: 0 };
    task.0.make_fileport(info, Some(&file)).unwrap_or(0)
}

/// # Safety
/// The host supplies a 1024-byte output buffer and takes ownership of
/// the returned handle. The recorded name is metadata only.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_open_reader_v1(
    task: &mut Task, name: u32, path: *mut u8,
) -> RawHandle {
    unsafe { open_named(task, name, path, 0) }
}

/// # Safety
/// Caller supplies a 1024-byte output buffer and owns the returned handle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_open_writer_v1(
    task: &mut Task, name: u32, path: *mut u8,
) -> RawHandle {
    unsafe { open_named(task, name, path, 1) }
}

unsafe fn open_named(task: &mut Task, name: u32, path: *mut u8, flags: u32) -> RawHandle {
    use std::os::windows::io::IntoRawHandle;
    let Ok((info, Some(file))) = task.0.open_fileport(name) else { return std::ptr::null_mut(); };
    if path.is_null() || info.flags != flags || info.offset != 0 || !valid_named(&info.path, flags) {
        return std::ptr::null_mut();
    }
    unsafe {
        std::ptr::copy_nonoverlapping(info.path.as_ptr(), path, info.path.len());
        *path.add(info.path.len()) = 0;
    }
    file.into_raw_handle()
}

pub struct ServiceLease {
    kernel: Arc<Kernel>,
    task: u64,
    revoked: Arc<AtomicBool>,
}

impl Drop for ServiceLease {
    fn drop(&mut self) {
        self.kernel.revoke_task(self.task);
        self.revoked.store(true, Ordering::Release);
    }
}

// A thread advertises itself only after Windows has finished thread startup.
// No task, audit identity, or handle is assigned until bootstrap_child succeeds.
// Each thread serves exactly one private pipe. Dropping the root disconnects
// pending registrations and all unused receivers.
use std::sync::mpsc::{self, Receiver, Sender};
type Job = Box<dyn FnOnce() + Send>;
pub(super) struct ServerReserve {
    #[cfg(test)]
    register: Sender<Sender<Job>>,
    ready: Receiver<Sender<Job>>,
    replenish: Sender<()>,
}

impl ServerReserve {
    fn new(count: usize) -> Self {
        let (register, ready) = mpsc::channel();
        let (replenish, requests) = mpsc::channel();
        // Creating a replacement thread can itself stall under boot load.
        // Keep both initial creation and refill off launchd's emulation thread.
        // Each consumed slot issues at most one request, bounding spare threads
        // (including those still starting) by the initial count.
        let slots = register.clone();
        let _ = std::thread::Builder::new().spawn(move || {
            for _ in 0..count {
                Self::refill(slots.clone());
            }
            while requests.recv().is_ok() {
                Self::refill(slots.clone());
            }
        });
        Self {
            #[cfg(test)]
            register,
            ready, replenish,
        }
    }

    fn refill(register: Sender<Sender<Job>>) {
        let _ = std::thread::Builder::new().spawn(move || {
            let (send, recv) = mpsc::channel();
            if register.send(send).is_ok() && let Ok(job) = recv.recv() {
                job();
            }
        });
    }

    fn dispatch(pool: Option<&mut Self>, work: impl FnOnce() + Send + 'static) -> bool {
        if let Some(pool) = pool && let Ok(thread) = pool.ready.try_recv() {
            let sent = thread.send(Box::new(work));
            let _ = pool.replenish.send(());
            return match sent {
                Ok(()) => true,
                Err(error) => std::thread::Builder::new().spawn(error.0).is_ok(),
            };
        }
        std::thread::Builder::new().spawn(work).is_ok()
    }
}

enum ChildRole {
    Ordinary,
    VerifiedProxy,
    Service(Arc<AtomicBool>),
}

fn serve_child(root: &mut Task, name: u32, second: u32, pipe: Pipe, audit: BootAudit,
               role: ChildRole) -> Option<(Arc<Kernel>, u64, u32, u32)> {
    let (kernel, parent) = root.0.local_task()?;
    let proxy = matches!(role, ChildRole::VerifiedProxy);
    let system = !matches!(role, ChildRole::Service(_));
    let (child, granted, extra) = kernel.bootstrap_child(parent, name, second, audit, proxy, system).ok()?;
    let server = kernel.clone();
    let serve = move || {
        // Match BootThreadPriority on PID 1's I/O-bound IPC server threads so
        // ABOVE_NORMAL worker entry threads cannot starve BootAttach/Mach RPCs.
        unsafe {
            use windows_sys::Win32::System::Threading::{
                GetCurrentThread, SetThreadPriority, THREAD_PRIORITY_ABOVE_NORMAL,
            };
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        }
        pipe.serve_task(&server, child, || {
            matches!(&role, ChildRole::Service(revoked) if revoked.load(Ordering::Acquire))
        });
    };
    if !ServerReserve::dispatch(root.2.as_mut(), serve) {
        kernel.detach(child);
        return None;
    }
    Some((kernel, child, granted, extra))
}

#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_root_v3(pid: u32, uid: u32, gid: u32, version: u32) -> *mut Task {
    phase3_boot_root_v4(pid, uid, gid, version, 0)
}

fn reserve_enabled(pid: u32, expanded: bool, setting: Option<&str>) -> bool {
    pid == 1 && setting.map_or(expanded, |s| s == "1")
}

#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_root_v4(
    pid: u32, uid: u32, gid: u32, version: u32, expanded: u32,
) -> *mut Task {
    let Ok(vm) = staging() else {
        return std::ptr::null_mut();
    };
    let kernel = Arc::new(Kernel::default());
    let client = Client::local(kernel.clone());
    if kernel.bind_boot_audit(client.pid().into(), BootAudit { pid, uid, gid, version }).is_err() {
        return std::ptr::null_mut();
    }
    if pid == 1 && std::env::var_os("IUWP_BOOT_SESSION").is_some() {
        // PID 1 owns the first task. Only the coordinator receives the
        // per-role application endpoints. System children keep private pipes.
        if let Err(err) = crate::session::admit_boot(&kernel, client.pid()) {
            eprintln!("boot session admission: {err}");
            return std::ptr::null_mut();
        }
    }
    let setting = std::env::var("IUWP_BOOT_IPC_RESERVE").ok();
    let reserve = reserve_enabled(pid, expanded == 1, setting.as_deref())
        .then(|| ServerReserve::new(8));
    Box::into_raw(Box::new(Task(client, vm, reserve)))
}

/// Optional auto-reset event for a newly created system task. The supervisor
/// owns the returned handle and grants only SYNCHRONIZE to the worker.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_wake_v1(root: &mut Task, pid: u32, version: u32) -> RawHandle {
    use std::os::windows::io::{FromRawHandle, IntoRawHandle, OwnedHandle};
    use std::ptr::{null, null_mut};
    use windows_sys::Win32::System::Threading::CreateEventW;
    let Some((kernel, parent)) = root.0.local_task() else { return null_mut() };
    let raw = unsafe { CreateEventW(null(), 0, 0, null()) };
    if raw.is_null() { return null_mut(); }
    let event = unsafe { OwnedHandle::from_raw_handle(raw) };
    let Ok(writer) = event.try_clone() else { return null_mut() };
    if kernel.boot_wake(parent, pid, version, writer).is_err() { return null_mut(); }
    event.into_raw_handle()
}

/// # Safety
/// Root is the exclusive task returned by phase3_boot_root_v3. Two distinct,
/// valid pipe handles are consumed even on failure.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_copy_send_v3(
    root: &mut Task,
    name: u32,
    input: RawHandle,
    output: RawHandle,
    pid: u32,
    uid: u32,
    gid: u32,
    version: u32,
) -> u32 {
    let pipe = unsafe { Pipe::from_handles(input, output) };
    serve_child(root, name, 0, pipe, BootAudit { pid, uid, gid, version }, ChildRole::Ordinary)
        .map_or(0, |(_, _, granted, _)| granted)
}

/// Copy the registered port and a distinct bootstrap send right to the same
/// authenticated task. Publish neither alias if either grant fails.
///
/// # Safety
/// Same handle ownership as phase3_boot_copy_send_v3. The supervisor
/// supplies writable storage for the secondary alias.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_copy_send_v4(
    root: &mut Task,
    name: u32,
    input: RawHandle,
    output: RawHandle,
    pid: u32,
    uid: u32,
    gid: u32,
    version: u32,
    second_name: u32,
    second_alias: &mut u32,
) -> u32 {
    let pipe = unsafe { Pipe::from_handles(input, output) };
    *second_alias = 0;
    if second_name == 0 || second_name == name {
        return 0;
    }
    let audit = BootAudit { pid, uid, gid, version };
    let Some((_, _, granted, extra)) = serve_child(root, name, second_name, pipe, audit, ChildRole::Ordinary) else {
        return 0;
    };
    *second_alias = extra;
    granted
}

/// Authorize the original xpcproxy image to drop to mobile or _logd, GID first.
/// As in v4, both send rights are granted atomically. A zero second name
/// requests a single right.
///
/// # Safety
/// Same handle and alias ownership as phase3_boot_copy_send_v4. The supervisor
/// must have verified the child image and its xpcproxy entitlement.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_copy_proxy_v1(
    root: &mut Task,
    name: u32,
    input: RawHandle,
    output: RawHandle,
    pid: u32,
    uid: u32,
    gid: u32,
    version: u32,
    second_name: u32,
    second_alias: &mut u32,
) -> u32 {
    let pipe = unsafe { Pipe::from_handles(input, output) };
    *second_alias = 0;
    if second_name == name {
        return 0;
    }
    let audit = BootAudit { pid, uid, gid, version };
    let Some((_, _, granted, extra)) = serve_child(root, name, second_name, pipe, audit, ChildRole::VerifiedProxy) else {
        return 0;
    };
    *second_alias = extra;
    granted
}

/// # Safety
/// Consumes both pipe handles like phase3_boot_copy_send_v3. Lease points to
/// writable storage in the supervisor and must stay there after the handoff.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_grant_service_v1(
    root: &mut Task,
    name: u32,
    input: RawHandle,
    output: RawHandle,
    pid: u32,
    uid: u32,
    gid: u32,
    version: u32,
    lease: &mut *mut ServiceLease,
) -> u32 {
    let pipe = unsafe { Pipe::from_handles(input, output) };
    *lease = std::ptr::null_mut();
    let revoked = Arc::new(AtomicBool::new(false));
    let Some((kernel, task, granted, _)) =
        serve_child(root, name, 0, pipe, BootAudit { pid, uid, gid, version }, ChildRole::Service(revoked.clone()))
    else {
        return 0;
    };
    *lease = Box::into_raw(Box::new(ServiceLease { kernel, task, revoked }));
    granted
}

/// # Safety
/// Consumes a live lease returned by phase3_boot_grant_service_v1 exactly once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_revoke_service_v1(lease: *mut ServiceLease) {
    drop(unsafe { Box::from_raw(lease) });
}

/// # Safety
/// Takes ownership of two distinct valid pipe handles, even on failure. The
/// supplied alias was granted to this pipe's task by phase3_boot_copy_send_v3.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_attach(
    input: RawHandle,
    output: RawHandle,
    name: u32,
) -> *mut Task {
    let pipe = unsafe { Pipe::from_handles(input, output) };
    let Some((client, kind)) = Client::private_attach(pipe, name) else {
        return std::ptr::null_mut();
    };
    if kind != 1 << 16 {
        return std::ptr::null_mut();
    }
    let Ok(vm) = staging() else {
        return std::ptr::null_mut();
    };
    Box::into_raw(Box::new(Task(client, vm, None)))
}

/// # Safety
/// Audit points to four writable words in the host, never in guest memory.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_received_audit_v2(task: &Task, audit: *mut [u32; 4]) {
    let BootAudit { pid, uid, gid, version } = task.0.last_boot_audit().unwrap_or_default();
    unsafe { audit.write([pid, uid, gid, version]) };
}

/// # Safety
/// Child is the exclusive attached task. The host supplies the freshly allocated
/// audit version at a committed guest exec, before running the replacement.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_exec(child: &mut Task, version: u32) -> u32 {
    child.0.advance_boot_audit(version)
}

/// Supply the complete resulting identity for one guest setgid or setuid.
/// The private pipe selects the task. Only a committed change returns zero.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_drop_ids_v1(child: &mut Task, uid: u32, gid: u32) -> u32 {
    child.0.drop_boot_ids(uid, gid)
}

/// Only launchd's local handle can mark an application after creation.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_mark_foreground_v1(
    root: &Task, pid: u32, uid: u32, gid: u32, version: u32,
) -> u32 {
    let Some((kernel, parent)) = root.0.local_task() else { return super::INVALID; };
    kernel.mark_foreground(parent, BootAudit { pid, uid, gid, version }).err().unwrap_or(0)
}

/// # Safety
/// The local supervisor supplies the verified image and the exact audit
/// identity while the worker is suspended. Both buffers are host memory.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_seed_image_v1(
    root: &Task, audit: *const BootAudit, data: *const u8, len: u32,
) -> u32 {
    let Some((kernel, parent)) = root.0.local_task() else { return super::INVALID; };
    if audit.is_null() || data.is_null() || !(1..=BOOT_IMAGE_LIMIT).contains(&(len as usize)) {
        return super::INVALID;
    }
    let (audit, image) = unsafe { (*audit, std::slice::from_raw_parts(data, len as usize)) };
    kernel.seed_launch_image(parent, audit, image).err().unwrap_or(0)
}

/// # Safety
/// Audit and length are writable and disjoint. A nonzero version requests
/// the image in a disjoint host buffer of at least capacity bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_launch_task_v1(
    child: &mut Task, pid: u32, version: u32, audit: *mut BootAudit,
    out: *mut u8, capacity: u32, length: *mut u32,
) -> u32 {
    if audit.is_null() || length.is_null() { return 0; }
    unsafe { audit.write(BootAudit::default()); length.write(0); }
    if version != 0 && (out.is_null() || capacity == 0) { return 0; }
    let Ok((id, identity, bytes)) = child.0.launch_task(pid, version) else { return 0; };
    if bytes.len() > capacity as usize { return 0; }
    unsafe {
        if !bytes.is_empty() { std::ptr::copy_nonoverlapping(bytes.as_ptr(), out, bytes.len()); }
        audit.write(identity);
        length.write(bytes.len() as u32);
    }
    id
}

/// The host must verify runningboardd and publish the current image first.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_enable_task_name_broker_v1(child: &mut Task) -> u32 {
    child.0.enable_task_name_broker()
}

/// The host must verify SpringBoard and publish its initial service image first.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_enable_foreground_receiver_v1(child: &mut Task) -> u32 {
    child.0.enable_foreground_receiver()
}

/// The audit records are private host snapshots from the authenticated
/// send-once reply. Return only a status, never image or identity data.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_valid_foreground_reply_v1(
    child: &mut Task, issuer: u32, broker: &[u32; 4], app: u32, target: &[u32; 4],
) -> u32 {
    let audit = |&[pid, uid, gid, version]: &[u32; 4]| BootAudit { pid, uid, gid, version };
    child.0.valid_foreground_reply(issuer, audit(broker), app, audit(target))
}

/// Return the live WSM task ID and its audit snapshot, or zero on denial.
///
/// # Safety
/// Audit points to four writable host words distinct from the task.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_foreground_task_v1(
    child: &mut Task, pid: u32, audit: *mut [u32; 4],
) -> u32 {
    if audit.is_null() { return 0; }
    unsafe { audit.write([0; 4]) };
    let Ok((id, BootAudit { pid, uid, gid, version })) = child.0.foreground_task(pid) else { return 0; };
    unsafe { audit.write([pid, uid, gid, version]) };
    id
}

/// Operate on task-local WSM names. Action 1 marks a launchd service,
/// action 2 binds a fresh connection to a service send right, and action 3
/// checks both receive rights. No action consumes a right.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_service_port_v1(
    task: &mut Task, action: u32, port: u32, listener: u32,
) -> u32 {
    task.0.boot_service_port(action, port, listener)
}

/// # Safety
/// The caller supplies an aligned output for two u32 values per requested row.
unsafe fn copy_status_rows(rows: Result<Vec<[u32; 2]>, u32>, count: usize, out: *mut u32) -> u32 {
    let Ok(rows) = rows else { return super::INVALID };
    if rows.len() != count { return super::INVALID; }
    let words = rows.as_flattened();
    unsafe { std::ptr::copy_nonoverlapping(words.as_ptr(), out, words.len()); }
    0
}

/// Read [queued messages, has senders] for each task-local receive name.
/// A failed batch writes nothing, allowing the host to retry individual probes.
///
/// # Safety
/// The host owns the task exclusively. Ports and counts refer to aligned
/// host buffers with len readable and 2 * len writable u32 entries.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_statuses(
    task: *mut Task, ports: *const u32, counts: *mut u32, len: u32,
) -> u32 {
    if task.is_null() || ports.is_null() || counts.is_null() ||
        !(1..=BOOT_STATUS_LIMIT).contains(&(len as usize)) {
        return super::INVALID;
    }
    let names = unsafe { std::slice::from_raw_parts(ports, len as usize) };
    let rows = unsafe { &mut *task }.0.boot_statuses(names);
    unsafe { copy_status_rows(rows, names.len(), counts) }
}

/// Snapshot task-local rights without receiving a message. Each flag selects
/// [queue, 0] (0), [queue, has_sender] (1), [type, 0] (2) or
/// [type, send_possible] (3). Errors write nothing.
///
/// # Safety
/// The host owns the task exclusively. Names and flags each point to count
/// aligned readable u32 values, and results to 2 * count writable u32 values.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_poll(
    task: *mut Task, names: *const u32, flags: *const u32, results: *mut u32, count: u32,
) -> u32 {
    // Reject oversize requests before dereferencing any legacy caller buffers.
    if count as usize > BOOT_STATUS_LIMIT { return super::INVALID; }
    unsafe { phase3_boot_poll_1024_v1(task, names, flags, results, count) }
}

/// Mixed readiness snapshot for up to 1024 names on the same boot task.
///
/// # Safety
/// The task and input/output buffers must satisfy phase3_boot_poll's contract.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_poll_1024_v1(
    task: *mut Task, names: *const u32, flags: *const u32, results: *mut u32, count: u32,
) -> u32 {
    if count > 1024 { return super::INVALID; }
    unsafe { phase3_boot_poll_2048_v1(task, names, flags, results, count) }
}

/// Mixed readiness snapshot for up to 2048 names on the same boot task.
///
/// # Safety
/// The task and input/output buffers must satisfy phase3_boot_poll's contract.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_poll_2048_v1(
    task: *mut Task, names: *const u32, flags: *const u32, results: *mut u32, count: u32,
) -> u32 {
    if task.is_null() || names.is_null() || flags.is_null() || results.is_null() ||
        !(1..=BOOT_POLL_LIMIT).contains(&(count as usize)) {
        return super::INVALID;
    }
    let names = unsafe { std::slice::from_raw_parts(names, count as usize) };
    let flags = unsafe { std::slice::from_raw_parts(flags, count as usize) };
    let rows = unsafe { &mut *task }.0.boot_poll(names, flags);
    unsafe { copy_status_rows(rows, names.len(), results) }
}

#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_send_watch_v1() -> u32 { 0x103 }

#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_depth_watch_v1() -> u32 { 0x100 }

/// Publish an opaque snapshot for the current verified platform image.
///
/// # Safety
/// The host verifies the image before publication. Bytes must point to
/// length readable host bytes, never to guest memory.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_publish_image_v1(
    task: &mut Task, version: u32, bytes: *const u8, length: u32,
) -> u32 {
    if bytes.is_null() || !(1..=BOOT_IMAGE_LIMIT).contains(&(length as usize)) {
        return super::INVALID;
    }
    let image = unsafe { std::slice::from_raw_parts(bytes, length as usize) };
    task.0.publish_boot_image(version, image)
}

/// Copy a complete snapshot of a live sibling whose message was received.
///
/// # Safety
/// Length and the capacity bytes at out must be distinct writable host
/// storage. The host independently verifies delivery of the audit token.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_boot_peer_image_v1(
    task: &mut Task, pid: u32, version: u32, out: *mut u8, capacity: u32, length: *mut u32,
) -> u32 {
    if length.is_null() { return super::INVALID; }
    unsafe { length.write(0) };
    if out.is_null() || capacity == 0 { return super::INVALID; }
    let image = match task.0.peer_boot_image(pid, version) {
        Ok(image) if (1..=BOOT_IMAGE_LIMIT).contains(&image.len()) && image.len() <= capacity as usize => image,
        Ok(_) => return super::INVALID,
        Err(e) => return e,
    };
    unsafe {
        std::ptr::copy_nonoverlapping(image.as_ptr(), out, image.len());
        length.write(image.len() as u32);
    }
    0
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::BUF;
    use std::os::windows::io::IntoRawHandle;
    use std::time::{Duration, Instant};

    fn worker(root: &mut Task, name: u32, pid: u32) -> (Box<Task>, u32) {
        let (parent_read, child_write) = std::io::pipe().unwrap();
        let (child_read, parent_write) = std::io::pipe().unwrap();
        let alias = unsafe {
            phase3_boot_copy_send_v3(
                root, name, parent_read.into_raw_handle(), parent_write.into_raw_handle(),
                pid, 501, 501, pid,
            )
        };
        assert_ne!(alias, 0);
        let child = unsafe {
            phase3_boot_attach(child_read.into_raw_handle(), child_write.into_raw_handle(), alias)
        };
        assert!(!child.is_null());
        (unsafe { Box::from_raw(child) }, alias)
    }

    fn send_right(task: &mut Task, dest: u32, name: u32, disposition: u32, id: u32) -> u32 {
        let words = [0x80000013, 40, dest, 0, 0, id, 1, name, 0, disposition << 16];
        for (i, word) in words.into_iter().enumerate() {
            assert!(task.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
        }
        task.0.mach_msg(&mut task.1, BUF, 40, 0, 0, 0, 0x11, 0)
    }

    fn received_right(task: &mut Task, port: u32) -> u32 {
        assert_eq!(task.0.mach_msg(&mut task.1, 0, 0, BUF, 64, port, 0x102, 0), 0);
        task.1.read_u32(BUF + 28).unwrap()
    }

    include!("boot_image_tests.rs");
    include!("send_once_tests.rs");
    include!("boot_status_tests.rs");
    include!("dead_copy_tests.rs");

    #[test]
    fn boot_bootstrap_send_commits_each_moved_name_once_after_validation() {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let service = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(service, service, 20), 0);
        let (mut child, dst) = worker(&mut root, service, 2);
        let port = child.0.allocate(1).unwrap();
        let other = child.0.allocate(1).unwrap();
        assert_eq!(child.0.insert(port, port, 20), 0);
        // Move a send right as both reply and descriptor. One uref is insufficient.
        let send = |task: &mut Task| {
            let words = [0x80001113, 40, dst, port, 0, 77, 1, port, 0, 17 << 16];
            for (i, word) in words.into_iter().enumerate() {
                assert!(task.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
            }
            task.0.mach_msg(&mut task.1, BUF, 40, 0, 0, 0, 0x11, 0)
        };
        assert_eq!(send(&mut child), 0x1000000a);
        assert_eq!(child.0.refs(port, 0), Ok(1));
        empty_queue(&mut root, service);
        assert_eq!(child.0.modify(port, 0, 1), 0);
        assert_eq!(root.0.set_qlimit(service, 0), 0);
        assert_eq!(send(&mut child), 0x10000004);
        assert_eq!(child.0.refs(port, 0), Ok(2));
        assert_eq!(root.0.set_qlimit(service, 5), 0);
        assert_eq!(send(&mut child), 0);
        assert_eq!(child.0.refs(port, 0), Ok(0));
        assert_eq!(child.0.refs(port, 1), Ok(1));
        assert_eq!(child.0.refs(other, 1), Ok(1));
        let got = received_right(&mut root, service);
        assert_eq!(root.1.read_u32(BUF + 8), Some(got));
        assert_eq!(root.0.refs(got, 0), Ok(2));
        assert_eq!(send_right(&mut root, got, got, 17, 78), 0);
        assert_eq!(root.0.refs(got, 0), Ok(1));
        assert_eq!(send_right(&mut root, got, got, 17, 79), 0);
        assert!(root.0.port_type(got).is_err());
    }

    #[test]
    fn boot_bootstrap_service_connection_survives_both_receive_transfers() {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let bootstrap = root.0.allocate(1).unwrap();
        let service = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(bootstrap, bootstrap, 20), 0);
        assert_eq!(root.0.insert(service, service, 20), 0);
        assert_eq!(phase3_boot_service_port_v1(&mut root, 1, service, 0), 0);
        let (mut client, target) = worker(&mut root, service, 2);
        let (mut server, parent) = worker(&mut root, bootstrap, 3);
        let connection = client.0.allocate(1).unwrap();
        assert_ne!(phase3_boot_service_port_v1(&mut client, 1, connection, 0), 0);
        assert_eq!(phase3_boot_service_port_v1(&mut client, 2, connection, target), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut client, 3, connection, target), 0);
        // Queue a connection before the service has checked in. An otherwise
        // identical handshake cannot turn a plain port into a connection.
        let plain = client.0.allocate(1).unwrap();
        assert_eq!(send_right(&mut client, target, connection, 16, 0x1234), 0);
        assert_eq!(send_right(&mut client, target, plain, 16, 0x77303074), 0);
        drop(client);
        let inbox = server.0.allocate(1).unwrap();
        assert_eq!(send_right(&mut server, parent, inbox, 20, 0x100), 0);
        let sender = received_right(&mut root, bootstrap);
        assert_eq!(send_right(&mut root, sender, service, 16, 0x101), 0);
        let listener = received_right(&mut server, inbox);
        let bound = received_right(&mut server, listener);
        let unbound = received_right(&mut server, listener);
        assert_eq!(phase3_boot_service_port_v1(&mut server, 3, bound, listener), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut server, 3, bound, inbox), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut server, 3, unbound, listener), 0);
        assert_eq!(server.0.insert(listener, listener, 20), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut server, 2, unbound, listener), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut server, 2, bound, listener), 0);
        assert_eq!(phase3_boot_service_port_v1(&mut server, 3, bound, listener), 0);
    }

    #[test]
    fn boot_bootstrap_service_connection_rejects_rebinding_and_name_reuse() {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let service = root.0.allocate(1).unwrap();
        let other = root.0.allocate(1).unwrap();
        let conn = root.0.allocate(1).unwrap();
        assert_ne!(phase3_boot_service_port_v1(&mut root, 1, service, other), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 4, service, 0), 0);
        assert_eq!(phase3_boot_service_port_v1(&mut root, 1, service, 0), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 1, service, 0), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 2, conn, service), 0);
        assert_eq!(root.0.insert(service, service, 20), 0);
        assert_eq!(root.0.insert(other, other, 20), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 2, conn, other), 0);
        assert_eq!(phase3_boot_service_port_v1(&mut root, 1, other, 0), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 2, service, other), 0);
        assert_eq!(phase3_boot_service_port_v1(&mut root, 2, conn, service), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 2, conn, other), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 3, conn, other), 0);
        assert_eq!(phase3_boot_service_port_v1(&mut root, 3, conn, service), 0);
        assert_eq!(root.0.destroy(service), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 3, conn, service), 0);
        let replacement = root.0.allocate(1).unwrap();
        assert_eq!(phase3_boot_service_port_v1(&mut root, 1, replacement, 0), 0);
        assert_eq!(root.0.insert(service, replacement, 16), 0);
        assert_eq!(root.0.insert(service, service, 20), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 3, conn, service), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 2, conn, service), 0);
        assert_eq!(root.0.destroy(conn), 0);
        let fresh = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(conn, fresh, 16), 0);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 3, conn, service), 0);
        assert_eq!(phase3_boot_service_port_v1(&mut root, 2, conn, service), 0);
        assert_eq!(phase3_boot_service_port_v1(&mut root, 3, conn, service), 0);
    }

    #[test]
    fn boot_bootstrap_service_registration_requires_unused_port_and_launchd() {
        for (pid, uid, gid) in [(2, 0, 0), (1, 501, 0), (1, 0, 501)] {
            let mut task = unsafe { Box::from_raw(phase3_boot_root_v3(pid, uid, gid, 1)) };
            let port = task.0.allocate(1).unwrap();
            assert_ne!(phase3_boot_service_port_v1(&mut task, 1, port, 0), 0);
        }
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let dest = root.0.allocate(1).unwrap();
        let port = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(dest, dest, 20), 0);
        assert_ne!(send_right(&mut root, dest, port, 19, 10), 0);
        assert_eq!(phase3_boot_service_port_v1(&mut root, 1, port, 0), 0);
        assert_eq!(send_right(&mut root, dest, port, 20, 11), 0);
        assert_eq!(received_right(&mut root, dest), port);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 1, dest, 0), 0);
        let exported = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(exported, exported, 20), 0);
        let _client = worker(&mut root, exported, 2);
        assert_ne!(phase3_boot_service_port_v1(&mut root, 1, exported, 0), 0);
    }

    fn proxy(root: &mut Task, service: u32, second: u32, uid: u32, gid: u32) -> Option<(Box<Task>, u32)> {
        let (parent_read, child_write) = std::io::pipe().unwrap();
        let (child_read, parent_write) = std::io::pipe().unwrap();
        let mut extra = u32::MAX;
        let alias = unsafe {
            phase3_boot_copy_proxy_v1(
                root, service, parent_read.into_raw_handle(), parent_write.into_raw_handle(),
                2, uid, gid, 2, second, &mut extra,
            )
        };
        if alias == 0 {
            assert_eq!(extra, 0);
            return None;
        }
        let child = unsafe {
            phase3_boot_attach(child_read.into_raw_handle(), child_write.into_raw_handle(), alias)
        };
        assert!(!child.is_null());
        let mut child = unsafe { Box::from_raw(child) };
        if second == 0 {
            assert_eq!(extra, 0);
        } else {
            assert_ne!(alias, extra);
            assert_eq!(child.0.port_type(extra), Ok(1 << 16));
        }
        Some((child, alias))
    }

    #[test]
    fn boot_bootstrap_proxy_mobile_drop_preserves_enqueued_audit() {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let service = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(service, service, 20), 0);
        let (mut child, alias) = proxy(&mut root, service, 0, 0, 0).unwrap();
        let send = |child: &mut Task| {
            for (i, word) in [19, 24, alias, 0, 0, 0x4455].into_iter().enumerate() {
                assert!(child.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
            }
            assert_eq!(child.0.mach_msg(&mut child.1, BUF, 24, 0, 0, 0, 0x11, 0), 0);
        };
        send(&mut child);
        for (uid, gid) in [(0, 0), (501, 0), (501, 501), (0, 20), (0, u32::MAX)] {
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, uid, gid), 0);
        }
        assert_eq!(phase3_boot_drop_ids_v1(&mut child, 0, 501), 0);
        send(&mut child);
        assert_ne!(phase3_boot_exec(&mut child, 3), 0);
        for (uid, gid) in [(0, 0), (0, 501), (501, 20), (502, 501), (u32::MAX, 501),
                           (272, 501), (501, 272), (272, 272), (33, 501), (33, 33), (266, 501), (266, 266),
                           (276, 501), (276, 276), (263, 501), (263, 263), (241, 501), (241, 241)] {
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, uid, gid), 0);
        }
        assert_eq!(phase3_boot_drop_ids_v1(&mut child, 501, 501), 0);
        assert_ne!(phase3_boot_drop_ids_v1(&mut child, 501, 501), 0);
        assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, 0), 0);
        send(&mut child);
        assert_eq!(phase3_boot_exec(&mut child, 3), 0);
        send(&mut child);
        for (uid, gid, version) in [(0, 0, 2), (0, 501, 2), (501, 501, 2), (501, 501, 3)] {
            assert_eq!(root.0.mach_msg(&mut root.1, 0, 0, BUF, 64, service, 0x102, 0), 0);
            assert_eq!(root.0.last_sender(), child.0.pid());
            assert_eq!(root.0.last_boot_audit(), Some(BootAudit { pid: 2, uid, gid, version }));
        }
    }

    #[test]
    fn boot_bootstrap_proxy_installd_preserves_audit_and_rejects_mixed_ids() {
        check_fixed_proxy_role(33);
    }

    #[test]
    fn boot_bootstrap_proxy_timed_preserves_audit_and_rejects_mixed_ids() {
        check_fixed_proxy_role(266);
    }

    #[test]
    fn boot_bootstrap_proxy_securityd_preserves_audit_and_rejects_mixed_ids() {
        check_fixed_proxy_role(64);
    }

    #[test]
    fn boot_bootstrap_proxy_iconservicesagent_preserves_audit_and_rejects_mixed_ids() {
        check_fixed_proxy_role(276);
    }

    #[test]
    fn boot_bootstrap_proxy_analyticsd_preserves_audit_and_rejects_mixed_ids() {
        check_fixed_proxy_role(263);
    }

    #[test]
    fn boot_bootstrap_proxy_distnoted_preserves_audit_and_rejects_mixed_ids() {
        check_fixed_proxy_role(241);
    }

    #[test]
    fn boot_proxy_network_accessory_and_sensor_audit() {
        for role in [24, 25, 65, 278, 300] {
            check_fixed_proxy_role(role);
        }
    }

    fn check_fixed_proxy_role(role: u32) {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let service = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(service, service, 20), 0);
        let (mut child, alias) = proxy(&mut root, service, 0, 0, 0).unwrap();
        let send = |child: &mut Task| {
            for (i, word) in [19, 24, alias, 0, 0, 0x4455].into_iter().enumerate() {
                assert!(child.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
            }
            assert_eq!(child.0.mach_msg(&mut child.1, BUF, 24, 0, 0, 0, 0x11, 0), 0);
        };
        send(&mut child);
        for (uid, gid) in [(role, 0), (role, role), (0, 264), (0, 275), (0, 34), (0, 282)] {
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, uid, gid), 0);
        }
        assert_eq!(phase3_boot_drop_ids_v1(&mut child, 0, role), 0);
        send(&mut child);
        assert_ne!(phase3_boot_exec(&mut child, 3), 0);
        for (uid, gid) in [(0, role), (0, 501), (0, 272), (501, role), (272, role),
                           (role, 501), (role, 272), (501, 501), (272, 272), (0, 0)] {
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, uid, gid), 0);
        }
        for other in [33, 241, 266, 64, 276, 263, 282, 24, 25, 65, 278, 300].into_iter().filter(|&id| id != role) {
            for (uid, gid) in [(0, other), (other, role), (role, other), (other, other)] {
                assert_ne!(phase3_boot_drop_ids_v1(&mut child, uid, gid), 0);
            }
        }
        assert_eq!(phase3_boot_drop_ids_v1(&mut child, role, role), 0);
        send(&mut child);
        assert_ne!(phase3_boot_drop_ids_v1(&mut child, role, role), 0);
        assert_eq!(phase3_boot_exec(&mut child, 3), 0);
        assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, role), 0);
        send(&mut child);
        for (uid, gid, version) in [(0, 0, 2), (0, role, 2), (role, role, 2), (role, role, 3)] {
            assert_eq!(root.0.mach_msg(&mut root.1, 0, 0, BUF, 64, service, 0x102, 0), 0);
            assert_eq!(root.0.last_boot_audit(), Some(BootAudit { pid: 2, uid, gid, version }));
        }
    }

    #[test]
    fn boot_bootstrap_proxy_logd_requires_matching_ids_before_exec() {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let service = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(service, service, 20), 0);
        let (mut child, alias) = proxy(&mut root, service, 0, 0, 0).unwrap();
        assert_ne!(phase3_boot_drop_ids_v1(&mut child, 272, 0), 0);
        assert_ne!(phase3_boot_drop_ids_v1(&mut child, 272, 272), 0);
        assert_eq!(phase3_boot_drop_ids_v1(&mut child, 0, 272), 0);
        assert_ne!(phase3_boot_exec(&mut child, 3), 0);
        for (uid, gid) in [(0, 501), (501, 272), (272, 501), (501, 501), (33, 272), (33, 33), (266, 272), (266, 266),
                           (276, 272), (276, 276), (263, 272), (263, 263), (241, 272), (241, 241)] {
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, uid, gid), 0);
        }
        assert_eq!(phase3_boot_drop_ids_v1(&mut child, 272, 272), 0);
        assert_ne!(phase3_boot_drop_ids_v1(&mut child, 501, 501), 0);
        assert_eq!(phase3_boot_exec(&mut child, 3), 0);
        for (i, word) in [19, 24, alias, 0, 0, 0x4455].into_iter().enumerate() {
            assert!(child.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
        }
        assert_eq!(child.0.mach_msg(&mut child.1, BUF, 24, 0, 0, 0, 0x11, 0), 0);
        assert_eq!(root.0.mach_msg(&mut root.1, 0, 0, BUF, 64, service, 0x102, 0), 0);
        assert_eq!(root.0.last_boot_audit(), Some(BootAudit { pid: 2, uid: 272, gid: 272, version: 3 }));
    }

    #[test]
    fn boot_bootstrap_proxy_grant_requires_pid_one_and_expires_on_exec() {
        for (pid, uid, gid) in [(3, 0, 0), (1, 501, 0), (1, 0, 501), (1, 0, 0)] {
            let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(pid, uid, gid, 1)) };
            let service = root.0.allocate(1).unwrap();
            let second = root.0.allocate(1).unwrap();
            assert_eq!(root.0.insert(service, service, 20), 0);
            let before = root.0.stats().unwrap();
            assert_ne!(phase3_boot_drop_ids_v1(&mut root, 0, 501), 0);
            if (pid, uid, gid) != (1, 0, 0) {
                assert!(proxy(&mut root, service, 0, 0, 0).is_none());
                assert_eq!(root.0.stats().unwrap(), before);
                continue;
            }
            assert!(proxy(&mut root, service, 0, 501, 0).is_none());
            assert!(proxy(&mut root, service, 0, 0, 501).is_none());
            assert!(proxy(&mut root, service, service, 0, 0).is_none());
            assert!(proxy(&mut root, service, second, 0, 0).is_none());
            assert_eq!(root.0.stats().unwrap(), before);
            assert_eq!(root.0.insert(second, second, 20), 0);
            let (mut child, _) = proxy(&mut root, service, second, 0, 0).unwrap();
            assert_ne!(phase3_boot_exec(&mut child, 2), 0);
            assert_eq!(phase3_boot_exec(&mut child, 3), 0);
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, 501), 0);
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, 272), 0);
        }
    }

    #[test]
    fn boot_bootstrap_ordinary_and_leased_root_children_cannot_drop_ids() {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let service = root.0.allocate(1).unwrap();
        let second = root.0.allocate(1).unwrap();
        assert_eq!(phase3_boot_service_port_v1(&mut root, 1, service, 0), 0);
        assert_eq!(root.0.insert(service, service, 20), 0);
        assert_eq!(root.0.insert(second, second, 20), 0);
        for pid in 2..=4 {
            let (parent_read, child_write) = std::io::pipe().unwrap();
            let (child_read, parent_write) = std::io::pipe().unwrap();
            let input = parent_read.into_raw_handle();
            let output = parent_write.into_raw_handle();
            let mut lease = std::ptr::null_mut();
            let alias = unsafe {
                match pid {
                    2 => phase3_boot_copy_send_v3(&mut root, service, input, output, pid, 0, 0, pid),
                    3 => phase3_boot_copy_send_v4(&mut root, service, input, output, pid, 0, 0, pid, second, &mut 0),
                    _ => phase3_boot_grant_service_v1(&mut root, service, input, output, pid, 0, 0, pid, &mut lease),
                }
            };
            assert_ne!(alias, 0);
            let child = unsafe {
                phase3_boot_attach(child_read.into_raw_handle(), child_write.into_raw_handle(), alias)
            };
            assert!(!child.is_null());
            let mut child = unsafe { Box::from_raw(child) };
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, 501), 0);
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, 33), 0);
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, 241), 0);
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, 266), 0);
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, 64), 0);
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, 276), 0);
            assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, 263), 0);
            for role in [24, 25, 65, 278, 300] {
                assert_ne!(phase3_boot_drop_ids_v1(&mut child, 0, role), 0);
            }
            let conn = child.0.allocate(1).unwrap();
            let bound = phase3_boot_service_port_v1(&mut child, 2, conn, alias);
            assert_eq!(bound == 0, lease.is_null(), "Hybrid has no service-port authority");
            if !lease.is_null() {
                assert_ne!(publish_image(&mut child, pid, b"leased"), 0);
                assert!(child.0.boot_statuses(&[conn]).is_err());
                unsafe { phase3_boot_revoke_service_v1(lease) };
                assert!(child.0.boot_statuses(&[conn]).is_err());
            } else {
                assert_eq!(publish_image(&mut child, pid, b"service"), 0);
                assert_ne!(phase3_boot_enable_task_name_broker_v1(&mut child), 0);
                assert_eq!(phase3_boot_exec(&mut child, pid + 10), 0);
                assert_eq!(publish_image(&mut child, pid + 10, b"service"), 0);
                assert_ne!(phase3_boot_enable_task_name_broker_v1(&mut child), 0);
            }
        }
    }

    #[test]
    fn boot_bootstrap_grants_two_rights_to_one_audited_task() {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let service = root.0.allocate(1).unwrap();
        let second = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(service, service, 20), 0);
        for live in [false, true] {
            if live {
                assert_eq!(root.0.insert(second, second, 20), 0);
            }
            let baseline = root.0.stats().unwrap();
            let (parent_read, child_write) = std::io::pipe().unwrap();
            let (child_read, parent_write) = std::io::pipe().unwrap();
            let mut extra = u32::MAX;
            let alias = unsafe {
                phase3_boot_copy_send_v4(
                    &mut root,
                    service,
                    parent_read.into_raw_handle(),
                    parent_write.into_raw_handle(),
                    2, 501, 20, 2,
                    second,
                    &mut extra,
                )
            };
            if !live {
                assert_eq!((alias, extra), (0, 0));
                assert_eq!(root.0.stats().unwrap(), baseline);
                continue;
            }
            assert_ne!(alias, 0);
            assert_ne!(extra, 0);
            assert_ne!(alias, extra);
            let child = unsafe {
                phase3_boot_attach(child_read.into_raw_handle(), child_write.into_raw_handle(), alias)
            };
            assert!(!child.is_null());
            let mut child = unsafe { Box::from_raw(child) };
            assert_ne!(root.0.pid(), child.0.pid());
            assert_eq!(child.0.port_type(alias), Ok(1 << 16));
            assert_eq!(child.0.port_type(extra), Ok(1 << 16));
            for (destination, receive) in [(alias, service), (extra, second)] {
                for (i, word) in [19, 24, destination, 0, 0, 0x4455].into_iter().enumerate() {
                    assert!(child.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
                }
                assert_eq!(child.0.mach_msg(&mut child.1, BUF, 24, 0, 0, 0, 0x11, 0), 0);
                assert_eq!(root.0.mach_msg(&mut root.1, 0, 0, BUF, 64, receive, 0x102, 0), 0);
                assert_eq!(root.0.last_sender(), child.0.pid());
                assert_eq!(root.0.last_boot_audit(), Some(BootAudit { pid: 2, uid: 501, gid: 20, version: 2 }));
            }
        }
    }

    #[test]
    fn boot_bootstrap_copies_only_a_live_send_right() {
        let root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let mut root = root;
        let baseline = root.0.stats().unwrap();
        let dummy = root.0.allocate(1).unwrap();
        let service = root.0.allocate(1).unwrap();
        let (parent_read, child_write) = std::io::pipe().unwrap();
        let (child_read, parent_write) = std::io::pipe().unwrap();
        assert_eq!(
            unsafe {
                phase3_boot_copy_send_v3(
                    &mut root,
                    service,
                    parent_read.into_raw_handle(),
                    parent_write.into_raw_handle(),
                    2,
                    501,
                    501,
                    2,
                )
            },
            0,
            "a bare receive right is not an inheritable send right",
        );
        drop((child_read, child_write));
        assert_eq!(root.0.insert(service, service, 20), 0); // MAKE_SEND
        let (parent_read, child_write) = std::io::pipe().unwrap();
        let (child_read, parent_write) = std::io::pipe().unwrap();
        let alias = unsafe {
            phase3_boot_copy_send_v3(
                &mut root,
                service,
                parent_read.into_raw_handle(),
                parent_write.into_raw_handle(),
                2,
                501,
                501,
                2,
            )
        };
        assert_ne!(alias, 0);
        assert_ne!(alias, service);
        let child = unsafe {
            phase3_boot_attach(child_read.into_raw_handle(), child_write.into_raw_handle(), alias)
        };
        assert!(!child.is_null());
        let mut child = unsafe { Box::from_raw(child) };
        assert_ne!(child.0.pid(), root.0.pid());
        assert_eq!(root.0.port_type(service), Ok((1 << 16) | (1 << 17)));
        assert_eq!(child.0.port_type(alias), Ok(1 << 16));
        assert_eq!(child.0.destroy(service), 15, "parent names are private to the parent task");
        let reply = child.0.allocate(1).unwrap();
        for (i, word) in [0x1513, 24, alias, reply, 0, 0x4455].into_iter().enumerate() {
            assert!(child.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
        }
        assert_eq!(child.0.mach_msg(&mut child.1, BUF, 24, 0, 0, 0, 0x11, 0), 0);
        assert_eq!(root.0.mach_msg(&mut root.1, 0, 0, BUF, 64, service, 0x102, 0), 0);
        assert_eq!(root.1.read_u32(BUF + 20), Some(0x4455));
        assert_eq!(root.0.last_sender(), child.0.pid());
        let child_audit = BootAudit { pid: 2, uid: 501, gid: 501, version: 2 };
        assert_eq!(root.0.last_boot_audit(), Some(child_audit));
        let once = root.1.read_u32(BUF + 8).unwrap();
        for (i, word) in [18, 24, once, 0, 0, 0x6677].into_iter().enumerate() {
            assert!(root.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
        }
        assert_eq!(root.0.mach_msg(&mut root.1, BUF, 24, 0, 0, 0, 0x11, 0), 0);
        assert_ne!(root.0.mach_msg(&mut root.1, BUF, 24, 0, 0, 0, 0x11, 0), 0);
        assert_eq!(child.0.mach_msg(&mut child.1, 0, 0, BUF, 64, reply, 0x102, 0), 0);
        assert_eq!(child.1.read_u32(BUF + 20), Some(0x6677));
        assert_eq!(child.0.last_sender(), root.0.pid());
        assert_eq!(child.0.last_boot_audit(), Some(BootAudit { pid: 1, uid: 0, gid: 0, version: 1 }));

        // Enqueued datagrams retain the sending image's version across exec and exit.
        for (i, word) in [19, 24, alias, 0, 0, 0x7788].into_iter().enumerate() {
            assert!(child.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
        }
        let transport_id = child.0.pid();
        assert_eq!(child.0.mach_msg(&mut child.1, BUF, 24, 0, 0, 0, 0x11, 0), 0);
        assert_ne!(phase3_boot_exec(&mut child, 1), 0);
        assert_ne!(phase3_boot_exec(&mut child, 2), 0);
        assert_eq!(phase3_boot_exec(&mut child, 3), 0);
        assert!(child.1.guest_write_bytes(BUF + 20, &0x8899u32.to_le_bytes()));
        assert_eq!(child.0.mach_msg(&mut child.1, BUF, 24, 0, 0, 0, 0x11, 0), 0);
        drop(child);
        let deadline = Instant::now() + Duration::from_secs(2);
        while root.0.stats().unwrap().tasks != baseline.tasks {
            assert!(Instant::now() < deadline, "private pipe did not detach");
            std::thread::yield_now();
        }
        assert_eq!(root.0.mach_msg(&mut root.1, 0, 0, BUF, 64, service, 0x102, 0), 0);
        assert_eq!(root.1.read_u32(BUF + 20), Some(0x7788));
        assert_eq!(root.0.last_sender(), transport_id);
        assert_eq!(root.0.last_boot_audit(), Some(child_audit));
        assert_eq!(root.0.mach_msg(&mut root.1, 0, 0, BUF, 64, service, 0x102, 0), 0);
        assert_eq!(root.1.read_u32(BUF + 20), Some(0x8899));
        assert_eq!(root.0.last_sender(), transport_id);
        assert_eq!(root.0.last_boot_audit(), Some(BootAudit { version: 3, ..child_audit }));
        assert_ne!(root.0.mach_msg(&mut root.1, 0, 0, BUF, 64, service, 0x102, 0), 0);
        assert_eq!(root.0.last_boot_audit(), None);
        assert_eq!(root.0.destroy(dummy), 0);
        assert_eq!(root.0.destroy(service), 0);
        let deadline = Instant::now() + Duration::from_secs(2);
        loop {
            if root.0.stats().unwrap() == baseline {
                break;
            }
            assert!(Instant::now() < deadline, "dropped child task must release its rights and ports");
            std::thread::yield_now();
        }
    }

    #[test]
    fn boot_attach_rejects_invalid_and_receive_names_and_handles_concurrency() {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let service = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(service, service, 20), 0);

        // Invalid alias must be rejected without returning a Task.
        let (parent_read, child_write) = std::io::pipe().unwrap();
        let (child_read, parent_write) = std::io::pipe().unwrap();
        let alias = unsafe {
            phase3_boot_copy_send_v3(
                &mut root, service, parent_read.into_raw_handle(), parent_write.into_raw_handle(),
                2, 501, 501, 2,
            )
        };
        assert_ne!(alias, 0);
        let rejected = unsafe {
            phase3_boot_attach(child_read.into_raw_handle(), child_write.into_raw_handle(), alias + 0x100)
        };
        assert!(rejected.is_null(), "boot_attach must reject ungranted port names");

        // Concurrent attach under background boot_poll contention must succeed quickly.
        let mut bg = Vec::new();
        let mut root_ports = Vec::with_capacity(64);
        for _ in 0..64 {
            root_ports.push(root.0.allocate(1).unwrap());
        }
        for i in 0..64u32 {
            let pid = 10 + i;
            let (child, _) = worker(&mut root, service, pid);
            bg.push(child);
        }
        let mut pending = Vec::new();
        for i in 0..16u32 {
            let pid = 100 + i;
            let (parent_read, child_write) = std::io::pipe().unwrap();
            let (child_read, parent_write) = std::io::pipe().unwrap();
            let granted = unsafe {
                phase3_boot_copy_send_v3(
                    &mut root, service, parent_read.into_raw_handle(), parent_write.into_raw_handle(),
                    pid, 501, 501, pid,
                )
            };
            assert_ne!(granted, 0);
            pending.push((child_read.into_raw_handle() as usize, child_write.into_raw_handle() as usize, granted));
        }
        let done = Arc::new(AtomicBool::new(false));
        let stop = done.clone();
        let (kernel, root_id) = root.0.local_task().unwrap();
        let flags = vec![1u32; root_ports.len()];
        let poller = std::thread::spawn(move || {
            while !stop.load(Ordering::Relaxed) {
                let _ = kernel.boot_poll(root_id, &root_ports, &flags);
            }
        });
        let started = Instant::now();
        let mut handles = Vec::new();
        for (r, w, name) in pending {
            handles.push(std::thread::spawn(move || {
                let t0 = Instant::now();
                let task = unsafe { phase3_boot_attach(r as RawHandle, w as RawHandle, name) };
                assert!(!task.is_null());
                let dt = t0.elapsed();
                unsafe { crate::phase3_close(task) };
                dt
            }));
        }
        let mut max_dt = Duration::ZERO;
        for h in handles {
            max_dt = max_dt.max(h.join().unwrap());
        }
        let total = started.elapsed();
        done.store(true, Ordering::Relaxed);
        poller.join().unwrap();
        assert!(total < Duration::from_secs(5), "concurrent boot_attach took {total:?} (max {max_dt:?})");
        drop(bg);
    }

    #[test]
    fn boot_bootstrap_default_task_has_no_audit_identity() {
        let mut client = Client::default();
        assert_ne!(client.advance_boot_audit(2), 0);
        assert_ne!(client.drop_boot_ids(0, 501), 0);
        let mut vm = staging().unwrap();
        let receive = client.allocate(1).unwrap();
        assert_ne!(client.boot_service_port(1, receive, 0), 0);
        assert_eq!(client.insert(receive, receive, 20), 0);
        for (i, word) in [19, 24, receive, 0, 0, 0x7711].into_iter().enumerate() {
            assert!(vm.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
        }
        assert_eq!(client.mach_msg(&mut vm, BUF, 24, 0, 0, 0, 0x11, 0), 0);
        assert_eq!(client.mach_msg(&mut vm, 0, 0, BUF, 64, receive, 0x102, 0), 0);
        assert_eq!(client.last_sender(), client.pid());
        assert_eq!(client.last_boot_audit(), None);
    }
}

#[cfg(test)]
mod reserve_tests {
    use super::{ServerReserve, reserve_enabled};
    use std::sync::mpsc;
    use std::time::Duration;

    #[test]
    fn default_only_applies_to_expanded_init() {
        assert!(reserve_enabled(1, true, None));
        assert!(!reserve_enabled(1, false, None));
        assert!(!reserve_enabled(1, true, Some("0")));
        assert!(!reserve_enabled(1, true, Some("other")));
        assert!(reserve_enabled(1, false, Some("1")));
        assert!(!reserve_enabled(2, true, Some("1")));
    }

    #[test]
    fn no_worker_falls_back_to_direct_launch() {
        let mut empty = ServerReserve::new(0);
        let (tx, rx) = mpsc::channel();
        assert!(ServerReserve::dispatch(Some(&mut empty), move || tx.send(7).unwrap()));
        assert_eq!(rx.recv_timeout(Duration::from_secs(5)).unwrap(), 7);
        assert!(rx.recv().is_err());
    }

    #[test]
    fn ready_and_disconnected_slots_each_dispatch_once() {
        let mut pool = ServerReserve::new(0);
        let (dead, unused) = mpsc::channel();
        drop(unused);
        pool.register.send(dead).unwrap();
        let (tx, rx) = mpsc::channel();
        let wake = tx.clone();
        assert!(ServerReserve::dispatch(Some(&mut pool), move || wake.send(1).unwrap()));
        assert_eq!(rx.recv_timeout(Duration::from_secs(5)).unwrap(), 1);
        // The failed slot was replenished. Wait for readiness without
        // depending on host scheduling or assigning a task before dispatch.
        let ready = pool.ready.recv_timeout(Duration::from_secs(5)).unwrap();
        pool.register.send(ready).unwrap();
        assert!(ServerReserve::dispatch(Some(&mut pool), move || tx.send(2).unwrap()));
        drop(pool);
        assert_eq!(rx.recv_timeout(Duration::from_secs(5)).unwrap(), 2);
        assert!(rx.recv().is_err());
    }

    #[test]
    fn dropping_root_cancels_idle_jobs() {
        let pool = ServerReserve::new(0);
        let (send, recv) = mpsc::channel();
        pool.register.send(send).unwrap();
        drop(pool);
        assert!(matches!(recv.recv_timeout(Duration::from_secs(5)),
                         Err(mpsc::RecvTimeoutError::Disconnected)));
    }
}
