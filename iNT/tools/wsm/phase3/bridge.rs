// SPDX-License-Identifier: GPL-3.0-only
pub use wsapple_ipc::{ipc, private, session, shared, vm};
mod boot;
mod trust;

use ipc::Client;
use shared::SharedMapping;
use std::sync::Arc;
use vm::{GUEST_PAGE_SIZE, PROT_READ, PROT_WRITE, VmSpace};

const BUF: u64 = 0x2_0010_0000;
const STAGING: u64 = 5 * GUEST_PAGE_SIZE;
const INVALID: u32 = 4;
// ports_session.inc clears this byte on ordinary guest OOL descriptors.
// Only host-tagged live objects can preserve a mapping.
const ENTRY_READER: u8 = 0x41;
const ENTRY_NAMED: u8 = 0x43;
const ENTRY_SURFACE: u8 = 0x45;
const ENTRY_DISPLACED_READER: u8 = 0x49;
const ENTRY_READ_WRITE: u8 = 0x4b;
const ENTRY_NECP_POLICY: u8 = 0x53;
const ENTRY_SEMAPHORE: u8 = 0x57;
// File readers use the separate read-only lease path in wsapple_ipc.
const LIVE_ENTRIES: &[u8] = &[
    ENTRY_READER, ENTRY_NAMED, ENTRY_SURFACE, ENTRY_DISPLACED_READER, ENTRY_READ_WRITE, ENTRY_NECP_POLICY,
    ENTRY_SEMAPHORE,
];
// Older bridges would snapshot a policy, breaking its process lock.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_necp_policy_v1() -> u32 {
    ENTRY_NECP_POLICY.into()
}
const RW: u32 = PROT_READ | PROT_WRITE;

pub struct Task(Client, VmSpace, Option<boot::ServerReserve>);

fn staging() -> Result<VmSpace, String> {
    let mut vm = VmSpace::new_staging();
    vm.map_anon_fixed(BUF, STAGING, PROT_READ, RW)?;
    vm.protect(BUF, STAGING, RW)?;
    Ok(vm)
}

#[unsafe(no_mangle)]
pub extern "C" fn phase3_open() -> *mut Task {
    let Ok(Some(conn)) = session::Connection::from_env() else {
        return std::ptr::null_mut();
    };
    let (Ok(client), Ok(vm)) = (Client::connect(conn), staging()) else {
        return std::ptr::null_mut();
    };
    Box::into_raw(Box::new(Task(client, vm, None)))
}

/// # Safety
/// Release a live handle from phase3_open exactly once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_close(task: *mut Task) {
    drop(unsafe { Box::from_raw(task) });
}

/// Open the session's notification counters. The session owns the backing
/// file and returns a duplicate handle in this worker, never a guest path.
///
/// # Safety
/// The caller exclusively owns the task and must close the returned handle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_notification_memory(
    task: &mut Task,
    create: bool,
    exclusive: bool,
    handle: &mut *mut std::ffi::c_void,
) -> i32 {
    use std::os::windows::io::IntoRawHandle;
    match task.0.shm_open("apple.shm.notification_center".into(), create, exclusive) {
        Ok(file) => {
            *handle = file.into_raw_handle();
            0
        }
        Err(error) => error,
    }
}

/// # Safety
/// The host owns this task exclusively. Never return raw names to guests.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_v2_control(task: &mut Task, op: u32, port: u32, arg: u32) -> u32 {
    let client = &mut task.0;
    match op {
        1 => client.allocate(1).unwrap_or(0),
        2 | 3 => {
            let Ok(key) = std::env::var("IUWP_IPC_SERVICE") else { return 0 };
            if op == 2 { client.publish(&key, port) } else { client.lookup(&key).unwrap_or(0) }
        }
        4 => client.destroy(port),
        5 => client.insert(port, port, 20),
        6 => client.deallocate(port),
        7 => client.port_type(port).unwrap_or(0),
        8 => client.set_qlimit(port, arg),
        9 => client.pid(),
        10 => client.status(port).map(|s| s[6]).unwrap_or(0),
        11 => client.last_sender(),
        13 => u32::from(client.disconnected()),
        14 => client.service_generation(arg != 0),
        15 => client.status(port).map(|s| s[4]).unwrap_or(0),
        // Materialize a local send-once name while this task still owns
        // the receiver. The IPC kernel checks the receive right.
        16 => match client.extract(port, 21) {
            Ok((name, 18)) => name,
            _ => 0,
        },
        17 => client.boot_cancel_extract_once(port, arg),
        // Older controls return INVALID on unknown opcodes, not a port.
        18 => 1,
        19 => u32::from(client.process_alive(port)),
        12 => std::env::var("IUWP_IPC_SERVICE")
            .ok()
            .and_then(|key| client.check_in(&key).ok())
            .unwrap_or(0),
        _ => INVALID,
    }
}

