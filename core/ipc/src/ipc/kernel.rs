use super::*;
use std::collections::{BTreeMap, BTreeSet, VecDeque};
use std::sync::{Condvar, Mutex, MutexGuard};
use std::time::{Duration, Instant};

type Id = u64;
mod boot_image;
mod boot_port;
use boot_port::BootPort;
mod bootstrap;
mod catalog;
pub(crate) use catalog::Access;
mod display;
mod fileport;
mod fsevents;
mod hid;
mod remote_map;
#[cfg(test)]
mod restart_tests;

#[derive(Default)]
pub struct Kernel {
    state: Mutex<State>,
    presenter: Mutex<display::Presenter>,
    capture_next: std::sync::atomic::AtomicBool,
    changed: Condvar,
}
#[derive(Default)]
struct State {
    // One-shot hints, keyed by port object then task. Never pin either endpoint.
    send_watches: BTreeMap<Id, BTreeMap<Id, u32>>,
    next_asid: u32,
    // A typed session port pins metadata and the first exporter's audit
    // mask while any task, queued message or staged spawn holds a send.
    audit_ports: BTreeMap<Id, AuditInfo>,
    boot_uuid: Option<String>,
    clock: crate::commpage::HostClock,
    io_ports: BTreeSet<Id>,
    hid: hid::Hid,
    fs_events: fsevents::Subscriptions,
    display: display::DisplayState,
    termination_epoch: Option<SharedMapping>,
    exit_status: BTreeMap<u32, u32>,
    timers: BTreeMap<Id, Option<(Instant, u64)>>,
    fileports: BTreeMap<Id, fileport::Fileport>,
    memory_entries: BTreeMap<Id, (SharedMapping, u32, u64)>,
    shm: BTreeMap<String, std::fs::File>,
    next_task: Id,
    init: Option<Id>,
    next_id: Id,
    tasks: BTreeMap<Id, Task>,
    ports: BTreeMap<Id, Port>,
    // Source object -> (notification target, make-send threshold). Key by
    // object so the request follows its receive right across task transfers.
    no_senders: BTreeMap<Id, (Id, u32)>,
    services: BTreeMap<String, Id>,
    // A parked service still owns its receive right and in-flight queue.
    parked: BTreeSet<Id>,
    managed: BTreeMap<String, u32>,
    keep_service: Option<String>,
    stopped: bool,
}
#[derive(Default)]
struct Task {
    access: Access,
    boot_audit: Option<BootAudit>,
    boot_proxy: bool,
    boot_system: bool,
    wake: Option<Arc<std::os::windows::io::OwnedHandle>>,
    boot_image: boot_image::BootImage,
    deny_attach: bool,
    terminated: Option<u32>,
    remote_map: Option<remote_map::Pending>,
    credentials: Credentials,
    name_port: Id,
    identity_port: Option<Id>,
    image: Option<(String, u32, u32)>,
    exec_generation: u32,
    worker: Option<std::os::windows::io::OwnedHandle>,
    boot_file_worker: Option<std::os::windows::io::OwnedHandle>,
    ports: TaskPorts,
    staged: Option<(SpawnTicket, TaskPorts, Option<Id>)>,
    space: Space,
    threads: BTreeMap<u64, Id>,
    // Keep the section alive until the receiver has opened its own view.
    pending: Vec<SharedMapping>,
    // Rights copied out for the current message, in case guest copyout faults.
    grants: Vec<(u32, u32)>,
}
// Stashed send rights refer to kernel objects, never task-local names.
#[derive(Copy, Clone, Default)]
struct TaskPorts {
    special: [Id; 12],
    registered: [Id; 3],
}

impl TaskPorts {
    fn bootstrap(&self) -> Id {
        // launchd publishes through its first registered port and clears
        // its own bootstrap slot. Readiness and attachment must agree.
        match self.special[4] {
            0 => self.registered[0],
            port => port,
        }
    }

    fn set(&mut self, slot: u32, id: Id) -> Kr<()> {
        match slot {
            9 if self.special[9] != 0 => return Err(8),
            2 | 4 | 9..=11 => self.special[slot as usize] = id,
            _ => return Err(4),
        }
        Ok(())
    }

    fn objects(&self) -> impl Iterator<Item = &Id> {
        self.special.iter().chain(&self.registered)
    }
}

impl Task {
    fn stashed(&self) -> impl Iterator<Item = &Id> {
        self.ports.objects().chain(
            self.staged
                .iter()
                .flat_map(|(_, ports, audit)| ports.objects().chain(audit)),
        )
    }
}

#[derive(Clone, Default)]
struct Space {
    next: u32,
    names: BTreeMap<u32, Right>,
    notifications: BTreeMap<u32, Notification>,
    reserved: BTreeMap<u32, Id>,
}
#[derive(Clone)]
enum Right {
    Port {
        object: Id,
        receive: bool,
        sends: u16,
        sets: BTreeSet<u32>,
    },
    // The second word is a host-only request serial, zero for untraced rights.
    Once(Id, Id),
    Set,
    Dead(u16),
}

// Send-possible and dead-name requests share a single send-once right
// per task-local name. Either request turns into DEAD_NAME on port death.
#[derive(Clone, Copy)]
struct Notification {
    target: Id,
    kind: NotificationKind,
}
#[derive(Clone, Copy)]
enum NotificationKind {
    DeadName,
    SendPossible { armed: bool },
}

#[derive(Default)]
struct Port {
    // A hint only. None for the name means a stashed right. Neither ID
    // keeps an object alive, and every hit is checked under the state lock.
    sender_hint: Option<(Id, Option<u32>)>,
    boot: BootPort,
    // A port-destroyed notification restores the service manager's strict
    // guard. The running service installs its own context in the meantime.
    backup: Option<(Id, Option<u64>)>,
    seqno: u32,
    context: u64,
    guarded: bool,
    strict_guard: bool,
    // The connection's receive right moves to the server. Retain its
    // originating service object across task-local port name translations.
    service: Option<Id>,
    make_send_count: u32,
    limit: Option<u32>,
    importance_donation: bool,
    kernel_owner: Option<Id>,
    semaphore: Option<Semaphore>,
    queue: VecDeque<Message>,
    // A receive right in transit is owned by its destination queue.
    transit: Option<Id>,
    wake: std::sync::Weak<std::os::windows::io::OwnedHandle>,
    watch_depth: bool,
}
impl Port {
    fn set_wake(&mut self, wake: std::sync::Weak<std::os::windows::io::OwnedHandle>) {
        self.watch_depth = false;
        self.wake = wake;
    }
    fn enqueue(&mut self, message: Message) {
        self.queue.push_back(message);
        if std::mem::take(&mut self.watch_depth) || self.queue.len() == 1 {
            self.signal_receiver();
        }
    }
    fn signal_receiver(&self) {
        if let Some(event) = self.wake.upgrade() {
            signal_boot_event(&event);
        }
    }
}
// Events are hints, never substitutes for queue or rights checks.
fn signal_boot_event(event: &std::os::windows::io::OwnedHandle) {
    use std::os::windows::io::AsRawHandle;
    unsafe { windows_sys::Win32::System::Threading::SetEvent(event.as_raw_handle()); }
}
struct Semaphore {
    count: u32,
    waiters: VecDeque<Id>,
    ready: BTreeSet<Id>,
}
enum TransferSlot {
    Inline(usize),
    Array(usize),
}

// The connection's task, its Darwin PID and the private boot identity
// have different lifetimes. Snapshot them together at enqueue time.
#[derive(Default)]
struct Sender {
    task: Id,
    reply_to: Id,
    pid: u32,
    credentials: Credentials,
    boot_audit: Option<BootAudit>,
}

struct Message {
    sender: Sender,
    packet: Packet,
    transfers: Vec<(TransferSlot, Transfer)>,
    mappings: Vec<SharedMapping>,
    sequence: Id,
}
#[derive(Clone, Copy)]
struct Transfer {
    id: Id,
    kind: u8,
}
impl Right {
    fn type_bits(&self) -> u32 {
        self.counts().iter().enumerate()
            .fold(0, |v, (i, &c)| v | (((c > 0) as u32) << (16 + i)))
    }
    fn counts(&self) -> [u32; 5] {
        match self {
            Self::Port { sends, receive, .. } => [(*sends).into(), (*receive).into(), 0, 0, 0],
            Self::Once(..) => [0, 0, 1, 0, 0],
            Self::Set => [0, 0, 0, 1, 0],
            Self::Dead(n) => [0, 0, 0, 0, (*n).into()],
        }
    }
    fn object(&self) -> Option<Id> {
        match self {
            Self::Port { object, .. } | Self::Once(object, _) => Some(*object),
            _ => None,
        }
    }
    fn receiver(&self) -> Kr<Id> {
        match self {
            Self::Port {
                object,
                receive: true,
                ..
            } => Ok(*object),
            _ => Err(INVALID_RIGHT),
        }
    }
}
fn updated(count: u16, delta: i32) -> Kr<u16> {
    if delta < -(count as i32) || delta > 65535 {
        return Err(INVALID_VALUE);
    }
    if count == 65535 && delta != -65535 {
        return Ok(count);
    }
    Ok((count as i32 + delta).min(65535) as u16)
}
impl Space {
    fn copy_send(&self, name: u32) -> Kr<Id> {
        match name {
            0 => Ok(0),
            u32::MAX => Ok(Id::MAX),
            _ => match self.get(name)? {
                Right::Port {
                    object, sends: 1.., ..
                } => Ok(*object),
                _ => Err(INVALID_RIGHT),
            },
        }
    }

    fn registered(&self, [a, b, c]: [u32; 3]) -> Kr<[Id; 3]> {
        Ok([self.copy_send(a)?, self.copy_send(b)?, self.copy_send(c)?])
    }

