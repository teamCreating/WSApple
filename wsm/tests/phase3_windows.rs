//! Controlled pre-composition sample. The fixture supplies stacking, bounds,
//! document ownership and input ports. A desktop scanout cannot supply them.
#![cfg(all(windows, target_arch = "x86_64"))]

use wsm::{
    ipc::Client,
    session::Session,
    surface::SurfaceDesc,
    vm::{GUEST_PAGE_SIZE, VmSpace},
};

struct Window {
    pid: u32,
    surface: u32,
    parent: Option<u32>,
    bounds: [u32; 4],
    receive: u32,
    send: u32,
}

#[test]
fn controlled_document_surfaces_and_pointer_delivery() {
    let session = Session::start(env!("CARGO_BIN_EXE_wsm-sessiond")).unwrap();
    let connect = || Client::connect(session.connect().unwrap()).unwrap();
    let mut apps = [connect(), connect()];
    let mut display = connect();
    let baseline = display.stats().unwrap();
    let mut vm = VmSpace::new();
    let buf = vm.map_anon(0, GUEST_PAGE_SIZE, 3, false).unwrap();

    let mut window = |app: usize, bounds: [u32; 4], color: u32, parent| {
        let producer = &mut apps[app];
        let [_, _, width, height] = bounds;
        let surface = producer
            .create_surface(SurfaceDesc::bgra(width, height))
            .unwrap();
        let addr = vm.import_shared(surface.mapping).unwrap();
        let pixels = color.to_le_bytes().repeat((width * height) as usize);
        producer.lock_surface(surface.id, 0).unwrap();
        assert!(vm.guest_write_bytes(addr, &pixels));
        producer.swap_surface(surface.id).unwrap();
        vm.unmap(addr, GUEST_PAGE_SIZE);

        let receive = producer.allocate(1).unwrap();
        let name = format!("input-{}", surface.id);
        assert_eq!(producer.publish(&name, receive), 0);
        let send = display.lookup(&name).unwrap();
        let frame = display.acquire_frame(1000).unwrap().unwrap();
        assert_eq!((frame.producer_pid, frame.id), (producer.pid(), surface.id));
        assert_eq!(frame.desc, surface.desc);
        let mut readback = vec![0; frame.len()];
        frame.copy_pixels(&mut readback).unwrap();
        assert_eq!(readback, pixels);
        Window {
            pid: frame.producer_pid,
            surface: frame.id,
            parent,
            bounds,
            receive,
            send,
        }
    };

    let back = window(1, [0, 0, 8, 8], 0xff11_2233, None);
    let first = window(0, [1, 1, 4, 4], 0xff44_5566, None);
    let second = window(0, [3, 2, 4, 4], 0xff77_8899, None);
    let sheet = window(0, [4, 3, 2, 2], 0xffaa_bbcc, Some(second.surface));
    assert_ne!(back.pid, first.pid);
    assert_ne!(first.surface, second.surface);
    let windows = [back, first, second, sheet];

    // Back to front. A document-modal sheet blocks only its own document.
    // Hide it for the final click at the overlap of both documents.
    for (visible, x, y, expected) in [
        (4, 0, 0, Some(0)),
        (4, 1, 2, Some(1)),
        (4, 5, 4, Some(3)),
        (4, 3, 2, None),
        (3, 3, 2, Some(2)),
    ] {
        let stack = &windows[..visible];
        let hit = stack.iter().rev().find(|w| {
            let [left, top, width, height] = w.bounds;
            (left..left + width).contains(&x) && (top..top + height).contains(&y)
        });
        if let Some(w) = hit.filter(|w| !stack.iter().any(|s| s.parent == Some(w.surface))) {
            let local = [x - w.bounds[0], y - w.bounds[1]];
            let words = [19, 32, w.send, 0, 0, w.surface, local[0], local[1]];
            for (i, word) in words.into_iter().enumerate() {
                assert!(vm.write_u32(buf + 4 * i as u64, word));
            }
            assert_eq!(display.mach_msg(&mut vm, buf, 32, 0, 0, 0, 0x11, 0), 0);
        }
        for (i, w) in windows.iter().enumerate() {
            let owner = apps.iter_mut().find(|app| app.pid() == w.pid).unwrap();
            if Some(i) != expected {
                assert_eq!(owner.peek_port(w.receive), Ok(None));
                continue;
            }
            let dst = buf + 128;
            let kr = owner.mach_msg(&mut vm, 0, 0, dst, 128, w.receive, 0x102, 0);
            assert_eq!(kr, 0);
            assert_eq!(vm.read_u32(dst + 20), Some(w.surface));
            assert_eq!(vm.read_u32(dst + 24), Some(x - w.bounds[0]));
            assert_eq!(vm.read_u32(dst + 28), Some(y - w.bounds[1]));
            println!(
                "controlled click ({x},{y}) pid={} surface={}",
                w.pid, w.surface
            );
        }
    }
    for w in windows {
        let owner = apps.iter_mut().find(|app| app.pid() == w.pid).unwrap();
        owner.release_surface(w.surface).unwrap();
        assert_eq!(display.deallocate(w.send), 0);
        assert_eq!(owner.destroy(w.receive), 0);
    }
    assert_eq!(display.stats().unwrap(), baseline);
}
