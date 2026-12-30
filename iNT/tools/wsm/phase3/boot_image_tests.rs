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
    for (pid, uid, gid) in [(3, 0, 0), (1, 501, 0), (1, 0, 501), (1, 0, 0)] {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(pid, uid, gid, 1)) };
        let port = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(port, port, 20), 0);
        assert_ne!(publish_image(&mut root, 1, b"root"), 0);
        let (mut child, _) = worker(&mut root, port, 2);
        if (pid, uid, gid) != (1, 0, 0) {
            assert_ne!(publish_image(&mut child, 2, b"child"), 0);
            assert_ne!(phase3_boot_mark_foreground_v1(&root, 2, 501, 501, 2), 0);
            continue;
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

fn foreground(task: &mut Task, pid: u32) -> Option<(u32, [u32; 4])> {
    let mut audit = [u32::MAX; 4];
    let id = unsafe { phase3_boot_foreground_task_v1(task, pid, &mut audit) };
    if id == 0 {
        assert_eq!(audit, [0; 4]);
        return None;
    }
    Some((id, audit))
}

#[test]
fn boot_bootstrap_launch_audit_is_read_only_and_generation_bound() {
    use windows_sys::Win32::System::Threading::{CreateEventW, SetEvent};
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let port = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(port, port, 20), 0);
    let (mut broker, _) = proxy(&mut root, port, 0, 0, 0).unwrap();
    assert_eq!(phase3_boot_exec(&mut broker, 3), 0);
    assert_eq!(publish_image(&mut broker, 3, b"service"), 0);
    let (mut child, _) = worker(&mut root, port, 4);
    let audit = BootAudit { pid: 4, uid: 501, gid: 501, version: 4 };
    let bind = |root: &mut Task, pid, version| unsafe {
        // A manual-reset event models a process handle signalled on exit.
        let event = CreateEventW(std::ptr::null(), 1, 0, std::ptr::null());
        assert_eq!(phase3_boot_file_worker_v1(root, pid, version, event), 1);
        event
    };
    let seed = |task: &Task, a: BootAudit| unsafe {
        phase3_boot_seed_image_v1(task, &a, b"seed".as_ptr(), 4)
    };
    assert_ne!(seed(&root, audit), 0);
    let event = bind(&mut root, 4, 4);
    assert_ne!(seed(&child, audit), 0);
    assert_ne!(seed(&root, BootAudit { version: 5, ..audit }), 0);
    assert_eq!(seed(&root, audit), 0);
    assert_ne!(seed(&root, audit), 0);
    assert!(broker.0.launch_task(4, 0).is_err());
    assert_eq!(phase3_boot_enable_task_name_broker_v1(&mut broker), 0);
    for pid in [0, 1, 2, u32::MAX] { assert!(broker.0.launch_task(pid, 0).is_err()); }
    let id = child.0.pid();
    assert_eq!(broker.0.launch_task(4, 0), Ok((id, audit, vec![])));
    assert_eq!(broker.0.launch_task(4, 4), Ok((id, audit, b"seed".to_vec())));
    assert!(broker.0.launch_task(4, 5).is_err());
    assert_eq!(publish_image(&mut child, 4, b"worker"), 0);
    assert_eq!(broker.0.launch_task(4, 4), Ok((id, audit, b"worker".to_vec())));
    assert_eq!(foreground(&mut broker, 4), None);
    assert_eq!(peer_image(&mut broker, 4, 4, 16), None);
    assert_eq!(broker.0.last_sender(), 0);
    assert_eq!(broker.0.last_boot_audit(), None);
    assert_ne!(unsafe { SetEvent(event) }, 0);
    assert!(broker.0.launch_task(4, 0).is_err());
    assert!(broker.0.launch_task(4, 4).is_err());
    assert_eq!(phase3_boot_exec(&mut broker, 5), 0);
    assert_eq!(publish_image(&mut broker, 5, b"new"), 0);
    assert!(broker.0.launch_task(4, 0).is_err());
}