    fn get(&self, n: u32) -> Kr<&Right> {
        self.names.get(&n).ok_or(INVALID_NAME)
    }
    fn remove(&mut self, n: u32) {
        self.names.remove(&n);
        self.notifications.remove(&n);
    }
    fn add(&mut self, r: Right) -> u32 {
        loop {
            let n = self.next;
            self.next = self.next.wrapping_add(0x100);
            if let std::collections::btree_map::Entry::Vacant(e) = self.names.entry(n) {
                e.insert(r);
                return n;
            }
        }
    }
    fn grant(&mut self, t: Transfer) -> u32 {
        self.grant_with_serial(t, 0)
    }
    fn grant_with_serial(&mut self, t: Transfer, serial: Id) -> u32 {
        if t.kind == 18 {
            return self.add(Right::Once(t.id, serial));
        }
        for (&n, r) in &mut self.names {
            if let Right::Port {
                object,
                receive,
                sends,
                ..
            } = r
                && *object == t.id
            {
                if t.kind == 16 {
                    *receive = true
                } else {
                    *sends = sends.saturating_add(1)
                }
                return n;
            }
        }
        let right = Right::Port {
            object: t.id,
            receive: t.kind == 16,
            sends: (t.kind == 17) as u16,
            sets: Default::default(),
        };
        if let Some((&name, _)) = self.reserved.iter().find(|(_, id)| **id == t.id) {
            self.names.insert(name, right);
            name
        } else {
            self.add(right)
        }
    }
    fn take(&mut self, n: u32, disposition: u32) -> Kr<Transfer> {
        let right = self.names.get_mut(&n).ok_or(INVALID_NAME)?;
        let id = right.object().ok_or(INVALID_RIGHT)?;
        let kind = match (disposition, right) {
            (16, Right::Port { receive, sets, .. }) if *receive => {
                *receive = false;
                sets.clear();
                16
            }
            (17 | 19, Right::Port { sends, .. }) if *sends > 0 => {
                if disposition == 17 {
                    *sends = updated(*sends, -1)?
                }
                17
            }
            (18, Right::Once(..)) => {
                self.remove(n);
                18
            }
            (20 | 21, Right::Port { receive: true, .. }) => disposition as u8 - 3,
            _ => return Err(INVALID_RIGHT),
        };
        if matches!(
            self.names.get(&n),
            Some(Right::Port {
                receive: false,
                sends: 0,
                ..
            })
        ) {
            self.remove(n)
        }
        Ok(Transfer { id, kind })
    }
    fn insert(&mut self, n: u32, source: u32, d: u32) -> Kr<u32> {
        if n == 0 || n == u32::MAX {
            return Err(INVALID_NAME);
        }
        // MAKE_SEND on the receive name cannot move or rename the right.
        // Validate first so the common bootstrap case needs no Space clone.
        if n == source && d == 20 {
            let right = self.names.get_mut(&n).ok_or(INVALID_NAME)?;
            let Right::Port { object, receive: true, sends, .. } = right else {
                return Err(INVALID_RIGHT);
            };
            if self.reserved.get(&n).is_some_and(|id| id != object) {
                return Err(13);
            }
            *sends = sends.saturating_add(1);
            return Ok(0);
        }
        let mut space = self.clone();
        let t = space.take(source, d)?;
        if space.reserved.contains_key(&n) && space.reserved[&n] != t.id
            || n != source && space.reserved.contains_key(&source)
        {
            return Err(13);
        }
        if t.kind != 18
            && let Some((&other, _)) = space
                .names
                .iter()
                .find(|(_, r)| matches!(r,Right::Port{object,..} if *object==t.id))
        {
            if other != n {
                return Err(13);
            }
            if space.grant(t) != n {
                return Err(13);
            }
        } else {
            if space.names.contains_key(&n) {
                return Err(13);
            }
            let r = if t.kind == 18 {
                Right::Once(t.id, 0)
            } else {
                Right::Port {
                    object: t.id,
                    receive: t.kind == 16,
                    sends: (t.kind == 17) as u16,
                    sets: Default::default(),
                }
            };
            space.names.insert(n, r);
        }
        *self = space;
        Ok(0)
    }
    fn member(&mut self, n: u32, set: u32, op: i32) -> Kr<u32> {
        if (set != 0 || op != -20) && !matches!(self.get(set)?, Right::Set) {
            return Err(INVALID_RIGHT);
        }
        let Right::Port {
            receive: true,
            sets,
            ..
        } = self.names.get_mut(&n).ok_or(INVALID_NAME)?
        else {
            return Err(INVALID_RIGHT);
        };
        match op {
            -20 => {
                if set == 0 && sets.is_empty() {
                    return Err(12);
                }
                sets.clear();
                if set != 0 {
                    sets.insert(set);
                }
            }
            -22 => {
                if !sets.insert(set) {
                    return Err(11);
                }
            }
            -23 => {
                if !sets.remove(&set) {
                    return Err(12);
                }
            }
            _ => return Err(4),
        }
        Ok(0)
    }
    fn notify(&mut self, n: u32, notify: u32, d: u32, kind: NotificationKind) -> Kr<u32> {
        if !matches!(self.get(n)?, Right::Port { .. } | Right::Once(..)) {
            return Err(INVALID_RIGHT);
        }
        let old = if notify == 0 {
            self.notifications.remove(&n)
        } else {
            if !matches!(d, 18 | 21) || n == notify && d == 18 {
                return Err(INVALID_RIGHT);
            }
            let t = self.take(notify, d)?;
            self.notifications
                .insert(n, Notification { target: t.id, kind })
        };
        Ok(old.map_or(0, |old| {
            self.grant(Transfer {
                id: old.target,
                kind: 18,
            })
        }))
    }
}

impl State {
    fn serial(&mut self) -> Id {
        self.next_id += 1;
        self.next_id
    }
    fn port(&mut self, p: Port) -> Id {
        let id = self.serial();
        self.ports.insert(id, p);
        id
    }
    fn space(&mut self, task: Id) -> &mut Space {
        &mut self.tasks.get_mut(&task).unwrap().space
    }
    fn stats(&self) -> Stats {
        let mut stats = Stats {
            tasks: self.tasks.len(),
            ports: self.ports.len(),
            ..Default::default()
        };
        for p in self.ports.values() {
            stats.messages += p.queue.len();
            stats.mappings += p.queue.iter().map(|m| m.mappings.len()).sum::<usize>();
            if let Some(s) = &p.semaphore {
                stats.waiters += s.waiters.len()
            }
        }
        stats.mappings += self.display.mappings();
        stats.mappings += self.hid.mappings();
        stats.mappings += self.tasks.values().map(|t| t.pending.len()).sum::<usize>();
        stats.mappings += self.memory_entries.len();
        stats
    }
    fn kill(&mut self, ids: impl IntoIterator<Item = Id>) {
        let mut todo: Vec<_> = ids.into_iter().collect();
        while let Some(id) = todo.pop() {
            if let Some((target, guard)) = self.ports.get_mut(&id).and_then(|p| p.backup.take()) {
                // A backup participates in the same cycle check as MOVE_RECEIVE.
                // A dead target or a cycle leaves no reachable receiver.
                let mut next = Some(target);
                while let Some(ancestor) = next {
                    if ancestor == id {
                        break;
                    }
                    next = self.ports.get(&ancestor).and_then(|p| p.transit);
                }
                if next.is_none() && self.ports.contains_key(&target) {
                    let seq = self.serial();
                    let port = self.ports.get_mut(&id).unwrap();
                    port.set_wake(Default::default());
                    port.transit = Some(target);
                    port.context = guard.unwrap_or_default();
                    port.guarded = guard.is_some();
                    port.strict_guard = guard.is_some();
                    self.ports
                        .get_mut(&target)
                        .unwrap()
                        .enqueue(Message::port_destroyed(seq, id));
                    continue;
                }
            }
            self.fileports.remove(&id);
            self.audit_ports.remove(&id);
            self.io_ports.remove(&id);
            self.hid.drop_port(id);
            self.display.drop_port(id);
            self.memory_entries.remove(&id);
            self.timers.remove(&id);
            self.wake_boot_senders(id);
            let Some(p) = self.ports.remove(&id) else {
                continue;
            };
            self.no_senders.remove(&id);
            self.advance_generation(id);
            self.parked.remove(&id);
            self.services.retain(|_, v| *v != id);
            for msg in p.queue {
                self.discard_replies(&msg);
                todo.extend(msg.receivers())
            }
            let mut notices = Vec::new();
            for task in self.tasks.values_mut() {
                let s = &mut task.space;
                s.notifications.retain(|_, request| request.target != id);
                s.names.retain(|&n, r| {
                    if r.object() != Some(id) {
                        return true;
                    }
                    let mut refs = match r {
                        Right::Port { sends, .. } => *sends,
                        _ => 1,
                    };
                    if let Some(request) = s.notifications.remove(&n) {
                        notices.push((request.target, n));
                        refs = refs.saturating_add(1);
                    }
                    *r = Right::Dead(refs);
                    refs != 0
                });
            }
            for (target, n) in notices {
                let sequence = self.serial();
                if let Some(dest) = self.ports.get_mut(&target) {
                    dest.boot.used();
                    dest.enqueue(Message::dead_name(sequence, n));
                }
            }
        }
    }
    fn modify(&mut self, task: Id, n: u32, right: u32, delta: i32) -> Kr<u32> {
        if matches!(n, 0 | u32::MAX) && matches!(right, 0 | 2) {
            return Ok(0);
        }
        let s = self.space(task);
        let r = s.names.get_mut(&n).ok_or(INVALID_NAME)?;
        if r.counts().get(right as usize).copied().unwrap_or(0) == 0 {
            return Err(INVALID_RIGHT);
        }
        if delta == 0 {
            return Ok(0);
        }
        match (right, r) {
            (0, Right::Port { sends, receive, .. }) => {
                *sends = updated(*sends, delta)?;
                if *sends == 0 && !*receive {
                    s.remove(n)
                }
            }
            (4, Right::Dead(refs)) => {
                *refs = updated(*refs, delta)?;
                if *refs == 0 {
                    s.remove(n)
                }
            }
            (_, _) if delta != -1 => return Err(INVALID_VALUE),
            (1, Right::Port { object, .. }) => {
                let id = *object;
                // Preserve local send rights if the port has a live backup.
                s.take(n, 16)?;
                self.kill([id])
            }
            (3, Right::Set) => {
                s.remove(n);
                for r in s.names.values_mut() {
                    if let Right::Port { sets, .. } = r {
                        sets.remove(&n);
                    }
                }
            }
            (2, Right::Once(id, _)) => {
                let id = *id;
                s.remove(n);
                self.abandoned_reply(id);
            }
            _ => return Err(INVALID_RIGHT),
        }
        Ok(0)
    }
    fn copyout_send(&mut self, t: Id, id: Id) -> Kr<u32> {
        if id == 0 {
            Ok(0)
        } else if !self.ports.contains_key(&id) {
            Ok(u32::MAX)
        } else {
            Ok(self.space(t).grant(Transfer { id, kind: 17 }))
        }
    }

    fn stage_ports(&mut self, t: Id, ticket: Option<SpawnTicket>, actions: PortActions) -> Kr<u32> {
        let task = self.tasks.get_mut(&t).unwrap();
        let mut ports = task.ports;
        if ticket.is_some() {
            // Only the bootstrap, task-access and host slots are inherited.
            ports.special[10..].fill(0);
        }
        if let Some(names) = actions.registered {
            ports.registered = task.space.registered(names)?;
        }
        for (slot, name) in actions.special {
            ports.set(slot, task.space.copy_send(name)?)?;
        }
        for name in actions.validate {
            task.space.copy_send(name)?;
        }
        // PSPA_AU_SESSION is COPY_SEND. Validate all actions before changing
        // a live task. A staged send pins the target until inheritance.
        let mut audit = None;
        for name in actions.audit {
            let id = task.space.copy_send(name)?;
            if !self.audit_ports.contains_key(&id) {
                return Err(INVALID_RIGHT);
            }
            audit = Some(id);
        }
        if let Some(ticket) = ticket {
            task.staged = Some((ticket, ports, audit));
        } else {
            // SETEXEC commits all overrides together after loading the new image.
            task.ports = ports;
            if let Some(id) = audit {
                let info = self.audit_ports[&id];
                if task.credentials.audit.asid != info.asid {
                    task.credentials.audit = info;
                }
            }
            task.exec_generation = task.exec_generation.wrapping_add(1);
        }
        Ok(0)
    }

