// SPDX-License-Identifier: GPL-3.0-only
//! Private system bootstrap. Host-supplied identities and inherited send
//! rights are committed together under the session lock.
use super::*;

// One private pipe worker per boot task. Keep diagnostics off the kernel
// lock and omit names, object IDs and payloads from the host trace.
#[derive(Default)]
struct PollWindow {
    pid: u32,
    calls: u32,
    names: usize,
    pending: usize,
    wait_us: u128,
    held_us: u128,
    sender_us: u128,
}

fn poll_start() -> Option<Instant> {
    static ENABLED: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    ENABLED.get_or_init(|| std::env::var("IUWP_PROFILE_TRANSLATION").as_deref() == Ok("1"))
        .then(Instant::now)
}

fn record_poll(pid: u32, names: usize, pending: usize, start: Instant, locked: Instant, checked: Instant, end: Instant) {
    use std::io::Write;
    thread_local! {
        static WINDOW: std::cell::RefCell<PollWindow> = Default::default();
    }
    WINDOW.with_borrow_mut(|w| {
        if w.pid != pid {
            *w = PollWindow { pid, ..Default::default() };
        }
        w.calls += 1;
        w.names += names;
        w.pending += pending;
        w.wait_us += (locked - start).as_micros();
        w.held_us += (end - locked).as_micros();
        if pending != 0 {
            w.sender_us += (end - checked).as_micros();
        }
        if w.calls == 1024 {
            // Supervisor spawn records span multiple stderr writes. A Rust
            // stderr lock cannot serialize against the C runtime.
            static LOG: std::sync::OnceLock<Option<Mutex<std::fs::File>>> = std::sync::OnceLock::new();
            if let Some(file) = LOG.get_or_init(|| {
                let route = std::path::PathBuf::from(std::env::var_os("IUWP_BOOT_ROUTE_FILE")?);
                std::fs::File::create_new(route.with_file_name("boot-polls.log")).ok().map(Mutex::new)
            }) {
                let _ = writeln!(file.lock().unwrap(),
                    "iUWPBootPoll pid={} calls={} names={} pending={} wait_us={} held_us={} sender_us={}",
                    pid, w.calls, w.names, w.pending, w.wait_us, w.held_us, w.sender_us);
            }
            *w = PollWindow::default();
        }
    });
}

// Retain only the query and a permutation, never a right, port or result.
// A task may change rights between identical polls, including across exec.
#[derive(Default)]
pub(super) struct PollOrder {
    names: Vec<u32>,
    order: Vec<usize>,
}

impl PollOrder {
    #[inline(never)]
    fn lookup<'a>(slot: &mut Option<Box<Self>>, space: &'a Space, names: &[u32]) -> Option<Vec<Option<&'a Right>>> {
        // Avoid scanning large sparse spaces or sorting one-off queries.
        if space.names.len() > names.len() * 2 {
            return None;
        }
        let cache = slot.get_or_insert_with(Default::default);
        if cache.names != names {
            cache.names.clear();
            cache.names.extend_from_slice(names);
            cache.order.clear();
            return None;
        }
        if cache.order.is_empty() {
            cache.order.extend(0..names.len());
            cache.order.sort_unstable_by_key(|&i| names[i]);
        }
        // Walk the current namespace once, keeping the cursor on a match
        // for repeated names. Restore caller order before handling watches.
        let mut rights = vec![None; names.len()];
        let mut entries = space.names.range(names[cache.order[0]]..);
        let mut current = entries.next();
        for &i in &cache.order {
            while current.is_some_and(|(&n, _)| n < names[i]) {
                current = entries.next();
            }
            if let Some((&n, right)) = current && n == names[i] {
                rights[i] = Some(right);
            }
        }
        Some(rights)
    }
}

impl Kernel {
    fn validate_boot_audit(state: &State, audit: BootAudit) -> Kr<()> {
        if !(1..=i32::MAX as u32).contains(&audit.pid)
            || !(1..=i32::MAX as u32).contains(&audit.version)
            || state.tasks.values().any(|t| {
                t.boot_audit
                    .is_some_and(|a| a.pid == audit.pid || a.version == audit.version)
            })
        {
            return Err(INVALID_RIGHT);
        }
        Ok(())
    }

