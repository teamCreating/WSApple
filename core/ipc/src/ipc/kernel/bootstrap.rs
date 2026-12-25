// SPDX-License-Identifier: GPL-3.0-only
//! Private system bootstrap. Host-supplied identities and inherited send
//! rights are committed together under the session lock.
use super::*;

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
        const ENABLED: &[u32] = &[501, 272, 33, 241, 266, 64, 276, 263];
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

    // Read status words 4 and 6 for a batch of local receive names under a
    // single lock. Include the same send sources as Request::Status.
    pub(crate) fn boot_statuses(&self, t: Id, names: &[u32]) -> Kr<Vec<[u32; 2]>> {
        if !(1..=BOOT_STATUS_LIMIT).contains(&names.len()) {
            return Err(INVALID_VALUE);
        }
        let state = self.state.lock().unwrap();
        let task = state.tasks.get(&t)
            .filter(|t| t.boot_system && t.boot_audit.is_some())
            .ok_or(INVALID_RIGHT)?;
        if state.stopped {
            return Err(INVALID_RIGHT);
        }
        let mut no_senders = BTreeSet::new();
        let objects: Vec<_> = names.iter().map(|&name| {
            let right = task.space.get(name).ok()?;
            let id = right.receiver().ok()?;
            if right.counts()[0] == 0 && !state.hid.notifies(id) {
                no_senders.insert(id);
            }
            Some(id)
        }).collect();
        for task in state.tasks.values() {
            if no_senders.is_empty() {
                break;
            }
            for id in task.stashed() {
                no_senders.remove(id);
            }
            for right in task.space.names.values() {
                if let Right::Port { object, sends: 1.., .. } = right {
                    no_senders.remove(object);
                }
            }
        }
        Ok(objects.into_iter().map(|object| match object {
            Some(id) => [state.ports[&id].queue.len() as u32, u32::from(!no_senders.contains(&id))],
            None => [0, 0],
        }).collect())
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
        Request::BootExec(3),
    ] {
        assert!(matches!(kernel.dispatch(child, request), Reply::Value(Err(INVALID_RIGHT))));
    }
    assert_eq!(kernel.boot_statuses(parent, &[]), Err(INVALID_VALUE));
    assert_eq!(kernel.boot_statuses(parent, &[service; BOOT_STATUS_LIMIT + 1]), Err(INVALID_VALUE));
    kernel.detach(child);
}