#[test]
fn mobile_proxy_needs_first_exec_and_supervisor_approval() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let port = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(port, port, 20), 0);
    let (mut child, _) = proxy(&mut root, port, 0, 0, 0).unwrap();
    assert_eq!(phase3_boot_drop_ids_v1(&mut child, 0, 501), 0);
    assert_eq!(phase3_boot_drop_ids_v1(&mut child, 501, 501), 0);
    assert_ne!(phase3_boot_mark_foreground_v1(&root, 2, 501, 501, 2), 0);
    assert_eq!(phase3_boot_exec(&mut child, 3), 0);
    assert_ne!(phase3_boot_mark_foreground_v1(&child, 2, 501, 501, 3), 0);
    assert_ne!(phase3_boot_mark_foreground_v1(&root, 2, 501, 501, 2), 0);
    assert_eq!(phase3_boot_mark_foreground_v1(&root, 2, 501, 501, 3), 0);
    assert_ne!(phase3_boot_mark_foreground_v1(&root, 2, 501, 501, 3), 0);
    assert_eq!(phase3_boot_exec(&mut child, 4), 0);
    assert_ne!(phase3_boot_mark_foreground_v1(&root, 2, 501, 501, 4), 0);
}

#[test]
fn boot_bootstrap_foreground_requires_verified_proxy_exec_and_parent_approval() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let port = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(port, port, 20), 0);
    let (mut broker, _) = proxy(&mut root, port, 0, 0, 0).unwrap();
    let (mut app, _) = worker(&mut root, port, 4);
    let (mut sibling, _) = worker(&mut root, port, 5);
    assert_eq!(publish_image(&mut broker, 2, b"proxy"), 0);
    assert_ne!(phase3_boot_enable_task_name_broker_v1(&mut broker), 0);
    assert_eq!(phase3_boot_exec(&mut broker, 3), 0);
    assert_ne!(phase3_boot_enable_task_name_broker_v1(&mut broker), 0);
    assert_eq!(publish_image(&mut broker, 3, b"service"), 0);
    assert_eq!(publish_image(&mut sibling, 5, b"service"), 0);
    assert_ne!(phase3_boot_enable_task_name_broker_v1(&mut root), 0);
    assert_ne!(phase3_boot_enable_task_name_broker_v1(&mut sibling), 0);
    assert_ne!(phase3_boot_mark_foreground_v1(&broker, 4, 501, 501, 4), 0);
    assert_ne!(phase3_boot_mark_foreground_v1(&app, 4, 501, 501, 4), 0);
    for (pid, uid, gid, version) in [(1, 0, 0, 1), (2, 0, 0, 3), (4, 0, 501, 4),
                                    (4, 501, 0, 4), (4, 501, 501, 5), (9, 501, 501, 4)] {
        assert_ne!(phase3_boot_mark_foreground_v1(&root, pid, uid, gid, version), 0);
    }
    assert_eq!(phase3_boot_mark_foreground_v1(&root, 4, 501, 501, 4), 0);
    assert_ne!(phase3_boot_mark_foreground_v1(&root, 4, 501, 501, 4), 0);
    assert_eq!(foreground(&mut broker, 4), None);
    assert_eq!(phase3_boot_enable_task_name_broker_v1(&mut broker), 0);
    for pid in [0, 1, 2, 5, u32::MAX] {
        assert_eq!(foreground(&mut broker, pid), None);
    }
    assert_eq!(foreground(&mut root, 4), None);
    assert_eq!(foreground(&mut sibling, 4), None);
    assert_eq!(foreground(&mut app, 4), None);
    // Launchd's completed grant precedes the app's first publication and message.
    let expected = Some((app.0.pid(), [4, 501, 501, 4]));
    assert_eq!(foreground(&mut broker, 4), expected);
    // Before the foreground app publishes its image, peer_image stays unavailable.
    assert!(peer_image(&mut broker, 4, 4, 16).is_none());
    assert_eq!(publish_image(&mut app, 4, b"app"), 0);
    assert_eq!(foreground(&mut broker, 4), expected);
    assert_eq!(broker.0.last_boot_audit(), None);
    assert_eq!(broker.0.last_sender(), 0);
    // TaskNameBroker can audit the published foreground app before its first IPC,
    // strictly matching PID and audit version; non-brokers and wrong versions fail.
    assert_eq!(peer_image(&mut broker, 4, 4, 16), Some(b"app".to_vec()));
    assert!(peer_image(&mut broker, 4, 5, 16).is_none());
    assert!(peer_image(&mut sibling, 4, 4, 16).is_none());
    assert!(peer_image(&mut app, 2, 3, 16).is_none());
    assert_eq!(phase3_boot_exec(&mut app, 6), 0);
    assert_eq!(publish_image(&mut app, 6, b"replacement"), 0);
    assert_ne!(phase3_boot_mark_foreground_v1(&root, 4, 501, 501, 4), 0);
    assert_ne!(phase3_boot_mark_foreground_v1(&root, 4, 501, 501, 6), 0);
    assert_eq!(foreground(&mut broker, 4), None);
    assert!(peer_image(&mut broker, 4, 4, 16).is_none());
    assert!(peer_image(&mut broker, 4, 6, 16).is_none());
}

