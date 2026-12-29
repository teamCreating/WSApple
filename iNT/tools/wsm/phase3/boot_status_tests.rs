// SPDX-License-Identifier: GPL-3.0-only
fn read_statuses(task: &mut Task, names: &[u32]) -> Vec<[u32; 2]> {
    let mut rows = vec![[u32::MAX; 2]; names.len()];
    assert_eq!(unsafe {
        phase3_boot_statuses(task, names.as_ptr(), rows.as_mut_ptr().cast(), names.len() as u32)
    }, 0);
    for (&name, &row) in names.iter().zip(&rows) {
        assert_eq!(row, task.0.status(name).map(|s| [s[4], s[6]]).unwrap_or_default());
    }
    rows
}

#[test]
fn boot_bootstrap_statuses_match_local_and_private_without_dequeue() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let service = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(service, service, 20), 0);
    let (mut child, alias) = worker(&mut root, service, 2);
    let reply = child.0.allocate(1).unwrap();
    assert_eq!(root.0.deallocate(service), 0); // Only the child still holds a send right.
    assert_eq!(send_right(&mut child, alias, reply, 20, 41), 0);
    let names = [0, service, u32::MAX, service];
    assert_eq!(read_statuses(&mut root, &names), [[0, 0], [1, 1], [0, 0], [1, 1]]);
    assert_eq!(child.0.deallocate(alias), 0);
    assert_eq!(read_statuses(&mut root, &[service]), [[1, 0]]);
    let dest = received_right(&mut root, service);
    assert_eq!(root.1.read_u32(BUF + 20), Some(41));
    assert_eq!(read_statuses(&mut root, &[service, dest]), [[0, 0], [0, 0]]);
    for id in [42, 43] { assert_eq!(send_right(&mut root, dest, service, 20, id), 0); }
    assert_eq!(read_statuses(&mut child, &[reply, alias, reply]), [[2, 1], [0, 0], [2, 1]]);
    assert_eq!(child.0.last_sender(), 0);
    received_right(&mut child, reply);
    assert_eq!(child.1.read_u32(BUF + 20), Some(42));
    let audit = child.0.last_boot_audit();
    assert_eq!(read_statuses(&mut child, &[reply; BOOT_STATUS_LIMIT]), [[1, 1]; BOOT_STATUS_LIMIT]);
    assert_eq!(child.0.last_boot_audit(), audit);
    received_right(&mut child, reply);
    assert_eq!(child.1.read_u32(BUF + 20), Some(43));
    assert_eq!(child.0.destroy(reply), 0);
    assert_eq!(read_statuses(&mut child, &[reply]), [[0, 0]]);
}

#[test]
fn boot_bootstrap_statuses_reject_bad_bounds_and_non_boot_clients() {
    let mut ordinary = Task(Client::default(), staging().unwrap(), None);
    let name = ordinary.0.allocate(1).unwrap();
    let mut out = [99; 2];
    assert_ne!(unsafe { phase3_boot_statuses(&mut ordinary, &name, out.as_mut_ptr(), 1) }, 0);
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    for len in [0, 257] {
        assert_ne!(unsafe { phase3_boot_statuses(&mut *root, &name, out.as_mut_ptr(), len) }, 0);
        assert!(root.0.boot_statuses(&vec![name; len as usize]).is_err());
    }
    unsafe {
        assert_ne!(phase3_boot_statuses(std::ptr::null_mut(), &name, out.as_mut_ptr(), 1), 0);
        assert_ne!(phase3_boot_statuses(&mut *root, std::ptr::null(), out.as_mut_ptr(), 1), 0);
        assert_ne!(phase3_boot_statuses(&mut *root, &name, std::ptr::null_mut(), 1), 0);
    }
    assert_eq!(out, [99; 2]);
}

