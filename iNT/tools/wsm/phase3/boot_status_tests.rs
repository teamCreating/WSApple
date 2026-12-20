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
    use crate::ipc::{Reply, Request};
    let mut ordinary = Task(Client::default(), staging().unwrap());
    let name = ordinary.0.allocate(1).unwrap();
    let mut out = [99; 2];
    assert_ne!(unsafe { phase3_boot_statuses(&mut ordinary, &name, out.as_mut_ptr(), 1) }, 0);
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let (kernel, id) = root.0.local_task().unwrap();
    assert!(matches!(kernel.dispatch(id, Request::BootStatuses(vec![name])), Reply::Value(Err(_))));
    for len in [0, 257] {
        assert_ne!(unsafe { phase3_boot_statuses(&mut *root, &name, out.as_mut_ptr(), len) }, 0);
        assert!(kernel.boot_statuses(id, &vec![name; len as usize]).is_err());
    }
    unsafe {
        assert_ne!(phase3_boot_statuses(std::ptr::null_mut(), &name, out.as_mut_ptr(), 1), 0);
        assert_ne!(phase3_boot_statuses(&mut *root, std::ptr::null(), out.as_mut_ptr(), 1), 0);
        assert_ne!(phase3_boot_statuses(&mut *root, &name, std::ptr::null_mut(), 1), 0);
    }
    assert_eq!(out, [99; 2]);
}
