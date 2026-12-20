// SPDX-License-Identifier: GPL-3.0-only
use super::*;

#[test]
fn parked_service_is_exclusive_and_drains_on_last_exit() {
    let kernel = Arc::new(Kernel::default());
    let call = |task, request| match kernel.dispatch(task, request) {
        Reply::Value(v) => v,
        _ => panic!("expected Mach result"),
    };
    let service = "org.test.restart";
    kernel.keep_service(service.into());
    let listener = kernel.attach();
    let client = kernel.attach();
    let check_in = || Request::CheckIn(service.into());
    call(listener, check_in()).unwrap();
    call(listener, Request::CheckIn("unrelated".into())).unwrap();
    let alias = call(client, Request::Lookup(service.into())).unwrap();
    assert_eq!(call(client, check_in()), Err(13));
    kernel.detach(listener);
    assert_eq!(
        call(client, Request::Lookup("unrelated".into())),
        Err(INVALID_NAME)
    );
    assert_eq!(call(client, check_in()), Err(INVALID_RIGHT));

    // No replacement arrives. Include a receive right in the queued
    // message so the test also checks recursive destruction on teardown.
    let rx = call(client, Request::Allocate(1)).unwrap();
    let mut bytes = vec![0; 40];
    message::put(&mut bytes, 0, 0x80000013);
    message::put(&mut bytes, 4, 40);
    message::put(&mut bytes, 8, alias);
    message::put(&mut bytes, 24, 1);
    message::put(&mut bytes, 28, rx);
    bytes[38] = 16;
    let packet = Packet {
        bytes,
        ..Default::default()
    };
    call(client, Request::Send(packet, Some(0), false)).unwrap();
    assert_eq!(kernel.state.lock().unwrap().stats().messages, 1);
    kernel.detach(client);
    let state = kernel.state.lock().unwrap();
    assert_eq!(state.stats(), Stats::default());
    assert!(state.services.is_empty() && state.parked.is_empty());
}

// These tests construct wire packets directly. WSM and the iNT DLL share
// this endpoint, including receipt confirmation and cleanup on disconnect.
fn value(kernel: &Arc<Kernel>, task: Id, request: Request) -> Kr<u32> {
    match kernel.dispatch(task, request) {
        Reply::Value(v) => v,
        _ => panic!("expected Mach result"),
    }
}

fn packet(words: &[u32]) -> Packet {
    Packet {
        bytes: words.iter().flat_map(|word| word.to_le_bytes()).collect(),
        ..Default::default()
    }
}

#[test]
fn managed_restart_preserves_only_authorized_messages() {
    const SIZE: usize = 16 * 1024 * 1024;
    let name = "org.test.restart.shared";
    let kernel = Arc::new(Kernel::default());
    kernel.manage(name.into());
    let listen = || {
        let task = kernel.attach_with_access(Access::Listener(name.into()));
        let rx = value(&kernel, task, Request::CheckIn(name.into())).unwrap();
        (task, rx)
    };
    let connect = || {
        let task = kernel.attach_with_access(Access::Client(vec![name.into()].into()));
        let dest = value(&kernel, task, Request::Lookup(name.into())).unwrap();
        (task, dest)
    };
    let (survivor, persistent_dest) = connect();
    let (mut listener, _) = listen();
    let generation = || value(&kernel, survivor, Request::ServiceGeneration(true));
    let stats = || kernel.state.lock().unwrap().stats();
    let baseline = stats();
    for round in 0..3 {
        let old = generation().unwrap();
        let (revoked, dest) = connect();
        let send = |task, message| {
            value(&kernel, task, Request::Send(message, Some(0), false)).unwrap();
        };
        send(survivor, packet(&[19, 24, persistent_dest, 0, 0, 10]));

        // The revoked request carries both a receive right and an OOL
        // mapping. Removing the queue entry must release both resources.
        let moved = value(&kernel, revoked, Request::Allocate(1)).unwrap();
        let mapping = SharedMapping::create(SIZE).unwrap();
        let section = mapping.name().to_owned();
        let mut body = packet(&[
            0x8000_0013,
            56,
            dest,
            0,
            0,
            11,
            2,
            moved,
            0,
            16 << 16,
            0,
            0,
            0x0100_0100,
            SIZE as u32,
        ]);
        body.mappings.push(section.clone());
        send(revoked, body);
        drop(mapping);
        assert_eq!(stats().mappings, 1);
        kernel.detach(listener);
        assert_eq!(generation(), Err(INVALID_RIGHT));
        send(survivor, packet(&[19, 24, persistent_dest, 0, 0, 12]));
        assert_eq!(stats().messages, 3);
        assert!(SharedMapping::open(&section, SIZE).is_ok());
        kernel.revoke_task(revoked);
        assert_eq!(stats().messages, 2);
        assert_eq!(stats().mappings, 0);
        assert!(SharedMapping::open(&section, SIZE).is_err());
        assert_eq!(value(&kernel, revoked, Request::Pid), Err(INVALID_NAME));

        let (replacement, rx) = listen();
        listener = replacement;
        assert_ne!(generation().unwrap(), old);
        for expected in [10, 12] {
            let Reply::Message(body, _, sender, _) =
                kernel.dispatch(listener, Request::Receive(rx, 64, Some(0), 0))
            else {
                panic!("missing queued request");
            };
            assert_eq!(sender, survivor as u32);
            assert_eq!(message::word(&body.bytes, 20), expected);
            value(&kernel, listener, Request::FinishReceive(true)).unwrap();
        }
        let after = stats();
        eprintln!("managed restart round={round} before={baseline:?} after={after:?}");
        assert_eq!(after, baseline);
    }
    kernel.detach(listener);
    kernel.detach(survivor);
    assert_eq!(stats(), Stats::default());
}

#[test]
fn managed_rights_cannot_be_forwarded_as_reply_inline_or_ool() {
    let kernel = Arc::new(Kernel::default());
    let name = "org.test.grants";
    kernel.manage(name.into());
    let task = kernel.attach_with_access(Access::Client(vec![name.into()].into()));
    let call = |req| value(&kernel, task, req);
    let dest = call(Request::Lookup(name.into())).unwrap();
    let mut array = packet(&[0x8000_0013, 44, dest, 0, 0, 0, 1, 0, 0, 0x0211_0100, 1]);
    array.ports.push(dest);
    for message in [
        packet(&[0x1113, 24, dest, dest, 0, 0]),
        packet(&[0x8000_0013, 40, dest, 0, 0, 0, 1, dest, 0, 17 << 16]),
        array,
    ] {
        assert_eq!(
            call(Request::Send(message, Some(0), false)),
            Err(SEND_INVALID_RIGHT)
        );
        assert_eq!(call(Request::Refs(dest, 0)), Ok(1));
    }
    assert_eq!(kernel.state.lock().unwrap().stats().messages, 0);
    kernel.detach(task);
}
