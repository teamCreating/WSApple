// SPDX-License-Identifier: GPL-3.0-only
use crate::ipc::{BOOT_POLL_LIMIT, Kernel, Reply, Request};
use crate::session::{read_size, write_frame_into};
use serde::{Serialize, de::DeserializeOwned};
use std::fs::File;
use std::io::{self, BufRead, BufReader, Read, Write};
use std::os::windows::io::{FromRawHandle, RawHandle};
use std::sync::Arc;

pub struct Pipe {
    input: BufReader<File>,
    output: File,
    frame: Vec<u8>,
    poll: Option<Box<ClientPoll>>,
}

// The private pipe has one peer and one direction for requests. Keep just
// the last poll's encoding. Queue contents, send rights and wake watches
// must be evaluated by the kernel on every call, including exact repeats.
#[derive(Default)]
struct Poll {
    names: Vec<u32>,
    flags: Vec<u32>,
    wire: Vec<u8>,
}

impl Poll {
    fn send(&mut self, output: &mut impl Write, names: &[u32], flags: &[u32]) -> io::Result<()> {
        if self.names == names && self.flags == flags && !self.wire.is_empty() {
            return output.write_all(&self.wire);
        }
        // Match Request::BootPoll without allocating two temporary vectors.
        #[derive(Serialize)]
        enum Borrowed<'a> {
            BootPoll(&'a [u32], &'a [u32]),
        }
        write_frame_into(output, &Borrowed::BootPoll(names, flags), &mut self.wire)?;
        self.names.clear();
        self.names.extend_from_slice(names);
        self.flags.clear();
        self.flags.extend_from_slice(flags);
        Ok(())
    }

    fn decode(&mut self, bytes: &[u8]) -> io::Result<Incoming> {
        if !bytes.is_empty() && self.wire == bytes {
            return Ok(Incoming::Poll { repeated: true });
        }
        match serde_json::from_slice(bytes)? {
            Request::BootPoll(names, flags) if (1..=BOOT_POLL_LIMIT).contains(&names.len())
                && names.len() == flags.len() && bytes.len() <= 65536 => {
                self.wire.clear();
                self.wire.extend_from_slice(bytes);
                self.names = names;
                self.flags = flags;
                Ok(Incoming::Poll { repeated: false })
            }
            other => Ok(Incoming::Other(other)),
        }
    }
}

// Only the client retains a decoded status vector. Always read the full
// reply, and reuse a decode only for an identical frame on this pipe.
#[derive(Default)]
struct ClientPoll {
    request: Poll,
    payload: Vec<u8>,
    rows: Vec<[u32; 2]>,
}

impl ClientPoll {
    fn decode(&mut self, bytes: &[u8]) -> io::Result<Reply> {
        if !self.payload.is_empty() && bytes == self.payload {
            return Ok(Reply::BootStatuses(self.rows.clone()));
        }
        let reply = serde_json::from_slice(bytes)?;
        if let Reply::BootStatuses(rows) = &reply
            && (1..=BOOT_POLL_LIMIT).contains(&rows.len()) && bytes.len() <= 65536
        {
            self.payload.clear();
            self.payload.extend_from_slice(bytes);
            self.rows.clone_from(rows);
        }
        Ok(reply)
    }
}

enum Incoming {
    Poll { repeated: bool },
    Other(Request),
}

// The server owns one output buffer. Only keep rows for repeated batches,
// so changing queries need neither a comparison nor a second frame.
#[derive(Default)]
struct ReplyFrame {
    wire: Vec<u8>,
    rows: Vec<[u32; 2]>,
}

