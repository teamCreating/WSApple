// SPDX-License-Identifier: GPL-3.0-only
#[test]
fn boot_bootstrap_copy_of_dead_send_is_a_sentinel_not_a_grant() {
    let mut root = unsafe { Box::from_raw(phase3_boot_root_v3(1, 0, 0, 1)) };
    let service = root.0.allocate(1).unwrap();
    assert_eq!(root.0.insert(service, service, 20), 0);
    let (mut child, target) = worker(&mut root, service, 2);
    let inbox = child.0.allocate(1).unwrap();
    assert_eq!(send_right(&mut child, target, inbox, 20, 1), 0);
    let back = received_right(&mut root, service);
    let fence = root.0.allocate(1).unwrap();
    assert_eq!(send_right(&mut root, back, fence, 20, 2), 0);
    let dead = received_right(&mut child, inbox);
    assert_eq!(root.0.destroy(fence), 0);
    assert_eq!(child.0.refs(dead, 4), Ok(1));
    for (name, kind) in [(dead, 16), (dead, 17), (dead, 18), (dead, 20), (dead, 21), (0x7fffff03, 19)] {
        assert_eq!(send_right(&mut child, target, name, kind, 4), 0x1000000a);
    }
    assert_eq!(send_right(&mut child, dead, inbox, 20, 5), 0x10000003);
    empty_queue(&mut root, service);
    assert_eq!(root.0.set_qlimit(service, 0), 0);
    assert_eq!(send_right(&mut child, target, dead, 19, 6), 0x10000004);
    assert_eq!(root.0.set_qlimit(service, 5), 0);
    for _ in 0..2 {
        assert_eq!(send_right(&mut child, target, dead, 19, 7), 0);
        assert_eq!(received_right(&mut root, service), u32::MAX);
        assert_eq!(root.1.read_u32(BUF + 36), Some(17 << 16));
        assert_eq!(child.0.refs(dead, 4), Ok(1));
    }
    assert_eq!(child.0.deallocate(dead), 0);
    assert_eq!(send_right(&mut child, target, dead, 19, 8), 0x1000000a);
    empty_queue(&mut root, service);

    let mut plain = Task(Client::local(Arc::new(Kernel::default())), staging().unwrap(), None);
    let dest = plain.0.allocate(1).unwrap();
    let port = plain.0.allocate(1).unwrap();
    assert_eq!(plain.0.insert(dest, dest, 20), 0);
    assert_eq!(plain.0.insert(port, port, 20), 0);
    assert_eq!(plain.0.modify(port, 1, -1), 0);
    assert_eq!(plain.0.refs(port, 4), Ok(1));
    assert_eq!(send_right(&mut plain, dest, port, 19, 9), 0x1000000a);
}
