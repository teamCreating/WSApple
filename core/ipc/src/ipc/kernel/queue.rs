use super::*;
use message::{put, word};

#[test]
fn sender_hint_rechecks_names_stashes_and_task_lifetime() {
    let mut state = State::default();
    let a = state.port(Port::default());
    let b = state.port(Port::default());
    let right = |object, sends| Right::Port {
        object, sends, receive: false, sets: BTreeSet::new(),
    };
    let absent = |state: &mut State| {
        let mut ids = BTreeSet::from([a, b]);
        state.exclude_task_senders(&mut ids);
        ids
    };
    state.tasks.entry(10).or_default().space.names.insert(7, right(a, 1));
    assert_eq!(absent(&mut state), BTreeSet::from([b]));
    assert_eq!(state.ports[&a].sender_hint, Some((10, Some(7))));
    assert_eq!(absent(&mut state), BTreeSet::from([b]));
    state.tasks.get_mut(&10).unwrap().space.names.insert(7, right(b, 1));
    assert_eq!(absent(&mut state), BTreeSet::from([a]));
    state.tasks.entry(12).or_default().ports.registered[0] = a;
    assert!(absent(&mut state).is_empty());
    assert_eq!(state.ports[&a].sender_hint, Some((12, None)));
    state.tasks.get_mut(&10).unwrap().space.names.insert(7, right(b, 0));
    assert_eq!(absent(&mut state), BTreeSet::from([b]));
    state.tasks.get_mut(&12).unwrap().ports.registered[0] = b;
    assert_eq!(absent(&mut state), BTreeSet::from([a]));
    state.tasks.remove(&12);
    assert_eq!(absent(&mut state), BTreeSet::from([a, b]));
}

const INVALID_DEST: u32 = 0x10000003;
const BAD_HEADER: u32 = 0x10000010;
const BAD_RECEIVER: u32 = 0x10004002;

// Host-only diagnostics. Keep packet data and object IDs out of the trace,
// and never perform console I/O under the shared kernel lock.
struct BootRoute {
    host_us: u128,
    sequence: Id,
    size: usize,
    reply_to: Id,
    sender: BootAudit,
    receiver: Option<BootAudit>,
    message: u32,
    transit: bool,
    carrier: Option<BootAudit>,
    hops: usize,
}

impl BootRoute {
    fn snapshot(state: &State, dest: Id, msg: &Message, receiver: Option<Id>) -> Option<Self> {
        let sender = msg.sender.boot_audit?;
        let message = u32::from_le_bytes(msg.packet.bytes.get(20..24)?.try_into().ok()?);
        static SELECTED: std::sync::OnceLock<Option<u32>> = std::sync::OnceLock::new();
        let selected = (*SELECTED.get_or_init(|| {
            u32::from_str_radix(&std::env::var("IUWP_BOOT_ROUTE_ID").ok()?, 16).ok()
        }))?;
        let legacy = message == selected || message == selected.wrapping_add(100);
        let request = matches!(message, 0x40000000 | 0x5b8d92 | 0x400002c8) &&
            msg.transfers.iter().any(|(slot, right)|
                matches!(slot, TransferSlot::Inline(8)) && right.kind == 18);
        if !legacy && !request && msg.sender.reply_to == 0 {
            return None;
        }
        // Enqueue and dequeue are serialized by this kernel. Record their
        // times here, since the diagnostic writes outside the lock can race.
        static ORIGIN: std::sync::OnceLock<Instant> = std::sync::OnceLock::new();
        let host_us = ORIGIN.get_or_init(Instant::now).elapsed().as_micros();
        let port = state.ports.get(&dest)?;
        let transit = port.transit.is_some();
        let owner_by_event = |p: &Port| state.tasks.values().find(|task| {
            task.wake.as_ref().is_some_and(|event| Arc::as_ptr(event) == p.wake.as_ptr())
        });
        // A moved receive right is inside a queued message. Its enclosing
        // queue's current owner may forward it again and is not the reader.
        let mut hops = 0;
        let mut outer = port;
        while let Some(next) = outer.transit {
            if hops >= state.ports.len() { return None; }
            outer = state.ports.get(&next)?;
            hops += 1;
        }
        let carrier = if transit { owner_by_event(outer).and_then(|t| t.boot_audit) } else { None };
        let owner = match receiver {
            Some(task) => state.tasks.get(&task),
            None if transit => None,
            // Private boot tasks have distinct event handles. Avoid a scan
            // of all port rights for each XPC message.
            None if port.wake.strong_count() != 0 => owner_by_event(port),
            None if legacy => state.tasks.values().find(|task| {
                task.space.names.values().any(|right| right.receiver() == Ok(dest))
            }),
            None => None,
        };
        Some(Self { host_us, sequence: msg.sequence, size: msg.packet.bytes.len(), reply_to: msg.sender.reply_to,
                    sender, receiver: owner.and_then(|t| t.boot_audit),
                    message, transit, carrier, hops })
    }