    // The kernel emits at most one outstanding mk_timer_expire_msg_t per
    // timer. Delivery uses the ordinary receive queue, including port sets.
    fn expire_timers(&mut self) {
        let now = Instant::now();
        for (&id, arm) in &mut self.timers {
            if arm.is_some_and(|(when, _)| when <= now) {
                *arm = None;
                let port = self.ports.get_mut(&id).unwrap();
                if port
                    .queue
                    .iter()
                    .any(|msg| msg.sender.task == 0 && msg.packet.bytes.len() == 48)
                {
                    continue;
                }
                let mut bytes = vec![0; 48];
                message::put(&mut bytes, 0, 17 << 8);
                message::put(&mut bytes, 4, 48);
                self.next_id += 1;
                let seq = self.next_id;
                port.enqueue(Message {
                    sender: Sender::default(),
                    packet: Packet {
                        bytes,
                        ..Default::default()
                    },
                    transfers: vec![],
                    mappings: vec![],
                    sequence: seq,
                });
            }
        }
    }

    fn audit_session(&self, asid: u32) -> Option<AuditInfo> {
        self.audit_ports
            .values()
            .copied()
            .find(|a| a.asid == asid)
            .or_else(|| {
                self.tasks
                    .values()
                    .map(|task| task.credentials.audit)
                    .find(|a| a.asid == asid)
                    .map(|a| AuditInfo { mask: [0; 2], ..a })
            })
    }

    fn audit_port(&mut self, t: Id, asid: u32) -> Kr<u32> {
        let caller = self.tasks[&t].credentials;
        let asid = if asid == u32::MAX {
            caller.audit.asid
        } else {
            asid
        };
        if asid != caller.audit.asid && caller.user[1] != 0 {
            return Err(1);
        }
        let id = if let Some((&id, _)) = self.audit_ports.iter().find(|(_, a)| a.asid == asid) {
            id
        } else {
            let mut info = self.audit_session(asid).ok_or(22u32)?;
            info.mask = caller.audit.mask;
            let id = self.port(Port::default());
            self.audit_ports.insert(id, info);
            id
        };
        self.copyout_send(t, id)
    }

    // Audit sessions live as long as their members or send rights. Hold the kernel state
    // mutex across lookup, policy checks, adoption and token publication.
    fn audit(&mut self, t: Id, request: AuditRequest) -> Result<AuditInfo, i32> {
        let caller = self.tasks[&t].credentials;
        let root = caller.user[1] == 0;
        let visible = |mut info: AuditInfo| {
            if !root {
                info.mask = [u32::MAX; 2];
            }
            Ok(info)
        };
        let mut new = match request {
            AuditRequest::Current => return visible(caller.audit),
            AuditRequest::Session(id) => return visible(self.audit_session(id).ok_or(22)?),
            AuditRequest::Join(name) => {
                // COPY_SEND. Joining never consumes the user's send right,
                // and does not change uid/gid or the session's flags.
                let id = self.tasks[&t].space.copy_send(name).map_err(|_| 22)?;
                let info = *self.audit_ports.get(&id).ok_or(22)?;
                if info.asid == caller.audit.asid {
                    return visible(caller.audit);
                }
                self.tasks.get_mut(&t).unwrap().credentials.audit = info;
                return visible(info);
            }
            AuditRequest::SetFlags(flags) => AuditInfo {
                flags,
                ..caller.audit
            },
            _ if !root => return Err(1),
            AuditRequest::Process(pid) => {
                if !(1..=99999).contains(&pid) {
                    return Err(22);
                }
                let target = if pid == 1 {
                    self.init.ok_or(3)?
                } else {
                    Id::from(pid)
                };
                if pid != 1 && self.init == Some(target) {
                    return Err(3);
                }
                return Ok(self.tasks.get(&target).ok_or(3)?.credentials.audit);
            }
            AuditRequest::SetId(auid) => AuditInfo {
                auid,
                ..caller.audit
            },
            AuditRequest::Set(info) => info,
        };
        if !matches!(new.terminal[1], 4 | 16) {
            return Err(22);
        }
        if matches!(new.asid, 0 | u32::MAX) {
            loop {
                let id = self.next_asid.max(AUDIT_SESSION + 1);
                self.next_asid = id + 1;
                if self.next_asid == u32::MAX {
                    self.next_asid = AUDIT_SESSION + 1;
                }
                if self.audit_session(id).is_none() {
                    new.asid = id;
                    break;
                }
            }
        } else if let Some(old) = self.audit_session(new.asid) {
            // XNU audit_session_update_check. Members may clear their
            // authenticated bit, but may never grant themselves access.
            let writable = if root { 0x0010 | 0x2000 | 0x4000 } else { 0 };
            if old.auid != u32::MAX && old.auid != new.auid
                || old.terminal[..3] != [0, 4, 0] && old.terminal != new.terminal
                || (new.flags & !old.flags) & !writable != 0
                || (old.flags & !new.flags) & !(writable | 0x4000) != 0
            {
                return Err(22);
            }
            for info in self
                .tasks
                .values_mut()
                .map(|task| &mut task.credentials.audit)
                .chain(self.audit_ports.values_mut())
            {
                if info.asid == new.asid {
                    *info = AuditInfo {
                        mask: info.mask,
                        ..new
                    };
                }
            }
        }
        self.tasks.get_mut(&t).unwrap().credentials.audit = new;
        visible(new)
    }

    fn peek(&self, t: Id, name: u32) -> Kr<Option<(u32, u32)>> {
        Ok(self.ready(t, name)?.map(|(member, id)| {
            let msg = self.ports[&id].queue.front().unwrap();
            (member, msg.packet.bytes.len() as u32)
        }))
    }

    fn boot_ready(&self, jobs: &[(&str, &str)]) -> bool {
        self.task_for_pid(1)
            .is_some_and(|init| self.ports.contains_key(&init.ports.bootstrap()))
            && jobs.iter().all(|&(_, path)| {
                self.tasks
                    .values()
                    .any(|task| matches!(&task.image, Some((image, 1, _)) if image == path))
            })
    }

    fn task_id_for_pid(&self, pid: u32) -> Option<Id> {
        if pid == 1 {
            self.init
        } else {
            Some(pid as Id).filter(|id| Some(*id) != self.init)
        }
    }

    fn task_for_pid(&self, pid: u32) -> Option<&Task> {
        self.tasks.get(&self.task_id_for_pid(pid)?)
    }

    fn bump_termination_epoch(&mut self) {
        use std::sync::atomic::{AtomicU32, Ordering};
        if self.termination_epoch.is_none() {
            self.termination_epoch = SharedMapping::create(4).ok();
        }
        if let Some(mapping) = &self.termination_epoch {
            // SAFETY: a page-aligned, four-byte section used only for atomic access.
            let word = unsafe { AtomicU32::from_ptr(mapping.page_ptr(0).cast()) };
            word.fetch_add(1, Ordering::Release);
        }
    }

    fn terminate_process(&mut self, caller: Id, pid: u32, signal: u32) -> Kr<u32> {
        if pid == 0 {
            return Err(22); // EINVAL
        }
        let target_id = self.task_id_for_pid(pid).ok_or(3u32)?; // ESRCH
        if !self.tasks.contains_key(&target_id) {
            return Err(3); // ESRCH
        }
        // XNU never permits terminating launchd (PID 1).
        if self.init == Some(target_id) {
            return Err(1); // EPERM
        }
        let caller_uid = self.tasks[&caller].credentials.user;
        let target_uid = self.tasks[&target_id].credentials.user;
        let allowed = target_id == caller
            || caller_uid[1] == 0
            || caller_uid[0] == target_uid[0]
            || caller_uid[0] == target_uid[2]
            || caller_uid[1] == target_uid[0]
            || caller_uid[1] == target_uid[2];
        if !allowed {
            return Err(1); // EPERM
        }
        if signal != 0 {
            self.tasks.get_mut(&target_id).unwrap().terminated = Some(signal);
            self.exit_status.insert(pid, signal & 0x7f);
            self.bump_termination_epoch();
        }
        Ok(0)
    }

