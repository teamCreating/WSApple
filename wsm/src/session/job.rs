//! Only the session owner keeps a handle open. Workers join before running
//! guest code and their descendants inherit job membership automatically.
use std::env;
use std::ffi::OsStr;
use std::io;
use std::os::windows::ffi::OsStrExt;
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
use std::process::Command;
use std::ptr;
use windows_sys::Win32::Foundation::{ERROR_ALREADY_EXISTS, GetLastError};
use windows_sys::Win32::System::JobObjects::{
    AssignProcessToJobObject, CreateJobObjectW, JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE,
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION, JOBOBJECT_BASIC_PROCESS_ID_LIST,
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION, JobObjectBasicAccountingInformation,
    JobObjectBasicProcessIdList, JobObjectExtendedLimitInformation, OpenJobObjectW,
    QueryInformationJobObject, SetInformationJobObject, TerminateJobObject,
};
use windows_sys::Win32::System::SystemServices::JOB_OBJECT_ASSIGN_PROCESS;
use windows_sys::Win32::System::Threading::{
    GetCurrentProcess, OpenProcess, PROCESS_SYNCHRONIZE, WaitForSingleObject,
};

const JOB_ENV: &str = "WSM_SESSION_JOB";

fn wide(name: &OsStr) -> Vec<u16> {
    name.encode_wide().chain([0]).collect()
}

pub(super) struct WorkerJob {
    _owner: OwnedHandle,
    name: String,
}

impl WorkerJob {
    pub(super) fn new() -> io::Result<Self> {
        let mut bytes = [0; 16];
        getrandom::fill(&mut bytes).map_err(|e| io::Error::other(e.to_string()))?;
        let id = u128::from_be_bytes(bytes);
        let name = format!(r"Local\wsm-{id:032x}");
        let wide_name = wide(name.as_ref());
        let raw = unsafe { CreateJobObjectW(ptr::null(), wide_name.as_ptr()) };
        if raw.is_null() {
            return Err(io::Error::last_os_error());
        }
        let owner = unsafe { OwnedHandle::from_raw_handle(raw) };
        if unsafe { GetLastError() } == ERROR_ALREADY_EXISTS {
            return Err(io::ErrorKind::AlreadyExists.into());
        }
        let mut limits = JOBOBJECT_EXTENDED_LIMIT_INFORMATION::default();
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if unsafe {
            SetInformationJobObject(
                owner.as_raw_handle(),
                JobObjectExtendedLimitInformation,
                ptr::from_ref(&limits).cast(),
                size_of_val(&limits) as u32,
            )
        } == 0
        {
            return Err(io::Error::last_os_error());
        }
        Ok(Self {
            _owner: owner,
            name,
        })
    }

    pub(super) fn configure(&self, cmd: &mut Command) {
        cmd.env(JOB_ENV, &self.name);
    }

    pub(super) fn assign(&self, process: std::os::windows::io::RawHandle) -> io::Result<()> {
        if unsafe { AssignProcessToJobObject(self._owner.as_raw_handle(), process) } == 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(())
    }

    pub(super) fn terminate_and_wait(&self) {
        unsafe {
            // Snapshot member PIDs before TerminateJobObject so we can wait on
            // the actual Windows process handles (ActiveProcesses can hit 0
            // slightly before kernel process object rundown signals handles).
            const MAX_IDS: usize = 64;
            let mut pids = Vec::new();
            let mut buf = [0usize; 2 + MAX_IDS];
            const _: () = assert!(
                align_of::<usize>() >= align_of::<JOBOBJECT_BASIC_PROCESS_ID_LIST>()
                    && size_of::<[usize; 2 + MAX_IDS]>()
                        >= size_of::<JOBOBJECT_BASIC_PROCESS_ID_LIST>()
                            + (MAX_IDS - 1) * size_of::<usize>()
            );
            let list = buf.as_mut_ptr().cast::<JOBOBJECT_BASIC_PROCESS_ID_LIST>();
            if QueryInformationJobObject(
                self._owner.as_raw_handle(),
                JobObjectBasicProcessIdList,
                list.cast(),
                size_of_val(&buf) as u32,
                ptr::null_mut(),
            ) != 0
            {
                let count = ((*list).NumberOfProcessIdsInList as usize).min(MAX_IDS);
                let slice = std::slice::from_raw_parts((*list).ProcessIdList.as_ptr(), count);
                for &pid in slice {
                    let raw = OpenProcess(PROCESS_SYNCHRONIZE, 0, pid as u32);
                    if !raw.is_null() {
                        pids.push(OwnedHandle::from_raw_handle(raw));
                    }
                }
            }
            let _ = TerminateJobObject(self._owner.as_raw_handle(), 1);
            for handle in &pids {
                let _ = WaitForSingleObject(handle.as_raw_handle(), 5000);
            }
            let mut accounting = JOBOBJECT_BASIC_ACCOUNTING_INFORMATION::default();
            for _ in 0..50 {
                if QueryInformationJobObject(
                    self._owner.as_raw_handle(),
                    JobObjectBasicAccountingInformation,
                    ptr::from_mut(&mut accounting).cast(),
                    size_of_val(&accounting) as u32,
                    ptr::null_mut(),
                ) == 0
                    || accounting.ActiveProcesses == 0
                {
                    break;
                }
                std::thread::sleep(std::time::Duration::from_millis(10));
            }
        }
    }
}

impl Drop for WorkerJob {
    fn drop(&mut self) {
        self.terminate_and_wait();
    }
}

pub(super) fn join_from_env() -> io::Result<()> {
    let Some(name) = env::var_os(JOB_ENV) else {
        // Direct connections to an independently managed wsm-sessiond.
        return Ok(());
    };
    let wide_name = wide(&name);
    let raw = unsafe { OpenJobObjectW(JOB_OBJECT_ASSIGN_PROCESS, 0, wide_name.as_ptr()) };
    if raw.is_null() {
        return Err(io::Error::last_os_error());
    }
    let job = unsafe { OwnedHandle::from_raw_handle(raw) };
    if unsafe { AssignProcessToJobObject(job.as_raw_handle(), GetCurrentProcess()) } == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}