    fn emit(self, stage: &str) {
        use std::io::Write;
        let (pid, version) = self.receiver.map_or((0, 0), |r| (r.pid, r.version));
        let (carrier, generation) = self.carrier.map_or((0, 0), |r| (r.pid, r.version));
        let line = format!(
            "\niUWPBootRoute stage={} seq={} id={:x} from={}/{} to={}/{} transit={} size={} reply_to={} hops={} carrier={}/{} host_us={}\n",
            stage, self.sequence, self.message, self.sender.pid, self.sender.version,
            pid, version, u8::from(self.transit), self.size, self.reply_to, self.hops, carrier, generation, self.host_us);
        // C++ emits one launch record across multiple stderr writes. Never
        // splice a route into a partially written identity in dedicated mode.
        static LOG: std::sync::OnceLock<Option<std::io::Result<Mutex<std::fs::File>>>> = std::sync::OnceLock::new();
        match LOG.get_or_init(|| {
            let path = std::env::var_os("IUWP_BOOT_ROUTE_FILE")?;
            Some(std::fs::File::create_new(path).map(Mutex::new))
        }) {
            Some(Ok(file)) => { let _ = file.lock().unwrap().write_all(line.trim_start().as_bytes()); }
            Some(Err(_)) => {}
            None => { let _ = std::io::stderr().lock().write_all(line.as_bytes()); }
        }
    }
}

fn deadline(ms: Option<u32>) -> Option<Instant> {
    ms.map(|n| Instant::now() + Duration::from_millis(n as u64))
}

#[test]
fn reply_serial_belongs_to_one_grant_not_the_receive_port() {
    let mut space = Space { next: 0x103, ..Space::default() };
    let transfer = Transfer { id: 42, kind: 18 };
    let first = space.grant_with_serial(transfer, 7);
    let second = space.grant_with_serial(transfer, 8);
    let plain = space.grant(transfer);
    assert_ne!(first, second);
    assert!(matches!(space.get(first), Ok(Right::Once(42, 7))));
    assert!(matches!(space.get(second), Ok(Right::Once(42, 8))));
    assert!(matches!(space.get(plain), Ok(Right::Once(42, 0))));
    assert!(space.take(first, 19).is_err());
    assert_eq!(space.take(first, 18).unwrap().id, 42);
    assert!(space.get(first).is_err());
    assert!(matches!(space.get(second), Ok(Right::Once(42, 8))));
}