    pub fn bind_boot_audit(&self, task: Id, audit: BootAudit) -> Kr<()> {
        let mut state = self.state.lock().unwrap();
        Self::validate_boot_audit(&state, audit)?;
        let task = state.tasks.get_mut(&task).ok_or(INVALID_RIGHT)?;
        if task.boot_audit.is_some() {
            return Err(INVALID_RIGHT);
        }
        task.boot_audit = Some(audit);
        task.boot_system = true;
        Ok(())
    }

    // Only the inherited pipe can invoke this method. Advancing a generation
    // never changes PID or credentials, nor any already queued identity.
    pub(crate) fn exec_boot_audit(&self, task: Id, version: u32) -> Kr<u32> {
        let mut state = self.state.lock().unwrap();
        if version > i32::MAX as u32
            || state.stopped
            || state
                .tasks
                .values()
                .any(|t| t.boot_audit.is_some_and(|a| a.version == version))
        {
            return Err(INVALID_RIGHT);
        }
        let worker = state.tasks.get_mut(&task).ok_or(INVALID_RIGHT)?;
        let audit = worker.boot_audit.as_mut().ok_or(INVALID_RIGHT)?;
        // A proxy cannot replace its image halfway through dropping IDs.
        if version <= audit.version || (worker.boot_proxy && audit.uid == 0 && audit.gid != 0) {
            return Err(INVALID_RIGHT);
        }
        audit.version = version;
        let proxy = worker.boot_proxy;
        worker.boot_proxy = false;
        state.end_boot_image(task);
        if proxy {
            state.tasks.get_mut(&task).unwrap().boot_image.role = boot_image::LaunchRole::ProxyService;
        }
        Ok(0)
    }

    // Host-verified system proxies may drop to an enabled profile, GID first.
    // Enqueue takes a copy of BootAudit under this same lock.
    pub(crate) fn drop_boot_ids(&self, task: Id, uid: u32, gid: u32) -> Kr<u32> {
        const ENABLED: &[u32] = &[501, 272, 33, 241, 266, 64, 276, 263, 24, 25, 65, 278, 300];
        let mut state = self.state.lock().unwrap();
        if state.stopped || !ENABLED.contains(&gid) {
            return Err(INVALID_RIGHT);
        }
        let task = state.tasks.get_mut(&task).filter(|t| t.boot_proxy).ok_or(INVALID_RIGHT)?;
        let audit = task.boot_audit.as_mut().ok_or(INVALID_RIGHT)?;
        match (audit.uid, audit.gid, uid, gid) {
            (0, 0, 0, _) => audit.gid = gid,
            (0, previous, _, _) if previous == gid && uid == gid => {
                audit.uid = uid;
                task.boot_proxy = false;
            }
            _ => return Err(INVALID_RIGHT),
        }
        Ok(0)
    }

    pub fn bootstrap_child(
        &self,
        parent: Id,
        send: u32,
        second: u32,
        audit: BootAudit,
        proxy: bool,
        system: bool,
    ) -> Kr<(Id, u32, u32)> {
        let mut state = self.state.lock().unwrap();
        let creator = state.tasks.get(&parent).and_then(|t| t.boot_audit).ok_or(INVALID_RIGHT)?;
        let supervisor = (creator.pid, creator.uid, creator.gid) == (1, 0, 0);
        if state.stopped || (proxy && (!system || !supervisor || (audit.uid, audit.gid) != (0, 0))) {
            return Err(INVALID_RIGHT);
        }
        Self::validate_boot_audit(&state, audit)?;
        let copy = |name| -> Kr<Transfer> {
            let id = state.tasks[&parent].space.copy_send(name)?;
            let port = state.ports.get(&id).ok_or(INVALID_RIGHT)?;
            if port.kernel_owner.is_some() || state.managed_port(id) {
                return Err(INVALID_RIGHT);
            }
            Ok(Transfer { id, kind: 17 })
        };
        let transfer = copy(send)?;
        let extra = if second == 0 {
            None
        } else {
            Some(copy(second)?)
        };
        for grant in [Some(transfer), extra].into_iter().flatten() {
            state.ports.get_mut(&grant.id).unwrap().boot.used();
        }
        let child = Self::attach_locked(&mut state, None, Access::Unrestricted);
        let task = state.tasks.get_mut(&child).unwrap();
        task.boot_audit = Some(audit);
        task.boot_proxy = proxy;
        task.boot_system = system;
        if system && supervisor {
            task.boot_image.parent = Some(parent);
            if !proxy && (audit.uid, audit.gid) == (501, 501) {
                task.boot_image.role = boot_image::LaunchRole::DirectMobile;
            }
        }
        let space = state.space(child);
        let name = space.grant(transfer);
        let alias = extra.map_or(0, |right| space.grant(right));
        Ok((child, name, alias))
    }

