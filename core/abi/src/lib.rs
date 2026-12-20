//! ARM64 Darwin constants shared with the C++ host through arm64.def.
//! VM allocation policy, clock providers and CPU capabilities stay in each runtime.
#![no_std]

include!(concat!(env!("OUT_DIR"), "/arm64.rs"));

unsafe extern "C" {
    fn wsapple_trap_class_v1(number: u32) -> u32;
    fn wsapple_valid_pages_v1(start: u64, size: u64, limit: u64, prot: u32, maximum: u32) -> u32;
    fn wsapple_valid_cache_mapping_v1(
        start: u64,
        size: u64,
        offset: u64,
        file_size: u64,
        first: u64,
        limit: u64,
        prot: u32,
        maximum: u32,
    ) -> u32;
    fn wsapple_valid_suffix_v1(data: *const u8, length: usize) -> u32;
}

pub fn trap_class(w16: u32) -> u32 {
    // SAFETY: value-only, total C ABI function.
    unsafe { wsapple_trap_class_v1(w16) }
}

pub fn valid_pages(start: u64, size: u64, limit: u64, prot: u32, maximum: u32) -> bool {
    // SAFETY: value-only, total C ABI function.
    unsafe { wsapple_valid_pages_v1(start, size, limit, prot, maximum) != 0 }
}

pub fn valid_cache_mapping(
    start: u64,
    size: u64,
    offset: u64,
    file_size: u64,
    region: core::ops::Range<u64>,
    prot: u32,
    maximum: u32,
) -> bool {
    // SAFETY: no pointers or references cross this boundary.
    unsafe {
        wsapple_valid_cache_mapping_v1(
            start,
            size,
            offset,
            file_size,
            region.start,
            region.end,
            prot,
            maximum,
        ) != 0
    }
}

pub fn valid_suffix(name: &str) -> bool {
    // SAFETY: the call borrows exactly the supplied bytes and retains no pointers.
    unsafe { wsapple_valid_suffix_v1(name.as_ptr(), name.len()) != 0 }
}
