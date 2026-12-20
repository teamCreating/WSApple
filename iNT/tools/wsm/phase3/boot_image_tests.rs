// SPDX-License-Identifier: GPL-3.0-only
fn publish_image(task: &mut Task, version: u32, bytes: &[u8]) -> u32 {
    unsafe { phase3_boot_publish_image_v1(task, version, bytes.as_ptr(), bytes.len() as u32) }
}

fn peer_image(task: &mut Task, pid: u32, version: u32, capacity: usize) -> Option<Vec<u8>> {
    let mut data = vec![0x55; capacity];
    let mut length = u32::MAX;
    let result = unsafe {
        phase3_boot_peer_image_v1(task, pid, version, data.as_mut_ptr(), capacity as u32, &mut length)
    };
    if result != 0 {
        assert_eq!(length, 0);
        assert!(data.iter().all(|&b| b == 0x55));
        return None;
    }
    assert!((1..=capacity).contains(&(length as usize)));
    data.truncate(length as usize);
    Some(data)
}

#[test]
fn boot_bootstrap_image_requires_private_direct_children_and_current_version() {
    use crate::ipc::{Reply, Request};
    for (pid, uid, gid) in [(3, 0, 0), (1, 501, 0), (1, 0, 501), (1, 0, 0)] {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(pid, uid, gid, 1)) };
        let port = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(port, port, 20), 0);
        assert_ne!(publish_image(&mut root, 1, b"root"), 0);
        let (mut child, _) = worker(&mut root, port, 2);
        if (pid, uid, gid) != (1, 0, 0) {
            assert_ne!(publish_image(&mut child, 2, b"child"), 0);
            continue;
        }
        let (kernel, _) = root.0.local_task().unwrap();
        let id = child.0.pid().into();
        for request in [Request::BootPublishImage(2, vec![1]), Request::BootPeerImage(2, 2)] {
            assert!(matches!(kernel.dispatch(id, request), Reply::Value(Err(_))));
        }
        assert_ne!(publish_image(&mut child, 1, b"wrong"), 0);
        assert_ne!(publish_image(&mut child, 2, b""), 0);
        assert_ne!(publish_image(&mut child, 2, &vec![1; BOOT_IMAGE_LIMIT + 1]), 0);
        assert_ne!(unsafe { phase3_boot_publish_image_v1(&mut child, 2, std::ptr::null(), 3) }, 0);
        assert_eq!(publish_image(&mut child, 2, b"current"), 0);
        assert_ne!(publish_image(&mut child, 2, b"replacement"), 0);
        assert!(peer_image(&mut root, 2, 2, 16).is_none());
        assert!(peer_image(&mut child, 2, 2, 16).is_none());
        assert!(peer_image(&mut child, 1, 1, 16).is_none());
    }
}

#[test]
fn boot_bootstrap_peer_image_requires_delivered_audit_and_expires_on_exec_and_exit() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let bootstrap = root.0.allocate(1).unwrap();
    let service = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(bootstrap, bootstrap, 20), 0);
    assert_eq!(root.0.insert(service, service, 20), 0);
    let (mut caller, parent) = worker(&mut root, bootstrap, 3);
    let inbox = caller.0.allocate(1).unwrap();
    assert_eq!(send_right(&mut caller, parent, inbox, 20, 0x110), 0);
    let forward = received_right(&mut root, bootstrap);
    assert_eq!(send_right(&mut root, forward, service, 16, 0x111), 0);
    let listener = received_right(&mut caller, inbox);
    let baseline = root.0.stats().unwrap().tasks;
    let (mut peer, target) = worker(&mut root, service, 2);
    let reply = peer.0.allocate(1).unwrap();
    let original = vec![0xff; BOOT_IMAGE_LIMIT];
    assert_eq!(publish_image(&mut peer, 2, &original), 0);
    assert_eq!(send_right(&mut peer, target, reply, 20, 0x201), 0);
    // Failed copyout rolls back both descriptor grants and observation.
    assert_ne!(caller.0.mach_msg(&mut caller.1, 0, 0, 1, 64, listener, 0x102, 0), 0);
    assert_eq!(publish_image(&mut caller, 3, b"caller"), 0);
    assert!(peer_image(&mut caller, 2, 2, BOOT_IMAGE_LIMIT).is_none());
    assert_eq!(send_right(&mut peer, target, reply, 20, 0x202), 0);
    assert!(peer_image(&mut caller, 2, 2, BOOT_IMAGE_LIMIT).is_none());
    received_right(&mut caller, listener);
    assert!(peer_image(&mut caller, 2, 3, BOOT_IMAGE_LIMIT).is_none());
    assert!(peer_image(&mut caller, 2, 2, BOOT_IMAGE_LIMIT - 1).is_none());
    assert_eq!(peer_image(&mut caller, 2, 2, BOOT_IMAGE_LIMIT), Some(original));
    assert!(peer_image(&mut peer, 3, 3, 16).is_none());

    // A queued message from the old image never authorizes its replacement.
    assert_eq!(send_right(&mut peer, target, reply, 20, 0x203), 0);
    assert_eq!(phase3_boot_exec(&mut peer, 4), 0);
    assert_ne!(publish_image(&mut peer, 2, b"old"), 0);
    assert_eq!(publish_image(&mut peer, 4, b"new"), 0);
    received_right(&mut caller, listener);
    assert!(peer_image(&mut caller, 2, 2, BOOT_IMAGE_LIMIT).is_none());
    assert!(peer_image(&mut caller, 2, 4, 16).is_none());
    assert_eq!(send_right(&mut peer, target, reply, 20, 0x204), 0);
    received_right(&mut caller, listener);
    assert_eq!(peer_image(&mut caller, 2, 4, 16).as_deref(), Some(&b"new"[..]));

    assert_eq!(phase3_boot_exec(&mut caller, 5), 0);
    assert!(peer_image(&mut caller, 2, 4, 16).is_none());
    assert_eq!(publish_image(&mut caller, 5, b"next"), 0);
    assert!(peer_image(&mut caller, 2, 4, 16).is_none());
    assert_eq!(send_right(&mut peer, target, reply, 20, 0x205), 0);
    received_right(&mut caller, listener);
    assert_eq!(peer_image(&mut caller, 2, 4, 16).as_deref(), Some(&b"new"[..]));
    drop(peer);
    let deadline = Instant::now() + Duration::from_secs(2);
    while root.0.stats().unwrap().tasks != baseline {
        assert!(Instant::now() < deadline, "peer did not detach");
        std::thread::yield_now();
    }
    assert!(peer_image(&mut caller, 2, 4, 16).is_none());
    let (mut replacement, _) = worker(&mut root, service, 2);
    assert_eq!(phase3_boot_exec(&mut replacement, 4), 0);
    assert_eq!(publish_image(&mut replacement, 4, b"reused"), 0);
    assert!(peer_image(&mut caller, 2, 4, 16).is_none());
}