fn read_poll(task: &mut Task, names: &[u32], flags: &[u32]) -> Vec<[u32; 2]> {
    assert_eq!(names.len(), flags.len());
    let mut rows = vec![[u32::MAX; 2]; names.len()];
    let audit = task.0.last_boot_audit();
    let sender = task.0.last_sender();
    assert_eq!(unsafe {
        let poll = match names.len() {
            0..=BOOT_STATUS_LIMIT => phase3_boot_poll,
            257..=1024 => phase3_boot_poll_1024_v1,
            _ => phase3_boot_poll_2048_v1,
        };
        poll(task, names.as_ptr(), flags.as_ptr(), rows.as_mut_ptr().cast(), names.len() as u32)
    }, 0);
    assert_eq!(task.0.last_boot_audit(), audit);
    assert_eq!(task.0.last_sender(), sender);
    for ((&name, &flag), &row) in names.iter().zip(flags).zip(&rows) {
        let expected = match flag {
            0 => task.0.status(name).map(|s| [s[4], 0]).unwrap_or_default(),
            0x100 => task.0.status(name).map(|s| [s[4], row[1]]).unwrap_or_default(),
            1 => task.0.status(name).map(|s| [s[4], s[6]]).unwrap_or_default(),
            2 => [task.0.port_type(name).unwrap_or(0), 0],
            3 | 0x103 => [task.0.port_type(name).unwrap_or(0), row[1]],
            _ => unreachable!(),
        };
        assert_eq!(row, expected);
    }
    rows
}

#[test]
fn repeated_private_batches_refresh_depth_and_rights_without_intervening_client_calls() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let service = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(service, service, 20), 0);
    let (mut child, dst) = worker(&mut root, service, 2);
    let inbox = child.0.allocate(1).unwrap();
    assert_eq!(send_right(&mut child, dst, inbox, 20, 41), 0);
    let reply = received_right(&mut root, service);
    // read_poll also issues scalar calls, which would replace the last frame.
    let names = [inbox, dst].repeat(128);
    let flags = [0, 2].repeat(128);
    let mut check = |depth, kind| {
        for _ in 0..4 {
            assert_eq!(child.0.boot_poll(&names, &flags).unwrap(), [[depth, 0], [kind, 0]].repeat(128));
        }
    };
    check(0, 1 << 16);
    assert_eq!(send_right(&mut root, reply, service, 20, 42), 0);
    check(1, 1 << 16);
    assert_eq!(root.0.destroy(service), 0);
    check(1, 1 << 20);
    received_right(&mut child, inbox);
    assert_eq!(child.0.boot_poll(&names, &flags).unwrap(), [[0, 0], [1 << 20, 0]].repeat(128));
}

#[test]
fn identical_private_polls_observe_arrival_dequeue_and_right_loss() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let service = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(service, service, 20), 0);
    let (mut child, dst) = worker(&mut root, service, 2);
    let inbox = child.0.allocate(1).unwrap();
    assert_eq!(send_right(&mut child, dst, inbox, 20, 41), 0);
    let reply = received_right(&mut root, service);
    let names = [inbox, dst];
    let flags = [0, 2];
    assert_eq!(read_poll(&mut child, &names, &flags), [[0, 0], [1 << 16, 0]]);
    assert_eq!(send_right(&mut root, reply, service, 20, 42), 0);
    assert_eq!(read_poll(&mut child, &names, &flags), [[1, 0], [1 << 16, 0]]);
    received_right(&mut child, inbox);
    assert_eq!(read_poll(&mut child, &names, &flags), [[0, 0], [1 << 16, 0]]);
    assert_eq!(root.0.destroy(service), 0);
    assert_eq!(read_poll(&mut child, &names, &flags), [[0, 0], [1 << 20, 0]]);
}