    fn simple(&mut self, t: Id, req: Request) -> Kr<u32> {
        // In managed sessions only catalog endpoints confer bootstrap rights.
        // Do not allow staging a spawn or claiming the first-task slot to
        // bypass per-client service grants.
        if self.restrict_services(t)
            && matches!(
                req,
                Request::Publish(..)
                    | Request::Init
                    | Request::StagePorts(..)
                    | Request::InheritPorts(_)
            )
        {
            return Err(INVALID_RIGHT);
        }
        let s = self.space(t);
        match req {
            Request::Credentials(ids) => {
                let credentials = &mut self.tasks.get_mut(&t).unwrap().credentials;
                credentials.user = ids.user;
                credentials.group = ids.group;
                Ok(0)
            }
            Request::AuditPort(asid) => self.audit_port(t, asid),
            Request::Pid => Ok(if self.init == Some(t) { 1 } else { t as u32 }),
            Request::DenyAttach => {
                // A task cannot already have a debugger here. There is no
                // supported debug transport, and attach never grants rights.
                self.tasks.get_mut(&t).unwrap().deny_attach = true;
                Ok(0)
            }
            Request::DebugAttach(pid) => {
                let target = if pid == 1 {
                    self.init
                } else {
                    Some(pid as Id).filter(|id| Some(*id) != self.init)
                };
                let task = target.and_then(|id| self.tasks.get(&id)).ok_or(3u32)?;
                Err(if task.deny_attach || target == Some(t) {
                    1
                } else {
                    45
                })
            }
            Request::Register(names) => {
                let registered = s.registered(names)?;
                self.tasks.get_mut(&t).unwrap().ports.registered = registered;
                Ok(0)
            }
            Request::Registered(i) => {
                let id = *self.tasks[&t]
                    .ports
                    .registered
                    .get(i as usize)
                    .ok_or(INVALID_VALUE)?;
                self.copyout_send(t, id)
            }
            Request::StagePorts(ticket, actions) => self.stage_ports(t, ticket, actions),
            Request::CancelPorts => {
                self.tasks.get_mut(&t).unwrap().staged = None;
                Ok(0)
            }
            Request::InheritPorts(ticket) => {
                let (&parent, task) = self
                    .tasks
                    .iter_mut()
                    .find(|(_, task)| task.staged.is_some_and(|(key, _, _)| key == ticket))
                    .ok_or(INVALID_VALUE)?;
                let (_, ports, target) = task.staged.take().unwrap();
                let mut audit = task.credentials.audit;
                if let Some(id) = target {
                    let info = self.audit_ports.get(&id).ok_or(INVALID_RIGHT)?;
                    if info.asid != audit.asid {
                        audit = *info;
                    }
                }
                let child = self.tasks.get_mut(&t).unwrap();
                child.ports = ports;
                child.credentials.audit = audit;
                Ok(if self.init == Some(parent) {
                    1
                } else {
                    parent as u32
                })
            }
            Request::Init => {
                if self.init.is_some() || t != 100 {
                    return Err(8);
                }
                self.init = Some(t);
                Ok(1)
            }
            Request::CreateIdentity => {
                let id = match self.tasks[&t].identity_port {
                    Some(id) => id,
                    None => {
                        let id = self.port(Port {
                            kernel_owner: Some(t),
                            ..Default::default()
                        });
                        self.tasks.get_mut(&t).unwrap().identity_port = Some(id);
                        id
                    }
                };
                self.copyout_send(t, id)
            }
            Request::ResolveIdentity(name)
            | Request::IdentityPid(name)
            | Request::TaskPid(name) => {
                let id = s.copy_send(name)?;
                let owner = self
                    .ports
                    .get(&id)
                    .and_then(|p| p.kernel_owner)
                    .ok_or(4u32)?;
                let target = self.tasks.get(&owner).ok_or(16u32)?;
                let valid = if matches!(req, Request::IdentityPid(_) | Request::ResolveIdentity(_))
                {
                    target.identity_port == Some(id)
                } else {
                    target.name_port == id || target.space.reserved.get(&0x103) == Some(&id)
                };
                if !valid {
                    return Err(4);
                }
                if matches!(req, Request::ResolveIdentity(_)) {
                    let object = *target.space.reserved.get(&0x103).ok_or(4u32)?;
                    return self.copyout_send(t, object);
                }
                Ok(if self.init == Some(owner) {
                    1
                } else {
                    owner as u32
                })
            }
            Request::ProcessGeneration(pid) | Request::TaskName(pid) => {
                let task = self.task_for_pid(pid).ok_or(16u32)?;
                if matches!(req, Request::TaskName(_)) {
                    self.copyout_send(t, task.name_port)
                } else {
                    Ok(task.exec_generation)
                }
            }
            Request::Ready(name) => Ok(self.ready(t, name)?.map_or(0, |(member, _)| member)),
            Request::Special(slot) => {
                let id = *self.tasks[&t]
                    .ports
                    .special
                    .get(slot as usize)
                    .ok_or(INVALID_VALUE)?;
                self.copyout_send(t, id)
            }
            Request::SetSpecial(slot, name) => {
                let id = s.copy_send(name)?;
                self.tasks.get_mut(&t).unwrap().ports.set(slot, id)?;
                Ok(0)
            }
            Request::IoPort => {
                let id = self.port(Port {
                    kernel_owner: Some(t),
                    ..Default::default()
                });
                self.io_ports.insert(id);
                self.copyout_send(t, id)
            }
            Request::SelfPort(name) => {
                let id = *s.reserved.get(&name).ok_or(INVALID_NAME)?;
                Ok(s.grant(Transfer { id, kind: 17 }))
            }
            Request::ThreadPort(tid) => {
                let id = match self.tasks[&t].threads.get(&tid) {
                    Some(&id) => id,
                    None => {
                        let id = self.port(Port {
                            kernel_owner: Some(t),
                            ..Default::default()
                        });
                        self.tasks.get_mut(&t).unwrap().threads.insert(tid, id);
                        id
                    }
                };
                Ok(self.space(t).grant(Transfer { id, kind: 17 }))
            }
            Request::RetireThread(tid) => {
                let id = self
                    .tasks
                    .get_mut(&t)
                    .unwrap()
                    .threads
                    .remove(&tid)
                    .ok_or(INVALID_NAME)?;
                self.kill([id]);
                Ok(0)
            }
            Request::IsSemaphore(n) => Ok(self.sem_id(t, n).is_ok() as u32),
            Request::BindService(connection, service) => {
                let id = s.get(connection)?.receiver()?;
                let Right::Port {
                    object, sends: 1.., ..
                } = *s.get(service)?
                else {
                    return Err(INVALID_RIGHT);
                };
                let port = self.ports.get_mut(&id).ok_or(INVALID_RIGHT)?;
                if port.service.is_some() || object == id {
                    return Err(INVALID_RIGHT);
                }
                port.service = Some(object);
                Ok(0)
            }
            Request::CheckService(connection, service) => {
                let id = s.get(connection)?.receiver()?;
                let service = s.get(service)?.receiver()?;
                (self.ports[&id].service == Some(service))
                    .then_some(0)
                    .ok_or(20)
            }
            Request::SetContext(n, context) => {
                let id = s.get(n)?.receiver()?;
                let port = self.ports.get_mut(&id).unwrap();
                if port.strict_guard {
                    return Err(4);
                }
                port.context = context;
                Ok(0)
            }
            Request::Guard(n, guard, strict) => {
                let id = s.get(n)?.receiver()?;
                let port = self.ports.get_mut(&id).unwrap();
                if port.context != 0 {
                    return Err(4);
                }
                port.context = guard;
                port.guarded = true;
                port.strict_guard = strict;
                Ok(0)
            }
            Request::Unguard(n, guard) => {
                let id = s.get(n)?.receiver()?;
                let port = self.ports.get_mut(&id).unwrap();
                if !port.guarded || port.context != guard {
                    return Err(4);
                }
                port.context = 0;
                port.guarded = false;
                port.strict_guard = false;
                Ok(0)
            }
            Request::AssertGuard(n, guard) => {
                let id = s.get(n)?.receiver()?;
                let port = &self.ports[&id];
                if !port.strict_guard || guard != port.context {
                    return Err(4);
                }
                Ok(0)
            }
            Request::EnableDonation(n) => {
                if matches!(n, 0 | u32::MAX) {
                    return Err(INVALID_RIGHT);
                }
                let id = s.get(n)?.receiver()?;
                let port = self.ports.get_mut(&id).unwrap();
                if port.kernel_owner.is_some() || self.timers.contains_key(&id) {
                    return Err(4);
                }
                // Like XNU, both receiver flavors mark the underlying port.
                // WSM has no App Nap or host priority donation to schedule.
                port.importance_donation = true;
                Ok(0)
            }
            Request::Limit(n, limit) => {
                if limit > 1024 {
                    return Err(4);
                }
                let id = s.get(n)?.receiver()?;
                self.ports.get_mut(&id).unwrap().limit = Some(limit);
                self.wake_senders(id);
                Ok(0)
            }
            Request::TimerCreate => {
                let wake = self.tasks[&t].wake.as_ref().map(Arc::downgrade).unwrap_or_default();
                let id = self.port(Port { wake, ..Port::default() });
                self.timers.insert(id, None);
                Ok(self.space(t).grant(Transfer { id, kind: 16 }))
            }
            Request::TimerDestroy(name) => {
                let id = s.get(name)?.receiver()?;
                if !self.timers.contains_key(&id) {
                    return Err(4);
                }
                self.simple(t, Request::Destroy(name))
            }
            Request::TimerArm(name, deadline, now) => {
                use crate::commpage::APPLE_TIMEBASE_HZ;
                let id = s.get(name)?.receiver()?;
                let timer = self.timers.get_mut(&id).ok_or(4u32)?;
                let ticks = deadline.saturating_sub(now);
                let delay = Duration::new(
                    ticks / APPLE_TIMEBASE_HZ,
                    ((ticks % APPLE_TIMEBASE_HZ) * 1_000_000_000).div_ceil(APPLE_TIMEBASE_HZ)
                        as u32,
                );
                *timer = Some((Instant::now().checked_add(delay).ok_or(4u32)?, deadline));
                Ok(0)
            }
            Request::Allocate(1) => {
                let boot = if self.tasks[&t].boot_system {
                    BootPort::Fresh(t)
                } else {
                    BootPort::Ordinary
                };
                let wake = self.tasks[&t].wake.as_ref().map(Arc::downgrade).unwrap_or_default();
                let id = self.port(Port { boot, wake, ..Port::default() });
                Ok(self.space(t).grant(Transfer { id, kind: 16 }))
            }
            Request::Allocate(3) => Ok(s.add(Right::Set)),
            Request::Allocate(4) => Ok(s.add(Right::Dead(1))),
            Request::Modify(n, r, d) => self.modify(t, n, r, d),
            Request::Destroy(n) => {
                if matches!(s.get(n)?, Right::Once(..)) {
                    return self.modify(t, n, 2, -1);
                }
                if matches!(s.get(n)?, Right::Set) {
                    return self.modify(t, n, 3, -1);
                }
                let id = s.get(n)?.receiver().ok();
                s.remove(n);
                self.kill(id);
                Ok(0)
            }
            Request::Deallocate(n) => {
                if n == 0 || n == u32::MAX {
                    return Ok(0);
                }
                let r = match s.get(n)? {
                    Right::Once(..) => 2,
                    Right::Dead(_) => 4,
                    _ => 0,
                };
                self.modify(t, n, r, -1)
            }
            Request::Insert(n, source, d) => {
                s.insert(n, source, d)?;
                if d == 20 {
                    let id = s.get(source)?.receiver()?;
                    let port = self.ports.get_mut(&id).unwrap();
                    port.make_send_count = port.make_send_count.wrapping_add(1);
                }
                Ok(0)
            }
            Request::Member(n, set, op) => s.member(n, set, op),
            Request::Type(n) => Ok(s.get(n)?.type_bits()),
            Request::Refs(n, r) => s
                .get(n)?
                .counts()
                .get(r as usize)
                .copied()
                .ok_or(INVALID_RIGHT),
            Request::NoSenders(n, target, d, sync) => {
                let id = s.get(n)?.receiver()?;
                let old = if target == 0 {
                    self.no_senders.remove(&id)
                } else {
                    if !matches!(d, 18 | 21) {
                        return Err(INVALID_RIGHT);
                    }
                    let target = s.take(target, d)?.id;
                    self.no_senders.insert(id, (target, sync))
                };
                Ok(old.map_or(0, |(old, _)| {
                    self.space(t).grant(Transfer { id: old, kind: 18 })
                }))
            }
            Request::Backup(n, target, d) => {
                let id = s.get(n)?.receiver()?;
                if self.managed_port(id) {
                    return Err(INVALID_RIGHT);
                }
                if self.ports[&id].backup.is_some() {
                    return Err(5); // KERN_FAILURE on duplicate registration
                }
                if target != 0 {
                    if !matches!(d, 18 | 21) {
                        return Err(INVALID_RIGHT);
                    }
                    let backup = self.space(t).take(target, d)?;
                    let port = self.ports.get_mut(&id).unwrap();
                    port.backup = Some((backup.id, port.strict_guard.then_some(port.context)));
                }
                Ok(0)
            }
            Request::Notify(n, target, d, immediate)
            | Request::NotifySendPossible(n, target, d, immediate) => {
                let possible = matches!(req, Request::NotifySendPossible(..));
                if target == 0 && !s.notifications.contains_key(&n) {
                    s.get(n)?;
                    return Ok(0);
                }
                if let Right::Dead(count) = *s.get(n)? {
                    if !(immediate || possible) || target == 0 || !matches!(d, 18 | 21) {
                        return Err(INVALID_RIGHT);
                    }
                    let id = s.take(target, d)?.id;
                    s.names.insert(n, Right::Dead(count.saturating_add(1)));
                    let seq = self.serial();
                    let port = self.ports.get_mut(&id).unwrap();
                    port.boot.used();
                    port.enqueue(Message::dead_name(seq, n));
                    return Ok(0);
                }
                let kind = if possible {
                    NotificationKind::SendPossible { armed: immediate }
                } else {
                    NotificationKind::DeadName
                };
                let object = s.get(target).ok().and_then(Right::object);
                let prev = s.notify(n, target, d, kind)?;
                if let Some(port) = object.and_then(|id| self.ports.get_mut(&id)) {
                    port.boot.used();
                }
                if possible && immediate && target != 0 {
                    let right = self.tasks[&t].space.get(n)?;
                    let id = right.object().ok_or(INVALID_RIGHT)?;
                    let once = matches!(right, Right::Once(..));
                    let port = &self.ports[&id];
                    if once || port.kernel_owner.is_some() || !port.full() {
                        let request = self.space(t).notifications.remove(&n).unwrap();
                        self.send_possible(request.target, n);
                    }
                }
                Ok(prev)
            }
            Request::CheckIn(key) => self.check_in(t, key),
            Request::ServiceGeneration(live) => self.service_generation(t, live),
            Request::Publish(key, n) => {
                let id = s.get(n)?.receiver()?;
                if self.services.contains_key(&key) {
                    return Err(13);
                }
                self.ports.get_mut(&id).unwrap().boot.used();
                self.services.insert(key, id);
                Ok(0)
            }
            Request::Lookup(key) => self.lookup(t, key),
            Request::MakeFileport(info, raw) => self.make_fileport(t, info, raw),
            Request::MakeMemoryEntry(name, size, prot, data_offset) => {
                if data_offset >= crate::vm::GUEST_PAGE_SIZE || data_offset >= size as u64 {
                    return Err(INVALID_VALUE);
                }
                let mapping = SharedMapping::open(&name, size).map_err(|_| INVALID_VALUE)?;
                let id = self.port(Port::default());
                self.memory_entries.insert(id, (mapping, prot, data_offset));
                Ok(self.space(t).grant(Transfer { id, kind: 17 }))
            }
            Request::ShmUnlink(name) => self.shm.remove(&name).map(|_| 0).ok_or(2),
            Request::CreateSemaphore(policy, value) => {
                if value < 0 || !matches!(policy, 0 | 2 | 4 | 6) {
                    return Err(4);
                }
                let id = self.port(Port {
                    kernel_owner: Some(t),
                    semaphore: Some(Semaphore {
                        count: value as u32,
                        waiters: Default::default(),
                        ready: Default::default(),
                    }),
                    ..Default::default()
                });
                Ok(self.space(t).grant(Transfer { id, kind: 17 }))
            }
            Request::DestroySemaphore(n) => {
                let id = self
                    .sem_id(t, n)
                    .map_err(|e| if e == 20 { 4 } else { SEND_INVALID_RIGHT })?;
                if self.ports[&id].kernel_owner != Some(t) {
                    return Err(4);
                }
                self.space(t).take(n, 17)?;
                self.kill([id]);
                Ok(0)
            }
            Request::FinishReceive(success) => {
                self.finish_peer_receive(t, success);
                let task = self.tasks.get_mut(&t).unwrap();
                task.pending.clear();
                let grants = std::mem::take(&mut task.grants);
                if !success {
                    for (n, right) in grants.into_iter().rev() {
                        // Port death may have converted a newly granted send right.
                        let right = if matches!(self.space(t).get(n), Ok(Right::Dead(_))) {
                            4
                        } else {
                            right
                        };
                        let _ = self.modify(t, n, right, -1);
                    }
                }
                Ok(0)
            }
            _ => Err(4),
        }
    }
    fn sem_id(&self, t: Id, n: u32) -> Kr<Id> {
        let Right::Port {
            object, sends: 1.., ..
        } = self.tasks[&t].space.get(n)?
        else {
            return Err(INVALID_RIGHT);
        };
        self.ports[object].semaphore.as_ref().ok_or(20u32)?;
        Ok(*object)
    }
    fn sem(&mut self, id: Id) -> Kr<&mut Semaphore> {
        self.ports
            .get_mut(&id)
            .and_then(|p| p.semaphore.as_mut())
            .ok_or(37)
    }
}
impl Kernel {
    // Roll back a bridge-local MAKE_SEND_ONCE if the handoff failed. A
    // normal deallocate would queue MACH_NOTIFY_SEND_ONCE even though the
    // guest still holds its original right. Never cancel a remote reply.
    pub(crate) fn cancel_extract_once(&self, t: Id, receiver: u32, alias: u32) -> Kr<u32> {
        let mut state = self.state.lock().unwrap();
        let space = &mut state.tasks.get_mut(&t).ok_or(INVALID_NAME)?.space;
        let id = space.get(receiver)?.receiver()?;
        if !matches!(space.get(alias)?, Right::Once(object, 0) if *object == id) {
            return Err(INVALID_RIGHT);
        }
        space.remove(alias);
        Ok(0)
    }

