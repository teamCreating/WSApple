// SPDX-License-Identifier: GPL-3.0-only
use crate::ipc::{Kernel, Reply, Request};
use crate::session::{read_size, write_frame_into};
use serde::{Serialize, de::DeserializeOwned};
use std::fs::File;
use std::io::{self, BufRead, BufReader, Read};
use std::os::windows::io::{FromRawHandle, RawHandle};
use std::sync::Arc;

pub struct Pipe {
    input: BufReader<File>,
    output: File,
    frame: Vec<u8>,
}

// One reader per direction for the lifetime of the pipe. The first read
// usually includes both the length and the payload of a readiness poll.
fn read_frame<T: DeserializeOwned>(input: &mut BufReader<impl Read>) -> io::Result<T> {
    let size = read_size(input)?;
    if let Some(payload) = input.buffer().get(..size) {
        let value = serde_json::from_slice(payload);
        input.consume(size);
        return Ok(value?);
    }
    let mut payload = vec![0u8; size];
    input.read_exact(&mut payload)?;
    Ok(serde_json::from_slice(&payload)?)
}

impl Pipe {
    /// Takes ownership of two distinct valid pipe handles.
    pub unsafe fn from_handles(input: RawHandle, output: RawHandle) -> Self {
        Self {
            input: BufReader::with_capacity(4096, unsafe { File::from_raw_handle(input) }),
            output: unsafe { File::from_raw_handle(output) },
            frame: Vec::new(),
        }
    }

    fn send(&mut self, value: &impl Serialize) -> io::Result<()> {
        let result = write_frame_into(&mut self.output, value, &mut self.frame);
        // Avoid retaining large inline messages for every idle worker.
        if self.frame.capacity() > 65536 {
            self.frame = Vec::new();
        }
        result
    }

    pub(crate) fn call(&mut self, request: Request) -> io::Result<Reply> {
        self.send(&request)?;
        read_frame(&mut self.input)
    }

    pub fn serve(self, kernel: Arc<Kernel>) {
        let task = kernel.attach_with_access(crate::ipc::Access::Unrestricted);
        self.serve_task(&kernel, task, || false);
    }

    pub fn serve_task(mut self, kernel: &Arc<Kernel>, task: u64, revoked: impl Fn() -> bool) {
        while let Ok(request) = read_frame(&mut self.input) {
            if revoked() {
                break;
            }
            let reply = match request {
                Request::BootExec(version) => Reply::Value(kernel.exec_boot_audit(task, version)),
                Request::BootAttach(name) => kernel
                    .boot_attach(task, name)
                    .map(|(pid, kind)| Reply::BootAttach(pid, kind))
                    .unwrap_or_else(|e| Reply::Value(Err(e))),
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
            if revoked() || self.send(&reply).is_err() {
                break;
            }
        }
        kernel.detach(task);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn boot_bootstrap_pipe_frames_survive_read_ahead_and_fragmentation() {
        let mut wire = Vec::new();
        let mut frame = Vec::new();
        let messages = [vec![17u32, 28], vec![3; 8192], vec![1], vec![]];
        for message in &messages {
            write_frame_into(&mut wire, message, &mut frame).unwrap();
        }
        for capacity in [1, 4, 7, 4096, wire.len()] {
            let mut reader = BufReader::with_capacity(capacity, wire.as_slice());
            for message in &messages {
                assert_eq!(&read_frame::<Vec<u32>>(&mut reader).unwrap(), message);
            }
            assert_eq!(read_frame::<u32>(&mut reader).unwrap_err().kind(), io::ErrorKind::UnexpectedEof);
        }
    }

    #[test]
    fn boot_bootstrap_pipe_rejects_invalid_or_truncated_frames() {
        for bytes in [&u32::MAX.to_le_bytes()[..], &[4, 0, 0, 0, b'1'], &[1, 0, 0, 0, b'?']] {
            assert!(read_frame::<u32>(&mut BufReader::new(bytes)).is_err());
        }
    }
}
