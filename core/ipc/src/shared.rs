//! Win32 sections shared by Mach messages and worker page tables.
use crate::vm::{GUEST_PAGE_MASK, GUEST_VA_MAX, GUEST_VA_MIN};
use std::io;
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
use windows_sys::Win32::Foundation::{ERROR_ALREADY_EXISTS, GetLastError, INVALID_HANDLE_VALUE};
use windows_sys::Win32::System::Memory::{
    CreateFileMappingW, FILE_MAP_READ, FILE_MAP_WRITE, MEMORY_MAPPED_VIEW_ADDRESS, MapViewOfFile,
    OpenFileMappingW, PAGE_READONLY, PAGE_READWRITE, UnmapViewOfFile,
};

#[derive(Clone, Copy, PartialEq, Eq)]
enum Kind {
    Pages,
    FileSource,
    FileLease,
}

impl Kind {
    fn access(self) -> u32 {
        if self == Self::Pages { FILE_MAP_READ | FILE_MAP_WRITE } else { FILE_MAP_READ }
    }

    fn prefix(self, size: usize) -> String {
        if self == Self::Pages {
            format!(r"Local\wsm-{size:x}-")
        } else {
            format!(r"Local\wsm-ro-{size:x}-")
        }
    }
}

/// One process-local reference to a named section. Names are sent only over
/// the session transport, never in guest-visible Mach messages.
pub struct SharedMapping {
    kind: Kind,
    name: String,
    len: usize,
    view: MEMORY_MAPPED_VIEW_ADDRESS,
    section: OwnedHandle,
}

// A section and its view are process-wide. The view is stable until Drop.
// Never construct a Rust slice over memory another worker can mutate.
unsafe impl Send for SharedMapping {}
unsafe impl Sync for SharedMapping {}

fn padded_len(size: usize) -> Result<usize, String> {
    if size == 0 || size as u64 > GUEST_VA_MAX - GUEST_VA_MIN {
        return Err("invalid shared mapping size".into());
    }
    Ok((size + GUEST_PAGE_MASK as usize) & !(GUEST_PAGE_MASK as usize))
}

impl SharedMapping {
    pub fn create(size: usize) -> Result<Self, String> {
        Self::create_backed(INVALID_HANDLE_VALUE, size, Kind::Pages)
    }

    pub fn from_file(file: &std::fs::File) -> Result<Self, String> {
        let size = file.metadata().map_err(|e| e.to_string())?.len() as usize;
        Self::create_backed(file.as_raw_handle(), size, Kind::Pages)
    }

    pub(crate) fn file_size_valid(size: usize) -> bool {
        (1..=(16 << 20)).contains(&size) && size as u64 & GUEST_PAGE_MASK == 0
    }

    /// Only the host supplies an already authorized file. The section ends at
    /// the requested page boundary even when the underlying file is larger.
    pub fn read_only_file(file: &std::fs::File, size: usize) -> Result<Self, String> {
        let metadata = file.metadata().map_err(|e| format!("shared file metadata: {e}"))?;
        if !Self::file_size_valid(size) || !metadata.is_file() || metadata.len() < size as u64 {
            return Err("invalid shared file range".into());
        }
        Self::create_backed(file.as_raw_handle(), size, Kind::FileSource)
    }

    pub fn is_read_only_file(&self) -> bool {
        self.kind != Kind::Pages
    }

    /// Duplicate the section for an inherited writable mapping. A read-only
    /// file source or lease must never become a writable bootstrap object.
    pub fn clone_page_section(&self) -> Option<OwnedHandle> {
        if self.kind != Kind::Pages { return None; }
        self.section.try_clone().ok()
    }

    pub(crate) fn is_file_source(&self) -> bool {
        self.kind == Kind::FileSource
    }

    fn create_backed(
        file: windows_sys::Win32::Foundation::HANDLE,
        size: usize, kind: Kind,
    ) -> Result<Self, String> {
        let padded = padded_len(size)?;
        let mut nonce = [0u8; 16];
        getrandom::fill(&mut nonce).map_err(|e| format!("section name RNG: {e}"))?;
        let name = format!("{}{:032x}", kind.prefix(size), u128::from_le_bytes(nonce));
        let wide: Vec<_> = name.encode_utf16().chain([0]).collect();
        let handle = unsafe {
            CreateFileMappingW(
                file,
                std::ptr::null(),
                if kind == Kind::Pages { PAGE_READWRITE } else { PAGE_READONLY },
                (padded >> 32) as u32,
                padded as u32,
                wide.as_ptr(),
            )
        };
        if handle.is_null() {
            return Err(format!(
                "CreateFileMappingW: {}",
                io::Error::last_os_error()
            ));
        }
        let exists = unsafe { GetLastError() } == ERROR_ALREADY_EXISTS;
        let section = unsafe { OwnedHandle::from_raw_handle(handle) };
        if exists {
            return Err("shared mapping name collision".into());
        }
        Self::map(section, name, size, padded, kind)
    }