    // Observe the state without allocating an observer task. Even a brief
    // connection before launchd claims init would consume task 100.
    pub(crate) fn wait_for_boot(&self, jobs: &[(&str, &str)]) {
        let mut state = self.state.lock().unwrap();
        while !state.boot_ready(jobs) {
            state = self.changed.wait(state).unwrap();
        }
    }

    pub(crate) fn attach(&self) -> Id {
        self.attach_process(fileport::process(std::process::id()), Access::Unrestricted)
    }
    // The inherited pipe belongs to another worker. It must not be able
    // to name handles in the coordinator's process via a fileport request.
    pub(crate) fn attach_with_access(&self, access: Access) -> Id {
        self.attach_process(None, access)
    }
    fn attach_process(
        &self,
        worker: Option<std::os::windows::io::OwnedHandle>,
        access: Access,
    ) -> Id {
        let mut state = self.state.lock().unwrap();
        Self::attach_locked(&mut state, worker, access)
    }
    fn attach_locked(
        state: &mut State,
        worker: Option<std::os::windows::io::OwnedHandle>,
        access: Access,
    ) -> Id {
        let t = state.next_task + 100;
        state.next_task += 1;
        let mut task = Task {
            // Name rights permit identification without granting task control.
            name_port: state.port(Port {
                kernel_owner: Some(t),
                ..Default::default()
            }),
            worker,
            access,
            ..Task::default()
        };
        // Before init is claimed, independent clients can already share
        // the initial session. Attach with its current metadata.
        if let Some(info) = state.audit_session(AUDIT_SESSION) {
            task.credentials.audit = AuditInfo {
                mask: [0; 2],
                ..info
            };
        }
        for name in [0x103, 0x203, 0x303, 0x403, 0x503] {
            let id = state.port(Port {
                kernel_owner: Some(t),
                ..Default::default()
            });
            task.space.reserved.insert(name, id);
            task.space.grant(Transfer { id, kind: 17 });
        }
        // A worker attached directly by the session host joins init's
        // bootstrap namespace. spawn subsequently installs the parent's snapshot.
        if let Some(init) = state.init {
            task.credentials.audit = state.tasks[&init].credentials.audit;
            task.ports.special[4] = state.tasks[&init].ports.bootstrap();
        }
        task.space.next = 0x1003;
        state.tasks.insert(t, task);
        t
    }
    pub fn detach(&self, t: Id) {
        self.detach_task(t, false);
    }
    pub fn revoke_task(&self, t: Id) {
        self.detach_task(t, true);
    }
    fn detach_task(&self, t: Id, revoked: bool) {
        let mut state = self.state.lock().unwrap();
        if let Some(task) = state.tasks.remove(&t) {
            state.send_watches.retain(|_, entries| {
                entries.remove(&t);
                !entries.is_empty()
            });
            if task.boot_image.parent.is_some() {
                state.end_boot_image(t);
            }
            let pid = if state.init == Some(t) { 1 } else { t as u32 };
            if let Some(sig) = task.terminated {
                state.exit_status.insert(pid, sig & 0x7f);
            }
            state.display.detach(t);
            state.fs_events.detach(t);
            if state.init == Some(t) {
                state.init = None;
            }
            let mut dead: Vec<_> = task
                .space
                .names
                .values()
                .filter_map(|r| r.receiver().ok())
                .collect();
            if revoked {
                state.discard_sender(t, &mut dead);
            }
            for (&id, port) in &mut state.ports {
                if port.kernel_owner == Some(t) {
                    dead.push(id)
                }
                if let Some(sem) = &mut port.semaphore {
                    sem.waiters.retain(|&x| x != t);
                    sem.ready.remove(&t);
                }
            }
            state.park_service(&task.access, &mut dead);
            state.kill(dead);
            for right in task.space.names.values() {
                if let Right::Once(id, _) = right {
                    state.abandoned_reply(*id);
                }
            }
            state.notify_no_senders();
            state.collect_fileports();
            self.changed.notify_all();
        }
    }
    pub(crate) fn dispatch(self: &Arc<Self>, t: Id, req: Request) -> Reply {
        let mut state = self.state.lock().unwrap();
        if !state.tasks.contains_key(&t) {
            return Reply::Value(Err(INVALID_NAME));
        }
        // Pure read-only task/namespace lookups never inspect timers or queues.
        if !matches!(
            req,
            Request::Pid | Request::Type(_) | Request::Refs(_, _) | Request::ProcessGeneration(_)
        ) {
            state.expire_timers();
        }
        let result = match req {
            // Only a host-created private pipe can dispatch boot requests.
            Request::BootExec(_)
            | Request::BootCancelExtractOnce(..)
            | Request::BootAttach(_)
            | Request::BootDropIds(..)
            | Request::BootServicePort(..)
            | Request::BootPublishImage(..)
            | Request::BootPeerImage(..)
            | Request::BootStatuses(_) | Request::BootPoll(..)
            | Request::BootEnableTaskNameBroker | Request::BootForegroundTask(_)
            | Request::BootLaunchTask(..)
            | Request::BootEnableForegroundReceiver | Request::BootValidForegroundReply(..) => return Reply::Value(Err(INVALID_RIGHT)),
            Request::MapInto(task, entry, range) => {
                return Reply::Mapped(self.remote_map(state, t, task, entry, range));
            }
            Request::Mapped(ticket, result) => {
                let ack = state
                    .tasks
                    .get_mut(&t)
                    .unwrap()
                    .remote_map
                    .as_mut()
                    .ok_or(INVALID_NAME)
                    .and_then(|pending| pending.complete(ticket, result));
                self.changed.notify_all();
                return Reply::Value(ack);
            }
            Request::TaskAudit(name) => {
                return match state.simple(t, Request::TaskPid(name)) {
                    Ok(pid) => {
                        let target = if pid == 1 {
                            state.init.unwrap()
                        } else {
                            pid as Id
                        };
                        Reply::TaskAudit(state.tasks[&target].credentials.token(pid))
                    }
                    Err(e) => Reply::Value(Err(e)),
                };
            }
            Request::FsInterest
            | Request::FsWatch(..)
            | Request::FsFilter(..)
            | Request::FsUnwatch(..)
            | Request::FsRead(..)
            | Request::FsNotify(..) => {
                // These queues are polled by the guest's scheduler. No Mach
                // rights change and sleeping Mach receivers need not wake up.
                return state
                    .fs_request(t, req)
                    .unwrap_or_else(|e| Reply::Value(Err(e)));
            }
            // A poll changes no send rights. Sweeping every task and waking
            // every blocked receiver here makes idle workqueues poll each other.
            Request::Poll(queries) => {
                if queries.len() > MAX_POLL {
                    return Reply::Value(Err(INVALID_VALUE));
                }
                return Reply::Readiness(
                    queries
                        .into_iter()
                        .map(|query| match query {
                            Poll::Port(name) => Readiness::Port(state.peek(t, name)),
                            Poll::Process(pid) => Readiness::Process(
                                state.task_for_pid(pid).map(|task| task.exec_generation),
                            ),
                        })
                        .collect(),
                );
            }
            Request::Peek(name) => {
                return match state.peek(t, name) {
                    Ok(head) => Reply::Peek(head),
                    Err(e) => Reply::Value(Err(e)),
                };
            }
            // Successful copyout only releases temporary mappings and grant
            // bookkeeping. Failed copyout drops rights and needs the full sweep.
            Request::FinishReceive(true)
            | Request::Ready(_)
            | Request::ProcessGeneration(_)
            | Request::Pid
            | Request::Type(_)
            | Request::Refs(_, _) => return Reply::Value(state.simple(t, req)),
            Request::GetContext(name) => {
                return match state.space(t).get(name).and_then(Right::receiver) {
                    Ok(id) => {
                        let port = &state.ports[&id];
                        Reply::Context(if port.strict_guard { 0 } else { port.context })
                    }
                    Err(kr) => Reply::Value(Err(kr)),
                };
            }
            Request::TimerCancel(name) => {
                let deadline = state
                    .space(t)
                    .get(name)
                    .and_then(Right::receiver)
                    .and_then(|id| state.timers.get_mut(&id).ok_or(4u32));
                match deadline {
                    Ok(timer) => Reply::TimerDeadline(timer.take().map_or(0, |(_, ticks)| ticks)),
                    Err(kr) => Reply::Value(Err(kr)),
                }
            }
            Request::Extract(name, disposition) => {
                if !(16..=21).contains(&disposition) {
                    return Reply::Value(Err(INVALID_VALUE));
                }
                match state.space(t).take(name, disposition) {
                    Ok(transfer) => {
                        if disposition == 20 {
                            let port = state.ports.get_mut(&transfer.id).unwrap();
                            port.make_send_count = port.make_send_count.wrapping_add(1);
                        }
                        let extracted = state.space(t).grant(transfer);
                        Reply::Extracted(extracted, transfer.kind)
                    }
                    Err(e) => Reply::Value(Err(e)),
                }
            }
            Request::TerminationEpoch => {
                if state.termination_epoch.is_none() {
                    state.termination_epoch = SharedMapping::create(4).ok();
                }
                return match &state.termination_epoch {
                    Some(mapping) => Reply::TerminationEpoch(mapping.name().to_owned()),
                    None => Reply::Value(Err(5)),
                };
            }
            Request::PendingTermination => {
                return Reply::Value(Ok(state.tasks[&t].terminated.unwrap_or(0)));
            }
            Request::TerminateProcess(pid, signal) => {
                Reply::Value(state.terminate_process(t, pid, signal))
            }
            Request::ExitStatus(pid) => {
                return Reply::ExitStatus(state.exit_status.remove(&pid));
            }
            Request::Audit(request) => Reply::Audit(state.audit(t, request)),
            Request::CaptureNextFrame => {
                self.capture_next.store(true, std::sync::atomic::Ordering::Relaxed);
                return Reply::Value(Ok(0));
            }
            Request::LastPresentation => {
                return Reply::LastPresentation(state.display.last.clone());
            }
            Request::LastCursorPresentation => {
                return Reply::LastCursorPresentation(state.display.last_cursor);
            }
            Request::Present(id) => {
                drop(state);
                return Reply::Value(self.present(t, id, false, None).map(|_| 0));
            }
            Request::PresentCursor(id, destination) => {
                drop(state);
                return Reply::Value(self.present(t, id, true, destination).map(|_| 0));
            }
            Request::Display(req) => self
                .display(state, t, req)
                .unwrap_or_else(|e| Reply::Value(Err(e))),
            Request::HidGlobals(connection, enabled) => state
                .hid_globals(t, connection, enabled)
                .unwrap_or_else(|e| Reply::Value(Err(e))),
            Request::HidSetMouseLocation(connection, x, y) => {
                return Reply::Value(self.hid_set_mouse_location(&mut state, t, connection, x, y));
            }
            Request::HidMap(connection, keyboard) => state
                .hid_map(t, connection, keyboard)
                .unwrap_or_else(|e| Reply::Value(Err(e))),
            Request::HidOpen(connection, keyboard, open) => {
                Reply::Value(state.hid_open(t, connection, keyboard, open))
            }
            Request::HidNotify(connection, port, keyboard) => {
                Reply::Value(state.hid_notify(t, connection, port, keyboard))
            }
            Request::Stats => return Reply::Stats(state.stats()),
            Request::Clock => return Reply::Clock(state.clock.epoch()),
            Request::BootUuid => {
                if let Some(uuid) = &state.boot_uuid {
                    return Reply::BootUuid(uuid.clone());
                }
                let mut bytes = [0u8; 16];
                if getrandom::fill(&mut bytes).is_err() {
                    return Reply::Value(Err(5));
                }
                bytes[6] = (bytes[6] & 15) | 0x40;
                bytes[8] = (bytes[8] & 63) | 0x80;
                let hex = format!("{:032X}", u128::from_be_bytes(bytes));
                let uuid = format!(
                    "{}-{}-{}-{}-{}",
                    &hex[..8],
                    &hex[8..12],
                    &hex[12..16],
                    &hex[16..20],
                    &hex[20..],
                );
                state.boot_uuid = Some(uuid.clone());
                return Reply::BootUuid(uuid);
            }
            Request::SetImage(path, parent, group) => {
                state.tasks.get_mut(&t).unwrap().image = Some((path, parent, group));
                self.changed.notify_all();
                return Reply::Value(Ok(0));
            }
            Request::Image(pid) => {
                let id = if pid == 1 {
                    state.init
                } else {
                    Some(pid as Id).filter(|id| Some(*id) != state.init)
                };
                return match id
                    .and_then(|id| state.tasks.get(&id))
                    .and_then(|task| task.image.clone())
                {
                    Some((path, parent, group)) => Reply::Image(path, parent, group),
                    None => Reply::Value(Err(16)),
                };
            }
            Request::ShmOpen(name, create, exclusive) => {
                return state
                    .shm_open(t, name, create, exclusive)
                    .unwrap_or_else(|e| Reply::Value(Err(e)));
            }
            Request::OpenMemoryEntry(n) => {
                let Ok(Right::Port {
                    object, sends: 1.., ..
                }) = state.tasks[&t].space.get(n)
                else {
                    return Reply::Value(Err(INVALID_RIGHT));
                };
                let Some((mapping, prot, data_offset)) = state.memory_entries.get(object) else {
                    return Reply::Value(Err(INVALID_RIGHT));
                };
                return Reply::MemoryEntry(
                    mapping.name().to_owned(),
                    mapping.len(),
                    *prot,
                    *data_offset,
                );
            }
            Request::OpenFileport(n) => {
                return state
                    .open_fileport(t, n)
                    .unwrap_or_else(|e| Reply::Value(Err(e)));
            }
            Request::Status(n) => {
                let Ok(r) = state.tasks[&t].space.get(n) else {
                    return Reply::Value(Err(INVALID_NAME));
                };
                let Right::Port {
                    object,
                    receive: true,
                    sets,
                    ..
                } = r
                else {
                    return Reply::Value(Err(INVALID_RIGHT));
                };
                let mut words = [0; 10];
                words[0] = (!sets.is_empty()) as u32;
                words[1] = state.ports[object].seqno;
                words[3] = state.ports[object].limit.unwrap_or(5);
                words[4] = state.ports[object].queue.len() as u32;
                if state.ports[object].importance_donation {
                    words[9] |= 0x08; // MACH_PORT_STATUS_FLAG_IMP_DONATION
                }
                words[6] = (state.hid.notifies(*object)
                    || state.tasks.values().any(|task| {
                        task.stashed().any(|id| id == object)
                            || task
                                .space
                                .names
                                .values()
                                .any(|r| r.object() == Some(*object) && r.counts()[0] > 0)
                    })) as u32;
                return Reply::Status(words);
            }
            // Signals notify before a combined signal/wait can block.
            Request::Semaphore(trap, args) => {
                return Reply::Value(self.semaphore(state, t, trap, args));
            }
            Request::Send(packet, timeout, notify) => {
                Reply::Value(self.send(state, t, packet, timeout, notify))
            }
            Request::Receive(n, size, timeout, options) => {
                return self
                    .receive(state, t, n, size, timeout, options)
                    .unwrap_or_else(|e| Reply::Value(Err(e)));
            }
            _ => {
                let reply = state.simple(t, req);
                state.notify_no_senders();
                state.collect_fileports();
                Reply::Value(reply)
            }
        };
        self.changed.notify_all();
        result
    }
    fn wait<'a>(
        &self,
        state: MutexGuard<'a, State>,
        deadline: Option<Instant>,
    ) -> MutexGuard<'a, State> {
        let deadline = state
            .timers
            .values()
            .flatten()
            .map(|&(at, _)| at)
            .chain(deadline)
            .min();
        let mut state = match deadline {
            None => self.changed.wait(state).unwrap(),
            Some(d) => {
                self.changed
                    .wait_timeout(state, d.saturating_duration_since(Instant::now()))
                    .unwrap()
                    .0
            }
        };
        state.expire_timers();
        state
    }
    fn semaphore(&self, mut state: MutexGuard<State>, t: Id, trap: i32, a: [u32; 4]) -> Kr<u32> {
        let deadline = match trap {
            -38 | -39 => {
                let i = if trap == -38 { 1 } else { 2 };
                if a[i + 1] >= 1_000_000_000 {
                    return Err(INVALID_VALUE);
                }
                Some(Instant::now() + Duration::new(a[i] as u64, a[i + 1]))
            }
            -37..=-33 => None,
            _ => return Err(4),
        };
        // Resolve both before mutation. XNU looks up the signal side first.
        let signal = match trap {
            -39 | -37 => Some(state.sem_id(t, a[1])?),
            -35..=-33 => Some(state.sem_id(t, a[0])?),
            _ => None,
        };
        let wait = if trap <= -36 {
            Some(state.sem_id(t, a[0])?)
        } else {
            None
        };
        let mut acquired = false;
        if let Some(id) = wait {
            let sem = state.sem(id)?;
            if sem.count > 0 {
                sem.count -= 1;
                acquired = true
            }
        }
        let target = if trap == -35 && a[1] != 0 {
            let Right::Port {
                object, sends: 1.., ..
            } = state.tasks[&t].space.get(a[1])?
            else {
                return Err(INVALID_RIGHT);
            };
            Some(
                state
                    .tasks
                    .iter()
                    .find_map(|(&task, entry)| {
                        (entry.space.reserved.get(&0x203) == Some(object)
                            || entry.threads.values().any(|id| id == object))
                        .then_some(task)
                    })
                    .ok_or(4u32)?,
            )
        } else {
            None
        };
        if let Some(id) = signal {
            let sem = state.sem(id)?;
            if trap == -34 {
                sem.ready.extend(sem.waiters.drain(..))
            } else if let Some(target) = target {
                let pos = sem.waiters.iter().position(|&w| w == target).ok_or(14u32)?;
                sem.waiters.remove(pos);
                sem.ready.insert(target);
            } else if let Some(first) = sem.waiters.pop_front() {
                sem.ready.insert(first);
            } else {
                sem.count = sem.count.saturating_add(1)
            }
            self.changed.notify_all();
        }
        let Some(id) = wait else { return Ok(0) };
        if acquired {
            return Ok(0);
        }
        if deadline.is_some_and(|d| Instant::now() >= d) {
            return Err(49);
        }
        state.sem(id)?.waiters.push_back(t);
        loop {
            if state
                .tasks
                .get(&t)
                .is_some_and(|task| task.terminated.is_some())
            {
                if let Ok(sem) = state.sem(id) {
                    sem.waiters.retain(|&x| x != t);
                }
                return Err(14); // KERN_ABORTED
            }
            state = self.wait(state, deadline);
            if !state.tasks.contains_key(&t) {
                return Err(37);
            }
            if state
                .tasks
                .get(&t)
                .is_some_and(|task| task.terminated.is_some())
            {
                if let Ok(sem) = state.sem(id) {
                    sem.waiters.retain(|&x| x != t);
                }
                return Err(14); // KERN_ABORTED
            }
            let sem = state.sem(id)?;
            if sem.ready.remove(&t) {
                return Ok(0);
            }
            if deadline.is_some_and(|d| Instant::now() >= d) {
                sem.waiters.retain(|&x| x != t);
                return Err(49);
            }
        }
    }
}

