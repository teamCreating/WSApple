// SPDX-License-Identifier: GPL-3.0-only
//! Private System Mode Mach service and connection port attributes.
use super::*;

// Store the kernel object ID, which State::serial never recycles. Destruction
// drops the role with the port, even if a task reuses its old numeric name.
#[derive(Clone, Copy, Default, PartialEq)]
pub(super) enum BootPort {
    #[default]
    Ordinary,
    Fresh(Id),
    Service,
    Connection(Id),
}

impl BootPort {
    pub(super) fn used(&mut self) {
        if matches!(self, Self::Fresh(_)) {
            *self = Self::Ordinary;
        }
    }
}

impl Kernel {
    pub(crate) fn boot_service_port(&self, t: Id, action: u32, port: u32, listener: u32) -> Kr<u32> {
        let mut state = self.state.lock().unwrap();
        let task = state.tasks.get(&t).filter(|task| task.boot_system).ok_or(INVALID_RIGHT)?;
        let audit = task.boot_audit.ok_or(INVALID_RIGHT)?;
        let object = task.space.get(port)?.receiver()?;
        let current = state.ports.get(&object).ok_or(INVALID_RIGHT)?;
        if state.stopped || current.kernel_owner.is_some() || current.transit.is_some() {
            return Err(INVALID_RIGHT);
        }
        let role = match action {
            1 if listener == 0 && (audit.pid, audit.uid, audit.gid) == (1, 0, 0) => BootPort::Service,
            2 => {
                let Right::Port { object: service, sends: 1.., .. } = *task.space.get(listener)? else {
                    return Err(INVALID_RIGHT);
                };
                if !state.ports.get(&service).is_some_and(|p| p.boot == BootPort::Service) {
                    return Err(INVALID_RIGHT);
                }
                BootPort::Connection(service)
            }
            3 => {
                let service = task.space.get(listener)?.receiver()?;
                return if current.boot == BootPort::Connection(service)
                    && state.ports.get(&service).is_some_and(|p| p.boot == BootPort::Service)
                {
                    Ok(0)
                } else {
                    Err(INVALID_RIGHT)
                };
            }
            _ => return Err(INVALID_RIGHT),
        };
        if current.boot != BootPort::Fresh(t) || !current.queue.is_empty() {
            return Err(INVALID_RIGHT);
        }
        state.ports.get_mut(&object).unwrap().boot = role;
        Ok(0)
    }
}