/// # Safety
/// The task is live and exclusively borrowed. The name covers len readable
/// bytes supplied by the host bootstrap bridge.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_named_service(
    task: &mut Task, name: *const u8, len: usize, check_in: u32,
) -> u32 {
    if !(1..128).contains(&len) || name.is_null() { return 0; }
    let Ok(name) = std::str::from_utf8(unsafe { std::slice::from_raw_parts(name, len) }) else {
        return 0;
    };
    match check_in {
        0 => task.0.lookup(name),
        1 => task.0.check_in(name),
        _ => return 0,
    }.unwrap_or(0)
}

/// # Safety
/// Caller supplies an exclusive task and an initialized host buffer of len bytes.
/// The disjoint auxiliary vector has aux_len readable bytes on send,
/// or 1024 writable bytes on receive. Its length is returned separately.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_v3_message(
    task: &mut Task, port: u32, ptr: *mut u8, len: u32, timeout: u32,
    extra: *mut u8, aux_len: &mut u32,
) -> u32 {
    if *aux_len > 1024 || (*aux_len > 0 && extra.is_null()) || (port != 0 && *aux_len != 1024) {
        return INVALID;
    }
    let mut aux = Vec::new();
    if !(24..=65536).contains(&len) || ptr.is_null() { return INVALID; }
    let data = unsafe { std::slice::from_raw_parts_mut(ptr, len as usize) };
    let Task(client, vm, _) = task;
    if port == 0 {
        if !vm.guest_write_bytes(BUF, data) { return INVALID; }
        if *aux_len != 0 {
            aux.extend_from_slice(unsafe { std::slice::from_raw_parts(extra, *aux_len as usize) });
        }
        return match client.send_staged_mappings(vm, BUF, len, timeout, aux, LIVE_ENTRIES) {
            Ok(()) => 0,
            Err(code) => code,
        };
    }
    // WSM adds a minimal trailer. The host constructs the requested trailer
    // at delivery, after resolving guest names and the local context.
    let result = client.mach_msg_aux(vm, 0, 0, BUF, len + 8, port, 0x102, 0, &mut aux);
    if result != 0 { return result; }
    if aux.len() > *aux_len as usize { return INVALID; }
    *aux_len = aux.len() as u32;
    unsafe { std::ptr::copy_nonoverlapping(aux.as_ptr(), extra, aux.len()) };
    let size = vm.read_u32(BUF + 4).unwrap_or(0);
    if !(24..=len).contains(&size) || !vm.guest_read_bytes(BUF, &mut data[..size as usize]) {
        return INVALID;
    }
    0
}

// The transport VM has no running CPU. Flush its pending translation cache
// invalidations whenever a temporary OOL address is retired.
fn retire(vm: &mut VmSpace, addr: u64, len: u32) {
    vm.unmap(addr, len as u64);
    let _ = vm.take_icache_invalidations();
}

/// # Safety
/// Only the session owner may call this function. Sending creates a private
/// snapshot section. On receive, addr must come from WSM's copy_out.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_section(
    task: &mut Task, addr: &mut u64, len: u32, lease: &mut *const SharedMapping,
) -> *mut u8 {
    if len == 0 || len > 16 << 20 { return std::ptr::null_mut(); }
    let vm = &mut task.1;
    let size = len as usize;
    if *addr == 0 {
        let Ok(mapping) = SharedMapping::create(size).map(Arc::new) else {
            return std::ptr::null_mut();
        };
        let Ok(base) = vm.import_shared(mapping.clone()) else { return std::ptr::null_mut() };
        *addr = base;
        // Sender keeps the view alive in the transport VM until send finishes.
        return mapping.page_ptr(0);
    }
    // A file-backed reader is never an ordinary OOL snapshot.
    if vm.read_only_file_mapping(*addr, size).is_some() {
        return std::ptr::null_mut();
    }
    let mapping = vm.shared_mapping(*addr, size).or_else(|| {
        // WSM promotes only full pages. For an unaligned length, copy into
        // a private, zero-padded section to avoid exposing trailing bytes.
        let private = SharedMapping::create(size).ok()?;
        let private = Arc::new(private);
        // Validate every page, including short reads within a file lease.
        vm.export_shared(*addr, size, private.clone(), false).ok()?;
        Some(private)
    });
    retire(vm, *addr, len);
    let Some(mapping) = mapping else { return std::ptr::null_mut() };
    let view = mapping.page_ptr(0);
    *lease = Arc::into_raw(mapping);
    view
}

