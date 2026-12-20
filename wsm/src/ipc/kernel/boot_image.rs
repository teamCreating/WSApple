// SPDX-License-Identifier: GPL-3.0-only
//! Signed-image metadata for authenticated siblings on the private boot pipe.
use super::*;

#[derive(Default)]
pub(super) struct BootImage {
    pub(super) parent: Option<Id>,
    bytes: Option<Vec<u8>>,
    pub(super) pending: Option<(Id, u32)>,
    // WSM task IDs outlive numeric PID reuse. Keep only the current version.
    peers: BTreeMap<Id, u32>,
}

impl State {
    fn image_worker(&self, t: Id) -> Kr<(Id, BootAudit)> {
        let task = self.tasks.get(&t).filter(|t| t.boot_system).ok_or(INVALID_RIGHT)?;
        let audit = task.boot_audit.filter(|a| a.pid > 1).ok_or(INVALID_RIGHT)?;
        let parent = task.boot_image.parent.ok_or(INVALID_RIGHT)?;
        if self.stopped || !self.tasks.contains_key(&parent) {
            return Err(INVALID_RIGHT);
        }
        Ok((parent, audit))
    }

    // Only an acknowledged copyout can grant authority. The task ID and
    // image version are from the kernel's enqueue snapshot, never the guest.
    pub(super) fn finish_peer_receive(&mut self, t: Id, success: bool) {
        let Some((sender, version)) = self.tasks.get_mut(&t).unwrap().boot_image.pending.take() else {
            return;
        };
        if !success || t == sender { return; }
        let Ok((parent, _)) = self.image_worker(t) else { return };
        let Ok((source, audit)) = self.image_worker(sender) else { return };
        if parent == source && audit.version == version {
            self.tasks.get_mut(&t).unwrap().boot_image.peers.insert(sender, version);
        }
    }

    pub(super) fn end_boot_image(&mut self, t: Id) {
        for (&id, task) in &mut self.tasks {
            if id == t {
                task.boot_image = BootImage { parent: task.boot_image.parent, ..Default::default() };
            } else {
                task.boot_image.peers.remove(&t);
                if task.boot_image.pending.is_some_and(|(sender, _)| sender == t) {
                    task.boot_image.pending = None;
                }
            }
        }
    }
}

impl Kernel {
    pub(crate) fn publish_boot_image(&self, t: Id, version: u32, bytes: Vec<u8>) -> Kr<u32> {
        let mut state = self.state.lock().unwrap();
        let (_, audit) = state.image_worker(t)?;
        let image = &mut state.tasks.get_mut(&t).unwrap().boot_image;
        if audit.version != version || image.bytes.is_some() || !(1..=BOOT_IMAGE_LIMIT).contains(&bytes.len()) {
            return Err(INVALID_RIGHT);
        }
        image.bytes = Some(bytes);
        Ok(0)
    }

    pub(crate) fn peer_boot_image(&self, t: Id, pid: u32, version: u32) -> Kr<Vec<u8>> {
        let state = self.state.lock().unwrap();
        let (parent, caller) = state.image_worker(t)?;
        let image = &state.tasks[&t].boot_image;
        if pid <= 1 || pid == caller.pid || image.bytes.is_none() {
            return Err(INVALID_RIGHT);
        }
        for (&sender, &observed) in &image.peers {
            if observed != version { continue; }
            let (source, audit) = state.image_worker(sender)?;
            if source == parent && (audit.pid, audit.version) == (pid, version) {
                return state.tasks[&sender].boot_image.bytes.clone().ok_or(INVALID_RIGHT);
            }
        }
        Err(INVALID_RIGHT)
    }
}
