// SPDX-License-Identifier: GPL-3.0-only
//! Signed-image metadata for authenticated siblings on the private boot pipe.
use super::*;

// Bound to one image of a direct launchd child. Neither PID reuse nor
// republishing after exec restores the previous authorization.
#[derive(Default, PartialEq)]
pub(super) enum LaunchRole {
    #[default]
    None,
    DirectMobile,
    MobileProxy,
    MobileReplacement,
    ProxyService,
    Foreground,
    TaskNameBroker,
    ForegroundReceiver,
}

#[derive(Default)]
pub(super) struct BootImage {
    pub(super) parent: Option<Id>,
    pub(super) role: LaunchRole,
    bytes: Option<Vec<u8>>,
    // launchd's verified snapshot bridges CreateProcess -> worker publication.
    // Never use it to authenticate a received message or an ordinary peer.
    launch: Option<Vec<u8>>,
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
    pub fn seed_launch_image(&self, root: Id, audit: BootAudit, bytes: &[u8]) -> Kr<()> {
        let mut state = self.state.lock().unwrap();
        if state.stopped || !(1..=BOOT_IMAGE_LIMIT).contains(&bytes.len()) ||
            !state.tasks.get(&root).is_some_and(|r| r.boot_system &&
                r.boot_audit.is_some_and(|a| (a.pid, a.uid, a.gid) == (1, 0, 0))) {
            return Err(INVALID_RIGHT);
        }
        let task = state.tasks.values_mut().find(|t| t.boot_system && t.boot_file_worker.is_some()
            && t.boot_image.parent == Some(root) && t.boot_audit == Some(audit)
            && t.boot_image.role == LaunchRole::DirectMobile).ok_or(INVALID_RIGHT)?;
        let image = &mut task.boot_image;
        if image.bytes.is_some() || image.launch.is_some() { return Err(INVALID_RIGHT); }
        image.launch = Some(bytes.to_vec());
        Ok(())
    }

    // A task name only identifies a process. It does not make the target a
    // foreground app, count as an IPC receive or grant a task-control right.
    // Version zero requests only the name. An image read must name its generation.
    pub(crate) fn launch_task(&self, t: Id, pid: u32, version: u32) -> Kr<(u32, BootAudit, Vec<u8>)> {
        use std::os::windows::io::AsRawHandle;
        use windows_sys::Win32::{Foundation::WAIT_TIMEOUT, System::Threading::WaitForSingleObject};
        let state = self.state.lock().unwrap();
        let (parent, caller) = state.image_worker(t)?;
        let broker = &state.tasks[&t].boot_image;
        if pid <= 1 || pid == caller.pid || (caller.uid, caller.gid) != (0, 0)
            || broker.role != LaunchRole::TaskNameBroker || broker.bytes.is_none() {
            return Err(INVALID_RIGHT);
        }
        let (&id, task) = state.tasks.iter().find(|(_, target)|
            target.boot_audit.is_some_and(|a| a.pid == pid)).ok_or(INVALID_RIGHT)?;
        let (source, audit) = state.image_worker(id)?;
        let image = &task.boot_image;
        let handle = task.boot_file_worker.as_ref().ok_or(INVALID_RIGHT)?;
        if source != parent || (version != 0 && version != audit.version)
            || !matches!(image.role, LaunchRole::DirectMobile | LaunchRole::MobileReplacement |
                         LaunchRole::Foreground | LaunchRole::ProxyService)
            || unsafe { WaitForSingleObject(handle.as_raw_handle(), 0) } != WAIT_TIMEOUT {
            return Err(INVALID_RIGHT);
        }
        let data = image.bytes.as_ref().or(image.launch.as_ref()).ok_or(INVALID_RIGHT)?;
        Ok((u32::try_from(id).map_err(|_| INVALID_RIGHT)?, audit,
            if version == 0 { Vec::new() } else { data.clone() }))
    }

    // Only the local supervisor can confirm a completed foreground launch.
    // Match its full grant, including the exact audit version. A mobile
    // proxy can only be approved for its first committed replacement.
    pub fn mark_foreground(&self, parent: Id, audit: BootAudit) -> Kr<u32> {
        let mut state = self.state.lock().unwrap();
        let root = state.tasks.get(&parent).and_then(|task| task.boot_audit).ok_or(INVALID_RIGHT)?;
        if state.stopped || (root.pid, root.uid, root.gid) != (1, 0, 0)
            || (audit.uid, audit.gid) != (501, 501) || audit.pid <= 1 {
            return Err(INVALID_RIGHT);
        }
        let child = state.tasks.values_mut().find(|task| {
            task.boot_system && task.boot_image.parent == Some(parent) && task.boot_audit == Some(audit)
                && matches!(task.boot_image.role, LaunchRole::DirectMobile | LaunchRole::MobileReplacement)
        }).ok_or(INVALID_RIGHT)?;
        child.boot_image.role = LaunchRole::Foreground;
        Ok(0)
    }

