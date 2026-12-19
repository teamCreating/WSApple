// SPDX-License-Identifier: GPL-3.0-only
use std::process::{Child, Command};
use std::time::{Duration, Instant};
use windows_sys::Win32::Foundation::CloseHandle;
use windows_sys::Win32::System::Threading::{
    GetProcessHandleCount, OpenProcess, PROCESS_QUERY_INFORMATION,
};
use wsapple_ipc::{
    ipc::Client,
    session::Session,
    vm::{GUEST_PAGE_SIZE, VmSpace},
};

struct Worker(Child);
impl Drop for Worker {
    fn drop(&mut self) {
        let _ = self.0.kill();
        let _ = self.0.wait();
    }
}

// As in WSM tests/phase3_ipc.rs, track kernel handles as well as IPC counters.
fn handles(pid: u32) -> u32 {
    unsafe {
        let process = OpenProcess(PROCESS_QUERY_INFORMATION, 0, pid);
        assert!(!process.is_null());
        let mut count = 0;
        let ok = GetProcessHandleCount(process, &mut count);
        CloseHandle(process);
        assert_ne!(ok, 0);
        count
    }
}

fn until(label: &str, mut ready: impl FnMut() -> bool) {
    let start = Instant::now();
    while !ready() {
        assert!(start.elapsed() < Duration::from_secs(10), "{label} timeout");
        std::thread::sleep(Duration::from_millis(3));
    }
}

fn expect(worker: &mut Worker, code: i32) {
    until("worker", || {
        let Some(status) = worker.0.try_wait().unwrap() else {
            return false;
        };
        assert_eq!(status.code(), Some(code), "{status}");
        true
    });
}

// A native Rust client talks to the same unmodified guest server as the
// two C++ hosts. Both directions cross the daemon and an actual DLL boundary.
fn interop(session: &Session, mut listener: Worker) {
    let mut client = Client::connect(session.connect().unwrap()).unwrap();
    let mut vm = VmSpace::new();
    let buf = vm.map_anon(0, GUEST_PAGE_SIZE, 3, false).unwrap();
    let size = 16 << 20;
    let src = vm.map_anon(0, size, 3, false).unwrap();
    for i in 0..size / GUEST_PAGE_SIZE {
        assert!(vm.guest_write_bytes(src + i * GUEST_PAGE_SIZE, &[(i + 1) as u8]));
    }
    let reply = client.allocate(1).unwrap();
    let mut port = 0;
    until("iOS check-in", || {
        assert!(listener.0.try_wait().unwrap().is_none());
        port = client.lookup("org.iuwp.echo").unwrap_or(0);
        port != 0
    });
    let mut rpc = |words: &[u32], id| {
        let bytes: Vec<_> = words.iter().flat_map(|x| x.to_le_bytes()).collect();
        assert!(vm.guest_write_bytes(buf, &bytes));
        assert_eq!(
            client.mach_msg(
                &mut vm,
                buf,
                bytes.len() as u32,
                buf,
                128,
                reply,
                0x103,
                10000
            ),
            0
        );
        assert_eq!(vm.read_u32(buf + 20), Some(id));
        assert_ne!(client.last_sender(), 0);
        assert_ne!(client.last_sender(), client.pid());
        (
            vm.read_u32(buf + 24),
            vm.read_u64(buf + 28),
            vm.read_u32(buf + 40),
        )
    };
    let (answer, marker, _) = rpc(&[0x1513, 28, port, reply, 0, 77, 1234], 78);
    assert_eq!(answer, Some(1235));
    assert_eq!(marker.unwrap() as u32, 5678);
    let (count, target, length) = rpc(
        &[
            0x80001513,
            44,
            port,
            reply,
            0,
            79,
            1,
            src as u32,
            (src >> 32) as u32,
            0x01000100,
            size as u32,
        ],
        80,
    );
    assert_eq!((count, length), (Some(1), Some(17)));
    let mut data = [0; 18];
    assert!(vm.guest_read_bytes(target.unwrap(), &mut data));
    assert_eq!([data[0], data[16], data[17]], [42, 43, 0]);
    assert_eq!(vm.read_u32(src), Some(1));
    expect(&mut listener, 77);
}

fn main() {
    let program = std::env::args_os()
        .nth(1)
        .unwrap_or_else(|| "./phase3-sessiond.exe".into());
    let session = Session::start(&program).unwrap();
    println!("C ABI workers using {program:?}");
    let mut observer = Client::connect(session.connect().unwrap()).unwrap();
    let baseline = observer.stats().unwrap();
    let run = |host, role| {
        Worker(
            session
                .configure(&mut Command::new(host))
                .env("IUWP_IPC_SERVICE", "org.iuwp.echo")
                .arg("echo-arm64")
                .arg(role)
                .spawn()
                .unwrap(),
        )
    };
    interop(&session, run("./uc.exe", "server"));
    until("interop cleanup", || observer.stats().unwrap() == baseline);
    println!("Rust -> iNT C ABI: RPC, 16 MiB snapshot and partial-page reply passed");
    if std::env::args_os().nth(2).as_deref() == Some(std::ffi::OsStr::new("--interop")) {
        return;
    }
    let wait_for_service = || {
        let mut probe = Client::connect(session.connect().unwrap()).unwrap();
        until("check-in", || probe.lookup("org.iuwp.echo").is_ok());
    };
    for (server, client) in [("./uc.exe", "./probe.exe"), ("./probe.exe", "./uc.exe")] {
        let mut listener = run(server, "server");
        wait_for_service();
        let mut caller = run(client, "client");
        expect(&mut listener, 77);
        expect(&mut caller, 78);
        until("normal cleanup", || observer.stats().unwrap() == baseline);
        println!(
            "{client} -> {server}: reply, send-once exhaustion, 16 MiB OOL and cleanup passed"
        );

        let before = handles(session.id());
        let mut listener = run(server, "s!");
        wait_for_service();
        let mut caller = run(client, "c!");
        until("orphan message", || {
            assert!(listener.0.try_wait().unwrap().is_none());
            assert!(caller.0.try_wait().unwrap().is_none());
            let stats = observer.stats().unwrap();
            stats.messages > baseline.messages && stats.mappings == baseline.mappings + 1
        });
        listener.0.kill().unwrap();
        assert!(!listener.0.wait().unwrap().success());
        expect(&mut caller, 79);
        until("forced exit cleanup", || {
            observer.stats().unwrap() == baseline && handles(session.id()) <= before
        });
        println!(
            "baseline={baseline:?} final={:?} handles={before}->{}",
            observer.stats().unwrap(),
            handles(session.id())
        );
        println!(
            "{client} -> {server}: forced exit, port-set dead name, queue, mapping and handle cleanup passed"
        );
    }
}
