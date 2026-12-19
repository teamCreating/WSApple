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
        let audit = state
            .tasks
            .get_mut(&task)
            .and_then(|t| t.boot_audit.as_mut())
            .ok_or(INVALID_RIGHT)?;
        if version <= audit.version {
            return Err(INVALID_RIGHT);
        }
        audit.version = version;
        Ok(0)
    }

    pub fn bootstrap_child(
        &self,
        parent: Id,
        send: u32,
        second: u32,
        audit: BootAudit,
    ) -> Kr<(Id, u32, u32)> {
        let mut state = self.state.lock().unwrap();
        if state.stopped
            || !state
                .tasks
                .get(&parent)
                .is_some_and(|task| task.boot_audit.is_some())
        {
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
        let child = Self::attach_locked(&mut state, None, Access::Unrestricted);
        state.tasks.get_mut(&child).unwrap().boot_audit = Some(audit);
        let space = state.space(child);
        let name = space.grant(transfer);
        let alias = extra.map_or(0, |right| space.grant(right));
        Ok((child, name, alias))
    }
}