    pub fn open(name: &str, size: usize) -> Result<Self, String> {
        Self::open_ool(name, size, false)
    }

    pub(crate) fn open_ool(name: &str, size: usize, file: bool) -> Result<Self, String> {
        if file && !Self::file_size_valid(size) {
            return Err("invalid shared file size".into());
        }
        let kind = if file { Kind::FileLease } else { Kind::Pages };
        let padded = padded_len(size)?;
        let prefix = kind.prefix(size);
        if !name
            .strip_prefix(&prefix)
            .is_some_and(|s| s.len() == 32 && s.bytes().all(|b| b.is_ascii_hexdigit()))
        {
            return Err("invalid shared mapping name or length".into());
        }
        let wide: Vec<_> = name.encode_utf16().chain([0]).collect();
        let handle = unsafe { OpenFileMappingW(kind.access(), 0, wide.as_ptr()) };
        if handle.is_null() {
            return Err(format!("OpenFileMappingW: {}", io::Error::last_os_error()));
        }
        let section = unsafe { OwnedHandle::from_raw_handle(handle) };
        Self::map(section, name.to_owned(), size, padded, kind)
    }

    fn map(
        section: OwnedHandle, name: String, len: usize, padded: usize, kind: Kind,
    ) -> Result<Self, String> {
        let view = unsafe { MapViewOfFile(section.as_raw_handle(), kind.access(), 0, 0, padded) };
        if view.Value.is_null() {
            return Err(format!("MapViewOfFile: {}", io::Error::last_os_error()));
        }
        Ok(Self {
            kind,
            name,
            len,
            view,
            section,
        })
    }

    pub fn name(&self) -> &str {
        &self.name
    }

    pub fn len(&self) -> usize {
        self.len
    }

    pub fn is_empty(&self) -> bool {
        self.len == 0
    }

    /// Every page, including a partially filled last page, has 16 KiB of storage.
    pub fn page_ptr(&self, offset: usize) -> *mut u8 {
        assert!(offset < self.len && offset & GUEST_PAGE_MASK as usize == 0);
        unsafe { self.view.Value.cast::<u8>().add(offset) }
    }
}