impl ReplyFrame {
    fn send(&mut self, output: &mut impl Write, repeated: bool, reply: &mut Reply) -> io::Result<()> {
        // Small and changing queries go straight to the original encoder.
        if !repeated || !matches!(reply, Reply::BootStatuses(rows)
            if (128..=BOOT_POLL_LIMIT).contains(&rows.len()))
        {
            if !self.rows.is_empty() {
                self.rows = Vec::new();
            }
            return write_bounded(output, reply, &mut self.wire);
        }
        // A request match alone says nothing about rights, queue depth or
        // one-shot watches. Compare every word of the fresh kernel result.
        if let Reply::BootStatuses(rows) = reply && self.rows == *rows {
            return output.write_all(&self.wire);
        }
        // A failed write must never pair stale rows with a new frame.
        self.rows = Vec::new();
        write_bounded(output, reply, &mut self.wire)?;
        if !self.wire.is_empty() && let Reply::BootStatuses(rows) = reply {
            self.rows = std::mem::take(rows);
        }
        Ok(())
    }
}

fn write_bounded(output: &mut impl Write, value: &impl Serialize, frame: &mut Vec<u8>) -> io::Result<()> {
    let result = write_frame_into(output, value, frame);
    // Avoid retaining large inline messages for every idle worker.
    if frame.capacity() > 65536 {
        *frame = Vec::new();
    }
    result
}

// One reader per direction for the lifetime of the pipe. The first read
// usually includes both the length and the payload of a readiness poll.
fn read_frame<T: DeserializeOwned>(input: &mut BufReader<impl Read>) -> io::Result<T> {
    read_payload(input, |payload| Ok(serde_json::from_slice(payload)?))
}

fn read_payload<T>(input: &mut BufReader<impl Read>, decode: impl FnOnce(&[u8]) -> io::Result<T>) -> io::Result<T> {
    let size = read_size(input)?;
    if let Some(payload) = input.buffer().get(..size) {
        let value = decode(payload);
        input.consume(size);
        return value;
    }
    let mut payload = vec![0u8; size];
    input.read_exact(&mut payload)?;
    decode(&payload)
}

impl Pipe {
    /// Takes ownership of two distinct valid pipe handles.
    pub unsafe fn from_handles(input: RawHandle, output: RawHandle) -> Self {
        Self {
            input: BufReader::with_capacity(4096, unsafe { File::from_raw_handle(input) }),
            output: unsafe { File::from_raw_handle(output) },
            frame: Vec::new(),
            poll: None,
        }
    }

    fn send(&mut self, value: &impl Serialize) -> io::Result<()> {
        write_bounded(&mut self.output, value, &mut self.frame)
    }

    pub(crate) fn call(&mut self, request: Request) -> io::Result<Reply> {
        self.send(&request)?;
        read_frame(&mut self.input)
    }

    pub(crate) fn boot_poll(&mut self, names: &[u32], flags: &[u32]) -> io::Result<Reply> {
        let poll = self.poll.get_or_insert_with(Box::default);
        poll.request.send(&mut self.output, names, flags)?;
        read_payload(&mut self.input, |bytes| poll.decode(bytes))
    }

    pub fn serve(self, kernel: Arc<Kernel>) {
        let task = kernel.attach_with_access(crate::ipc::Access::Unrestricted);
        self.serve_task(&kernel, task, || false);
    }

    pub fn serve_task(mut self, kernel: &Arc<Kernel>, task: u64, revoked: impl Fn() -> bool) {
        let mut poll = Poll::default();
        let mut replies = ReplyFrame::default();
        while let Ok(incoming) = read_payload(&mut self.input, |bytes| poll.decode(bytes)) {
            if revoked() {
                break;
            }
            let repeated = matches!(incoming, Incoming::Poll { repeated: true });
            let mut reply = match incoming {
                Incoming::Poll { .. } => kernel.boot_poll(task, &poll.names, &poll.flags)
                    .map(Reply::BootStatuses).unwrap_or_else(|e| Reply::Value(Err(e))),
                Incoming::Other(request) => dispatch(kernel, task, request),
            };
            if revoked() || replies.send(&mut self.output, repeated, &mut reply).is_err() {
                break;
            }
        }
        kernel.detach(task);
    }
}

