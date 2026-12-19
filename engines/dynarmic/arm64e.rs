//! WSM's canonical-address execution mode for the pinned A64 frontend.
//! Lower instructions at fetch time only. Data reads, the firmware and the
//! icache invalidation mechanism continue to see the original guest bytes.

use super::{ThreadContext, VmSpace, data_addr};
use std::hash::{DefaultHasher, Hasher};
use wsm_fwprep::cache::arm64e_rewrite::{A64_NOP, PatchKind, rewrite_arm64e_instruction};

pub(super) fn translate(word: u32) -> u32 {
    if word & 0xffff_ffe0 == 0xd53b_e040 {
        // CNTVCT_EL0 and CNTPCT_EL0 share the guest's 24 MHz clock.
        return 0xd53b_e020 | (word & 31);
    }
    let Some((lowered, kind)) = rewrite_arm64e_instruction(word) else {
        return word;
    };
    match kind {
        // The offline decoder also supports a different execution mode
        // using TLS traps and a patches file. Keep Dynarmic's inline TLS
        // accesses and handle non-representable instructions below.
        PatchKind::MrsTpidrroToSvc
        | PatchKind::MrsTpidrToSvc
        | PatchKind::MsrTpidrToSvc
        | PatchKind::PacgaToMovzZero
        | PatchKind::LdraaLdrabToSvcFallback => word,
        // Zero-modifier forms require Rn=31. Preserve invalid encodings.
        PatchKind::PacSignOrAuthToNop
            if word & 0xffff_e000 == 0xdac1_2000 && (word >> 5) & 31 != 31 =>
        {
            word
        }
        // AND-immediate Rd=31 writes SP, whereas XPAC XZR discards its result.
        PatchKind::XpaciXpacdToAnd if word != 0xd503_20ff && word & 31 == 31 => A64_NOP,
        // The data address space uses Top Byte Ignore. Preserve the software
        // tag, including the flags in Objective-C class data pointers.
        PatchKind::XpaciXpacdToAnd if word & !31 == 0xdac1_47e0 => {
            let rd = word & 31;
            0x9248_dc00 | (rd << 5) | rd // AND Xd, Xd, #0xff00_ffff_ffff_ffff
        }
        _ => lowered,
    }
}

/// Handle one instruction requiring more than one A64 operation. A fault
/// leaves PC, the destination and the writeback register at the faulting op.
pub(super) fn emulate(vm: &mut VmSpace, ctx: &mut ThreadContext, pc: u64) -> bool {
    let Some(word) = vm.fetch_code_u32(pc) else {
        return false;
    };
    let rd = (word & 31) as usize;
    let rn = ((word >> 5) & 31) as usize;
    let result = if word & 0xffff_fc00 == 0x1e7e_0000 {
        fjcvtzs(ctx, rn)
    } else if word & 0xffe0_fc00 == 0x9ac0_3000 {
        // PACGA is a general-purpose tag. This guest model has no hardware
        // keys, so provide a deterministic, operand-dependent 32-bit tag.
        let rm = ((word >> 16) & 31) as usize;
        let mut hash = DefaultHasher::new();
        hash.write_u64(ctx.x.get(rn).copied().unwrap_or(0));
        hash.write_u64(ctx.x.get(rm).copied().unwrap_or(ctx.sp));
        hash.finish() & 0xffff_ffff_0000_0000
    } else if word & 0xff20_0400 == 0xf820_0400 {
        // LDRAA/LDRAB have a signed ten-bit offset scaled by eight. Only
        // the positive non-indexed and small displacements fit ordinary LDR.
        let writeback = word & (1 << 11) != 0;
        if writeback && rd == rn && rn != 31 {
            return false;
        }
        let offset = i64::from((word >> 12) & 511) - i64::from((word >> 22) & 1) * 512;
        let base = ctx.x.get_mut(rn).unwrap_or(&mut ctx.sp);
        let addr = base.wrapping_add_signed(offset * 8);
        let mut bytes = [0; 8];
        if !vm.guest_read_bytes(data_addr(addr), &mut bytes) {
            ctx.pc = pc;
            return true;
        }
        if writeback {
            *base = addr;
        }
        u64::from_le_bytes(bytes)
    } else {
        return false;
    };
    if let Some(dest) = ctx.x.get_mut(rd) {
        *dest = result;
    }
    ctx.pc = pc.wrapping_add(4);
    true
}

fn fjcvtzs(ctx: &mut ThreadContext, rn: usize) -> u64 {
    // JavaScript ToInt32 truncates and wraps instead of saturating. Z
    // indicates exact signed conversion, with negative zero distinguished.
    const FPCR_FZ: u32 = 1 << 24;
    const FPSR_IDC: u32 = 1 << 7;
    const FPSR_IXC: u32 = 1 << 4;
    const FPSR_IOC: u32 = 1;
    let mut input = f64::from_bits(ctx.v[rn][0]);
    if input.is_subnormal() && ctx.fpcr & FPCR_FZ != 0 {
        ctx.fpsr |= FPSR_IDC;
        input = 0.0_f64.copysign(input);
    }
    let integer = input.trunc();
    ctx.nzcv = 0;
    if !(f64::from(i32::MIN)..=f64::from(i32::MAX)).contains(&integer) {
        ctx.fpsr |= FPSR_IOC;
    } else if input != integer {
        ctx.fpsr |= FPSR_IXC;
    } else if input.to_bits() != (-0.0_f64).to_bits() {
        ctx.nzcv = 1 << 30;
    }
    u64::from((integer % 4_294_967_296.0) as i64 as u32)
}
