// SPDX-License-Identifier: GPL-3.0-only
// The two workers have separate task spaces and communicate over real pipes.
struct Rpc {
    root: Box<Task>,
    server: Box<Task>,
    caller: Box<Task>,
    service: u32,
    parent: u32,
    listener: u32,
    reply: u32,
}

fn send_header(task: &mut Task, words: [u32; 6]) {
    for (i, word) in words.into_iter().enumerate() {
        assert!(task.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
    }
    assert_eq!(task.0.mach_msg(&mut task.1, BUF, 24, 0, 0, 0, 0x11, 0), 0);
}

impl Rpc {
    fn queued() -> Self {
        Self::queued_with_server(|root, bootstrap| worker(root, bootstrap, 2))
    }

    fn queued_with_server(start: impl FnOnce(&mut Task, u32) -> (Box<Task>, u32)) -> Self {
        let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
        let bootstrap = root.0.allocate(1).unwrap();
        let service = root.0.allocate(1).unwrap();
        assert_eq!(root.0.insert(bootstrap, bootstrap, 20), 0);
        assert_eq!(root.0.insert(service, service, 20), 0);
        let (mut server, parent) = start(&mut root, bootstrap);
        let inbox = server.0.allocate(1).unwrap();
        assert_eq!(send_right(&mut server, parent, inbox, 20, 0x100), 0);
        let forward = received_right(&mut root, bootstrap);
        assert_eq!(send_right(&mut root, forward, service, 16, 0x101), 0);
        let listener = received_right(&mut server, inbox);
        let (mut caller, target) = worker(&mut root, service, 3);
        let reply = caller.0.allocate(1).unwrap();
        send_header(&mut caller, [0x1513, 24, target, reply, 0, 0x200]);
        Self { root, server, caller, service, parent, listener, reply }
    }

    fn claim(&mut self) -> u32 {
        let task = &mut *self.server;
        assert_eq!(task.0.mach_msg(&mut task.1, 0, 0, BUF, 64, self.listener, 0x102, 0), 0);
        assert_eq!(task.0.last_boot_audit(), Some(BootAudit { pid: 3, uid: 501, gid: 501, version: 3 }));
        let once = task.1.read_u32(BUF + 8).unwrap();
        assert_eq!(task.0.port_type(once), Ok(1 << 18));
        once
    }
}

fn empty_queue(task: &mut Task, port: u32) {
    assert_eq!(task.0.mach_msg(&mut task.1, 0, 0, BUF, 64, port, 0x102, 0), 0x10004003);
}

#[test]
fn expanded_boot_rpc_queued_before_service_start() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v4(1, 0, 0, 1, 1)) };
    let bootstrap = root.0.allocate(1).unwrap();
    let service = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(bootstrap, bootstrap, 20), 0);
    assert_eq!(root.0.insert(service, service, 20), 0);
    let (mut caller, target) = worker(&mut root, service, 2);
    let reply = caller.0.allocate(1).unwrap();
    let mut elapsed = Vec::new();
    for pid in 3..67 {
        // The client sends before the server exists. Hand off the receive right,
        // verify the authenticated request, then return the real send-once reply.
        send_header(&mut caller, [0x1513, 24, target, reply, 0, 0x40000000]);
        let begin = Instant::now();
        let (mut server, parent) = worker(&mut root, bootstrap, pid);
        let inbox = server.0.allocate(1).unwrap();
        assert_eq!(send_right(&mut server, parent, inbox, 20, 0x100), 0);
        let forward = received_right(&mut root, bootstrap);
        assert_eq!(send_right(&mut root, forward, service, 16, 0x101), 0);
        let listener = received_right(&mut server, inbox);
        assert_eq!(server.0.mach_msg(&mut server.1, 0, 0, BUF, 64, listener, 0x102, 0), 0);
        assert_eq!(server.0.last_boot_audit().unwrap().pid, 2);
        let once = server.1.read_u32(BUF + 8).unwrap();
        send_header(&mut server, [18, 24, once, 0, 0, 0x40000001]);
        assert_eq!(caller.0.mach_msg(&mut caller.1, 0, 0, BUF, 64, reply, 0x102, 0), 0);
        elapsed.push(begin.elapsed().as_micros());
        assert_eq!(caller.0.last_boot_audit().unwrap().pid, pid);
        assert_eq!(caller.1.read_u32(BUF + 20), Some(0x40000001));
        assert_eq!(send_right(&mut server, parent, listener, 16, 0x102), 0);
        assert_eq!(received_right(&mut root, bootstrap), service);
    }
    elapsed.sort_unstable();
    eprintln!("{} cold server RPCs, median {} us, p95 {} us", elapsed.len(), elapsed[31], elapsed[60]);
}

