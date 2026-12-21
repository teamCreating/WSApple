//! Adapt the pinned Dynarmic front end to WSM's canonical-address ABI.
//! Lower instructions on the JIT fetch path only. Guest reads, dyld, code
//! signatures and instruction-cache invalidations all use the original bytes.

use super::{ThreadContext, VmFault, VmSpace, data_addr};
use std::hash::{BuildHasher, RandomState};
use std::sync::LazyLock;
use wsm_fwprep::cache::arm64e_rewrite::{PatchKind, rewrite_arm64e_instruction};

fn casp(word: u32) -> bool {
    word & 0xffa0_7c00 == 0x4820_7c00
}

pub(super) fn translate(word: u32) -> u32 {
    // Darwin uses one timebase and no virtual counter offset.
    if word & !31 == 0xd53b_e040 {
        return 0xd53b_e020 | (word & 31); // CNTVCT_EL0 -> CNTPCT_EL0
    }
    // This Dynarmic revision emits a direct 128-bit CASP only with fastmem.
    // Route it to the checked VM operation below on the page-table backend.
    if casp(word) {
        return 0xd420_0000;
    }
    match rewrite_arm64e_instruction(word) {
        // TLS is native. Generic codes and extended loads need register state.
        Some((
            _,
            PatchKind::MrsTpidrroToSvc
            | PatchKind::MrsTpidrToSvc
            | PatchKind::MsrTpidrToSvc
            | PatchKind::PacgaToMovzZero
            | PatchKind::LdraaLdrabToSvcFallback,
        ))
        | None => word,
        Some((op, _)) => op,
    }
}

pub(super) fn execute(
    word: u32,
    ctx: &mut ThreadContext,
    vm: &mut VmSpace,
) -> Option<Result<(), VmFault>> {
    let rd = (word & 31) as usize;
    let rn = ((word >> 5) & 31) as usize;
    let rm = ((word >> 16) & 31) as usize;
    let base = |r| *ctx.x.get(r).unwrap_or(&ctx.sp);
    let value = if word & 0xffe0_fc00 == 0x9ac0_3000 {
        // PACGA uses an implementation-defined keyed function. A single
        // process key is shared by all threads of this Darwin task.
        static KEY: LazyLock<RandomState> = LazyLock::new(RandomState::new);
        KEY.hash_one((ctx.x.get(rn).copied().unwrap_or(0), base(rm))) & 0xffff_ffff_0000_0000
    } else if word & 0xffff_fc00 == 0x1e7e_0000 {
        // FJCVTZS converts by truncating and wrapping modulo 2^32.
        let d = f64::from_bits(ctx.v[rn][0]);
        let result = (d % 4294967296.0) as i64 as u32;
        let exact = f64::from(result as i32).to_bits() == d.to_bits();
        ctx.nzcv = (exact as u32) << 30;
        if !d.is_finite() || d.trunc() != f64::from(result as i32) {
            ctx.fpsr |= 1; // IOC
        } else if d != d.trunc() {
            ctx.fpsr |= 1 << 4; // IXC
        }
        u64::from(result)
    } else if word & 0xff20_0400 == 0xf820_0400 {
        // LDRAA/B use a signed 10-bit scaled offset and optional writeback.
        let writeback = word & (1 << 11) != 0;
        if writeback && rd == rn && rn != 31 {
            return None;
        }
        let offset = ((word >> 12) & 511) as i64 - ((word >> 22) & 1) as i64 * 512;
        let addr = base(rn).wrapping_add_signed(offset * 8);
        let mut bytes = [0; 8];
        if !vm.guest_read_bytes(data_addr(addr), &mut bytes) {
            return Some(Err(vm.last_fault.take()?));
        }
        if writeback {
            *ctx.x.get_mut(rn).unwrap_or(&mut ctx.sp) = addr;
        }
        u64::from_le_bytes(bytes)
    } else if casp(word) && (rd | rm) & 1 == 0 {
        let pair = |r: usize| {
            u128::from(ctx.x[r]) | (u128::from(ctx.x.get(r + 1).copied().unwrap_or(0)) << 64)
        };
        let old = vm.compare_pair(data_addr(base(rn)), pair(rm), pair(rd));
        return Some(old.map(|old| {
            ctx.x[rm] = old as u64;
            if rm != 30 {
                ctx.x[rm + 1] = (old >> 64) as u64;
            }
        }));
    } else {
        return None;
    };
    if rd != 31 {
        ctx.x[rd] = value;
    }
    Some(Ok(()))
}
