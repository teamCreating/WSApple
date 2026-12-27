//! Mach-O 64 / Fat binary loader, `dyld_shared_cache` pre-mapper (with Dynamic Region v4),
//! Commpage mapper, and `dyld4` `KernelArgs` initial stack builder.

use std::fs;
use std::path::Path;

use wsm_fwprep::cache::dsc::{
    format_uuid, parse_cache_header, parse_mappings_with_slide, parse_subcache_entries,
};

use crate::commpage::{
    COMMPAGE_PAGE_SIZE, COMMPAGE_RO_BASE, COMMPAGE_RW_BASE, HostClock, build_commpage_image,
};
use crate::vfs::{GUEST_DEV_ROOTFS, GuestVfs};
use crate::vm::{
    GUEST_PAGE_SIZE, MAIN_STACK_BASE, MAIN_STACK_GUARD, MAIN_STACK_SIZE, MAIN_STACK_TOP,
    MappedFile, PROT_NONE, PROT_READ, PROT_WRITE, VmSpace, align_down_16k,
};

pub const MH_MAGIC_64: u32 = 0xFEED_FACF;
pub const FAT_MAGIC: u32 = 0xCAFE_BABE;
pub const FAT_CIGAM: u32 = 0xBEBA_FECA;
pub const FAT_MAGIC_64: u32 = 0xCAFE_BABF;
pub const FAT_CIGAM_64: u32 = 0xBFBA_FECA;

pub const CPU_TYPE_ARM64: u32 = 0x0100_000C;
pub const CPU_SUBTYPE_ARM64_ALL: u32 = 0;
pub const CPU_SUBTYPE_ARM64E: u32 = 2;

pub use wsapple_macho::{LC_MAIN, LC_UNIXTHREAD, MachoSegment, ParsedMacho};
pub const LC_LOAD_DYLINKER: u32 = 0x0E;
pub const LC_SEGMENT_64: u32 = 0x19;
pub const LC_UUID: u32 = 0x1B;
pub const LC_CODE_SIGNATURE: u32 = 0x1D;

pub const DEFAULT_EXE_BASE: u64 = 0x1_0000_0000;
pub const DEFAULT_DYLD_BASE: u64 = 0x1_0400_0000;

/// Result of loading an executable + `/usr/lib/dyld` + `dyld_shared_cache` + Commpage into `VmSpace`.
#[derive(Debug, Clone)]
pub struct LoadedImage {
    pub entry_pc: u64,
    pub initial_sp: u64,
    pub exe_mh_addr: u64,
    pub dyld_mh_addr: Option<u64>,
    pub dyld_all_image_infos: u64,
    pub shared_cache_base: Option<u64>,
    pub shared_cache_size: u64,
    pub canonical_exe_path: String,
}

/// Extract the best ARM64 slice from a Fat (Universal) or Thin Mach-O 64 buffer,
/// preferring `CPU_SUBTYPE_ARM64E (2)` and falling back to `CPU_SUBTYPE_ARM64_ALL (0)`.
pub fn select_arm64_slice(data: &[u8]) -> Result<(usize, usize), String> {
    wsapple_macho::select_slice(data, wsapple_macho::Preference::Arm64e).map_err(str::to_owned)
}

pub fn parse_macho64(data: &[u8]) -> Result<ParsedMacho, String> {
    wsapple_macho::parse(data, wsapple_macho::Preference::Arm64e)
}

