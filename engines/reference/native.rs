//! Native straight-line A64 blocks for the Windows ARM64 reference machine.
//! Keep x17 for Cpu, x18 for Windows, and all nonvolatile registers untouched.
//! The checked interpreter handles control flow, guest memory, SP and traps.
use super::{
    Cpu,
    arm::{self, Op},
};
use std::{ffi::c_void, mem::offset_of, ptr::NonNull};
use windows_sys::Win32::System::{
    Diagnostics::Debug::FlushInstructionCache, Memory::*, Threading::GetCurrentProcess,
};

pub(super) struct Block {
    code: NonNull<c_void>,
    pub len: u64,
}

impl Drop for Block {
    fn drop(&mut self) {
        // SAFETY: the allocation is private to this block.
        unsafe {
            VirtualFree(self.code.as_ptr(), 0, MEM_RELEASE);
        }
    }
}

fn eligible(word: u32) -> bool {
    match arm::decode(word) {
        Some(Op::Mov { rd, .. }) => rd < 17,
        Some(Op::Add { rd, rn, flags, .. }) => rn < 17 && (rd < 17 || (flags && rd == 31)),
        Some(Op::Nop) => true,
        _ => false,
    }
}

impl Block {
    pub fn new(words: &[u32]) -> Result<Option<Self>, String> {
        let len = words
            .iter()
            .take(64)
            .take_while(|&&word| eligible(word))
            .count();
        if len == 0 {
            return Ok(None);
        }

        const FLAGS: u32 = offset_of!(Cpu, nzcv) as u32 / 4;
        const _: () = assert!(offset_of!(Cpu, x) == 0);
        // LDR/STR Xt, [x17, #8*t]. Only copy registers touched by this block.
        let mut live = 0u32;
        let mut dirty = 0u32;
        let mut flags = false;
        for &word in &words[..len] {
            match arm::decode(word).unwrap() {
                Op::Mov { rd, .. } => dirty |= 1 << rd,
                Op::Add {
                    rd, rn, flags: set, ..
                } => {
                    live |= (1 << rn) & !dirty;
                    if rd != 31 {
                        dirty |= 1 << rd;
                    }
                    flags |= set;
                }
                _ => {}
            }
        }
        let mut code = vec![0xaa0003f1u32]; // mov x17, x0
        let slot = |r: u32| (r << 10) | (17 << 5) | r;
        for r in 0..17 {
            if live & (1 << r) != 0 {
                code.push(0xf9400000 | slot(r));
            }
        }
        code.extend_from_slice(&words[..len]);
        for r in 0..17 {
            if dirty & (1 << r) != 0 {
                code.push(0xf9000000 | slot(r));
            }
        }
        if flags {
            code.push(0xd53b4200); // mrs x0, nzcv
            code.push(0xb9000000 | (FLAGS << 10) | (17 << 5)); // str w0, [x17, #nzcv]
        }
        code.push(0xd65f03c0); // ret
        let size = std::mem::size_of_val(code.as_slice());
        // SAFETY: allocate writable memory, finish the copy, then publish RX only.
        unsafe {
            let ptr = VirtualAlloc(
                std::ptr::null(),
                size,
                MEM_COMMIT | MEM_RESERVE,
                PAGE_READWRITE,
            );
            let block = Self {
                code: NonNull::new(ptr)
                    .ok_or_else(|| std::io::Error::last_os_error().to_string())?,
                len: len as u64,
            };
            std::ptr::copy_nonoverlapping(code.as_ptr(), ptr.cast(), code.len());
            let mut old = 0;
            if VirtualProtect(ptr, size, PAGE_EXECUTE_READ, &mut old) == 0
                || FlushInstructionCache(GetCurrentProcess(), ptr, size) == 0
            {
                return Err(std::io::Error::last_os_error().to_string());
            }
            Ok(Some(block))
        }
    }