fn dispatch(kernel: &Arc<Kernel>, task: u64, request: Request) -> Reply {
    match request {
        Request::BootExec(version) => Reply::Value(kernel.exec_boot_audit(task, version)),
        Request::BootAttach(name) => kernel
            .boot_attach(task, name)
            .map(|(pid, kind)| Reply::BootAttach(pid, kind))
            .unwrap_or_else(|e| Reply::Value(Err(e))),
        Request::BootDropIds(uid, gid) => Reply::Value(kernel.drop_boot_ids(task, uid, gid)),
        Request::BootCancelExtractOnce(receiver, alias) =>
            Reply::Value(kernel.cancel_extract_once(task, receiver, alias)),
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
        Request::BootLaunchTask(pid, version) => kernel.launch_task(task, pid, version)
            .map(|(id, audit, data)| Reply::BootLaunchTask(id, audit, data))
            .unwrap_or_else(|e| Reply::Value(Err(e))),
        Request::BootForegroundTask(pid) => kernel.foreground_task(task, pid)
            .map(|(id, audit)| Reply::BootForegroundTask(id, audit))
            .unwrap_or_else(|e| Reply::Value(Err(e))),
        Request::BootStatuses(ports) => kernel.boot_statuses(task, &ports)
            .map(Reply::BootStatuses).unwrap_or_else(|e| Reply::Value(Err(e))),
        Request::BootPoll(ports, flags) => kernel.boot_poll(task, &ports, &flags)
            .map(Reply::BootStatuses).unwrap_or_else(|e| Reply::Value(Err(e))),
        request => kernel.dispatch(task, request),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn repeated_status_frames_match_serde_and_invalidate_on_other_writes() {
        let mut server = ReplyFrame::default();
        let mut compare = |repeated, mut reply: Reply, retained| {
            let mut expected = Vec::new();
            write_frame_into(&mut expected, &reply, &mut Vec::new()).unwrap();
            let mut actual = Vec::new();
            server.send(&mut actual, repeated, &mut reply).unwrap();
            assert_eq!(actual, expected);
            assert_eq!(server.rows.len(), retained);
        };
        for n in [0, 1, 16, 127, 128, 256, 512, BOOT_POLL_LIMIT, BOOT_POLL_LIMIT + 1] {
            let retained = if (128..=BOOT_POLL_LIMIT).contains(&n) { n } else { 0 };
            let mut rows = vec![[0, 2]; n];
            compare(false, Reply::BootStatuses(rows.clone()), 0);
            for _ in 0..3 { compare(true, Reply::BootStatuses(rows.clone()), retained); }
            if n != 0 {
                for index in [0, n / 2, n - 1] {
                    rows[index] = [u32::MAX, 1];
                    compare(true, Reply::BootStatuses(rows.clone()), retained);
                    rows[index][1] = 0;
                    compare(true, Reply::BootStatuses(rows.clone()), retained);
                }
            }
            compare(true, Reply::Value(Err(4)), 0);
            compare(true, Reply::BootStatuses(rows), retained);
            compare(false, Reply::Value(Ok(0)), 0);
        }
    }

    #[test]
    fn failed_status_write_cannot_pair_old_rows_with_new_wire() {
        let mut server = ReplyFrame::default();
        let original = || Reply::BootStatuses(vec![[0, 0]; 128]);
        let mut expected = Vec::new();
        server.send(&mut expected, true, &mut original()).unwrap();
        let mut short = [0u8; 7];
        let mut changed = Reply::BootStatuses(vec![[1, 0]; 128]);
        assert!(server.send(&mut &mut short[..], true, &mut changed).is_err());
        assert!(server.rows.is_empty());
        let mut actual = Vec::new();
        server.send(&mut actual, true, &mut original()).unwrap();
        assert_eq!(actual, expected);
    }

    #[test]
    fn poll_reply_decode_tracks_exact_bytes_and_owns_its_rows() {
        let mut poll = ClientPoll::default();
        assert!(poll.decode(&[]).is_err());
        for rows in [
            vec![[0, 0], [1, 2]], vec![[0, 0], [1, 3]], vec![[1, 3], [0, 0]],
            vec![[1, 3]], vec![[u32::MAX, 1]; BOOT_POLL_LIMIT],
        ] {
            let wire = serde_json::to_vec(&Reply::BootStatuses(rows.clone())).unwrap();
            for _ in 0..2 {
                let Reply::BootStatuses(mut decoded) = poll.decode(&wire).unwrap() else { panic!() };
                assert_eq!(decoded, rows);
                decoded[0][0] ^= 1;
                assert_eq!(poll.rows, rows);
            }
            assert!(poll.decode(&wire[..wire.len() - 1]).is_err());
        }
        let previous = poll.payload.clone();
        let error = serde_json::to_vec(&Reply::Value(Err(5))).unwrap();
        assert!(matches!(poll.decode(&error).unwrap(), Reply::Value(Err(5))));
        for count in [0, BOOT_POLL_LIMIT + 1] {
            let wire = serde_json::to_vec(&Reply::BootStatuses(vec![[0, 0]; count])).unwrap();
            assert!(matches!(poll.decode(&wire).unwrap(), Reply::BootStatuses(r) if r.len() == count));
        }
        let mut padded = serde_json::to_vec(&Reply::BootStatuses(vec![[0, 0]])).unwrap();
        padded.resize(65537, b' ');
        assert!(matches!(poll.decode(&padded).unwrap(), Reply::BootStatuses(r) if r == [[0, 0]]));
        assert_eq!(poll.payload, previous);
    }

    #[test]
    fn private_poll_frames_match_the_existing_protocol_and_all_query_fields() {
        let queries = [
            (vec![1, 2], vec![0, 1]),
            (vec![1, 2], vec![0, 1]),
            (vec![2, 1], vec![0, 1]),
            (vec![2, 1], vec![0, 3]),
            (vec![2, 1], vec![0, 0x103]),
            (vec![u32::MAX; BOOT_POLL_LIMIT], vec![2; BOOT_POLL_LIMIT]),
        ];
        let mut sender = Poll::default();
        let mut wire = Vec::new();
        let mut reference = Vec::new();
        for (names, flags) in &queries {
            sender.send(&mut wire, names, flags).unwrap();
            let request = Request::BootPoll(names.clone(), flags.clone());
            write_frame_into(&mut reference, &request, &mut Vec::new()).unwrap();
        }
        assert_eq!(wire, reference);
        for capacity in [1, 7, 4096, wire.len()] {
            let mut reader = BufReader::with_capacity(capacity, wire.as_slice());
            let mut receiver = Poll::default();
            for (names, flags) in &queries {
                let req = read_payload(&mut reader, |b| receiver.decode(b)).unwrap();
                assert!(matches!(req, Incoming::Poll { .. }));
                assert_eq!(&receiver.names, names);
                assert_eq!(&receiver.flags, flags);
            }
        }
    }

    #[test]
    fn private_poll_does_not_reuse_a_query_for_other_or_malformed_messages() {
        let mut poll = Poll::default();
        let mut bytes = serde_json::to_vec(&Request::BootPoll(vec![1], vec![0])).unwrap();
        assert!(matches!(poll.decode(&bytes).unwrap(), Incoming::Poll { repeated: false }));
        let exec = serde_json::to_vec(&Request::BootExec(9)).unwrap();
        assert!(matches!(poll.decode(&exec).unwrap(), Incoming::Other(Request::BootExec(9))));
        assert!(matches!(poll.decode(&bytes).unwrap(), Incoming::Poll { repeated: true }));
        bytes[0] = b'?';
        assert!(poll.decode(&bytes).is_err());
        assert!(poll.decode(&[]).is_err());
        for ports in [vec![], vec![1, 2], vec![0; BOOT_POLL_LIMIT + 1]] {
            let bytes = serde_json::to_vec(&Request::BootPoll(ports, vec![0])).unwrap();
            assert!(matches!(poll.decode(&bytes).unwrap(), Incoming::Other(Request::BootPoll(..))));
        }
    }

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