/// Map a parsed Mach-O 64 image into `vm` with an optional 16 KiB-aligned `slide`.
/// Returns `(mh_base_addr, text_slide)`.
pub fn map_macho_into_vm(
    vm: &mut VmSpace,
    raw_bytes: &[u8],
    parsed: &ParsedMacho,
    preferred_base: Option<u64>,
) -> Result<(u64, u64), String> {
    let slice = raw_bytes
        .get(parsed.slice_offset..)
        .and_then(|data| data.get(..parsed.slice_size))
        .ok_or("truncated Mach-O slice")?;

    let text_seg = parsed
        .segments
        .iter()
        .find(|s| s.name == "__TEXT")
        .or_else(|| parsed.segments.iter().find(|s| s.name != "__PAGEZERO"))
        .ok_or("Mach-O has no loadable segments")?;

    let slide = if let Some(target) = preferred_base {
        let base = target
            .checked_add(GUEST_PAGE_SIZE - 1)
            .map(align_down_16k)
            .ok_or("Mach-O preferred base overflow")?;
        i64::try_from(i128::from(base) - i128::from(align_down_16k(text_seg.vmaddr)))
            .map_err(|_| "Mach-O slide overflow")?
    } else {
        0
    };

    // Validate the entire layout before installing any pages. Fixed mapping
    // would otherwise silently replace another segment, the stack or dyld.
    let mut mh_addr = None;
    let mut mappings = Vec::new();
    for seg in &parsed.segments {
        if seg.name == "__PAGEZERO" || seg.vmsize == 0 {
            continue;
        }
        let seg_va = seg
            .vmaddr
            .checked_add_signed(slide)
            .ok_or("Mach-O segment slide overflow")?;
        let page_va = align_down_16k(seg_va);
        let page_off = (seg_va - page_va) as usize;
        let map_size = (page_off as u64)
            .checked_add(seg.vmsize)
            .and_then(|size| size.checked_add(GUEST_PAGE_SIZE - 1))
            .map(align_down_16k)
            .ok_or("Mach-O segment size overflow")?;

        if !vm.is_range_free(page_va, map_size) {
            return Err(format!("invalid or occupied Mach-O region '{}'", seg.name));
        }
        if seg.fileoff == 0 && seg.filesize > 0 && seg.initprot & PROT_READ != 0 {
            mh_addr = Some(seg_va);
        }

        // Kernel writes can populate RX pages without widening the guest's maximum protection.
        let bytes = slice
            .get(seg.fileoff as usize..)
            .and_then(|data| data.get(..seg.filesize as usize))
            .ok_or_else(|| format!("truncated Mach-O segment '{}'", seg.name))?;
        mappings.push((page_va, map_size, seg_va, bytes, seg));
    }
    let mh_addr = mh_addr.ok_or("missing mapped Mach-O header")?;
    mappings.sort_unstable_by_key(|m| m.0);
    if mappings.windows(2).any(|m| m[0].0 + m[0].1 > m[1].0) {
        return Err("overlapping Mach-O segments".into());
    }
    for (page_va, map_size, seg_va, bytes, seg) in mappings {
        vm.map_anon_fixed(page_va, map_size, seg.initprot, seg.maxprot)?;
        if !vm.write_bytes_force(seg_va, bytes) {
            return Err(format!("cannot populate Mach-O segment '{}'", seg.name));
        }
    }

    // Preserve the two's-complement slide returned by the original public API.
    Ok((mh_addr, slide as u64))
}

/// Map the macOS ARM64 Commpage v3 RO (`0xFFFF_F4000`) and RW (`0xFFFF_FC000`) pages.
pub fn map_commpage(vm: &mut VmSpace, clock: &HostClock) -> Result<(), String> {
    let img = build_commpage_image(clock);
    vm.map_bytes_fixed(
        COMMPAGE_RO_BASE,
        COMMPAGE_PAGE_SIZE as u64,
        &img,
        PROT_READ,
        PROT_READ,
        false,
    )?;
    vm.map_bytes_fixed(
        COMMPAGE_RW_BASE,
        COMMPAGE_PAGE_SIZE as u64,
        &img,
        PROT_READ,
        PROT_READ,
        false,
    )?;
    Ok(())
}

/// Pre-map `dyld_shared_cache_arm64e` (plus all subcaches) at slide 0 and synthesize the
/// `dyld_data    v4` Dynamic Region header at `cache_base + header.dynamic_data_offset`.
pub fn map_shared_cache(
    vm: &mut VmSpace,
    vfs: &mut GuestVfs,
) -> Result<Option<(u64, u64)>, String> {
    Ok(map_cache_with_metadata(vm, vfs)?.map(|cache| (cache.base, cache.size)))
}

struct SharedCache {
    base: u64,
    size: u64,
    uuid: [u8; 16],
}