impl Drop for SharedMapping {
    fn drop(&mut self) {
        unsafe { UnmapViewOfFile(self.view) };
        // OwnedHandle releases the section after this view is gone.
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::vm::{
        GUEST_PAGE_SHIFT, GUEST_PAGE_SIZE as PAGE, PROT_EXEC, PROT_NONE, PROT_READ, PROT_WRITE,
        VmSpace,
    };
    use std::sync::Arc;

    const RW: u32 = PROT_READ | PROT_WRITE;
    const A: u64 = GUEST_VA_MIN;
    const B: u64 = A + 4 * PAGE;
    const C: u64 = B + 4 * PAGE;

    #[test]
    fn boot_bootstrap_file_reader_keeps_an_exact_live_read_only_lease() {
        use crate::ipc::{BootAudit, Client};
        use std::fs::{File, OpenOptions};

        struct Remove(std::path::PathBuf);
        impl Drop for Remove {
            fn drop(&mut self) {
                let _ = std::fs::remove_file(&self.0);
            }
        }

        const SIZE: usize = 2 * PAGE as usize;
        const READER: u32 = 0x014d0100;
        const INVALID: u32 = 0x1000000c;
        let mut nonce = [0; 16];
        getrandom::fill(&mut nonce).unwrap();
        let path = std::env::temp_dir().join(format!("iuwp-file-{:032x}", u128::from_le_bytes(nonce)));
        let writer = OpenOptions::new().create_new(true).read(true).write(true).open(&path).unwrap();
        let _cleanup = Remove(path.clone());
        writer.set_len(3 * PAGE).unwrap();
        // A second writable mapping of the same local file checks coherence
        // without relying on the interaction between WriteFile and mapped I/O.
        let handle = unsafe {
            CreateFileMappingW(writer.as_raw_handle(), std::ptr::null(), PAGE_READWRITE, 0, 0, std::ptr::null())
        };
        assert!(!handle.is_null());
        let section = unsafe { OwnedHandle::from_raw_handle(handle) };
        let peer = SharedMapping::map(section, String::new(), SIZE, SIZE, Kind::Pages).unwrap();
        let file = File::open(path).unwrap();
        assert!(SharedMapping::file_size_valid(16 << 20));
        assert!(!SharedMapping::file_size_valid((16 << 20) + PAGE as usize));
        for size in [0, SIZE - 1, 4 * PAGE as usize] {
            assert!(SharedMapping::read_only_file(&file, size).is_err());
        }
        let source = Arc::new(SharedMapping::read_only_file(&file, SIZE).unwrap());
        let name = source.name().to_owned();
        drop(file);
        drop(writer);
        let pages = Arc::new(SharedMapping::create(SIZE).unwrap());
        assert!(SharedMapping::open(&name, SIZE).is_err());
        assert!(SharedMapping::open_ool(&name, SIZE / 2, true).is_err());
        assert!(SharedMapping::open_ool(pages.name(), SIZE, true).is_err());

        let mut vm = VmSpace::new();
        vm.map_anon_fixed(A, PAGE, RW, RW).unwrap();
        let src = vm.import_shared(source.clone()).unwrap();
        let other = vm.import_shared(pages).unwrap();
        assert!(vm.shared_mapping(src, SIZE).is_none());
        assert!(vm.export_shared(other, SIZE, source, true).is_err());
        assert!(!vm.write_bytes_force(src, &[1]));
        let mut client = Client::default();
        let port = client.allocate(1).unwrap();
        assert_eq!(client.insert(port, port, 20), 0);
        let send = |client: &mut Client, vm: &mut VmSpace, addr: u64, size: usize, flags: u32| {
            let words = [0x80000013, 44, port, 0, 0, 123, 1, addr as u32, (addr >> 32) as u32, flags, size as u32];
            for (i, word) in words.into_iter().enumerate() {
                assert!(vm.write_u32(A + 4 * i as u64, word));
            }
            client.mach_msg(vm, A, 44, 0, 0, 0, 0x11, 0)
        };
        assert_eq!(send(&mut client, &mut vm, src, SIZE, READER), INVALID);
        let (kernel, id) = client.local_task().unwrap();
        kernel.bind_boot_audit(id, BootAudit { pid: 1, uid: 0, gid: 0, version: 1 }).unwrap();
        for flags in [0x01000100, 0x01410100, 0x014b0100, READER | 1, 0x014d0000, 0x034d0100] {
            assert_eq!(send(&mut client, &mut vm, src, SIZE, flags), INVALID);
        }
        for (addr, size) in [(other, SIZE), (src, 0), (src, SIZE / 2), (src + 1, SIZE), (src, SIZE - 1)] {
            assert_eq!(send(&mut client, &mut vm, addr, size, READER), INVALID);
        }
        vm.protect(src + PAGE, PAGE, PROT_NONE).unwrap();
        assert_eq!(send(&mut client, &mut vm, src, SIZE, READER), INVALID);
        vm.protect(src + PAGE, PAGE, PROT_READ).unwrap();
        assert_eq!(client.set_qlimit(port, 0), 0);
        assert_eq!(send(&mut client, &mut vm, src, SIZE, READER), 0x10000004);
        assert_eq!(client.set_qlimit(port, 5), 0);
        assert_eq!(client.stats().unwrap().mappings, 0);
        assert_eq!(send(&mut client, &mut vm, src, SIZE, READER), 0);
        vm.unmap(src, SIZE as u64);
        assert_eq!(client.mach_msg(&mut vm, 0, 0, A, 44, port, 0x106, 0), 0x10004004);
        assert_eq!(client.stats().unwrap().mappings, 1);
        assert_eq!(client.mach_msg(&mut vm, 0, 0, A, 52, port, 0x102, 0), 0);
        let dst = vm.read_u64(A + 28).unwrap();
        assert_eq!(vm.read_u32(A + 36), Some(READER | 1));
        assert_eq!(vm.query_region(dst), Some((dst, SIZE as u64, PROT_READ, PROT_READ)));
        let lease = vm.read_only_file_mapping(dst, SIZE).unwrap();
        assert!(!lease.is_file_source());
        assert!(vm.protect(dst, PAGE, RW).is_err());
        assert!(!vm.write_u32(dst, 42));
        assert_eq!(send(&mut client, &mut vm, dst, SIZE, READER), INVALID);
        vm.unmap(dst, SIZE as u64);
        unsafe {
            peer.page_ptr(PAGE as usize).write_volatile(77);
            assert_eq!(lease.page_ptr(PAGE as usize).read_volatile(), 77);
        }
        drop(lease);
        assert!(SharedMapping::open_ool(&name, SIZE, true).is_err());

        // Ordinary virtual copies preserve the sender's snapshot.
        let original = vm.read_u32(other).unwrap();
        assert_eq!(send(&mut client, &mut vm, other, SIZE, 0x01000100), 0);
        assert_eq!(client.mach_msg(&mut vm, 0, 0, A, 52, port, 0x102, 0), 0);
        let dst = vm.read_u64(A + 28).unwrap();
        assert!(vm.write_u32(dst, 42));
        assert_eq!(vm.read_u32(dst), Some(42));
        assert_eq!(vm.read_u32(other), Some(original));
    }

    #[test]
    fn shared_pages_preserve_remaps_and_release_after_last_unmap() {
        let mut sender = VmSpace::new();
        sender.map_anon_fixed(A, 2 * PAGE, RW, RW).unwrap();
        sender.remap(A, B, PAGE, false).unwrap();
        sender.protect(B, PAGE, PROT_READ).unwrap();
        assert!(sender.write_u32(A, 42));
        let len = (2 * PAGE) as usize;
        let section = Arc::new(SharedMapping::create(len).unwrap());
        let name = section.name().to_owned();
        sender.export_shared(A, len, section, true).unwrap();
        assert_eq!(sender.shared_mapping(A, len).unwrap().name(), name);
        assert!(sender.shared_mapping(A, len / 2).is_none());
        let mut receiver = VmSpace::new();
        let view = Arc::new(SharedMapping::open(&name, len).unwrap());
        let dst = receiver.import_shared(view).unwrap();
        assert_eq!(receiver.read_u32(dst), Some(42));
        assert!(receiver.write_u32(dst, 17));
        assert_eq!(sender.read_u32(B), Some(17));
        assert!(!sender.write_u32(B, 55));
        assert!(sender.write_u64(A + PAGE - 4, u64::MAX));
        assert_eq!(receiver.read_u64(dst + PAGE - 4), Some(u64::MAX));
        assert!(receiver.protect(dst, PAGE, PROT_EXEC).is_err());
        receiver.remap(dst, C, PAGE, false).unwrap();
        assert!(receiver.write_u32(C, 19));
        let fast = unsafe {
            *sender
                .page_table_ptr()
                .add((A >> GUEST_PAGE_SHIFT) as usize)
        };
        assert!(!fast.is_null());
        assert_eq!(unsafe { fast.cast::<u32>().read() }, 19);
        drop(receiver);
        sender.unmap(A, 2 * PAGE);
        assert_eq!(sender.read_u32(B), Some(19));
        assert!(SharedMapping::open(&name, len).is_ok());
        sender.unmap(B, PAGE);
        assert!(SharedMapping::open(&name, len).is_err());
    }

    #[test]
    fn unaligned_ool_is_a_snapshot_with_zero_padding_and_checked_access() {
        let mut vm = VmSpace::new();
        vm.map_anon_fixed(A, 2 * PAGE, RW, RW).unwrap();
        let base = A + PAGE - 2;
        assert!(vm.guest_write_bytes(base - 1, b"_data_SECRET"));
        let section = Arc::new(SharedMapping::create(4).unwrap());
        assert!(SharedMapping::create(0).is_err());
        assert!(SharedMapping::create(usize::MAX).is_err());
        assert!(SharedMapping::open(section.name(), 3).is_err());
        assert!(SharedMapping::open("Local\\foreign", 4).is_err());
        vm.protect(A + PAGE, PAGE, PROT_NONE).unwrap();
        assert!(vm.export_shared(base, 4, section.clone(), true).is_err());
        vm.protect(A + PAGE, PAGE, RW).unwrap();
        vm.export_shared(base, 4, section.clone(), true).unwrap();
        let dst = vm.import_shared(section).unwrap();
        assert!(vm.write_u32(base, 123));
        let mut bytes = [1; 8];
        assert!(vm.guest_read_bytes(dst, &mut bytes));
        assert_eq!(&bytes, b"data\0\0\0\0");
    }

    #[test]
    fn remap_copies_shared_storage_and_validates_all_pages_before_overwriting() {
        let mut vm = VmSpace::new();
        let section = Arc::new(SharedMapping::create((PAGE * 2) as usize).unwrap());
        let src = vm.import_shared(section).unwrap();
        vm.protect(src + PAGE, PAGE, PROT_READ).unwrap();
        assert!(vm.write_u32(src, 42));
        assert_eq!(vm.remap(src, A, PAGE + 1, true), Ok((PROT_READ, RW)));
        assert!(vm.write_u32(src, 77));
        assert_eq!(vm.read_u32(A), Some(42));
        assert!(!vm.write_u32(A + PAGE, 88));
        assert_eq!(vm.remap(src, A, 3 * PAGE, false), Err(1));
        assert_eq!(vm.read_u32(A), Some(42));
        vm.protect(src + PAGE, PAGE, PROT_NONE).unwrap();
        assert_eq!(vm.remap(src, A, PAGE + 1, true), Err(2));
        assert_eq!(vm.read_u32(A), Some(42));
    }
}