impl Message {
    pub(super) fn port_destroyed(sequence: Id, id: Id) -> Self {
        // mach_port_destroyed_notification_t carries a single receive right.
        let mut bytes = vec![0; 40];
        put(&mut bytes, 0, 0x80000000 | (18 << 8));
        put(&mut bytes, 4, 40);
        put(&mut bytes, 20, 69);
        put(&mut bytes, 24, 1);
        bytes[38] = 16;
        Self {
            sender: Sender::default(),
            packet: Packet {
                bytes,
                ..Default::default()
            },
            transfers: vec![(TransferSlot::Inline(28), Transfer { id, kind: 16 })],
            mappings: vec![],
            sequence,
        }
    }
    pub(super) fn dead_name(sequence: Id, name: u32) -> Self {
        Self::name_notification(sequence, name, 72)
    }
    fn name_notification(sequence: Id, name: u32, kind: u32) -> Self {
        let mut bytes = vec![0; 36];
        put(&mut bytes, 0, 18 << 8);
        put(&mut bytes, 4, 36);
        put(&mut bytes, 20, kind);
        bytes[28] = 1; // NDR.int_rep = little endian
        put(&mut bytes, 32, name);
        Self {
            sender: Sender::default(),
            packet: Packet {
                bytes,
                ..Default::default()
            },
            transfers: vec![],
            mappings: vec![],
            sequence,
        }
    }
    pub(super) fn receivers(&self) -> impl Iterator<Item = Id> + '_ {
        self.transfers
            .iter()
            .filter_map(|(_, t)| (t.kind == 16).then_some(t.id))
    }
}
impl Port {
    pub(super) fn full(&self) -> bool {
        self.queue.len() >= self.limit.unwrap_or(5) as usize
    }
}
impl State {
    // MACH_NOTIFY_SEND_ONCE is a header-only kernel message. A failed RPC
    // still wakes its caller if the server dies without using its reply right.
    pub(super) fn abandoned_reply(&mut self, id: Id) {
        let sequence = self.serial();
        if let Some(port) = self.ports.get_mut(&id) {
            let mut bytes = vec![0; 24];
            put(&mut bytes, 0, 18 << 8);
            put(&mut bytes, 4, 24);
            put(&mut bytes, 20, 71);
            port.boot.used();
            port.enqueue(Message {
                sender: Sender::default(),
                packet: Packet {
                    bytes,
                    ..Default::default()
                },
                transfers: vec![],
                mappings: vec![],
                sequence,
            });
        }
    }
    pub(super) fn discard_replies(&mut self, msg: &Message) {
        for (_, right) in &msg.transfers {
            if right.kind == 18 {
                self.abandoned_reply(right.id);
            }
        }
    }

    // Task-held rights are common to boot snapshots and notifications.
    // Only notifications also inspect transfers still in message queues.
    pub(super) fn exclude_task_senders(&mut self, candidates: &mut BTreeSet<Id>) {
        // A repeated poll usually sees the same sender. Never cache absence:
        // names can be reused and staged ports can move between polls.
        candidates.retain(|id| {
            let Some((owner, name)) = self.ports.get(id).and_then(|p| p.sender_hint)
                else { return true };
            let Some(task) = self.tasks.get(&owner) else { return true };
            match name {
                Some(n) => !matches!(task.space.names.get(&n),
                    Some(Right::Port { object, sends: 1.., .. }) if object == id),
                None => !task.stashed().any(|object| object == id),
            }
        });
        if candidates.is_empty() {
            return;
        }
        for (&owner, task) in &self.tasks {
            for id in task.stashed() {
                if candidates.remove(id) {
                    if let Some(port) = self.ports.get_mut(id) {
                        port.sender_hint = Some((owner, None));
                    }
                    if candidates.is_empty() {
                        return;
                    }
                }
            }
            for (&name, right) in &task.space.names {
                if let Right::Port { object, sends: 1.., .. } = right
                    && candidates.remove(object)
                {
                    if let Some(port) = self.ports.get_mut(object) {
                        port.sender_hint = Some((owner, Some(name)));
                    }
                    if candidates.is_empty() {
                        return;
                    }
                }
            }
        }
    }

    pub(super) fn notify_no_senders(&mut self) {
        // Called under the kernel lock after each send. Only subscribed
        // ports can become due, in the same object order as self.ports.
        let mut due = BTreeSet::new();
        for (&id, &(_, sync)) in &self.no_senders {
            if self.ports[&id].make_send_count >= sync {
                due.insert(id);
            }
        }
        if due.is_empty() {
            return;
        }
        self.exclude_task_senders(&mut due);
        if due.is_empty() {
            return;
        }
        for msg in self.ports.values().flat_map(|p| &p.queue) {
            for (_, right) in &msg.transfers {
                if right.kind == 17 {
                    due.remove(&right.id);
                }
            }
            if due.is_empty() {
                return;
            }
        }
        for id in due {
            let (target, _) = self.no_senders.remove(&id).unwrap();
            let count = self.ports[&id].make_send_count;
            let seq = self.serial();
            if let Some(port) = self.ports.get_mut(&target) {
                port.enqueue(Message::name_notification(seq, count, 70));
            }
        }
    }
    pub(super) fn send_possible(&mut self, target: Id, name: u32) {
        let seq = self.serial();
        if let Some(dest) = self.ports.get_mut(&target) {
            dest.enqueue(Message::name_notification(seq, name, 66));
        }
    }