fn map_cache_with_metadata(
    vm: &mut VmSpace,
    vfs: &mut GuestVfs,
) -> Result<Option<SharedCache>, String> {
    let main_cache_path = find_prepared_shared_cache(vfs);
    let Some(main_cache_path) = main_cache_path else {
        return Ok(None);
    };

    let main_dir = main_cache_path.parent().unwrap_or_else(|| Path::new("."));
    let main_name = main_cache_path
        .file_name()
        .and_then(|n| n.to_str())
        .unwrap_or("dyld_shared_cache_arm64e");

    let main_file = MappedFile::open_readonly(&main_cache_path)?;
    let main_hdr_len = main_file.len().min(4 * 1024 * 1024);
    let main_hdr = parse_cache_header(&main_file.as_slice()[..main_hdr_len])
        .map_err(|e| format!("parse main DSC header: {e}"))?;
    let main_mappings = parse_mappings_with_slide(&main_file.as_slice()[..main_hdr_len], &main_hdr)
        .map_err(|e| format!("parse main DSC mappings: {e}"))?;
    let subcaches = parse_subcache_entries(&main_file.as_slice()[..main_hdr_len], &main_hdr)
        .map_err(|e| format!("parse DSC subcaches: {e}"))?;

    let cache_base = main_mappings
        .first()
        .map(|m| m.address)
        .ok_or("main DSC has no mappings")?;

    // Resolve and validate all declared files before installing the first guest page.
    let mut files = vec![(main_name.to_owned(), main_file, main_mappings)];
    for sc in &subcaches {
        if !wsapple_abi::valid_suffix(&sc.file_suffix) {
            return Err(format!("invalid DSC subcache suffix {:?}", sc.file_suffix));
        }
        let sub_path = main_dir.join(format!("{main_name}{}", sc.file_suffix));
        let sub_file = MappedFile::open_readonly(&sub_path)
            .map_err(|e| format!("cannot open DSC subcache '{}': {e}", sc.file_suffix))?;
        let sub_hdr_len = sub_file.len().min(4 * 1024 * 1024);
        let sub_hdr = parse_cache_header(&sub_file.as_slice()[..sub_hdr_len])
            .map_err(|e| format!("parse subcache '{}' header: {e}", sc.file_suffix))?;
        if sub_hdr.uuid != sc.uuid {
            return Err(format!(
                "DSC subcache '{}' UUID mismatch: expected {}, got {}",
                sc.file_suffix,
                format_uuid(&sc.uuid),
                format_uuid(&sub_hdr.uuid)
            ));
        }
        let sub_mappings = parse_mappings_with_slide(&sub_file.as_slice()[..sub_hdr_len], &sub_hdr)
            .map_err(|e| format!("parse subcache '{}' mappings: {e}", sc.file_suffix))?;
        if sub_mappings
            .first()
            .and_then(|m| m.address.checked_sub(cache_base))
            != Some(sc.cache_vm_offset)
        {
            return Err(format!(
                "DSC subcache '{}' address mismatch",
                sc.file_suffix
            ));
        }
        files.push((sc.file_suffix.clone(), sub_file, sub_mappings));
    }
    // Legacy headers can omit the shared region size. Never extend past the
    // platform's VA limit, even if a modern header declares a larger region.
    let limit = if main_hdr.shared_region_size == 0 {
        crate::vm::GUEST_VA_MAX
    } else {
        cache_base
            .checked_add(main_hdr.shared_region_size)
            .filter(|&end| end <= crate::vm::GUEST_VA_MAX)
            .ok_or("invalid DSC shared region")?
    };
    let mut ranges = Vec::new();
    for (name, file, mappings) in &files {
        for m in mappings {
            if !wsapple_abi::valid_cache_mapping(
                m.address,
                m.size,
                m.file_offset,
                file.len() as u64,
                cache_base..limit,
                m.init_prot,
                m.max_prot,
            ) {
                return Err(format!("invalid or truncated DSC mapping in '{name}'"));
            }
            ranges.push((m.address, m.address + m.size));
        }
    }
    let dynamic = if main_hdr.dynamic_data_offset != 0 {
        let start = cache_base
            .checked_add(main_hdr.dynamic_data_offset)
            .ok_or("DSC dynamic region overflow")?;
        let len = main_hdr.dynamic_data_max_size.max(GUEST_PAGE_SIZE);
        if start % GUEST_PAGE_SIZE != 0 || start >= limit || len > limit - start {
            return Err("invalid DSC dynamic region".into());
        }
        ranges.push((start, start + len));
        Some(start)
    } else {
        None
    };
    ranges.sort_unstable();
    if ranges.windows(2).any(|pair| pair[0].1 > pair[1].0)
        || ranges
            .iter()
            .any(|&(start, end)| !vm.is_range_free(start, end - start))
    {
        return Err("overlapping DSC mappings".into());
    }
    let mut max_end = cache_base;
    for (_, file, mappings) in files {
        for m in mappings {
            let is_cow = (m.init_prot & PROT_WRITE) != 0;
            vm.map_file_fixed(
                m.address,
                m.size,
                file.clone(),
                m.file_offset,
                m.init_prot,
                m.max_prot,
                is_cow,
            )?;
            if m.address + m.size > max_end {
                max_end = m.address + m.size;
            }
        }
    }

    // Synthesize read-only Dynamic Region v4 (`dyld_data    v4\0`) page at `cache_base + dynamic_data_offset`.
    let guest_cache_path = "/System/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e";
    let (cache_dev, cache_ino) = vfs
        .stat_canonical(guest_cache_path)
        .map(|st| (st.dev, st.ino))
        .unwrap_or_else(|_| vfs.intern_ino(GUEST_DEV_ROOTFS, guest_cache_path));

    if let Some(dyn_va) = dynamic {
        let mut dyn_page = [0u8; GUEST_PAGE_SIZE as usize];
        dyn_page[0..16].copy_from_slice(b"dyld_data    v4\0");
        dyn_page[16..24].copy_from_slice(&(cache_dev as u64).to_le_bytes());
        dyn_page[24..32].copy_from_slice(&cache_ino.to_le_bytes());
        let path_bytes = guest_cache_path.as_bytes();
        let path_len_nul = path_bytes.len() + 1;
        let off1: usize = 0x70;
        let off2: usize = off1 + path_len_nul;
        // Offset 0x20 / size 0x58: runtime path; offset 0x24 / size 0x5c: cache file path
        dyn_page[0x20..0x24].copy_from_slice(&(off1 as u32).to_le_bytes());
        dyn_page[0x24..0x28].copy_from_slice(&(off2 as u32).to_le_bytes());
        dyn_page[0x58..0x5c].copy_from_slice(&(path_len_nul as u32).to_le_bytes());
        dyn_page[0x5c..0x60].copy_from_slice(&(path_len_nul as u32).to_le_bytes());
        dyn_page[off1..off1 + path_bytes.len()].copy_from_slice(path_bytes);
        dyn_page[off2..off2 + path_bytes.len()].copy_from_slice(path_bytes);
        vm.map_bytes_fixed(
            dyn_va,
            GUEST_PAGE_SIZE,
            &dyn_page,
            PROT_READ,
            PROT_READ,
            false,
        )?;
        if dyn_va + GUEST_PAGE_SIZE > max_end {
            max_end = dyn_va + GUEST_PAGE_SIZE;
        }
    }

    let region_size = if main_hdr.shared_region_size > 0 {
        main_hdr.shared_region_size
    } else {
        max_end.saturating_sub(cache_base)
    };
    Ok(Some(SharedCache {
        base: cache_base,
        size: region_size,
        uuid: main_hdr.uuid,
    }))
}