#[test]
fn boot_bootstrap_foreground_expires_on_exit_pid_reuse_and_broker_exec() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let port = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(port, port, 20), 0);
    let (mut broker, _) = proxy(&mut root, port, 0, 0, 0).unwrap();
    assert_eq!(phase3_boot_exec(&mut broker, 3), 0);
    assert_eq!(publish_image(&mut broker, 3, b"service"), 0);
    assert_eq!(phase3_boot_enable_task_name_broker_v1(&mut broker), 0);
    let baseline = root.0.stats().unwrap().tasks;
    let (app, _) = worker(&mut root, port, 4);
    assert_eq!(phase3_boot_mark_foreground_v1(&root, 4, 501, 501, 4), 0);
    let original = app.0.pid();
    assert_eq!(foreground(&mut broker, 4), Some((original, [4, 501, 501, 4])));
    drop(app);
    let deadline = Instant::now() + Duration::from_secs(2);
    while root.0.stats().unwrap().tasks != baseline {
        assert!(Instant::now() < deadline, "foreground worker did not detach");
        std::thread::yield_now();
    }
    assert_eq!(foreground(&mut broker, 4), None);
    let (replacement, _) = worker(&mut root, port, 4);
    assert_ne!(replacement.0.pid(), original);
    assert_eq!(foreground(&mut broker, 4), None);
    assert_eq!(phase3_boot_mark_foreground_v1(&root, 4, 501, 501, 4), 0);
    assert_eq!(foreground(&mut broker, 4), Some((replacement.0.pid(), [4, 501, 501, 4])));
    assert_eq!(phase3_boot_exec(&mut broker, 5), 0);
    assert_eq!(publish_image(&mut broker, 5, b"replacement"), 0);
    assert_ne!(phase3_boot_enable_task_name_broker_v1(&mut broker), 0);
    assert_eq!(foreground(&mut broker, 4), None);
}