fn expect_abandoned(task: &mut Task, reply: u32) {
    assert_eq!(task.0.mach_msg(&mut task.1, 0, 0, BUF, 64, reply, 0x102, 2000), 0);
    for (i, word) in [18 << 8, 24, 0, reply, 0, 71].into_iter().enumerate() {
        assert_eq!(task.1.read_u32(BUF + 4 * i as u64), Some(word));
    }
    assert_eq!(task.0.last_sender(), 0);
    assert_eq!(task.0.last_boot_audit(), None);
    empty_queue(task, reply);
}

#[test]
fn boot_bootstrap_send_once_server_exit_before_and_after_receive() {
    for claimed in [false, true] {
        let mut rpc = Rpc::queued();
        let (mut other, _) = worker(&mut rpc.root, rpc.service, 4);
        let unrelated = other.0.allocate(1).unwrap();
        assert_eq!(unrelated, rpc.reply, "the same name denotes a different object in a sibling");
        if claimed { rpc.claim(); }
        // A reply right is entitled to one message even on a full queue.
        assert_eq!(rpc.caller.0.set_qlimit(rpc.reply, 0), 0);
        drop(rpc.server);
        expect_abandoned(&mut rpc.caller, rpc.reply);
        empty_queue(&mut other, unrelated);
    }
}

#[test]
fn boot_bootstrap_send_once_abandonment_and_failed_copyout_are_single_use() {
    for mode in 0..5 {
        let mut rpc = Rpc::queued();
        if mode < 3 {
            let once = rpc.claim();
            let kr = match mode {
                0 => rpc.server.0.deallocate(once),
                1 => rpc.server.0.modify(once, 2, -1),
                _ => rpc.server.0.destroy(once),
            };
            assert_eq!(kr, 0);
            assert_ne!(rpc.server.0.deallocate(once), 0);
        } else {
            let (addr, size, error) = if mode == 3 {
                (BUF, 24, 0x10004004) // Too small without MACH_RCV_LARGE.
            } else {
                (1, 64, 0x10004008) // FinishReceive(false) rolls back the grant.
            };
            assert_eq!(rpc.server.0.mach_msg(&mut rpc.server.1, 0, 0, addr, size, rpc.listener, 0x102, 0), error);
            assert_eq!(rpc.server.0.last_boot_audit(), None);
        }
        expect_abandoned(&mut rpc.caller, rpc.reply);
        drop(rpc.server);
        let deadline = Instant::now() + Duration::from_secs(2);
        while rpc.root.0.stats().unwrap().tasks != 2 {
            assert!(Instant::now() < deadline);
            std::thread::yield_now();
        }
        empty_queue(&mut rpc.caller, rpc.reply);
    }
}