fn find_prepared_shared_cache(vfs: &GuestVfs) -> Option<std::path::PathBuf> {
    let candidates = [
        vfs.cache_dir.join("dyld_shared_cache_arm64e"),
        vfs.rootfs_dir
            .join("System/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e"),
        vfs.rootfs_dir
            .join("System/Library/dyld/dyld_shared_cache_arm64e"),
    ];
    candidates.into_iter().find(|p| p.exists())
}

/// Full Phase 2 process loader: maps Commpage, pre-maps `dyld_shared_cache`, maps main
/// `MH_EXECUTE` and `/usr/lib/dyld`, allocates 8 MiB main stack + guard page, and writes
/// the process arguments. Only dyld receives an extra executable header pointer before argc.
pub fn load_guest_process(
    vm: &mut VmSpace,
    vfs: &mut GuestVfs,
    clock: &HostClock,
    cwd: &str,
    guest_exe_path: &str,
    argv: &[String],
    envp: &[String],
) -> Result<LoadedImage, String> {
    // 1. Map Commpage RO & RW
    map_commpage(vm, clock)?;

    // 2. Pre-map dyld_shared_cache (if present in runtime-out)
    let shared_cache = map_cache_with_metadata(vm, vfs)?;

    // 3. Allocate 8 MiB main stack + bottom 16 KiB PROT_NONE guard page
    vm.map_anon_fixed(MAIN_STACK_GUARD, GUEST_PAGE_SIZE, PROT_NONE, PROT_NONE)?;
    vm.map_anon_fixed(
        MAIN_STACK_BASE,
        MAIN_STACK_SIZE,
        PROT_READ | PROT_WRITE,
        PROT_READ | PROT_WRITE,
    )?;

    // 4. Resolve & load main executable (`MH_EXECUTE`)
    let exe_stat = vfs
        .stat(cwd, guest_exe_path, true)
        .map_err(|e| format!("cannot stat guest executable '{guest_exe_path}': errno {e}"))?;
    let exe_host = exe_stat
        .host_path
        .as_ref()
        .ok_or_else(|| format!("guest executable '{guest_exe_path}' has no host file"))?;
    let exe_bytes =
        fs::read(exe_host).map_err(|e| format!("read '{}': {e}", exe_host.display()))?;
    let exe_parsed = parse_macho64(&exe_bytes)?;
    if exe_parsed.filetype != 2 {
        return Err("expected ARM64 MH_EXECUTE".into());
    }
    let (exe_mh_addr, exe_slide) =
        map_macho_into_vm(vm, &exe_bytes, &exe_parsed, Some(DEFAULT_EXE_BASE))?;

    // 5. Load `/usr/lib/dyld` if `LC_LOAD_DYLINKER` is present
    let mut dyld_mh_addr = None;
    let mut dyld_all_image_infos = 0u64;
    let mut dyld_dev_ino = (exe_stat.dev, exe_stat.ino);
    let entry_pc = if let Some(dylinker_path) = &exe_parsed.dylinker {
        let dyld_stat = vfs
            .stat("/", dylinker_path, true)
            .map_err(|e| format!("cannot stat dylinker '{dylinker_path}': errno {e}"))?;
        dyld_dev_ino = (dyld_stat.dev, dyld_stat.ino);
        let dyld_host = dyld_stat
            .host_path
            .as_ref()
            .ok_or_else(|| format!("dylinker '{dylinker_path}' has no host file"))?;
        let dyld_bytes =
            fs::read(dyld_host).map_err(|e| format!("read '{}': {e}", dyld_host.display()))?;
        let dyld_parsed = parse_macho64(&dyld_bytes)?;
        if dyld_parsed.filetype != 7 || dyld_parsed.dylinker.is_some() {
            return Err("expected ARM64 MH_DYLINKER without another interpreter".into());
        }
        let (dmh, dslide) =
            map_macho_into_vm(vm, &dyld_bytes, &dyld_parsed, Some(DEFAULT_DYLD_BASE))?;
        dyld_mh_addr = Some(dmh);
        if let Some(aii) = dyld_parsed.all_image_infos_vmaddr {
            dyld_all_image_infos = aii
                .checked_add_signed(dslide as i64)
                .ok_or("dyld image info slide overflow")?;
        }
        // dyld MUST enter via LC_UNIXTHREAD (not LC_MAIN)
        let pc = dyld_parsed
            .unixthread_pc
            .ok_or("dyld missing LC_UNIXTHREAD entry point")?;
        pc.checked_add_signed(dslide as i64)
            .ok_or("dyld entry slide overflow")?
    } else if let Some(pc) = exe_parsed.entry_vmaddr {
        pc.checked_add_signed(exe_slide as i64)
            .ok_or("executable entry slide overflow")?
    } else {
        return Err("executable has neither LC_LOAD_DYLINKER, LC_UNIXTHREAD, nor LC_MAIN".into());
    };

    // 6. Build argv, envp, and apple[] on the main stack.
    let mut apple_vars = vec![
        format!("executable_path={}", exe_stat.canonical_path),
        "ptr_munge=0x1122334455667788".to_string(),
        format!(
            "main_stack={MAIN_STACK_TOP:#x},{MAIN_STACK_SIZE:#x},{MAIN_STACK_TOP:#x},{MAIN_STACK_SIZE:#x}"
        ),
        format!("executable_file={:#x},{:#x}", exe_stat.dev, exe_stat.ino),
        format!("dyld_file={:#x},{:#x}", dyld_dev_ino.0, dyld_dev_ino.1),
        "executable_cdhash=0000000000000000000000000000000000000000".to_string(),
        "executable_boothash=0000000000000000000000000000000000000000".to_string(),
        "arm64e_abi=os".to_string(),
        "th_port=0x203".to_string(),
        "stack_guard=0x0123456789abcdef".to_string(),
        "malloc_entropy=0x1111111111111111,0x2222222222222222".to_string(),
    ];

    if let Some(cache) = &shared_cache {
        apple_vars.push(format!(
            "dyld_shared_cache_uuid={}",
            format_uuid(&cache.uuid)
        ));
    }
    let initial_sp = write_initial_stack(
        vm,
        dyld_mh_addr.map(|_| exe_mh_addr),
        argv,
        envp,
        &apple_vars,
    )?;

    Ok(LoadedImage {
        entry_pc,
        initial_sp,
        exe_mh_addr,
        dyld_mh_addr,
        dyld_all_image_infos,
        shared_cache_base: shared_cache.as_ref().map(|cache| cache.base),
        shared_cache_size: shared_cache.map_or(0, |cache| cache.size),
        canonical_exe_path: exe_stat.canonical_path,
    })
}