mod queue;

#[cfg(test)]
mod tests {
    use super::*;

    fn receive_packet(client: &mut Client, name: u32) -> Packet {
        let Reply::Message(packet, ..) = client.call(Request::Receive(name, 128, Some(0), 0)) else {
            panic!("expected queued message");
        };
        assert_eq!(client.code(Request::FinishReceive(true)), 0);
        packet
    }

    #[test]
    fn rollback_only_cancels_own_matching_send_once_mirror() {
        let kernel = Arc::new(Kernel::default());
        let mut client = Client::local(kernel);
        let port = client.allocate(1).unwrap();
        let other = client.allocate(1).unwrap();
        let (alias, 18) = client.extract(port, 21).unwrap() else { panic!() };
        // Generic clients cannot suppress the normal abandonment message.
        assert_eq!(client.code(Request::BootCancelExtractOnce(port, alias)), INVALID_RIGHT);
        assert_eq!(client.boot_cancel_extract_once(other, alias), INVALID_RIGHT);
        assert_eq!(client.port_type(alias), Ok(1 << 18));
        assert_eq!(client.boot_cancel_extract_once(port, alias), 0);
        assert_eq!(client.port_type(alias), Err(INVALID_NAME));
        assert_eq!(client.status(port).unwrap()[4], 0);
        let (unused, _) = client.extract(port, 21).unwrap();
        assert_eq!(client.deallocate(unused), 0);
        let notice = receive_packet(&mut client, port);
        assert_eq!(message::word(&notice.bytes, 20), 71);
        assert_eq!(client.status(port).unwrap()[4], 0);
    }