#[test]
fn boot_bootstrap_foreground_reply_checks_all_three_live_images_without_granting_peers() {
    for replaced in ["receiver", "issuer", "app", "reused"] {
        let mut rpc = Rpc::queued_with_server(|root, bootstrap| {
            let (mut service, port) = proxy(root, bootstrap, 0, 0, 0).unwrap();
            assert_eq!(phase3_boot_exec(&mut service, 4), 0);
            assert_eq!(publish_image(&mut service, 4, b"broker"), 0);
            (service, port)
        });
        let baseline = rpc.root.0.stats().unwrap().tasks;
        let (mut app, _) = worker(&mut rpc.root, rpc.service, 5);
        let issuer = rpc.server.0.pid();
        let id = app.0.pid();
        let broker = [2, 0, 0, 4];
        let target = [5, 501, 501, 5];
        let valid = |task: &mut Task| {
            phase3_boot_valid_foreground_reply_v1(task, issuer, &broker, id, &target) == 0
        };
        let caller = rpc.caller.0.pid();
        let audit = |[pid, uid, gid, version]: [u32; 4]| BootAudit { pid, uid, gid, version };
        assert_ne!(phase3_boot_enable_foreground_receiver_v1(&mut rpc.root), 0);
        assert_ne!(phase3_boot_enable_foreground_receiver_v1(&mut rpc.server), 0);
        assert_ne!(phase3_boot_enable_foreground_receiver_v1(&mut rpc.caller), 0);
        assert_eq!(publish_image(&mut rpc.caller, 3, b"receiver"), 0);
        assert_eq!(phase3_boot_enable_foreground_receiver_v1(&mut rpc.caller), 0);
        assert_ne!(phase3_boot_mark_foreground_v1(&rpc.root, 3, 501, 501, 3), 0);
        if replaced != "app" {
            assert_eq!(phase3_boot_mark_foreground_v1(&rpc.root, 5, 501, 501, 5), 0);
        }
        if replaced != "issuer" {
            assert_eq!(phase3_boot_enable_task_name_broker_v1(&mut rpc.server), 0);
        }
        assert!(!valid(&mut rpc.caller));
        let once = rpc.claim();
        send_header(&mut rpc.server, [18, 24, once, 0, 0, 0x201]);
        assert!(!valid(&mut rpc.caller));
        let receiver = &mut *rpc.caller;
        assert_eq!(receiver.0.mach_msg(&mut receiver.1, 0, 0, BUF, 64, rpc.reply, 0x102, 0), 0);
        if replaced == "app" {
            assert!(!valid(receiver));
            assert_eq!(phase3_boot_mark_foreground_v1(&rpc.root, 5, 501, 501, 5), 0);
        } else if replaced == "issuer" {
            assert!(!valid(receiver));
            assert_eq!(phase3_boot_enable_task_name_broker_v1(&mut rpc.server), 0);
        }
        assert!(valid(receiver));
        assert!(foreground(receiver, 5).is_none());
        assert_eq!(publish_image(&mut app, 5, b"app"), 0);
        assert_ne!(phase3_boot_enable_foreground_receiver_v1(&mut app), 0);
        assert!(valid(receiver));
        assert!(peer_image(receiver, 5, 5, 16).is_none());
        assert_eq!(peer_image(&mut rpc.server, 5, 5, 16), Some(b"app".to_vec()));
        assert_eq!(receiver.0.last_sender(), issuer);
        assert_eq!(receiver.0.last_boot_audit(), Some(audit(broker)));
        assert!(!valid(&mut app) && !valid(&mut rpc.server) && !valid(&mut rpc.root));
        for index in 0..4 {
            let (mut bad_broker, mut bad_target) = (broker, target);
            bad_broker[index] ^= 1;
            bad_target[index] ^= 1;
            assert_ne!(phase3_boot_valid_foreground_reply_v1(receiver, issuer, &bad_broker, id, &target), 0);
            assert_ne!(phase3_boot_valid_foreground_reply_v1(receiver, issuer, &broker, id, &bad_target), 0);
        }
        for (source, subject) in [(caller, id), (id, issuer), (issuer, caller), (issuer, issuer), (0, id), (issuer, 0)] {
            assert_ne!(phase3_boot_valid_foreground_reply_v1(receiver, source, &broker, subject, &target), 0);
        }
        match replaced {
            "receiver" => {
                assert_eq!(phase3_boot_exec(receiver, 6), 0);
                assert_eq!(publish_image(receiver, 6, b"receiver"), 0);
                assert_ne!(phase3_boot_enable_foreground_receiver_v1(receiver), 0);
            }
            "issuer" => assert_eq!(phase3_boot_exec(&mut rpc.server, 6), 0),
            "app" => assert_eq!(phase3_boot_exec(&mut app, 6), 0),
            _ => {
                drop(app);
                let deadline = Instant::now() + Duration::from_secs(2);
                while rpc.root.0.stats().unwrap().tasks != baseline {
                    assert!(Instant::now() < deadline, "foreground worker did not detach");
                    std::thread::yield_now();
                }
                assert!(!valid(receiver));
                let (replacement, _) = worker(&mut rpc.root, rpc.service, 5);
                assert_ne!(replacement.0.pid(), id);
                assert_eq!(phase3_boot_mark_foreground_v1(&rpc.root, 5, 501, 501, 5), 0);
                assert!(!valid(receiver));
            }
        }
        assert!(!valid(receiver));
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