/// Push `KernelArgs` strings and pointer arrays onto the top of the main stack with 16-byte SP alignment.
pub fn write_kernel_args_to_stack(
    vm: &mut VmSpace,
    exe_mh_addr: u64,
    argv: &[String],
    envp: &[String],
    apple: &[String],
) -> Result<u64, String> {
    write_initial_stack(vm, Some(exe_mh_addr), argv, envp, apple)
}

pub(crate) fn write_initial_stack(
    vm: &mut VmSpace,
    dyld_executable_header: Option<u64>,
    argv: &[String],
    envp: &[String],
    apple: &[String],
) -> Result<u64, String> {
    let mut sp = MAIN_STACK_TOP - 64;

    let mut push_cstr = |s: &str| -> Result<u64, String> {
        let bytes = s.as_bytes();
        let len = bytes.len() + 1;
        sp -= len as u64;
        if !vm.guest_write_bytes(sp, bytes) || !vm.guest_write_bytes(sp + bytes.len() as u64, &[0])
        {
            return Err("failed writing string to guest stack".into());
        }
        Ok(sp)
    };

    let mut apple_ptrs = Vec::with_capacity(apple.len());
    for a in apple {
        apple_ptrs.push(push_cstr(a)?);
    }
    let mut envp_ptrs = Vec::with_capacity(envp.len());
    for e in envp {
        envp_ptrs.push(push_cstr(e)?);
    }
    let mut argv_ptrs = Vec::with_capacity(argv.len());
    for a in argv {
        argv_ptrs.push(push_cstr(a)?);
    }

    // Align string pool end down to 16 bytes
    sp &= !15;

    // Optional dyld header, argc, and three null-terminated pointer arrays.
    let words = usize::from(dyld_executable_header.is_some())
        + 1
        + argv_ptrs.len()
        + 1
        + envp_ptrs.len()
        + 1
        + apple_ptrs.len()
        + 1;
    let total_bytes = (words * 8) as u64;
    sp = (sp - total_bytes) & !15;

    let mut cur = sp;
    let mut write_u64 = |val: u64| -> Result<(), String> {
        if !vm.guest_write_bytes(cur, &val.to_le_bytes()) {
            return Err("failed writing KernelArgs slot to guest stack".into());
        }
        cur += 8;
        Ok(())
    };

    if let Some(header) = dyld_executable_header {
        write_u64(header)?;
    }
    write_u64(argv_ptrs.len() as u64)?;
    for p in argv_ptrs {
        write_u64(p)?;
    }
    write_u64(0)?;
    for p in envp_ptrs {
        write_u64(p)?;
    }
    write_u64(0)?;
    for p in apple_ptrs {
        write_u64(p)?;
    }
    write_u64(0)?;

    Ok(sp)
}