    #[test]
    fn no_senders_replacement_cancel_and_sync() {
        let kernel = Arc::new(Kernel::default());
        let mut client = Client::local(kernel.clone());
        let source = client.allocate(1).unwrap();
        let first = client.allocate(1).unwrap();
        let second = client.allocate(1).unwrap();
        assert_eq!(client.notify_no_senders(source, first, 21, 1), Ok(0));
        assert!(client.notify_no_senders(source, second, 19, 1).is_err());
        let previous = client.notify_no_senders(source, second, 21, 1).unwrap();
        assert_eq!(client.port_type(previous), Ok(1 << 18));
        let cancelled = client.notify_no_senders(source, 0, 0, 0).unwrap();
        assert_eq!(client.port_type(cancelled), Ok(1 << 18));
        assert!(kernel.state.lock().unwrap().no_senders.is_empty());

        // Rearm using the returned send-once right. The threshold has
        // not been reached until the first send right is made and dropped.
        assert_eq!(client.notify_no_senders(source, cancelled, 18, 1), Ok(0));
        assert_eq!(client.status(second).unwrap()[4], 0);
        assert_eq!(client.insert(source, source, 20), 0);
        assert_eq!(client.status(second).unwrap()[4], 0);
        assert_eq!(client.deallocate(source), 0);
        let notice = receive_packet(&mut client, second);
        assert_eq!(message::word(&notice.bytes, 20), 70);
        assert_eq!(message::word(&notice.bytes, 32), 1);
        assert_eq!(client.status(first).unwrap()[4], 0);
        assert_eq!(client.status(second).unwrap()[4], 0);
        assert!(kernel.state.lock().unwrap().no_senders.is_empty());
    }

    #[test]
    fn no_senders_waits_for_in_flight_remote_and_registered_rights() {
        let kernel = Arc::new(Kernel::default());
        let mut owner = Client::local(kernel.clone());
        let mut peer = Client::local(kernel);
        let inbox = peer.check_in("test.no-senders").unwrap();
        let dest = owner.lookup("test.no-senders").unwrap();
        let source = owner.allocate(1).unwrap();
        let target = owner.allocate(1).unwrap();
        assert_eq!(owner.insert(source, source, 20), 0);
        assert_eq!(owner.notify_no_senders(source, target, 21, 1), Ok(0));
        // MOVE_SEND the only send right as the message's reply port.
        let words = [0x1113, 24, dest, source, 0, 42];
        let packet = Packet {
            bytes: words.into_iter().flat_map(u32::to_le_bytes).collect(),
            ..Default::default()
        };
        assert_eq!(owner.code(Request::Send(packet, Some(0), false)), 0);
        assert_eq!(owner.status(target).unwrap()[4], 0);
        let alias = message::word(&receive_packet(&mut peer, inbox).bytes, 8);
        assert_eq!(owner.status(target).unwrap()[4], 0);
        assert_eq!(peer.register_ports([alias, 0, 0]), 0);
        assert_eq!(peer.deallocate(alias), 0);
        assert_eq!(owner.status(target).unwrap()[4], 0);
        assert_eq!(peer.register_ports([0; 3]), 0);
        assert_eq!(message::word(&receive_packet(&mut owner, target).bytes, 20), 70);
        assert_eq!(owner.status(target).unwrap()[4], 0);
    }

    #[test]
    fn no_senders_survives_backup_until_recursive_destruction() {
        let kernel = Arc::new(Kernel::default());
        let mut client = Client::local(kernel.clone());
        let source = client.allocate(1).unwrap();
        let backup = client.allocate(1).unwrap();
        let target = client.allocate(1).unwrap();
        assert_eq!(client.notify_no_senders(source, target, 21, 1), Ok(0));
        assert_eq!(client.notify_port_destroyed(source, backup, 21, 0), Ok(0));
        assert_eq!(client.destroy(source), 0);
        assert_eq!(client.status(backup).unwrap()[4], 1);
        assert_eq!(kernel.state.lock().unwrap().no_senders.len(), 1);
        // Destroy the queue holding the transferred receive right.
        assert_eq!(client.destroy(backup), 0);
        assert!(kernel.state.lock().unwrap().no_senders.is_empty());
        assert_eq!(client.status(target).unwrap()[4], 0);
    }

    #[test]
    fn boot_requires_live_init_port_and_init_children() {
        let kernel = Arc::new(Kernel::default());
        let jobs = [("first", "/one"), ("second", "/two")];
        let ready = || kernel.state.lock().unwrap().boot_ready(&jobs);
        assert!(!ready());
        let mut init = Client::local(kernel.clone());
        init.claim_init().unwrap();
        let mut first = Client::local(kernel.clone());
        let mut second = Client::local(kernel.clone());
        first.set_image("/one", 1, 0);
        second.set_image("/two", 1, 0);
        assert!(!ready());
        second.set_image("/two", first.pid(), 0);
        let port = init.allocate(1).unwrap();
        assert_eq!(init.insert(port, port, 20), 0);
        assert_eq!(init.register_ports([port, 0, 0]), 0);
        assert!(!ready());
        second.set_image("/usr/libexec/xpcproxy", 1, 0);
        assert!(!ready());
        second.set_image("/two", 1, 0);
        assert!(ready());
        assert_ne!(Client::local(kernel.clone()).bootstrap().unwrap(), 0);
        assert_eq!(init.destroy(port), 0);
        assert!(!ready());
    }

    #[cfg(windows)]
    fn wake_event() -> Arc<std::os::windows::io::OwnedHandle> {
        use std::os::windows::io::FromRawHandle;
        let handle = unsafe {
            windows_sys::Win32::System::Threading::CreateEventW(
                std::ptr::null(),
                0, // auto-reset so each signal edge is observed independently
                0,
                std::ptr::null(),
            )
        };
        assert!(!handle.is_null());
        Arc::new(unsafe { std::os::windows::io::OwnedHandle::from_raw_handle(handle) })
    }

    #[cfg(windows)]
    fn event_signaled(event: &std::os::windows::io::OwnedHandle) -> bool {
        use std::os::windows::io::AsRawHandle;
        unsafe {
            windows_sys::Win32::System::Threading::WaitForSingleObject(event.as_raw_handle(), 0)
                == 0
        }
    }

    #[cfg(windows)]
    fn set_task_wake(kernel: &Kernel, client: &mut Client, event: Arc<std::os::windows::io::OwnedHandle>) -> Id {
        let tid = client.pid() as Id;
        kernel.state.lock().unwrap().tasks.get_mut(&tid).unwrap().wake = Some(event);
        tid
    }

