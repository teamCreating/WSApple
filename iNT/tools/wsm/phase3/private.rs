// SPDX-License-Identifier: GPL-3.0-only
use crate::ipc::{Kernel, Reply, Request};
use crate::session::{read_frame, write_frame};
use std::fs::File;
use std::io;
use std::os::windows::io::{FromRawHandle, RawHandle};
use std::sync::Arc;

pub(crate) struct Pipe(File, File);

impl Pipe {
    /// Takes ownership of two distinct valid pipe handles.
    pub(crate) unsafe fn from_handles(input: RawHandle, output: RawHandle) -> Self {
        unsafe { Self(File::from_raw_handle(input), File::from_raw_handle(output)) }
    }

    pub(crate) fn call(&mut self, request: Request) -> io::Result<Reply> {
        write_frame(&mut self.1, &request)?;
        read_frame(&mut self.0)
    }

    pub(crate) fn serve(self, kernel: Arc<Kernel>) {
        let task = kernel.attach();
        self.serve_task(&kernel, task, || false);
    }

    pub(crate) fn serve_task(mut self, kernel: &Kernel, task: u64, revoked: impl Fn() -> bool) {
        while let Ok(request) = read_frame(&mut self.0) {
            if revoked() {
                break;
            }
            let reply = match request {
                Request::BootExec(version) => Reply::Value(kernel.exec_boot_audit(task, version)),
                Request::BootDropIds(uid, gid) => Reply::Value(kernel.drop_boot_ids(task, uid, gid)),
                Request::BootServicePort(action @ (2 | 3), port, listener) =>
                    Reply::Value(kernel.boot_service_port(task, action, port, listener)),
                Request::BootPublishImage(version, bytes) =>
                    Reply::Value(kernel.publish_boot_image(task, version, bytes)),
                Request::BootPeerImage(pid, version) => kernel.peer_boot_image(task, pid, version)
                    .map(Reply::BootImage).unwrap_or_else(|e| Reply::Value(Err(e))),
                Request::BootEnableTaskNameBroker => Reply::Value(kernel.enable_task_name_broker(task)),
                Request::BootEnableForegroundReceiver => Reply::Value(kernel.enable_foreground_receiver(task)),
                Request::BootValidForegroundReply(issuer, broker, app, target) =>
                    Reply::Value(kernel.valid_foreground_reply(task, issuer.into(), broker, app.into(), target)),
                Request::BootForegroundTask(pid) => kernel.foreground_task(task, pid)
                    .map(|(id, audit)| Reply::BootForegroundTask(id, audit))
                    .unwrap_or_else(|e| Reply::Value(Err(e))),
                Request::BootStatuses(ports) => kernel.boot_statuses(task, &ports)
                    .map(Reply::BootStatuses).unwrap_or_else(|e| Reply::Value(Err(e))),
                Request::BootPoll(ports, flags) => kernel.boot_poll(task, &ports, &flags)
                    .map(Reply::BootStatuses).unwrap_or_else(|e| Reply::Value(Err(e))),
                request => kernel.dispatch(task, request),
            };
            if revoked() || write_frame(&mut self.1, &reply).is_err() {
                break;
            }
        }
        kernel.detach(task);
    }
}