#[test]
fn boot_bootstrap_send_once_typed_null_reply() {
    fn send(task: &mut Task, bits: u32, dest: u32, reply: u32, voucher: u32) -> u32 {
        let words = [bits, 28, dest, reply, voucher, 0x201, 0];
        for (i, word) in words.into_iter().enumerate() {
            assert!(task.1.guest_write_bytes(BUF + 4 * i as u64, &word.to_le_bytes()));
        }
        task.0.mach_msg(&mut task.1, BUF, 28, 0, 0, 0, 0x11, 0)
    }

    let mut ordinary = Task(Client::default(), staging().unwrap(), None);
    let name = ordinary.0.allocate(1).unwrap();
    assert_eq!(ordinary.0.insert(0x70003, name, 21), 0);
    assert_eq!(send(&mut ordinary, 0x1112, 0x70003, 0, 0), 0x10000010);
    assert_eq!(ordinary.0.port_type(0x70003), Ok(1 << 18));

    let mut rpc = Rpc::queued();
    let once = rpc.claim();
    let server = &mut *rpc.server;
    for bits in [0x1111, 0x1113, 0x1212, 0x1312, 0x1512, 0x131112, 0x80001112] {
        assert_eq!(send(server, bits, once, 0, 0), 0x10000010);
    }
    assert_eq!(send(server, 0x1112, once, 0, rpc.parent), 0x10000010);
    assert_eq!(send(server, 0x1112, once, rpc.listener, 0), 0x10000009);
    assert_eq!(send(server, 0x1112, rpc.parent, 0, 0), 0x10000003);
    assert_eq!(send(server, 0x1112, 0, 0, 0), 0x10000003);
    assert_eq!(server.0.port_type(once), Ok(1 << 18));
    empty_queue(&mut rpc.caller, rpc.reply);

    assert_eq!(send(server, 0x1112, once, 0, 0), 0);
    assert_eq!(send(server, 0x1112, once, 0, 0), 0x10000003);
    let caller = &mut *rpc.caller;
    assert_eq!(caller.0.mach_msg(&mut caller.1, 0, 0, BUF, 64, rpc.reply, 0x102, 0), 0);
    for (i, word) in [0x1211, 28, 0, rpc.reply, 0, 0x201, 0].into_iter().enumerate() {
        assert_eq!(caller.1.read_u32(BUF + 4 * i as u64), Some(word));
    }
    assert_eq!(caller.0.port_type(rpc.reply), Ok(1 << 17));
    assert_eq!(caller.0.last_boot_audit(), Some(BootAudit { pid: 2, uid: 501, gid: 501, version: 2 }));
    empty_queue(caller, rpc.reply);
}

#[test]
fn boot_bootstrap_send_once_large_retry_and_actual_reply_do_not_notify() {
    let mut rpc = Rpc::queued();
    assert_eq!(rpc.server.0.mach_msg(&mut rpc.server.1, 0, 0, BUF, 24, rpc.listener, 0x106, 0), 0x10004004);
    empty_queue(&mut rpc.caller, rpc.reply);
    let once = rpc.claim();
    send_header(&mut rpc.server, [18, 24, once, 0, 0, 0x201]);
    assert_ne!(rpc.server.0.destroy(once), 0);
    drop(rpc.server);
    assert_eq!(rpc.caller.0.mach_msg(&mut rpc.caller.1, 0, 0, BUF, 64, rpc.reply, 0x102, 0), 0);
    assert_eq!(rpc.caller.1.read_u32(BUF + 20), Some(0x201));
    assert_eq!(rpc.caller.0.last_boot_audit(), Some(BootAudit { pid: 2, uid: 501, gid: 501, version: 2 }));
    empty_queue(&mut rpc.caller, rpc.reply);
}

#[test]
fn boot_bootstrap_send_once_revoke_forwarder_and_reuse_dead_reply_name() {
    let mut rpc = Rpc::queued();
    let once = rpc.claim();
    assert_eq!(send_right(&mut rpc.server, rpc.parent, once, 18, 0x300), 0);
    empty_queue(&mut rpc.caller, rpc.reply);
    let (kernel, _) = rpc.root.0.local_task().unwrap();
    kernel.revoke_task(rpc.server.0.pid().into());
    expect_abandoned(&mut rpc.caller, rpc.reply);

    let mut rpc = Rpc::queued();
    assert_eq!(rpc.caller.0.destroy(rpc.reply), 0);
    let replacement = rpc.caller.0.allocate(1).unwrap();
    assert_eq!(rpc.caller.0.insert(rpc.reply, replacement, 16), 0);
    assert_eq!(rpc.server.0.destroy(rpc.listener), 0);
    empty_queue(&mut rpc.caller, rpc.reply);
}