#[test]
fn boot_depth_watch_requires_receiver_and_coalesces_nonempty_arrivals() {
    use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
    use windows_sys::Win32::System::Threading::WaitForSingleObject;
    use windows_sys::Win32::Foundation::{WAIT_OBJECT_0, WAIT_TIMEOUT};
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let raw = phase3_boot_wake_v1(&mut root, 1, 1);
    assert!(!raw.is_null());
    let event = unsafe { OwnedHandle::from_raw_handle(raw) };
    let poll = || unsafe { WaitForSingleObject(event.as_raw_handle(), 0) };
    let service = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(service, service, 20), 0);
    let (mut child, dst) = worker(&mut root, service, 2);
    let inbox = child.0.allocate(1).unwrap();
    let watch = phase3_boot_depth_watch_v1();
    assert_eq!(send_right(&mut child, dst, inbox, 20, 41), 0);
    assert_eq!(poll(), WAIT_OBJECT_0);
    assert_eq!(read_poll(&mut child, &[dst], &[watch]), [[0, 0]]);
    assert_eq!(read_poll(&mut child, &[inbox], &[watch]), [[0, 0]]);
    for _ in 0..32 {
        assert_eq!(read_poll(&mut root, &[service], &[watch]), [[1, 2]]);
    }
    assert_eq!(poll(), WAIT_TIMEOUT);
    for (id, result) in [(42, WAIT_OBJECT_0), (43, WAIT_TIMEOUT)] {
        assert_eq!(send_right(&mut child, dst, inbox, 20, id), 0);
        assert_eq!(poll(), result);
    }
    assert_eq!(read_poll(&mut root, &[service], &[watch]), [[3, 2]]);
    assert_eq!(send_right(&mut child, dst, inbox, 20, 44), 0);
    assert_eq!(poll(), WAIT_OBJECT_0);
    for _ in 0..4 { received_right(&mut root, service); }
    assert_eq!(read_poll(&mut root, &[service], &[0]), [[0, 0]]);
}