    // The trusted worker verifies runningboardd's signing profile. The
    // private pipe supplies the caller, never a caller-selected PID.
    pub(crate) fn enable_task_name_broker(&self, t: Id) -> Kr<u32> {
        let mut state = self.state.lock().unwrap();
        let (_, audit) = state.image_worker(t)?;
        let image = &mut state.tasks.get_mut(&t).unwrap().boot_image;
        if (audit.uid, audit.gid) != (0, 0) || image.bytes.is_none()
            || image.role != LaunchRole::ProxyService {
            return Err(INVALID_RIGHT);
        }
        image.role = LaunchRole::TaskNameBroker;
        Ok(0)
    }

    // The host verifies SpringBoard before enabling its private connection.
    // Direct mobile services and foreground apps have disjoint roles.
    pub(crate) fn enable_foreground_receiver(&self, t: Id) -> Kr<u32> {
        let mut state = self.state.lock().unwrap();
        let (_, audit) = state.image_worker(t)?;
        let image = &mut state.tasks.get_mut(&t).unwrap().boot_image;
        if (audit.uid, audit.gid) != (501, 501) || image.bytes.is_none()
            || image.role != LaunchRole::DirectMobile {
            return Err(INVALID_RIGHT);
        }
        image.role = LaunchRole::ForegroundReceiver;
        Ok(0)
    }

    // Validate a host-held snapshot, never a PID lookup. The caller has
    // received the issuer's reply and the issuer has received its request.
    // The application need not have sent anything. Do not add a peer.
    pub(crate) fn valid_foreground_reply(
        &self, t: Id, issuer: Id, broker: BootAudit, app: Id, target: BootAudit,
    ) -> Kr<u32> {
        let state = self.state.lock().unwrap();
        let (parent, caller) = state.image_worker(t)?;
        let receiver = &state.tasks[&t].boot_image;
        if receiver.role != LaunchRole::ForegroundReceiver || receiver.bytes.is_none()
            || (caller.uid, caller.gid) != (501, 501) || t == issuer || t == app || issuer == app
            || (broker.uid, broker.gid) != (0, 0) || (target.uid, target.gid) != (501, 501)
            || receiver.peers.get(&issuer) != Some(&broker.version)
            || state.image_worker(issuer)? != (parent, broker)
            || state.image_worker(app)? != (parent, target) {
            return Err(INVALID_RIGHT);
        }
        let source = &state.tasks[&issuer].boot_image;
        if source.role != LaunchRole::TaskNameBroker || source.bytes.is_none()
            || source.peers.get(&t) != Some(&caller.version)
            || state.tasks[&app].boot_image.role != LaunchRole::Foreground {
            return Err(INVALID_RIGHT);
        }
        Ok(0)
    }

    // This lookup neither receives a message nor grants image access.
    pub(crate) fn foreground_task(&self, t: Id, pid: u32) -> Kr<(u32, BootAudit)> {
        let state = self.state.lock().unwrap();
        let (parent, caller) = state.image_worker(t)?;
        let image = &state.tasks[&t].boot_image;
        if pid <= 1 || pid == caller.pid || (caller.uid, caller.gid) != (0, 0)
            || image.bytes.is_none() || image.role != LaunchRole::TaskNameBroker {
            return Err(INVALID_RIGHT);
        }
        let (&id, _) = state.tasks.iter().find(|(_, task)| {
            task.boot_image.role == LaunchRole::Foreground && task.boot_audit.is_some_and(|a| a.pid == pid)
        }).ok_or(INVALID_RIGHT)?;
        let (source, audit) = state.image_worker(id)?;
        if source != parent || (audit.uid, audit.gid) != (501, 501) {
            return Err(INVALID_RIGHT);
        }
        Ok((u32::try_from(id).map_err(|_| INVALID_RIGHT)?, audit))
    }

    pub(crate) fn publish_boot_image(&self, t: Id, version: u32, bytes: Vec<u8>) -> Kr<u32> {
        let mut state = self.state.lock().unwrap();
        let (_, audit) = state.image_worker(t)?;
        let image = &mut state.tasks.get_mut(&t).unwrap().boot_image;
        if audit.version != version || image.bytes.is_some() || !(1..=BOOT_IMAGE_LIMIT).contains(&bytes.len()) {
            return Err(INVALID_RIGHT);
        }
        image.launch = None;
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
        // RunningBoard (TaskNameBroker) audits a newly launched foreground app
        // via csops_audittoken before the app sends its first XPC message.
        if (caller.uid, caller.gid) == (0, 0) && image.role == LaunchRole::TaskNameBroker {
            if let Some((&id, task)) = state.tasks.iter().find(|(_, task)| {
                task.boot_image.role == LaunchRole::Foreground
                    && task.boot_audit.is_some_and(|a| (a.pid, a.uid, a.gid, a.version) == (pid, 501, 501, version))
            }) {
                let (source, audit) = state.image_worker(id)?;
                if source == parent && (audit.pid, audit.uid, audit.gid, audit.version) == (pid, 501, 501, version) {
                    return task.boot_image.bytes.clone().ok_or(INVALID_RIGHT);
                }
            }
        }
        Err(INVALID_RIGHT)
    }
}