// Keep the incoming VM address until the last local right or waiter
// releases it. Forwarding must use the same section, never a snapshot.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_boot_semaphore_v1(task: &Task, addr: u64) -> *mut u8 {
    task.1.shared_mapping(addr, GUEST_PAGE_SIZE as usize)
        .map_or(std::ptr::null_mut(), |mapping| mapping.page_ptr(0))
}

/// Stage a received surface for another send without changing its lease.
///
/// # Safety
/// The caller must retain the lease returned by phase3_section during this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_stage_surface_v1(
    task: &mut Task, lease: *const SharedMapping, len: u32,
) -> u64 {
    if lease.is_null() || len == 0 || len > 16 << 20 ||
        !(len as u64).is_multiple_of(GUEST_PAGE_SIZE) {
        return 0;
    }
    unsafe { Arc::increment_strong_count(lease) };
    let mapping = unsafe { Arc::from_raw(lease) };
    if mapping.len() != len as usize { return 0; }
    task.1.import_shared(mapping).unwrap_or(0)
}

/// Duplicate a complete outgoing live section for a registered spawn port.
/// The host owns the returned handle. The transport VM retains its mapping.
#[unsafe(no_mangle)]
pub extern "C" fn phase3_clone_section(
    task: &Task, addr: u64, len: u32,
) -> std::os::windows::io::RawHandle {
    use std::os::windows::io::IntoRawHandle;
    if len == 0 || len > 16 << 20 { return std::ptr::null_mut(); }
    task.1.shared_mapping(addr, len as usize)
        .and_then(|m| m.clone_page_section())
        .map_or(std::ptr::null_mut(), IntoRawHandle::into_raw_handle)
}

/// Export only an existing readable system-data file view. The receiver
/// adopts the same read-only mapping and never falls back to a copy.
///
/// # Safety
/// The caller owns the task exclusively. An outgoing handle is borrowed
/// from the host VFS for this call only. Incoming addresses come from WSM.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_file_section(
    task: &mut Task, addr: &mut u64, len: u32, lease: &mut *const SharedMapping,
    file: std::os::windows::io::RawHandle,
) -> *mut u8 {
    use std::os::windows::io::BorrowedHandle;

    if len == 0 || len > 16 << 20 || u64::from(len) % GUEST_PAGE_SIZE != 0 {
        return std::ptr::null_mut();
    }
    let vm = &mut task.1;
    let size = len as usize;
    if *addr == 0 {
        if file.is_null() || file as isize == -1 { return std::ptr::null_mut(); }
        let handle = unsafe { BorrowedHandle::borrow_raw(file) };
        let Ok(owned) = handle.try_clone_to_owned() else { return std::ptr::null_mut() };
        let file = std::fs::File::from(owned);
        let Ok(mapping) = SharedMapping::read_only_file(&file, size).map(Arc::new) else {
            return std::ptr::null_mut();
        };
        let Ok(base) = vm.import_shared(mapping.clone()) else { return std::ptr::null_mut() };
        *addr = base;
        return mapping.page_ptr(0);
    }
    if !file.is_null() { return std::ptr::null_mut(); }
    let Some(mapping) = vm.read_only_file_mapping(*addr, size) else { return std::ptr::null_mut() };
    retire(vm, *addr, len);
    let view = mapping.page_ptr(0);
    *lease = Arc::into_raw(mapping);
    view
}

/// # Safety
/// A non-null lease from either section function is consumed exactly once.
/// For an outgoing section the task remains alive through this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn phase3_release_section(
    task: *mut Task, addr: u64, len: u32, lease: *const SharedMapping,
) {
    if lease.is_null() {
        retire(&mut unsafe { &mut *task }.1, addr, len);
    } else {
        drop(unsafe { Arc::from_raw(lease) });
    }
}

#[test]
fn only_cpu_spaces_commit_a_direct_page_table() {
    let mut vm = staging().unwrap();
    assert!(vm.page_table_ptr().is_null());
    assert!(vm.guest_write_bytes(BUF, &[1, 2, 3, 4]));
    assert_eq!(vm.read_u32(BUF), Some(0x04030201));
    #[cfg(windows)]
    assert!(!VmSpace::new().page_table_ptr().is_null());
}