    pub(super) fn wake_boot_senders(&mut self, id: Id) {
        let Some(entries) = self.send_watches.remove(&id) else { return };
        for (tid, name) in entries {
            let Some(task) = self.tasks.get(&tid) else { continue };
            if let Ok(Right::Port { object, sends: 1.., .. }) = task.space.get(name)
                && *object == id && let Some(event) = &task.wake {
                signal_boot_event(event);
            }
        }
    }

    pub(super) fn wake_senders(&mut self, id: Id) {
        if self.ports[&id].full() {
            return;
        }
        self.wake_boot_senders(id);
        let mut notices = Vec::new();
        for task in self.tasks.values_mut() {
            let s = &mut task.space;
            s.notifications.retain(|&name, request| {
                if matches!(request.kind, NotificationKind::SendPossible { armed: true })
                    && s.names.get(&name).and_then(Right::object) == Some(id)
                {
                    notices.push((request.target, name));
                    return false;
                }
                true
            });
        }
        for (target, name) in notices {
            self.send_possible(target, name);
        }
    }

    pub(super) fn ready(&self, t: Id, n: u32) -> Kr<Option<(u32, Id)>> {
        let task = self.tasks.get(&t).ok_or(BAD_RECEIVER)?;
        let names = &task.space.names;
        match names.get(&n) {
            Some(Right::Set) => Ok(names
                .iter()
                .filter_map(|(&member, r)| {
                    let Right::Port {
                        receive: true,
                        object,
                        sets,
                        ..
                    } = r
                    else {
                        return None;
                    };
                    if !sets.contains(&n) {
                        return None;
                    }
                    Some((member, *object, self.ports[object].queue.front()?.sequence))
                })
                .min_by_key(|x| x.2)
                .map(|(member, id, _)| (member, id))),
            Some(Right::Port {
                receive: true,
                object,
                ..
            }) => Ok((!self.ports[object].queue.is_empty()).then_some((n, *object))),
            _ => Err(BAD_RECEIVER),
        }
    }
}