    #[cfg(windows)]
    fn send_empty_msg(client: &mut Client, dest: u32, id: u32) -> u32 {
        let words = [19u32, 24, dest, 0, 0, id];
        let packet = Packet {
            bytes: words.into_iter().flat_map(u32::to_le_bytes).collect(),
            ..Default::default()
        };
        client.code(Request::Send(packet, Some(0), false))
    }

    #[cfg(windows)]
    #[test]
    fn notify_no_senders_signals_receiver_on_zero_to_one_only() {
        let kernel = Arc::new(Kernel::default());
        let mut client = Client::local(kernel.clone());
        let event = wake_event();
        set_task_wake(&kernel, &mut client, event.clone());

        let target = client.allocate(1).unwrap();
        let first = client.allocate(1).unwrap();
        let second = client.allocate(1).unwrap();
        assert_eq!(client.insert(first, first, 20), 0);
        assert_eq!(client.insert(second, second, 20), 0);
        assert_eq!(client.notify_no_senders(first, target, 21, 1), Ok(0));
        assert_eq!(client.notify_no_senders(second, target, 21, 1), Ok(0));
        assert!(!event_signaled(&event));

        // 0 -> 1 must signal the wake event.
        assert_eq!(client.deallocate(first), 0);
        assert_eq!(client.status(target).unwrap()[4], 1);
        assert!(event_signaled(&event));
        assert!(!event_signaled(&event));

        // 1 -> 2 must not emit another edge signal.
        assert_eq!(client.deallocate(second), 0);
        assert_eq!(client.status(target).unwrap()[4], 2);
        assert!(!event_signaled(&event));

        assert_eq!(message::word(&receive_packet(&mut client, target).bytes, 20), 70);
        assert_eq!(message::word(&receive_packet(&mut client, target).bytes, 20), 70);
    }

    #[cfg(windows)]
    #[test]
    fn send_possible_signals_receiver_on_zero_to_one_only() {
        let kernel = Arc::new(Kernel::default());
        let mut client = Client::local(kernel.clone());
        let event = wake_event();
        set_task_wake(&kernel, &mut client, event.clone());

        let source = client.allocate(1).unwrap();
        let target = client.allocate(1).unwrap();
        let immediate_src = client.allocate(1).unwrap();
        assert_eq!(client.insert(source, source, 20), 0);
        assert_eq!(client.insert(immediate_src, immediate_src, 20), 0);
        assert_eq!(client.code(Request::Limit(source, 1)), 0);

        // Fill `source`, then consume the 0->1 signal from the data message itself.
        assert_eq!(send_empty_msg(&mut client, source, 1), 0);
        assert!(event_signaled(&event));
        assert_eq!(client.notify_send_possible(source, target, 21, false), Ok(0));
        assert_eq!(send_empty_msg(&mut client, source, 2), 0x10000004);
        assert_eq!(client.status(target).unwrap()[4], 0);
        assert!(!event_signaled(&event));

        // Wait via a non-notify send? Use notify=true so the request is armed.
        let words = [19u32, 24, source, 0, 0, 3];
        let packet = Packet {
            bytes: words.into_iter().flat_map(u32::to_le_bytes).collect(),
            ..Default::default()
        };
        assert_eq!(client.code(Request::Send(packet, Some(0), true)), 0x10000004);
        assert!(!event_signaled(&event));

        // Draining `source` wakes senders and queues SEND_POSSIBLE (0 -> 1).
        let _ = receive_packet(&mut client, source);
        assert_eq!(client.status(target).unwrap()[4], 1);
        assert!(event_signaled(&event));
        assert!(!event_signaled(&event));

        // Immediate SEND_POSSIBLE on an already non-empty `target` (1 -> 2) must not re-signal.
        assert_eq!(client.notify_send_possible(immediate_src, target, 21, true), Ok(0));
        assert_eq!(client.status(target).unwrap()[4], 2);
        assert!(!event_signaled(&event));

        // Empty `target`, then verify immediate SEND_POSSIBLE signals on 0 -> 1.
        assert_eq!(message::word(&receive_packet(&mut client, target).bytes, 20), 66);
        assert_eq!(message::word(&receive_packet(&mut client, target).bytes, 20), 66);
        assert_eq!(client.notify_send_possible(immediate_src, target, 21, true), Ok(0));
        assert_eq!(client.status(target).unwrap()[4], 1);
        assert!(event_signaled(&event));
        assert_eq!(message::word(&receive_packet(&mut client, target).bytes, 20), 66);
    }

    #[cfg(windows)]
    #[test]
    fn kill_backup_clears_port_wake_and_signals_backup_receiver() {
        let kernel = Arc::new(Kernel::default());
        let mut owner = Client::local(kernel.clone());
        let mut backup_owner = Client::local(kernel.clone());
        let owner_event = wake_event();
        let backup_event = wake_event();
        let owner_tid = set_task_wake(&kernel, &mut owner, owner_event.clone());
        let backup_tid = set_task_wake(&kernel, &mut backup_owner, backup_event.clone());

        let source = owner.allocate(1).unwrap();
        assert_eq!(owner.insert(source, source, 20), 0);
        let backup = backup_owner.allocate(1).unwrap();
        let (source_id, backup_id) = {
            let state = kernel.state.lock().unwrap();
            (
                state.tasks[&owner_tid].space.get(source).unwrap().receiver().unwrap(),
                state.tasks[&backup_tid].space.get(backup).unwrap().receiver().unwrap(),
            )
        };

        // Grant `owner` a send-once right to `backup` and register it as backup.
        let backup_so = kernel
            .state
            .lock()
            .unwrap()
            .space(owner_tid)
            .grant(Transfer { id: backup_id, kind: 18 });
        assert_eq!(owner.notify_port_destroyed(source, backup_so, 18, 0), Ok(0));
        {
            let state = kernel.state.lock().unwrap();
            assert!(
                state.ports[&source_id]
                    .wake
                    .upgrade()
                    .is_some_and(|w| Arc::ptr_eq(&w, &owner_event))
            );
        }
        assert!(!event_signaled(&backup_event));

        // Destroying `source`'s receive right transfers it to `backup`: preserves the
        // local send right, clears `source.wake`, and signals `backup`.
        assert_eq!(owner.modify(source, 1, -1), 0);
        {
            let state = kernel.state.lock().unwrap();
            let port = &state.ports[&source_id];
            assert_eq!(port.wake.strong_count(), 0);
            assert_eq!(port.transit, Some(backup_id));
        }
        assert_eq!(backup_owner.status(backup).unwrap()[4], 1);
        assert!(event_signaled(&backup_event));
        assert!(!event_signaled(&owner_event));

        // A message sent while in transit must not signal the old owner's event.
        assert_eq!(send_empty_msg(&mut owner, source, 99), 0);
        assert!(!event_signaled(&owner_event));
        assert!(!event_signaled(&backup_event));

        // Receiving `port_destroyed` restores `source.wake` to `backup_owner` and signals
        // because `source` already has a queued message.
        let notice = receive_packet(&mut backup_owner, backup);
        assert_eq!(message::word(&notice.bytes, 20), 69);
        assert!(event_signaled(&backup_event));
        {
            let state = kernel.state.lock().unwrap();
            let port = &state.ports[&source_id];
            assert_eq!(port.transit, None);
            assert!(
                port.wake
                    .upgrade()
                    .is_some_and(|w| Arc::ptr_eq(&w, &backup_event))
            );
        }
    }

    #[cfg(windows)]
    #[test]
    fn expire_timers_wires_wake_and_signals_receiver_on_zero_to_one() {
        let kernel = Arc::new(Kernel::default());
        let mut client = Client::local(kernel.clone());
        let event = wake_event();
        let tid = set_task_wake(&kernel, &mut client, event.clone());

        let timer = client.timer_create();
        assert_ne!(timer, 0);
        let timer_id = kernel
            .state
            .lock()
            .unwrap()
            .tasks[&tid]
            .space
            .get(timer)
            .unwrap()
            .receiver()
            .unwrap();
        assert!(
            kernel.state.lock().unwrap().ports[&timer_id]
                .wake
                .upgrade()
                .is_some_and(|w| Arc::ptr_eq(&w, &event))
        );

        assert_eq!(client.timer_arm(timer, 0, 0), 0);
        assert!(!event_signaled(&event));
        kernel.state.lock().unwrap().expire_timers();
        assert_eq!(client.status(timer).unwrap()[4], 1);
        assert!(event_signaled(&event));
        assert!(!event_signaled(&event));

        // Re-arming while the 48-byte expire message is still queued must not re-signal.
        assert_eq!(client.timer_arm(timer, 0, 0), 0);
        kernel.state.lock().unwrap().expire_timers();
        assert_eq!(client.status(timer).unwrap()[4], 1);
        assert!(!event_signaled(&event));

        let msg = receive_packet(&mut client, timer);
        assert_eq!(msg.bytes.len(), 48);
    }

    #[cfg(windows)]
    #[test]
    fn check_in_and_park_service_update_and_clear_port_wake() {
        let kernel = Arc::new(Kernel::default());
        let name = "org.test.wake.park";
        kernel.manage(name.into());

        let mut worker1 = Client::local(kernel.clone());
        let event1 = wake_event();
        let tid1 = set_task_wake(&kernel, &mut worker1, event1.clone());
        kernel.state.lock().unwrap().tasks.get_mut(&tid1).unwrap().access =
            Access::Listener(name.into());
        let rx1 = worker1.check_in(name).unwrap();
        let id = kernel.state.lock().unwrap().tasks[&tid1]
            .space
            .get(rx1)
            .unwrap()
            .receiver()
            .unwrap();
        assert!(
            kernel.state.lock().unwrap().ports[&id]
                .wake
                .upgrade()
                .is_some_and(|w| Arc::ptr_eq(&w, &event1))
        );

        let mut sender = Client::local(kernel.clone());
        let sender_tid = sender.pid() as Id;
        kernel.state.lock().unwrap().tasks.get_mut(&sender_tid).unwrap().access =
            Access::Client(Arc::from([name.into()]));
        let tx = sender.lookup(name).unwrap();

        // Dropping worker1 parks the service and clears the stale wake handle.
        drop(worker1);
        assert_eq!(kernel.state.lock().unwrap().ports[&id].wake.strong_count(), 0);
        assert_eq!(send_empty_msg(&mut sender, tx, 7), 0);
        assert!(!event_signaled(&event1));

        // worker2 checking in installs its wake handle and receives the queued-message signal.
        let mut worker2 = Client::local(kernel.clone());
        let event2 = wake_event();
        let tid2 = set_task_wake(&kernel, &mut worker2, event2.clone());
        kernel.state.lock().unwrap().tasks.get_mut(&tid2).unwrap().access =
            Access::Listener(name.into());
        let rx2 = worker2.check_in(name).unwrap();
        assert!(
            kernel.state.lock().unwrap().ports[&id]
                .wake
                .upgrade()
                .is_some_and(|w| Arc::ptr_eq(&w, &event2))
        );
        assert!(event_signaled(&event2));
        assert_eq!(message::word(&receive_packet(&mut worker2, rx2).bytes, 20), 7);
    }
}