#[test]
fn boot_bootstrap_wake_tracks_the_receiver_not_the_sender() {
    use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
    use windows_sys::Win32::System::Threading::WaitForSingleObject;
    use windows_sys::Win32::Foundation::{WAIT_OBJECT_0, WAIT_TIMEOUT};
    let event = |root: &mut Task, pid| {
        let raw = phase3_boot_wake_v1(root, pid, pid);
        assert!(!raw.is_null());
        unsafe { OwnedHandle::from_raw_handle(raw) }
    };
    let poll = |h: &OwnedHandle| unsafe { WaitForSingleObject(h.as_raw_handle(), 0) };
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let parent = event(&mut root, 1);
    let service = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(service, service, 20), 0);
    let (mut child, dst) = worker(&mut root, service, 2);
    assert!(phase3_boot_wake_v1(&mut child, 2, 2).is_null());
    assert!(phase3_boot_wake_v1(&mut root, 2, 3).is_null());
    let worker = event(&mut root, 2);
    assert!(phase3_boot_wake_v1(&mut root, 2, 2).is_null());
    let inbox = child.0.allocate(1).unwrap();
    assert_eq!(send_right(&mut child, dst, inbox, 20, 41), 0);
    assert_eq!(poll(&parent), WAIT_OBJECT_0);
    assert_eq!(poll(&parent), WAIT_TIMEOUT);
    assert_eq!(poll(&worker), WAIT_TIMEOUT);
    let watch = phase3_boot_send_watch_v1();
    assert_eq!(root.0.set_qlimit(service, 1), 0);
    assert_eq!(read_poll(&mut child, &[dst; 2], &[3, watch]), [[1 << 16, 0], [1 << 16, 2]]);
    assert_eq!(poll(&worker), WAIT_TIMEOUT);
    assert_eq!(root.0.set_qlimit(service, 2), 0);
    assert_eq!(poll(&worker), WAIT_OBJECT_0);
    assert_eq!(root.0.set_qlimit(service, 1), 0);
    // Repeat the identical request after the first one-shot watch fired.
    assert_eq!(read_poll(&mut child, &[dst; 2], &[3, watch]), [[1 << 16, 0], [1 << 16, 2]]);
    assert_eq!(root.0.set_qlimit(service, 2), 0);
    assert_eq!(poll(&worker), WAIT_OBJECT_0);
    assert_eq!(root.0.set_qlimit(service, 1), 0);
    assert_eq!(read_poll(&mut child, &[dst; 2], &[watch; 2]), [[1 << 16, 2]; 2]);
    for _ in 0..32 {
        assert_eq!(read_poll(&mut child, &[dst], &[watch]), [[1 << 16, 2]]);
    }
    assert_eq!(poll(&worker), WAIT_TIMEOUT);
    let reply = received_right(&mut root, service);
    assert_eq!(poll(&worker), WAIT_OBJECT_0);
    assert_eq!(poll(&worker), WAIT_TIMEOUT);
    assert_eq!(read_poll(&mut child, &[dst], &[watch]), [[1 << 16, 1]]);
    assert_eq!(send_right(&mut root, reply, service, 20, 42), 0);
    assert_eq!(poll(&worker), WAIT_OBJECT_0);
    received_right(&mut child, inbox);
    assert_eq!(send_right(&mut child, dst, inbox, 16, 43), 0);
    assert_eq!(poll(&parent), WAIT_OBJECT_0);
    assert_eq!(send_right(&mut root, reply, service, 20, 44), 0);
    assert_eq!(poll(&worker), WAIT_TIMEOUT);
    assert_eq!(poll(&parent), WAIT_TIMEOUT);
    assert_eq!(received_right(&mut root, service), reply);
    assert_eq!(poll(&parent), WAIT_OBJECT_0);
    assert_eq!(poll(&parent), WAIT_TIMEOUT);
    assert_eq!(poll(&worker), WAIT_TIMEOUT);
    received_right(&mut root, reply);
    assert_eq!(root.1.read_u32(BUF + 20), Some(44));
    assert_eq!(send_right(&mut root, reply, service, 20, 45), 0);
    assert_eq!(poll(&parent), WAIT_OBJECT_0);
    assert_eq!(poll(&worker), WAIT_TIMEOUT);
    assert_eq!(root.0.set_qlimit(service, 0), 0);
    assert_eq!(read_poll(&mut child, &[dst], &[watch]), [[1 << 16, 2]]);
    assert_eq!(root.0.destroy(service), 0);
    assert_eq!(poll(&worker), WAIT_OBJECT_0);
    assert_eq!(read_poll(&mut child, &[dst], &[watch]), [[1 << 20, 0]]);
}