    // Only the local supervisor can register a wakeup, before the first
    // receive right is allocated. No handles cross the request protocol.
    pub fn boot_wake(&self, root: Id, pid: u32, version: u32,
                            event: std::os::windows::io::OwnedHandle) -> Kr<()> {
        let mut state = self.state.lock().unwrap();
        if state.stopped || !state.tasks.get(&root).is_some_and(|task|
            task.boot_system && task.boot_audit.is_some_and(|a| a.pid == 1)) {
            return Err(INVALID_RIGHT);
        }
        let target = state.tasks.values_mut().find(|task| task.boot_system &&
            task.boot_audit.is_some_and(|a| (a.pid, a.version) == (pid, version)))
            .ok_or(INVALID_RIGHT)?;
        if target.wake.is_some() || target.space.names.values().any(|r| r.receiver().is_ok()) {
            return Err(INVALID_RIGHT);
        }
        target.wake = Some(Arc::new(event));
        Ok(())
    }

    // Read status words 4 and 6 for a batch of local receive names under a
    // single lock. Include the same send sources as Request::Status.
    pub(crate) fn boot_attach(&self, t: Id, name: u32) -> Kr<(u32, u32)> {
        let state = self.state.lock().unwrap();
        if state.stopped {
            return Err(INVALID_RIGHT);
        }
        let task = state.tasks.get(&t).ok_or(INVALID_NAME)?;
        let pid = if state.init == Some(t) { 1 } else { t as u32 };
        let kind = task.space.get(name)?.type_bits();
        Ok((pid, kind))
    }

    pub(crate) fn boot_statuses(&self, t: Id, names: &[u32]) -> Kr<Vec<[u32; 2]>> {
        let flags = [1; BOOT_STATUS_LIMIT];
        self.boot_poll(t, names, flags.get(..names.len()).ok_or(INVALID_VALUE)?)
    }