impl Kernel {
    pub(super) fn send(
        &self,
        mut state: MutexGuard<State>,
        t: Id,
        mut packet: Packet,
        timeout: Option<u32>,
        notify: bool,
    ) -> Kr<u32> {
        let until = deadline(timeout);
        let aux = &packet.aux;
        if !aux.is_empty()
            && (!(8..=1024).contains(&aux.len())
                || word(aux, 0) as usize != aux.len()
                || word(aux, 4) != 0)
        {
            return Err(BAD_HEADER);
        }
        let descriptors = message::descriptors(&packet.bytes)?;
        let system = state.tasks.get(&t).ok_or(INVALID_DEST)?.boot_system;
        if !system && descriptors.iter().any(|&off| packet.bytes[off + 10] == FILE_READER) {
            return Err(SEND_INVALID_MEMORY);
        }
        let mappings = message::open(&packet)?;
        let b = &mut packet.bytes;
        let bits = word(b, 0);
        let dst = word(b, 8);
        let reply = word(b, 12);
        let remote = bits & 255;
        let local = (bits >> 8) & 255;
        let voucher = word(b, 16);
        let voucher_disp = (bits >> 16) & 255;
        let null_reply = system && bits == 0x1112 && reply == 0;
        if !(17..=21).contains(&remote)
            || !matches!((voucher, voucher_disp), (0, 0) | (1.., 17 | 19))
            || (reply == 0 && local != 0 && !null_reply)
            || (reply != 0 && !(17..=21).contains(&local))
        {
            return Err(BAD_HEADER);
        }
        // Stage every move in a private namespace until the destination has space.
        // On wake, repeat lookup because the port may have died while sleeping.
        loop {
            if state
                .tasks
                .get(&t)
                .is_some_and(|task| task.terminated.is_some())
            {
                return Err(0x10000007); // MACH_SEND_INTERRUPTED
            }
            let original = &state.tasks.get(&t).ok_or(INVALID_DEST)?.space;
            let mut space = Space::default();
            let mut moves = Vec::new();
            // Snapshot before the first take: a repeated name must never
            // reload a right already consumed by an earlier descriptor.
            let mut stage = |name, disposition| {
                if let Some(right) = original.names.get(&name) {
                    space.names.entry(name).or_insert_with(|| right.clone());
                    if (16..=18).contains(&disposition) {
                        moves.push(name);
                    }
                }
            };
            stage(dst, remote);
            if reply != 0 {
                stage(reply, local);
            }
            if voucher != 0 {
                stage(voucher, voucher_disp);
            }
            let mut array = packet.ports.iter().copied();
            for &off in &descriptors {
                if b[off + 11] == 2 {
                    for name in array.by_ref().take(word(b, off + 12) as usize) {
                        stage(name, b[off + 10] as u32);
                    }
                }
                if b[off + 11] == 0 {
                    let name = word(b, off);
                    if name != 0 && name != u32::MAX {
                        stage(name, b[off + 10] as u32);
                    }
                }
            }
            let reply_to = match space.names.get(&dst) {
                Some(Right::Once(_, serial)) if remote == 18 => *serial,
                _ => 0,
            };
            let dest = space.take(dst, remote).map_err(|_| INVALID_DEST)?;
            let port = state.ports.get(&dest.id).ok_or(INVALID_DEST)?;
            if port.kernel_owner.is_some()
                || state.fileports.contains_key(&dest.id)
                || state.audit_ports.contains_key(&dest.id)
                || state.memory_entries.contains_key(&dest.id)
                || state.display.is_surface_port(dest.id)
            {
                return Err(INVALID_DEST);
            }
            if dest.kind != 18 && port.full() {
                if until.is_some_and(|d| Instant::now() >= d) {
                    // MACH_SEND_NOTIFY arms a delayed request on a full
                    // queue, even though the message itself was not sent.
                    if notify
                        && let Some(Notification {
                            kind: NotificationKind::SendPossible { armed },
                            ..
                        }) = state.space(t).notifications.get_mut(&dst)
                    {
                        *armed = true;
                    }
                    return Err(0x10000004);
                }
                state = self.wait(state, until);
                continue;
            }
            // Consume the voucher's send disposition transactionally. WSM
            // currently carries no voucher attributes into the receiver.
            if voucher != 0 {
                space
                    .take(voucher, voucher_disp)
                    .map_err(|_| 0x10000005u32)?;
                put(b, 16, 0);
            }
            let mut transfers = Vec::new();
            let mut made_sends = Vec::new();
            if remote == 20 {
                made_sends.push(dest.id);
            }
            let mut new_bits = (bits & 0x80000000) | ((dest.kind as u32) << 8);
            if null_reply {
                new_bits |= local;
            } else if reply != 0 {
                let right = space.take(reply, local).map_err(|_| 0x10000009u32)?;
                if state.managed_port(right.id) {
                    return Err(SEND_INVALID_RIGHT);
                }
                if local == 20 {
                    made_sends.push(right.id);
                }
                new_bits |= right.kind as u32;
                transfers.push((TransferSlot::Inline(8), right));
            }
            let mut ports = packet.ports.iter().copied().enumerate();
            for &off in &descriptors {
                let ty = b[off + 11];
                if !matches!(ty, 0 | 2) {
                    continue;
                }
                let disposition = b[off + 10] as u32;
                // Even null and dead names must carry a receive disposition.
                b[off + 10] = match disposition {
                    16..=18 => disposition as u8,
                    19 | 20 => 17,
                    21 => 18,
                    _ => return Err(SEND_INVALID_RIGHT),
                };
                // A fence can die while the sender waits for queue space.
                if system && ty == 0 && disposition == 19 && matches!(space.get(word(b, off)), Ok(Right::Dead(_))) {
                    put(b, off, u32::MAX);
                    continue;
                }
                let mut stage = |slot, source| -> Kr<()> {
                    if source != 0 && source != u32::MAX {
                        let right = space
                            .take(source, disposition)
                            .map_err(|_| SEND_INVALID_RIGHT)?;
                        if state.managed_port(right.id) {
                            return Err(SEND_INVALID_RIGHT);
                        }
                        if disposition == 20 {
                            made_sends.push(right.id);
                        }
                        transfers.push((slot, right));
                    }
                    Ok(())
                };
                if ty == 0 {
                    stage(TransferSlot::Inline(off), word(b, off))?;
                } else {
                    for (index, name) in ports.by_ref().take(word(b, off + 12) as usize) {
                        stage(TransferSlot::Array(index), name)?;
                    }
                }
            }
            put(b, 0, new_bits);
            let len = b.len() as u32;
            put(b, 4, len);
            put(b, 8, 0);
            put(b, 12, 0);
            let msg = Message {
                // Capture the authenticated task at send time. The sender can
                // exit while the message is queued.
                sender: Sender {
                    task: t,
                    reply_to,
                    pid: if state.init == Some(t) { 1 } else { t as u32 },
                    credentials: state.tasks[&t].credentials,
                    boot_audit: state.tasks[&t].boot_audit,
                },
                packet,
                transfers,
                mappings,
                sequence: state.serial(),
            };
            for id in msg.receivers() {
                let mut next = Some(dest.id);
                while let Some(ancestor) = next {
                    if ancestor == id {
                        return Err(SEND_INVALID_RIGHT);
                    }
                    next = state.ports[&ancestor].transit;
                }
            }
            // Only a committed transfer consumes the creator's chance to label a port.
            for (_, right) in &msg.transfers {
                state.ports.get_mut(&right.id).unwrap().boot.used();
            }
            state.ports.get_mut(&dest.id).unwrap().boot.used();
            for id in msg.receivers() {
                // Context is a pointer in the sender's address space. An
                // ordinary MOVE_RECEIVE never conveys the sender's guard.
                let port = state.ports.get_mut(&id).unwrap();
                port.set_wake(Default::default());
                port.transit = Some(dest.id);
                port.context = 0;
                port.guarded = false;
                port.strict_guard = false;
            }
            for id in made_sends {
                let port = state.ports.get_mut(&id).unwrap();
                port.make_send_count = port.make_send_count.wrapping_add(1);
            }
            // Only MOVE_* mutates a right. Keep reservations and cancel
            // notifications only when the last right actually disappears.
            moves.sort_unstable();
            moves.dedup();
            let target = &mut state.tasks.get_mut(&t).unwrap().space;
            for name in moves {
                if let Some(right) = space.names.remove(&name) {
                    target.names.insert(name, right);
                } else {
                    target.remove(name);
                }
            }
            let route = BootRoute::snapshot(&state, dest.id, &msg, None);
            state.ports.get_mut(&dest.id).unwrap().enqueue(msg);
            state.notify_no_senders();
            drop(state);
            if let Some(route) = route { route.emit("enqueue"); }
            return Ok(0);
        }
    }