    pub fn run(&self, cpu: &mut Cpu) {
        // SAFETY: the only guest words admitted above are register-only operations
        // with no access to the base pointer, stack, return address or Windows TLS.
        unsafe {
            let f: unsafe extern "system" fn(*mut Cpu) = std::mem::transmute(self.code.as_ptr());
            f(cpu);
        }
        cpu.pc += 4 * self.len;
    }
}

// A main return must not land on a guest mapping or escape through host LR.
pub(super) const RETURN_PC: u64 = crate::vm::GUEST_VA_MAX;

impl super::Machine {
    /// Load a freestanding ARM64 MH_EXECUTE with one read-only executable mapping.
    /// The guest may read literals through the Darwin ABI but never write text.
    pub fn from_freestanding(
        bytes: &[u8],
        argv: &[String],
        envp: &[String],
    ) -> Result<Self, String> {
        use crate::vm::{
            GUEST_PAGE_SIZE, MAIN_STACK_BASE, MAIN_STACK_GUARD, MAIN_STACK_SIZE, PROT_EXEC,
            PROT_READ, PROT_WRITE, VmSpace,
        };
        let image = wsapple_macho::parse(bytes, wsapple_macho::Preference::Arm64)?;
        if image.filetype != 2
            || image.dylinker.is_some()
            || image.main_entryoff.is_none()
            || image.cpusubtype & 0x00ffffff != crate::loader::CPU_SUBTYPE_ARM64_ALL
        {
            return Err(
                "expected freestanding ARM64 MH_EXECUTE with LC_MAIN, without dyld or ARM64e"
                    .into(),
            );
        }
        let mut mappings = image
            .segments
            .iter()
            .filter(|s| s.name != "__PAGEZERO" && s.vmsize != 0);
        let text = mappings.next().ok_or("missing executable mapping")?;
        if mappings.next().is_some()
            || text.initprot != (PROT_READ | PROT_EXEC)
            || text.filesize > text.vmsize
            || text.vmsize > 256 << 20
        {
            return Err("native ARM64 currently requires a single RX segment up to 256 MiB".into());
        }
        let mut vm = VmSpace::new();
        let rw = PROT_READ | PROT_WRITE;
        vm.map_anon_fixed(MAIN_STACK_GUARD, GUEST_PAGE_SIZE, 0, 0)?;
        vm.map_anon_fixed(MAIN_STACK_BASE, MAIN_STACK_SIZE, rw, rw)?;
        let (base, _) = crate::loader::map_macho_into_vm(&mut vm, bytes, &image, None)?;
        let mut rx = vec![0; text.vmsize as usize];
        if !vm.read_bytes(base, &mut rx) {
            return Err("cannot read ARM64 executable mapping".into());
        }
        let program = argv.first().ok_or("missing guest argv[0]")?;
        let apple = [format!("executable_path={program}")];
        let sp = crate::loader::write_initial_stack(&mut vm, None, argv, envp, &apple)?;
        let mut memory = super::Memory::new(MAIN_STACK_BASE, MAIN_STACK_SIZE as usize);
        if !vm.read_bytes(MAIN_STACK_BASE, &mut memory.data) {
            return Err("cannot read ARM64 main stack".into());
        }
        drop(vm);
        let pc = image.entry_vmaddr.ok_or("missing executable entry")?;
        let words = rx[..text.filesize as usize]
            .chunks_exact(4)
            .map(|b| u32::from_le_bytes(b.try_into().unwrap()))
            .collect::<Vec<_>>();
        memory.image = Some((base, rx));
        let mut machine = Self::new(base, &words, memory)?;
        machine.cpu.pc = pc;
        machine.cpu.sp = sp;
        machine.cpu.x[0] = argv.len() as u64;
        machine.cpu.x[1] = sp + 8;
        machine.cpu.x[2] = machine.cpu.x[1] + 8 * (argv.len() as u64 + 1);
        machine.cpu.x[3] = machine.cpu.x[2] + 8 * (envp.len() as u64 + 1);
        machine.cpu.x[30] = RETURN_PC;
        Ok(machine)
    }
}