    pub fn boot_poll(&self, t: Id, names: &[u32], flags: &[u32]) -> Kr<Vec<[u32; 2]>> {
        if !(1..=BOOT_POLL_LIMIT).contains(&names.len()) || flags.len() != names.len() ||
            flags.iter().any(|&f| f > 3 && f != BOOT_SEND_WATCH) {
            return Err(INVALID_VALUE);
        }
        let mut rows = vec![[0, 0]; names.len()];
        let mut watches = Vec::new();
        let start = poll_start();
        let mut guard = self.state.lock().unwrap();
        let locked = start.map(|_| Instant::now());
        let state = &mut *guard;
        let task = state.tasks.get_mut(&t)
            .filter(|t| t.boot_system && t.boot_audit.is_some())
            .ok_or(INVALID_RIGHT)?;
        if state.stopped {
            return Err(INVALID_RIGHT);
        }
        let pid = task.boot_audit.unwrap().pid;
        let mut no_senders = BTreeSet::new();
        let mut pending = Vec::new();
        let rights = if names.len() >= 128 {
            PollOrder::lookup(&mut task.poll_order, &task.space, names)
        } else {
            None
        };
        for (i, (&name, &flag)) in names.iter().zip(flags).enumerate() {
            let right = match &rights {
                Some(batch) => batch[i],
                None => task.space.get(name).ok(),
            };
            let Some(right) = right else { continue };
            if flag >= 2 {
                rows[i][0] = right.type_bits();
                // A send right can observe readiness, never a remote queue
                // depth, limit, payload, or the identity of the receiver.
                if flag >= 3 && let Right::Port { object, sends: 1.., .. } = right
                    && let Some(port) = state.ports.get(object) {
                    if !port.full() {
                        rows[i][1] = 1;
                    } else if flag == BOOT_SEND_WATCH && task.wake.is_some() {
                        watches.push((i, *object, name));
                    }
                }
                continue;
            }
            let Ok(id) = right.receiver() else { continue };
            rows[i][0] = state.ports[&id].queue.len() as u32;
            if flag == 1 {
                if right.counts()[0] != 0 || state.hid.notifies(id) {
                    rows[i][1] = 1;
                } else {
                    no_senders.insert(id);
                    pending.push((i, id));
                }
            }
        }
        // Register under the snapshot lock so a dequeue cannot race the arm.
        // At capacity return 0 and let the host keep polling at its fast rate.
        for (i, object, name) in watches {
            if state.send_watches.len() >= 4096 && !state.send_watches.contains_key(&object) {
                continue;
            }
            let entries = state.send_watches.entry(object).or_default();
            if entries.len() < BOOT_STATUS_LIMIT || entries.contains_key(&t) {
                entries.insert(t, name);
                rows[i][1] = 2;
            }
        }
        // Type and queue-only batches never walk other tasks' namespaces.
        let checked = locked.map(|_| Instant::now());
        if !pending.is_empty() {
            state.exclude_task_senders(&mut no_senders);
        }
        let end = checked.map(|_| Instant::now());
        drop(guard);
        if let (Some(start), Some(locked), Some(checked), Some(end)) = (start, locked, checked, end) {
            record_poll(pid, names.len(), pending.len(), start, locked, checked, end);
        }
        for (i, id) in pending {
            rows[i][1] = u32::from(!no_senders.contains(&id));
        }
        Ok(rows)
    }
}

#[test]
fn make_send_in_place_keeps_receive_and_checks_reservations() {
    let mut space = Space::default();
    let name = 0x103;
    assert_eq!(space.insert(name, name, 20), Err(INVALID_NAME));
    space.names.insert(name, Right::Once(11, 0));
    assert_eq!(space.insert(name, name, 20), Err(INVALID_RIGHT));
    space.names.insert(name, Right::Port {
        object: 11, receive: true, sends: u16::MAX - 1, sets: Default::default(),
    });
    space.reserved.insert(name, 12);
    assert_eq!(space.insert(name, name, 20), Err(13));
    assert_eq!(space.get(name).unwrap().counts()[0], 65534);
    space.reserved.insert(name, 11);
    for _ in 0..2 {
        assert_eq!(space.insert(name, name, 20), Ok(0));
        assert_eq!(space.get(name).unwrap().receiver(), Ok(11));
        assert_eq!(space.get(name).unwrap().counts()[0], 65535);
    }
}

#[test]
fn public_dispatch_rejects_private_boot_requests() {
    let kernel = Arc::new(Kernel::default());
    let mut root = Client::local(kernel.clone());
    let (_, parent) = root.local_task().unwrap();
    let audit = BootAudit { pid: 1, uid: 0, gid: 0, version: 1 };
    kernel.bind_boot_audit(parent, audit).unwrap();
    let service = root.allocate(1).unwrap();
    assert_eq!(root.boot_service_port(1, service, 0), 0);
    assert_eq!(root.insert(service, service, 20), 0);
    let (child, listener, _) = kernel.bootstrap_child(
        parent, service, 0, BootAudit { pid: 2, version: 2, ..audit }, true, true,
    ).unwrap();
    let connection = match kernel.dispatch(child, Request::Allocate(1)) {
        Reply::Value(Ok(name)) => name,
        _ => panic!("could not allocate child port"),
    };
    for request in [
        Request::BootDropIds(0, 501),
        Request::BootServicePort(2, connection, listener),
        Request::BootPublishImage(2, vec![1]),
        Request::BootPeerImage(2, 2),
        Request::BootStatuses(vec![connection]),
        Request::BootPoll(vec![connection], vec![0]),
        Request::BootExec(3),
        Request::BootAttach(service),
    ] {
        assert!(matches!(kernel.dispatch(child, request), Reply::Value(Err(INVALID_RIGHT))));
    }
    assert_eq!(kernel.boot_statuses(parent, &[]), Err(INVALID_VALUE));
    assert_eq!(kernel.boot_statuses(parent, &[service; BOOT_STATUS_LIMIT + 1]), Err(INVALID_VALUE));
    kernel.detach(child);
}