#[test]
fn maximum_protection() {
    let mut vm = staging().unwrap();
    assert!(vm.protect(BUF, GUEST_PAGE_SIZE, vm::PROT_EXEC).is_err());
    assert!(vm.guest_write_bytes(BUF, &[42]));
    // Reproduce probe_map's old (prot, prot) contract, then supply the
    // actual maximum for a read-only mapping which may later become RW.
    let page = BUF + STAGING;
    for max in [PROT_READ, RW] {
        vm.map_bytes_fixed(page, GUEST_PAGE_SIZE, &[], PROT_READ, max, false).unwrap();
        assert_eq!(vm.protect(page, GUEST_PAGE_SIZE, RW).is_ok(), max == RW);
        vm.unmap(page, GUEST_PAGE_SIZE);
    }
}

#[test]
fn spawn_clones_only_complete_live_sections() {
    use std::os::windows::io::{FromRawHandle, OwnedHandle};
    let mut task = Task(Client::default(), staging().unwrap(), None);
    let page = GUEST_PAGE_SIZE as u32;
    let section = Arc::new(SharedMapping::create(2 * page as usize).unwrap());
    let base = task.1.import_shared(section).unwrap();
    assert!(phase3_clone_section(&task, BUF, page).is_null());
    assert!(phase3_clone_section(&task, base, page).is_null());
    assert!(phase3_clone_section(&task, base + GUEST_PAGE_SIZE, page).is_null());
    let handle = phase3_clone_section(&task, base, 2 * page);
    assert!(!handle.is_null());
    drop(unsafe { OwnedHandle::from_raw_handle(handle) });
    assert!(task.1.guest_write_bytes(base, &[42]));
}

#[test]
fn only_staged_live_entries_follow_writes_after_send() {
    let mut task = Task(Client::default(), staging().unwrap(), None);
    let port = task.0.allocate(1).unwrap();
    assert_eq!(task.0.insert(port, port, 20), 0);
    let section = Arc::new(SharedMapping::create(GUEST_PAGE_SIZE as usize).unwrap());
    let base = task.1.import_shared(section).unwrap();
    for (tag, staged, expected) in [
        (0, true, 17),
        (0x44, true, 17),
        (ENTRY_READER, false, 17),
        (ENTRY_NAMED, false, 17),
        (ENTRY_SURFACE, false, 17),
        (ENTRY_DISPLACED_READER, false, 17),
        (ENTRY_READ_WRITE, false, 17),
        (ENTRY_NECP_POLICY, false, 17),
        (ENTRY_SEMAPHORE, false, 17),
        (ENTRY_READER, true, 42),
        (ENTRY_NAMED, true, 42),
        (ENTRY_SURFACE, true, 42),
        (ENTRY_DISPLACED_READER, true, 42),
        (ENTRY_READ_WRITE, true, 42),
        (ENTRY_NECP_POLICY, true, 42),
        (ENTRY_SEMAPHORE, true, 42),
    ] {
        let mut bytes = [0u8; 128];
        let words = [0x80000013, 44, port, 0, 0, 1, 1, base as u32, (base >> 32) as u32,
                     0x01000100 | (tag as u32) << 16, GUEST_PAGE_SIZE as u32];
        for (dst, word) in bytes.chunks_exact_mut(4).zip(words) {
            dst.copy_from_slice(&word.to_le_bytes());
        }
        assert!(task.1.guest_write_bytes(base, &[17]));
        if staged {
            let result = unsafe {
                phase3_v3_message(&mut task, 0, bytes.as_mut_ptr(), 44, 0, std::ptr::null_mut(), &mut 0)
            };
            assert_eq!(result, 0);
        } else {
            assert!(task.1.guest_write_bytes(BUF, &bytes[..44]));
            assert_eq!(task.0.mach_msg(&mut task.1, BUF, 44, 0, 0, 0, 0x11, 0), 0);
        }
        assert_eq!(task.0.mach_msg(&mut task.1, 0, 0, BUF, 128, port, 0x102, 0), 0);
        let alias = task.1.read_u64(BUF + 28).unwrap();
        assert!(task.1.guest_write_bytes(base, &[42]));
        assert_eq!(task.1.read_u32(alias), Some(expected));
        if tag == ENTRY_READ_WRITE || tag == ENTRY_NECP_POLICY || tag == ENTRY_SEMAPHORE {
            assert!(task.1.guest_write_bytes(alias, &[73]));
            assert_eq!(task.1.read_u32(base), Some(if staged { 73 } else { 42 }));
        }
        retire(&mut task.1, alias, GUEST_PAGE_SIZE as u32);
    }
}