#[test]
fn boot_bootstrap_poll_matches_scalar_queries_on_both_transports() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let service = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(service, service, 20), 0);
    let (mut child, alias) = worker(&mut root, service, 2);
    let inbox = child.0.allocate(1).unwrap();
    assert_eq!(send_right(&mut child, alias, inbox, 20, 41), 0);
    assert_eq!(root.0.set_qlimit(service, 1), 0);
    assert_eq!(read_poll(&mut child, &[alias], &[0x103]), [[1 << 16, 0]]);
    assert_eq!(read_poll(&mut child, &[alias, inbox], &[3, 3]), [[1 << 16, 0], [1 << 17, 0]]);
    assert_eq!(read_poll(&mut root, &[service; 3], &[0, 1, 2]), [[1, 0], [1, 1], [3 << 16, 0]]);
    assert_eq!(root.0.deallocate(service), 0);
    assert_eq!(read_poll(&mut root, &[service; 3], &[1, 0, 1]), [[1, 1], [1, 0], [1, 1]]);
    let dest = received_right(&mut root, service);
    assert_eq!(read_poll(&mut child, &[alias], &[3]), [[1 << 16, 1]]);
    assert_eq!(root.1.read_u32(BUF + 20), Some(41));
    assert_eq!(send_right(&mut root, dest, service, 21, 42), 0);
    assert_eq!(read_poll(&mut child, &[inbox, alias, alias, inbox, 0, u32::MAX], &[0, 2, 1, 1, 2, 0]),
               [[1, 0], [1 << 16, 0], [0, 0], [1, 1], [0, 0], [0, 0]]);
    let once = received_right(&mut child, inbox);
    assert_eq!(child.1.read_u32(BUF + 20), Some(42));
    assert_eq!(read_poll(&mut child, &[once], &[2]), [[1 << 18, 0]]);
    assert_eq!(child.0.deallocate(alias), 0);
    assert_eq!(read_poll(&mut root, &[service], &[1]), [[0, 0]]);
    assert_eq!(child.0.destroy(inbox), 0);
    assert_eq!(read_poll(&mut root, &[dest; 2], &[2, 0]), [[1 << 20, 0], [0, 0]]);
    assert_eq!(read_poll(&mut root, &[dest], &[3]), [[1 << 20, 0]]);
    assert_eq!(read_poll(&mut child, &[once; BOOT_STATUS_LIMIT], &[2; BOOT_STATUS_LIMIT]),
               [[1 << 18, 0]; BOOT_STATUS_LIMIT]);
    assert_eq!(read_poll(&mut child, &[once; 1024], &[2; 1024]), [[1 << 18, 0]; 1024]);
    assert_eq!(read_poll(&mut child, &[once; BOOT_POLL_LIMIT], &[2; BOOT_POLL_LIMIT]),
               [[1 << 18, 0]; BOOT_POLL_LIMIT]);
}

#[test]
fn boot_bootstrap_poll_rejects_invalid_requests_without_partial_output() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let mut ordinary = Task(Client::default(), staging().unwrap(), None);
    let (kernel, id) = root.0.local_task().unwrap();
    let name = root.0.allocate(1).unwrap();
    let names = [name; 2];
    let mut out = [99; 4];
    assert!(kernel.boot_poll(id, &names, &[0]).is_err());
    assert!(kernel.boot_poll(id, &names, &[0, 4]).is_err());
    assert_ne!(unsafe { phase3_boot_poll(&mut *root, &name, &0, out.as_mut_ptr(), 257) }, 0);
    assert_ne!(unsafe { phase3_boot_poll_1024_v1(&mut *root, &name, &0, out.as_mut_ptr(), 1025) }, 0);
    for len in [0, BOOT_POLL_LIMIT + 1] {
        assert_ne!(unsafe { phase3_boot_poll_2048_v1(&mut *root, &name, &0, out.as_mut_ptr(), len as u32) }, 0);
        assert_ne!(unsafe { phase3_boot_poll_1024_v1(&mut *root, &name, &0, out.as_mut_ptr(), len as u32) }, 0);
        assert!(kernel.boot_poll(id, &vec![name; len], &vec![0; len]).is_err());
        assert_ne!(unsafe { phase3_boot_poll(&mut *root, &name, &0, out.as_mut_ptr(), len as u32) }, 0);
    }
    unsafe {
        assert_ne!(phase3_boot_poll(&mut ordinary, &name, &2, out.as_mut_ptr(), 1), 0);
        assert_ne!(phase3_boot_poll(&mut *root, names.as_ptr(), [2, 4].as_ptr(), out.as_mut_ptr(), 2), 0);
        assert_ne!(phase3_boot_poll(std::ptr::null_mut(), &name, &0, out.as_mut_ptr(), 1), 0);
        assert_ne!(phase3_boot_poll(&mut *root, std::ptr::null(), &0, out.as_mut_ptr(), 1), 0);
        assert_ne!(phase3_boot_poll(&mut *root, &name, std::ptr::null(), out.as_mut_ptr(), 1), 0);
        assert_ne!(phase3_boot_poll(&mut *root, &name, &0, std::ptr::null_mut(), 1), 0);
    }
    assert_eq!(out, [99; 4]);
}