#[test]
fn large_boot_polls_keep_input_order_and_use_live_rights() {
    use std::os::windows::io::{FromRawHandle, OwnedHandle};
    use windows_sys::Win32::System::Threading::CreateEventW;
    let kernel = Arc::new(Kernel::default());
    let mut root = Client::local(kernel.clone());
    let (_, task) = root.local_task().unwrap();
    kernel.bind_boot_audit(task, BootAudit { pid: 1, uid: 0, gid: 0, version: 1 }).unwrap();
    let event = unsafe { CreateEventW(std::ptr::null(), 0, 0, std::ptr::null()) };
    assert!(!event.is_null());
    kernel.boot_wake(task, 1, 1, unsafe { OwnedHandle::from_raw_handle(event) }).unwrap();

    let compare = |names: &[u32], flags: &[u32]| {
        let before = kernel.boot_poll(task, names, flags).unwrap();
        let expected: Vec<_> = names.chunks(17).zip(flags.chunks(17))
            .flat_map(|(n, f)| kernel.boot_poll(task, n, f).unwrap()).collect();
        assert_eq!(before, expected);
        for _ in 0..3 {
            assert_eq!(kernel.boot_poll(task, names, flags).unwrap(), expected);
        }
    };
    let mut ports = Vec::new();
    for len in [256, 1024, BOOT_POLL_LIMIT] {
        while ports.len() < len {
            let name = root.allocate(1).unwrap();
            if ports.len() % 13 == 0 {
                assert_eq!(root.insert(name, name, 20), 0);
                assert_eq!(root.set_qlimit(name, 1), 0);
                let bytes = [19u32, 24, name, 0, 0, 41].into_iter().flat_map(u32::to_le_bytes).collect();
                let packet = Packet { bytes, ..Default::default() };
                assert_eq!(root.code(Request::Send(packet, Some(0), false)), 0);
            }
            ports.push(name);
        }
        let mut names: Vec<_> = (0..len).map(|i| ports[(i * 37) % len]).collect();
        let mut flags: Vec<_> = (0..len).map(|i| (i % 4) as u32).collect();
        let victim = ports[0];
        names[..6].copy_from_slice(&[victim, victim, victim, victim, 0, u32::MAX]);
        compare(&names, &flags);
        names.reverse();
        compare(&names, &flags);
        flags.rotate_left(1);
        compare(&names, &flags);
        if len != BOOT_POLL_LIMIT { continue; }

        assert_eq!(root.deallocate(victim), 0);
        compare(&names, &flags);
        assert_eq!(root.destroy(victim), 0);
        compare(&names, &flags);
        let replacement = root.allocate(1).unwrap();
        assert_eq!(root.insert(victim, replacement, 16), 0);
        compare(&names, &flags);

        // Leave one global watch slot. The higher name appears first on purpose.
        names[..2].copy_from_slice(&[ports[26], ports[13]]);
        flags.fill(2);
        compare(&names, &flags);
        kernel.state.lock().unwrap().send_watches.extend((1..4096).map(|i| (Id::MAX - i, BTreeMap::new())));
        flags[..2].fill(BOOT_SEND_WATCH);
        for _ in 0..3 {
            let rows = kernel.boot_poll(task, &names, &flags).unwrap();
            assert_eq!([rows[0][1], rows[1][1]], [2, 0]);
        }
    }
}
