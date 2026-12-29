// SPDX-License-Identifier: GPL-3.0-only
//! Session-scoped service ownership. An ordinary published port dies with
//! its receiver. Only the supervisor can designate a restartable endpoint.
use super::*;

#[derive(Clone, Default)]
pub(crate) enum Access {
    #[default]
    Unrestricted,
    Client(Arc<[String]>),
    Listener(String),
}

impl Access {
    fn may_lookup(&self, key: &str) -> bool {
        match self {
            Self::Client(names) => names.iter().any(|name| name == key),
            Self::Listener(name) => name == key,
            Self::Unrestricted => false,
        }
    }

    fn listener(&self) -> Option<&str> {
        match self {
            Self::Listener(name) => Some(name),
            _ => None,
        }
    }

    fn single_service(&self) -> Option<&str> {
        match self {
            Self::Client(names) if names.len() == 1 => Some(&names[0]),
            _ => self.listener(),
        }
    }
}

impl State {
    pub(super) fn restrict_services(&self, task: Id) -> bool {
        !self.managed.is_empty() || !matches!(self.tasks[&task].access, Access::Unrestricted)
    }

    pub(super) fn managed_port(&self, id: Id) -> bool {
        self.managed
            .keys()
            .any(|name| self.services.get(name) == Some(&id))
    }

    pub(super) fn advance_generation(&mut self, id: Id) {
        for (name, generation) in &mut self.managed {
            if self.services.get(name) == Some(&id) {
                *generation = generation.saturating_sub(1);
            }
        }
    }

    fn generation(&self, key: &str) -> Kr<u32> {
        self.managed
            .get(key)
            .copied()
            .filter(|&g| g != 0)
            .ok_or(INVALID_NAME)
    }

    pub(super) fn service_generation(&self, t: Id, require_live: bool) -> Kr<u32> {
        let key = self.tasks[&t].access.single_service().ok_or(INVALID_NAME)?;
        let generation = self.generation(key)?;
        if require_live {
            let id = *self.services.get(key).ok_or(INVALID_NAME)?;
            if !self.tasks.values().any(|task| {
                task.access.listener() == Some(key)
                    && task.space.names.values().any(|r| r.receiver() == Ok(id))
            }) {
                return Err(INVALID_RIGHT);
            }
        }
        Ok(generation)
    }

    pub(super) fn lookup(&mut self, t: Id, key: String) -> Kr<u32> {
        if self.restrict_services(t) {
            if !self.tasks[&t].access.may_lookup(&key) {
                return Err(INVALID_NAME);
            }
            self.generation(&key)?;
            // A lookup reserves a stable destination, but startup waits for
            // the first message. A retired service cannot be recreated.
            if !self.services.contains_key(&key) {
                let id = self.port(Port::default());
                self.services.insert(key.clone(), id);
                self.parked.insert(id);
            }
        }
        let id = *self.services.get(&key).ok_or(INVALID_NAME)?;
        Ok(self.space(t).grant(Transfer { id, kind: 17 }))
    }

    pub(super) fn check_in(&mut self, t: Id, key: String) -> Kr<u32> {
        if self.restrict_services(t) {
            if self.tasks[&t].access.listener() != Some(key.as_str()) {
                return Err(INVALID_RIGHT);
            }
            self.generation(&key)?;
        }
        let id = match self.services.get(&key).copied() {
            Some(id) if self.parked.contains(&id) => {
                // Never merge a pre-existing send name into a fresh host name.
                if self.tasks[&t]
                    .space
                    .names
                    .values()
                    .any(|r| r.object() == Some(id))
                {
                    return Err(INVALID_RIGHT);
                }
                self.parked.remove(&id);
                let wake = self.tasks[&t].wake.as_ref().map(Arc::downgrade).unwrap_or_default();
                let port = self.ports.get_mut(&id).unwrap();
                port.set_wake(wake);
                if !port.queue.is_empty() {
                    port.signal_receiver();
                }
                id
            }
            Some(_) => return Err(13),
            None => {
                let wake = self.tasks[&t].wake.as_ref().map(Arc::downgrade).unwrap_or_default();
                let id = self.port(Port { wake, ..Port::default() });
                self.services.insert(key, id);
                id
            }
        };
        Ok(self.space(t).grant(Transfer { id, kind: 16 }))
    }

    pub(super) fn park_service(&mut self, access: &Access, dead: &mut Vec<Id>) {
        // Dropping the last task also drains all undelivered transfers.
        if self.tasks.is_empty() {
            dead.extend(std::mem::take(&mut self.parked));
            return;
        }
        let keep = if self.managed.is_empty() {
            self.keep_service.as_deref()
        } else {
            access.listener()
        };
        if let Some(key) = keep
            && let Some(&id) = self.services.get(key)
            && dead.contains(&id)
        {
            dead.retain(|&other| other != id);
            self.advance_generation(id);
            self.parked.insert(id);
            // Context and guards belong to the previous worker.
            let port = self.ports.get_mut(&id).unwrap();
            port.set_wake(Default::default());
            port.context = 0;
            port.guarded = false;
            port.strict_guard = false;
        }
    }

    // Revocation cancels only this authenticated task's undelivered sends.
    // Preserve FIFO order for other clients, reclaim all in-flight receive
    // rights and mappings, and notify senders if a full queue has room again.
    pub(super) fn discard_sender(&mut self, sender: Id, dead: &mut Vec<Id>) {
        let mut discarded = Vec::new();
        let mut writable = Vec::new();
        for (&id, port) in &mut self.ports {
            let full = port.full();
            for _ in 0..port.queue.len() {
                let message = port.queue.pop_front().unwrap();
                if message.sender.task == sender {
                    dead.extend(message.receivers());
                    discarded.push(message);
                } else {
                    port.enqueue(message);
                }
            }
            if full && !port.full() {
                writable.push(id);
            }
        }
        for msg in discarded {
            self.discard_replies(&msg);
        }
        for id in writable {
            self.wake_senders(id);
        }
    }
}

impl Kernel {
    pub(crate) fn keep_service(&self, name: String) {
        self.state.lock().unwrap().keep_service = Some(name);
    }

    pub(crate) fn manage(&self, name: String) {
        self.state
            .lock()
            .unwrap()
            .managed
            .entry(name)
            .or_insert(u32::MAX);
    }

    pub(crate) fn retire_service(&self, name: &str) -> bool {
        let mut state = self.state.lock().unwrap();
        let Some(generation) = state.managed.get_mut(name) else {
            return false;
        };
        *generation = 0;
        if let Some(&id) = state.services.get(name) {
            state.kill([id]);
            state.notify_no_senders();
            state.collect_fileports();
        }
        self.changed.notify_all();
        true
    }

    pub(crate) fn active_service(&self, name: &str) -> bool {
        let state = self.state.lock().unwrap();
        !state.stopped && state.generation(name).is_ok()
    }

    pub(crate) fn stop(&self) {
        self.state.lock().unwrap().stopped = true;
        self.changed.notify_all();
    }

    pub(crate) fn wait_for_demand(&self, name: &str) -> Option<Id> {
        let mut state = self.state.lock().unwrap();
        while !state.stopped && state.generation(name).is_ok() {
            if let Some(id) = state.services.get(name)
                && state.parked.contains(id)
                && let Some(msg) = state.ports[id].queue.front()
            {
                return Some(msg.sequence);
            }
            state = self.changed.wait(state).unwrap();
        }
        None
    }
}
