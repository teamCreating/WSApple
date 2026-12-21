//! Each worker tree has its own lifetime. Losing the coordinator closes
//! every Job handle. Rejecting one dependency closes only its own Job.
use std::io::{self, BufRead, BufReader, Read};
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
use std::os::windows::process::{ChildExt, CommandExt};
use std::process::{Child, Command, ExitStatus};
use std::sync::mpsc::{self, Receiver};
use std::thread;
use std::time::{Duration, Instant};
use windows_sys::Win32::System::JobObjects::*;
use windows_sys::Win32::System::Threading::{CREATE_NO_WINDOW, CREATE_SUSPENDED, ResumeThread};

use anyhow::{Context, Result, bail, ensure};

pub(super) struct Worker {
    pub child: Child,
    job: OwnedHandle,
}

impl Worker {
    pub fn start(command: &mut Command) -> Result<Self> {
        // SAFETY: the new anonymous Job has one owner and is not inherited.
        let raw = unsafe { CreateJobObjectW(std::ptr::null(), std::ptr::null()) };
        if raw.is_null() {
            return Err(io::Error::last_os_error().into());
        }
        let job = unsafe { OwnedHandle::from_raw_handle(raw) };
        let mut limits = JOBOBJECT_EXTENDED_LIMIT_INFORMATION::default();
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if unsafe {
            SetInformationJobObject(
                raw,
                JobObjectExtendedLimitInformation,
                std::ptr::from_ref(&limits).cast(),
                size_of_val(&limits) as u32,
            )
        } == 0
        {
            return Err(io::Error::last_os_error().into());
        }
        let mut child = command
            .creation_flags(CREATE_SUSPENDED | CREATE_NO_WINDOW)
            .spawn()
            .with_context(|| format!("starting {:?}", command.get_program()))?;
        // The worker cannot create descendants before assignment.
        if unsafe {
            AssignProcessToJobObject(raw, child.as_raw_handle()) == 0
                || ResumeThread(child.main_thread_handle().as_raw_handle()) == u32::MAX
        } {
            let err = io::Error::last_os_error();
            let _ = child.kill();
            let _ = child.wait();
            return Err(err.into());
        }
        Ok(Self { child, job })
    }

    pub fn live(&mut self) -> Result<()> {
        if let Some(status) = self.child.try_wait()? {
            bail!("worker {} exited with {status}", self.child.id());
        }
        Ok(())
    }

    pub fn wait(&mut self, timeout: Duration) -> Result<ExitStatus> {
        let end = Instant::now() + timeout;
        loop {
            if let Some(status) = self.child.try_wait()? {
                return Ok(status);
            }
            ensure!(Instant::now() < end, "worker {} timed out", self.child.id());
            thread::sleep(Duration::from_millis(20));
        }
    }

    pub fn output(&mut self) -> Result<Receiver<Vec<u8>>> {
        let mut pipe = BufReader::new(self.child.stdout.take().context("missing startup pipe")?);
        let (send, receive) = mpsc::sync_channel(2);
        thread::Builder::new().spawn(move || {
            loop {
                let mut line = Vec::new();
                if pipe
                    .by_ref()
                    .take(64 * 1024)
                    .read_until(b'\n', &mut line)
                    .is_err()
                    || line.last() != Some(&b'\n')
                    || send.send(line).is_err()
                {
                    break;
                }
            }
            // Keep guest writes from blocking after the handshake.
            let _ = io::copy(&mut pipe, &mut io::sink());
        })?;
        Ok(receive)
    }

    pub fn line(&mut self, pipe: &Receiver<Vec<u8>>, deadline: Instant) -> Result<Vec<u8>> {
        loop {
            self.live()?;
            ensure!(
                Instant::now() < deadline,
                "worker {} timed out",
                self.child.id()
            );
            match pipe.recv_timeout(Duration::from_millis(25)) {
                Ok(line) => return Ok(line),
                Err(mpsc::RecvTimeoutError::Timeout) => (),
                Err(mpsc::RecvTimeoutError::Disconnected) => {
                    // A process closes its pipe shortly before becoming signalled.
                    if let Ok(status) = self.wait(Duration::from_millis(500)) {
                        bail!("worker {} exited with {status}", self.child.id());
                    }
                    bail!("worker closed the startup pipe");
                }
            }
        }
    }
}

impl Drop for Worker {
    fn drop(&mut self) {
        // SAFETY: the private job and process handles are both still owned.
        if unsafe { TerminateJobObject(self.job.as_raw_handle(), 1) } == 0 {
            let _ = self.child.kill();
        }
        let _ = self.child.wait();
        // TerminateJobObject is asynchronous. A launchd descendant can
        // still hold Data files after its parent has been signalled.
        let deadline = Instant::now() + Duration::from_secs(5);
        let mut counts = JOBOBJECT_BASIC_ACCOUNTING_INFORMATION::default();
        loop {
            let ok = unsafe {
                QueryInformationJobObject(
                    self.job.as_raw_handle(),
                    JobObjectBasicAccountingInformation,
                    std::ptr::from_mut(&mut counts).cast(),
                    size_of_val(&counts) as u32,
                    std::ptr::null_mut(),
                )
            };
            if ok == 0 || counts.ActiveProcesses == 0 || Instant::now() >= deadline {
                break;
            }
            thread::sleep(Duration::from_millis(10));
        }
    }
}
