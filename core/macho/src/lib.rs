//! Safe Rust interface to the C++ parser shared with iNT. Offsets in the
//! parsed image are relative to the selected slice, before the platform slide.

use std::ffi::{CStr, c_char};

pub const LC_UNIXTHREAD: u32 = 0x05;
pub const LC_MAIN: u32 = 0x8000_0028;

#[derive(Debug, Clone)]
pub struct MachoSegment {
    pub name: String,
    pub vmaddr: u64,
    pub vmsize: u64,
    pub fileoff: u64,
    pub filesize: u64,
    pub maxprot: u32,
    pub initprot: u32,
}

#[derive(Debug, Clone)]
pub struct ParsedMacho {
    pub slice_offset: usize,
    pub slice_size: usize,
    pub cputype: u32,
    pub cpusubtype: u32,
    pub filetype: u32,
    pub flags: u32,
    pub segments: Vec<MachoSegment>,
    pub dylinker: Option<String>,
    pub unixthread_pc: Option<u64>,
    pub main_entryoff: Option<u64>,
    /// File-backed, executable address before applying the image slide.
    pub entry_vmaddr: Option<u64>,
    pub uuid: Option<[u8; 16]>,
    pub all_image_infos_vmaddr: Option<u64>,
}

// Mirrors the fixed-width records in load.hpp.
#[repr(C)]
#[derive(Default)]
struct LoadInfo {
    magic: u32,
    cputype: u32,
    cpusubtype: u32,
    filetype: u32,
    ncmds: u32,
    sizeofcmds: u32,
    flags: u32,
    reserved: u32,
    entry: u64,
    entry_vmaddr: u64,
    stack_size: u64,
    interpreter_offset: u64,
    all_image_info: u64,
    all_image_size: u64,
    entry_kind: u32,
    interpreter_size: u32,
    segment_count: u32,
    has_uuid: u32,
    uuid: [u8; 16],
}

#[repr(C)]
#[derive(Clone, Default)]
struct Segment {
    cmd: u32,
    cmdsize: u32,
    segname: [u8; 16],
    vmaddr: u64,
    vmsize: u64,
    fileoff: u64,
    filesize: u64,
    maxprot: u32,
    initprot: u32,
    nsects: u32,
    flags: u32,
}

const _: () = assert!(size_of::<LoadInfo>() == 112 && size_of::<Segment>() == 72);

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Preference {
    /// Prefer the plain ARM64 images shipped by third-party iOS applications.
    Arm64,
    /// Prefer arm64e system images, with plain ARM64 as a fallback.
    Arm64e,
}

unsafe extern "C" {
    fn wsapple_macho_select_v1(
        data: *const u8,
        length: usize,
        prefer_arm64e: u32,
        offset: *mut usize,
        size: *mut usize,
    ) -> std::ffi::c_int;
    fn wsapple_macho_parse_v1(
        data: *const u8,
        length: usize,
        info: *mut LoadInfo,
        segments: *mut Segment,
        capacity: usize,
    ) -> *const c_char;
}

/// Return the offset and length in the original buffer without copying the image.
pub fn select_slice(data: &[u8], preference: Preference) -> Result<(usize, usize), &'static str> {
    let (mut offset, mut size) = (0, 0);
    // SAFETY: the buffer is readable for data.len() bytes and the two distinct
    // outputs are writable. The synchronous selector retains no pointers.
    let status = unsafe {
        wsapple_macho_select_v1(
            data.as_ptr(),
            data.len(),
            u32::from(preference == Preference::Arm64e),
            &mut offset,
            &mut size,
        )
    };
    match status {
        0 if offset <= data.len() && size <= data.len() - offset => Ok((offset, size)),
        1 => Err("unsupported Mach-O magic"),
        2 => Err("truncated Mach-O header or architecture table"),
        3 => Err("invalid Mach-O architecture table"),
        4 => Err("no ARM64/arm64e slice in Fat Mach-O"),
        5 => Err("Mach-O slice header does not match architecture table"),
        _ => Err("invalid Mach-O slice result"),
    }
}

fn parse_thin(data: &[u8], segments: &mut [Segment]) -> Result<LoadInfo, String> {
    let mut info = LoadInfo::default();
    let out = if segments.is_empty() {
        std::ptr::null_mut()
    } else {
        segments.as_mut_ptr()
    };
    // SAFETY: C++ only borrows the input, fills info and at most segments.len()
    // records, and returns either null or a static NUL-terminated diagnostic.
    let error = unsafe {
        wsapple_macho_parse_v1(data.as_ptr(), data.len(), &mut info, out, segments.len())
    };
    if !error.is_null() {
        if info.magic == 0xfeed_facf && info.cputype != 0x0100_000c {
            return Err(format!(
                "expected ARM64 Mach-O, got CPU type {:#x}",
                info.cputype
            ));
        }
        // SAFETY: see the return value contract above.
        return Err(unsafe { CStr::from_ptr(error) }
            .to_str()
            .unwrap_or("invalid Mach-O")
            .to_owned());
    }
    Ok(info)
}

/// Validate the selected command table before allocating any segment records.
pub fn parse(data: &[u8], preference: Preference) -> Result<ParsedMacho, String> {
    let (slice_offset, slice_size) = select_slice(data, preference)?;
    let image = &data[slice_offset..slice_offset + slice_size];
    let info = parse_thin(image, &mut [])?;
    let mut records = vec![Segment::default(); info.segment_count as usize];
    if !records.is_empty() {
        parse_thin(image, &mut records)?;
    }
    let dylinker = if info.interpreter_size != 0 {
        let path = image
            .get(info.interpreter_offset as usize..)
            .and_then(|s| s.get(..info.interpreter_size as usize))
            .ok_or("invalid interpreter range")?;
        Some(
            std::str::from_utf8(path)
                .map_err(|_| "invalid interpreter path")?
                .to_owned(),
        )
    } else {
        None
    };
    let segments = records
        .into_iter()
        .map(|seg| {
            let end = seg
                .segname
                .iter()
                .position(|&b| b == 0)
                .unwrap_or(seg.segname.len());
            MachoSegment {
                name: String::from_utf8_lossy(&seg.segname[..end]).into_owned(),
                vmaddr: seg.vmaddr,
                vmsize: seg.vmsize,
                fileoff: seg.fileoff,
                filesize: seg.filesize,
                maxprot: seg.maxprot,
                initprot: seg.initprot,
            }
        })
        .collect();
    Ok(ParsedMacho {
        slice_offset,
        slice_size,
        cputype: info.cputype,
        cpusubtype: info.cpusubtype,
        filetype: info.filetype,
        flags: info.flags,
        segments,
        dylinker,
        unixthread_pc: (info.entry_kind == LC_UNIXTHREAD).then_some(info.entry),
        main_entryoff: (info.entry_kind == LC_MAIN).then_some(info.entry),
        entry_vmaddr: (info.entry_kind != 0 && matches!(info.filetype, 2 | 7))
            .then_some(info.entry_vmaddr),
        uuid: (info.has_uuid != 0).then_some(info.uuid),
        all_image_infos_vmaddr: (info.all_image_size != 0).then_some(info.all_image_info),
    })
}