    pub(super) fn receive(
        &self,
        mut state: MutexGuard<State>,
        t: Id,
        n: u32,
        capacity: u32,
        timeout: Option<u32>,
        options: u32,
    ) -> Kr<Reply> {
        let until = deadline(timeout);
        let (member, id) = loop {
            if state
                .tasks
                .get(&t)
                .is_some_and(|task| task.terminated.is_some())
            {
                return Err(0x10004005); // MACH_RCV_INTERRUPTED
            }
            if let Some(pending) = &mut state.tasks.get_mut(&t).ok_or(INVALID_NAME)?.remote_map
                && let Some(request) = pending.claim()
            {
                return Ok(request);
            }
            if let Some(found) = state.ready(t, n)? {
                break found;
            }
            if until.is_some_and(|d| Instant::now() >= d) {
                return Err(0x10004003);
            }
            state = self.wait(state, until)
        };
        let port = state.ports.get_mut(&id).unwrap();
        let q = &mut port.queue;
        let size = q.front().unwrap().packet.bytes.len() as u32;
        let too_large = size + trailer_size(options) > capacity;
        if too_large && options & 4 != 0 {
            return Ok(Reply::TooLarge(size, (options & 8 != 0).then_some(member)));
        }
        // The receiving client invalidates its snapshot on a real dequeue.
        port.watch_depth = false;
        let seqno = port.seqno;
        port.seqno = seqno.wrapping_add(1);
        let context = port.context;
        let was_full = q.len() >= port.limit.unwrap_or(5) as usize;
        let msg = q.pop_front().unwrap();
        let route = BootRoute::snapshot(&state, id, &msg, Some(t));
        // Notify only on dequeue, including a destructive short receive.
        // Empty polls and MACH_RCV_LARGE probes leave all waiters unchanged.
        self.changed.notify_all();
        if was_full {
            state.wake_senders(id);
        }
        let denied = !state.tasks[&t].boot_system && msg.mappings.iter().any(SharedMapping::is_read_only_file);
        if too_large || denied {
            state.discard_replies(&msg);
            state.kill(msg.receivers());
            state.notify_no_senders();
            state.collect_fileports();
            drop(state);
            if let Some(route) = route { route.emit("discard"); }
            return Err(if denied { RCV_INVALID_DATA } else { 0x10004004 });
        }
        let Message {
            sender:
                Sender {
                    task,
                    pid: sender_pid,
                    credentials,
                    boot_audit,
                    ..
                },
            mut packet,
            transfers,
            mappings,
            ..
        } = msg;
        let mut trailer = trailer(options, seqno, sender_pid, context);
        if sender_pid != 0 && trailer.len() >= 20 {
            put(&mut trailer, 12, credentials.user[1]);
            put(&mut trailer, 16, credentials.group[1]);
            if trailer.len() >= 52 {
                for (i, v) in credentials.token(sender_pid).into_iter().enumerate() {
                    put(&mut trailer, 20 + i * 4, v);
                }
            }
        }
        put(&mut packet.bytes, 12, member);
        let wake = state.tasks[&t].wake.as_ref().map(Arc::downgrade).unwrap_or_default();
        for (offset, right) in transfers {
            let name = if let Some(p) = state.ports.get_mut(&right.id) {
                if right.kind == 16 {
                    p.transit = None;
                    p.set_wake(wake.clone());
                    // Messages can arrive while MOVE_RECEIVE has no owner.
                    // Hand off the readiness edge along with the receive right.
                    if !p.queue.is_empty() {
                        p.signal_receiver();
                    }
                }
                let task = state.tasks.get_mut(&t).unwrap();
                // A header reply grant is unique even when its destination
                // port is reused. Never infer replies from descriptor rights.
                let serial = if matches!(offset, TransferSlot::Inline(8)) {
                    route.as_ref().map_or(0, |r| r.sequence)
                } else { 0 };
                let name = task.space.grant_with_serial(right, serial);
                let kind = match right.kind {
                    16 => 1,
                    17 => 0,
                    18 => 2,
                    _ => unreachable!(),
                };
                task.grants.push((name, kind));
                name
            } else {
                u32::MAX
            };
            match offset {
                TransferSlot::Inline(off) => put(&mut packet.bytes, off, name),
                TransferSlot::Array(index) => packet.ports[index] = name,
            }
        }
        let receiver = state.tasks.get_mut(&t).unwrap();
        receiver.pending = mappings;
        let audit = receiver.boot_audit.and(boot_audit);
        if receiver.boot_image.parent.is_some() {
            receiver.boot_image.pending = audit.map(|a| (task, a.version));
        }
        drop(state);
        if let Some(route) = route { route.emit("dequeue"); }
        Ok(Reply::Message(packet, trailer, task as u32, audit))
    }
}
